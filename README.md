# Tessera

![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)

**Tessera 是一个 C++23、header-only 的编译期最小完美哈希表。**

它不是“把普通哈希表的构造放进 constexpr”那么简单。对给定键集，Tessera 把最贵的部分全部放在编译期：**种子搜索、分桶、冲突位移求解、Bloom 掩码构造、最终槽位排布**。编译期产出的是一个已经求解好的布局；运行时没有探测循环、辅助 rank 表、空槽或扩容状态。

固定键集上的查询因而只需要：

```
用户哈希 -> 一个 64 位种子乘法 -> bucket word -> Bloom 位 -> entries_[slot] -> 校验完整 Key
```

命名空间是 `tessera`，容器是 `tessera::map`。

## 快速开始

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});

static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());

// 重复查询可复用不透明哈希 token（省去用户哈希，仍做完整 Key 校验）：
constexpr auto not_found_hash = http.hash_for("NOT FOUND"sv);
static_assert(http.at("NOT FOUND"sv, not_found_hash) == 404);
```

demo 使用 C++23 `std::print`；GCC 下它会自动链接 `stdc++exp`。不需要 demo 时设 `-DTESSERA_BUILD_DEMO=OFF`。

## 核心特性

- **编译期求解，不是运行时碰运气**：每个表都有 `seed_`、`bucket_words_`、`entries_`；运行时只有固定数量的指令和访问。
- **最小完美哈希**：N 个键放入恰好 N 个槽，`entries_` 就是最终槽位表，无需 rank/index 中间数组。
- **~1 次哈希 + 1 次种子乘法 + 2 次数据访问**：查 bucket word 得到位移与 Bloom 位；查 `entries_[slot]` 得到键值。没有探测链，也没有逐字节组的 SIMD 比较。
- **未命中也有快速拒绝路径**：bucket word 里的 16/32 位 Bloom 掩码在访问 `entries_` 前过滤绝大多数缺键；即使 Bloom 命中，仍以完整 Key 的 `Equal` 作最终判断。
- **编译期友好的现代 C++**：`constexpr` 查询、结构性非类型模板参数（NTTP）、透明查询、可定制 `Hash`/`Equal`、`hashed_key` 预哈希 token、owning key、move-only value。
- **小内存、无分配**：表是普通 `std::array` 数据，可放在 `.rodata`；运行时不分配、不修改。

## 编译期求解出的布局

对 64 位表哈希 `h`，存在表里的核心参数是一个奇数 64 位乘子 `seed_`：

```
mixed  = h * seed_
bucket = reduce32(high32(mixed), N)
base   = reduce32(low32(mixed), N)
word   = bucket_words_[bucket]
if ((word >> displacement_bits) 的 Bloom 位不含 h 的位) return end;
slot   = (base + (word & displacement_mask)) mod N
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

- `reduce32(x, N)` 在 N 是 2 的幂时是取高 `log2(N)` 位的右移；否则是一次 Lemire fast-range 乘法 `floor(x*N/2^32)`。
- `N = 65536` 及以下：bucket word 为 `uint32_t`，低位是位移，高位是 16 位 Bloom 掩码；更大时为 `uint64_t` + 32 位 Bloom。
- Bloom 掩码是桶内所有 key 各置一个 hash 派生 bit 的 OR。空桶掩码为 0，永不放行。Bloom 只会误放行、不会漏掉存在的键。

### 编译期做了什么

1. 对所有键各计算一次 64 位表哈希（种子重试时复用）。
2. 每次种子尝试按 `bucket` 计数排序分桶；桶内 `base` 有重复则直接换 seed。
3. 桶按大小降序放置：每个桶搜索一个循环位移 `d ∈ [0, N)`，使桶内所有键的 `(base + d) mod N` 不同且不占用已有槽。单键桶用**后继并查集**直接找下一空槽；多键桶顺序扫描 `d`。
4. 成功时，将 `entries_` 重排为槽位顺序，把位移与桶 Bloom 掩码压进 `bucket_words_`。失败则尝试下一个确定性奇数 seed，最多 256 次。
5. 若首次失败，会先区分**重复 Key** 与**两个不同 Key 共用同一 64 位哈希**，分别给出明确的 `construction_error`。

同一键集与策略得到与输入顺序无关的确定性布局。公开的 `entries_`、`bucket_words_`、`seed_` 只为 structural NTTP 而公开，调用方不应修改。

### 代价

- 编译时间就是求解时间；每个 seed O(N)，多键桶的位移扫描最坏可到 O(N²)。N=16384 的单表在本机 GCC 16.2 `-O2` 下约 28 秒，主要花在常量求值与生成对象上。
- CMake 为测试与基准放宽了常量求值限制：GCC `-fconstexpr-ops-limit=1000000000`、Clang `-fconstexpr-steps=1000000000`、MSVC `/constexpr:steps1000000000`。大表建议拆到独立翻译单元。
- 未知查询仍必须哈希完整 Key 并校验完整 Key；只有**查询本身是编译期常量**时，编译器才能把整个查找折叠成常量。
- `Hash` 必须足够分散。两个不同 Key 的 64 位表哈希相同无法通过 seed 修复；构造会抛出带 `same 64-bit hash` 信息的 `construction_error`（编译期为诊断）。因此全常量 hasher 不再被容纳。默认整数/枚举哈希不做额外的 MUM 归一化，字符串哈希内部已 avalanche。
- C++23 是基线；本机 GCC 16.2 的 `-std=c++26` 支持 constexpr exception，但仍不支持持久化的 constexpr 动态分配，而本布局不依赖它。

## API

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = /* constexpr-friendly default */,
          class Equal = std::equal_to<>>
class tessera::map;
```

- `N` 是精确条目数；Key 必须唯一。`size()`、`empty()` 为常量表达式；`begin/end` 按完美哈希槽位顺序迭代（非输入顺序）。
- 只读接口：`find`、`contains`、`count`、`at`、`operator[]`。`at` 缺键抛 `tessera::out_of_range`；`operator[]` 要求键存在（否则 UB）。`operator==` 按键值映射比较，与输入顺序、内部布局无关。
- 透明查询：`std::string_view` 键可直接用字面量、`const char*`、`std::string` 查询；默认字符串比较有覆盖每个字节的快速路径。
- `Hash`、`Equal` 必须是空类型、默认可构造、`noexcept` 可调用。默认可哈希整数、枚举、`std::string_view`、`std::string`；其它类型回退到 `std::hash`（constexpr 不保证）。自定义 hasher 返回至少 64 位且已经 avalanche 时，声明 `static constexpr bool is_avalanching = true`（或 `using is_avalanching = void;`）可跳过 MUM。
- 键与值都是 structural 类型时，表可作 `template<auto Map>` 的非类型模板参数。

### 构造语法

```cpp
// 1–32 条：显式写出 Key/Value，条目数自动推导。
constexpr auto status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201});

// 更多条目或已有 pair 数据：std::array / C 数组；左值复制，右值移动。
constexpr std::array entries{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
```

不接收 `make_map(std::pair{...}, ...)` 的对象直传，也没有字符串字面量 DSL：要么显式写 `{key, value}`，要么传数组。自定义策略写在 `Key, Value` 后面：`make_map<Key, Value, MyHash, MyEqual>(items)`。

### 预哈希查询

`hashed_key hash_for(query)` 返回 8 B 不透明 token（不能由裸整数隐式构造）。将其与查询缓存后，`find/contains/count/at(query, token)` 跳过用户哈希；seed 乘法、Bloom 过滤、slot 求解与完整 Key 校验仍然执行。token 必须来自同一 Key/Hash/N 的表且对应相等查询；不匹配的 token 行为为未找到，不会返回不等键的 value。没有 token 版 `operator[]`。

## 性能

2026-12-23，本机 i7-4700MQ / GCC 16.2 / `-O2 -DNDEBUG`：同进程配对比较**旧分组指纹后端**与当前完美哈希后端。N=1024 / 4096 / 16384，每组取中位数（ns/查询）：

| N | Key | hit：旧 → 新 | miss：旧 → 新 |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

所有 12 个单元改善：命中约 **−14% 到 −41%**，未命中约 **−26% 到 −42%**。命中热路径的优化包括：默认整数不做重复 MUM、恰好 16 B 的字符串只做一次 128 位 MUM、每个表只有一次 64 位 seed 乘法、无探测循环。完整数据、对象大小、被淘汰的实验与复现方法见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)；调研记录见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)。

这些是共享 CPU 上的本地微基准，不是跨库的普遍排名；`unordered_dense` 等仍是有力对照。本库的说法仅限“固定槽位布局下，单次查找需要的最少工作”。

## 构建、测试与 CI

推荐 CMake ≥ 3.28；依赖由 FetchContent 固定版本与 SHA256。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

选项：`TESSERA_BUILD_TESTS`（默认 ON）、`TESSERA_BUILD_DEMO`（默认 ON）、`TESSERA_BUILD_BENCHMARKS`（默认 OFF）。基准规模通过 `TESSERA_BENCHMARK_SIZES` / `TESSERA_SCENARIO_SIZES` 选择，例如：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) 在 Ubuntu（GCC 14 与 Clang 18）和 Windows（MSVC）运行测试、demo 与基准烟测。测试覆盖 constexpr/运行时查询、1–32 元花括号构造、数组/C 数组、空表、重复键、透明查询、自定义 Hash/Equal、token、NTTP、owning `std::string`、move-only value、长字符串逐字节哈希/比较，以及**布局不变量：每个键唯一落槽、槽位全覆盖、bucket word 编码正确**。还验证常量哈希/碰撞哈希的诊断。

本地快速迭代可用 `xmake.lua`（SDK 路径用命令行指定，不写死）。完整构建契约以 CMake 为准。

## 设计取舍与相关工作

- 只保留静态只读表、`Hash`/`Equal` 两种策略与单一固定布局；不引入动态扩容、有序索引、第二套 index 类型或运行时配置面。
- 求解器属于 CHD（Hash, Displace, and Compress）族：桶 + 循环位移，按桶大小降序放置，最终得到无需探测的槽位；但没有 CHD 的 rank 位向量，也不使用二次位移或压缩 pilot 表。与 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[Rust phf](https://github.com/rust-phf/rust-phf)、[PtrHash](https://arxiv.org/abs/2502.15539) 同属静态完美哈希谱系；当前实现优先单次查询的延迟。
- [static_maps: consteval std::map and std::unordered_map](https://arxiv.org/abs/2602.22506) 用两级 FKS 完美哈希与可窄化字段；其不存 Key 的变体可能在缺键时返回另一个键的 value。Tessera 始终保留 Key 并验证相等，没有拿正确性换吞吐。
- 没有采用动态表的 tombstone、rehash 和 allocator；表可作 `constexpr` 对象，也可由编译器放到只读段。更多完美哈希设计见 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)。

MIT License，见 [LICENSE](LICENSE)。
