# Tessera

![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)

[English](README.md) | 简体中文

C++23 header-only **compile-time minimal perfect hash map**。对固定键集，Tessera 在常量求值中完成种子搜索、分桶、位移求解和槽位重排；运行时只执行求解好的布局。

```
hash -> 一次 64 位种子乘法 -> bucket word -> Bloom 位 -> entries_[slot] -> 校验完整 Key
```

没有探测循环、rank 辅助数组、空槽或运行时分配。命名空间为 `tessera`，容器为 `tessera::map`。

## 快速开始

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});

static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());

// 重复查询可复用预哈希 token；仍会校验完整 Key。
constexpr auto not_found_hash = http.hash_for("NOT FOUND"sv);
static_assert(http.at("NOT FOUND"sv, not_found_hash) == 404);
```

## API

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = /* constexpr-friendly default */,
          class Equal = std::equal_to<>>
class tessera::map;
```

- `N` 是精确条目数，Key 必须唯一。只读接口：`find`、`contains`、`count`、`at`、`operator[]`。`at` 缺键抛 `tessera::out_of_range`；`operator[]` 要求键存在，否则未定义行为。
- `size()`、`empty()` 为常量表达式；`begin/end` 按完美哈希槽位顺序迭代，不保证输入顺序。`operator==` 比较键值映射，与布局无关。
- 透明查询：`std::string_view` 键接受字面量、`const char*` 和 `std::string`；默认字符串比较逐字节覆盖，自定义 `Equal` 始终调用。
- `Hash`、`Equal` 必须是空类型、默认可构造、`noexcept` 可调用。默认可哈希整数、枚举、`std::string_view`、`std::string`；其它类型回退到 `std::hash`（不保证 constexpr）。
- 默认整数/枚举直接进入种子乘法，不再做 MUM 归一化。自定义 Hash 若保证返回至少 64 位且已 avalanche，可声明 `static constexpr bool is_avalanching = true` 或 `using is_avalanching = void;`；否则表先做一次 MUM。两个不同 Key 共用同一 64 位表哈希时无法修复，构造失败。
- Key、Value 为 structural 类型时，表可作 NTTP：`template<auto Map>`。
- 预哈希：`auto token = map.hash_for(query);` 返回 8 B 不透明 `hashed_key`，可与 query 一起缓存；`find/contains/count/at(query, token)` 跳过用户哈希，其余校验照常。token 必须来自同一 Key/Hash/N 的表且对应相等查询。

### 构造

```cpp
// 1–32 条：显式写出 Key/Value，数量自动推导。
constexpr auto status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201});

// 更多条目或已有 pair 数据：std::array / C 数组；左值复制，右值移动。
constexpr std::array entries{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
```

不接受 `make_map(std::pair{...}, ...)` 的对象直传，也没有字面量 DSL；自定义策略写作 `make_map<Key, Value, MyHash, MyEqual>(items)`。

## 设计

### 编译期求解

1. 每个 Key 只哈希一次，得到 64 位表哈希；重试 seed 时复用。
2. 每次尝试用一个**奇数 64 位种子** `seed_`：`mixed = hash * seed_`，高 32 位选 bucket，低 32 位选 base。
3. 按桶大小降序放置。桶内 base 重复则换 seed；单键桶用**后继并查集**直接找下一个空槽，多键桶搜索循环位移 `d`，直到所有槽位唯一且无占用。
4. 成功后把条目重排到槽位顺序，把位移与桶的 Bloom 掩码压进 `bucket_words_`。最多尝试 256 个确定性 seed；失败路径会区分重复 Key 与哈希碰撞。

求解器的临时数组只存在于编译期。同一键集与策略得到与输入顺序无关的确定性布局。

### 运行时查找

```cpp
mixed  = hash * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (bloom bit for hash is absent) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

- `reduce32(x, N)`：N 为 2 的幂时取高 `log2(N)` 位；否则做 Lemire fast-range：`floor(x*N/2^32)`。
- bucket word：`N ≤ 65536` 用 `uint32_t`（位移 + 16 位 Bloom 掩码）；更大用 `uint64_t` + 32 位 Bloom。Bloom 是桶内每个 Key 的 hash 派生 bit 的 OR；空桶为 0。Bloom 只可能误放行，不会漏掉存在的 Key。
- `entries_` 只有 N 项，恰好占 N 个槽；`sizeof(map)` 就是表对象大小（不含 Key/Value 自身拥有的堆资源）。公开字段只用于 structural NTTP，不应修改。

### 代价与限制

- 编译时间就是求解时间：每个 seed O(N)，多键桶的位移扫描最坏可到 O(N²)。本机 GCC 16.2 `-O2` 下，N=16384 的单表约 28 秒。
- CMake 为测试和基准放宽常量求值：GCC `-fconstexpr-ops-limit=1000000000`、Clang `-fconstexpr-steps=1000000000`、MSVC `/constexpr:steps1000000000`。大表建议拆到独立翻译单元。
- 未知查询仍必须哈希并校验完整 Key；只有 Key 本身是编译期常量时，整个查找才可能被折叠为常量。
- Hash 必须足够分散；全常量 hasher 会被拒绝，不会退化为运行时探测。
- 标准基线为 C++23；当前布局不依赖 C++26 的 constexpr 异常或持久化动态分配。

## 性能

2026-12-23，i7-4700MQ / GCC 16.2 / `-O2 -DNDEBUG`；同进程交替测量旧分组指纹后端与当前后端，中位数（ns/查询）：

| N | Key | hit：旧 → 新 | miss：旧 → 新 |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

命中改善约 **14%–41%**，未命中改善约 **26%–42%**。完整数据、对象大小与被淘汰的实验见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)；调研记录见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)。这些是共享 CPU 上的本地微基准，不是跨库普遍排名。

## 构建与测试

需要 CMake ≥ 3.28；依赖由 FetchContent 固定版本与 SHA256。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

选项：`TESSERA_BUILD_TESTS`（默认 ON）、`TESSERA_BUILD_DEMO`（默认 ON）、`TESSERA_BUILD_BENCHMARKS`（默认 OFF），基准规模由 `TESSERA_BENCHMARK_SIZES` / `TESSERA_SCENARIO_SIZES` 选择：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) 在 Ubuntu（GCC 14、Clang 18）和 Windows（MSVC）运行测试、demo 与基准烟测。本地快速迭代可用 `xmake.lua`，规范入口是 CMake。

## 取舍与相关工作

- 当前实现属于 CHD 族（桶 + 循环位移、大桶优先），但没有 rank 位图、二次位移或压缩 pilot 表；与 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[Rust phf](https://github.com/rust-phf/rust-phf)、[PtrHash](https://arxiv.org/abs/2502.15539) 同属静态完美哈希谱系。
- 不采用 [static_maps](https://arxiv.org/abs/2602.22506) 中不保存 Key 的变体：对不存在的 Key，它可能返回另一个 Key 的 value。Tessera 始终保留 Key 并验证相等。
- 不引入动态扩容、tombstone、rehash、allocator 或运行时配置。更多设计见 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)。

MIT License，见 [LICENSE](LICENSE)。
