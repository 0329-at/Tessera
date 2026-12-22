# Tessera

![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)

`tessera` 是一个 C++23 header-only、编译期构造的静态只读哈希表。固定的一组键在常量求值中排好；运行时查询不分配、不插入、不扩容，使用 16-lane 指纹组、SIMD 候选识别和密集 rank。命名空间是 `tessera`，唯一容器是 `tessera::map`。

它从 [ankerl::unordered_dense](https://github.com/martinus/unordered_dense) 的 grouped fingerprint 布局出发，为不可变数据简化：没有删除标记、rehash 或运行时构建状态。指纹只做过滤，命中仍校验完整 Key；这不是「一次哈希绝无碰撞」的数学完美哈希。

## 快速开始

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});
static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());

// 同一查询重复使用时，可以复用不透明的哈希 token：
constexpr auto not_found_hash = http.hash_for("NOT FOUND"sv);
static_assert(http.at("NOT FOUND"sv, not_found_hash) == 404);
```

需要输出时可使用 C++23 `std::print`（demo 即如此）。GCC 的 `<print>` 链接 `stdc++exp`，仓库构建已处理；不想要 demo 可设 `-DTESSERA_BUILD_DEMO=OFF`。

## API

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = /* constexpr-friendly default */,
          class Equal = std::equal_to<>>
class tessera::map;
```

- `N` 是条目数。键必须唯一；重复键在常量求值中成为编译错误，运行时构造抛 `tessera::construction_error`。`size()`、`empty()` 为静态常量表达式，`begin/end` 按实现相关的密集 rank 顺序迭代，不保证插入顺序。
- 只读接口：`find`、`contains`、`count`、`at`、`operator[]`。`at` 缺键抛 `tessera::out_of_range`；`operator[]` 要求键存在。键与值的类型别名、标准迭代器别名齐全，`operator==` 按键值映射比较，与输入顺序无关。没有插入、擦除、rehash、allocator 或默认构造。
- 透明查找：`Hash`/`Equal` 支持时，`std::string_view` 键可直接用字面量、`std::string` 查询。默认字符串比较有逐字节覆盖的快速路径；自定义 `Equal` 始终调用。
- `Hash`、`Equal` 都是可替换策略，要求空类型、默认可构造、`noexcept` 可调用。默认 hash 覆盖整数、枚举、`std::string_view`、`std::string`，其它类型回退到 `std::hash`（不保证 constexpr）。对于返回至少 64 位的实现，可声明 `static constexpr bool is_avalanching = true`，或像 dense 那样用嵌套类型 `using is_avalanching = void`；否则表会做一次 MUM 归一化。
- 当 `Key` 和 `Value` 是 structural 类型，表可作非类型模板参数：`template<auto Map> constexpr ...`。

### 构造语法

```cpp
// 1–32 条：显式写出 Key/Value，条目数自动推导。
constexpr auto status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201});

// 更多条目或已有 pair 数据用 std::array / C 数组；左值复制，右值移动。
constexpr std::array entries{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
```

刻意不支持 `make_map(std::pair{...}, ...)` 的对象直传，也没有字符串字面量 DSL：要么用显式类型的 `{key, value}`，要么用数组。自定义策略写在 `Key, Value` 后，例如 `make_map<Key, Value, MyHash, MyEqual>(items)`。

### 预哈希查询

`hashed_key hash_for(query)` 返回绑定此表的 8 B 不透明 token（不能从裸整数隐式构造）。把 token 与查询一起缓存后，`find/contains/count/at(query, token)` 省去重复哈希；仍会探测并校验完整 Key。token 必须来自同一 Key/Hash/N 的表并对应相等的查询；不匹配的 token 正确表现为未找到，不会返回不等键的 value。没有 `operator[]` 的 token 重载。

## 数据结构与构建

- 公开的 `entries_` 是 `std::array<std::pair<Key, Value>, N>`，已按 dense rank 排好。`groups_` 每 16 lane 保存 16 个 `uint8_t` 指纹及 rank 定位信息；`N < 4096` 时每组是 16 个 `uint16_t` 索引（48 B）；`N ≥ 4096` 时改成 `Index base` + 16 个 `uint8_t local_ranks`（16 位基址 34 B，`N>65535` 时 32 位基址 36 B）。没有额外全局 rank 表。这些数组公开是为了 structural NTTP，调用者不应修改。
- 目标负载 4/5：组数从 `ceil(ceil(5N/4)/16)` 向上取到 2 的幂，所以实际负载常约 0.5；这换来了更短的三角探测。`N ≤ UINT32_MAX`，`sizeof(map)` 就是整表大小（Key/Value 自身持有的堆资源除外）。
- 编译期构造在常量求值中逐个哈希键、探测组并找空 lane；重复键用 `Equal` 检查。最后按组/lane 赋 dense rank 并重排 `entries_`。算法是确定性的，不需要保存种子或工作表；参数推导过程见 [基准记录](benchmarks/RESULTS.md)。
- 运行时查询：哈希一次 → 低 8 位指纹（0 映射为 8）与高位选起始组 → SSE2 比较 16 个指纹 → 取候选 lane 的 rank，访问 `entries_[rank]` 验证 Key → 命中返回迭代器；当前组有空 lane 且无匹配则返回 `end()`，否则继续三角探测。常量求值没有 SIMD intrinsics，改用精确的 SWAR 字节掩码。
- 默认字符串哈希按长度分路径：≤16 B 用首尾重叠字 + MUM；17–144 B 用独立 16 B 块的 MUM 级联；>144 B 用 XXH64 结构。重分支通过 `noinline` 分派，避免扩大短键热路径的代码体积。实现为 GCC/Clang 与 MSVC 都保留了 SIMD 和 128 位乘法路径，但本机只实测 GCC 16.2.0；其余平台由 CI 验证。

## 性能结论

完整的四库多规模、多数据集结果、内存和优化过程见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)（CSV 是原始中位数）。2026-12-22 笔记本环境、`-O2 -DNDEBUG` 的主要结论：

- 第 8 轮布局改动让 N=16384 的 12 个 Tessera 场景点相对上一轮全部改善，配对 `real_time` 中位数 −12.55%；N=4096 的整数查询改善约 17–25%。所有历史候选的收益与回退都在 RESULTS 中，不把编译成功或更小内存当作更快。
- 四库全量扫描中 dense 在 36 个可比单元中 29 个更快；Tessera 在 N=16384 的 id64 三个流量点及少数 miss 上领先，长字符串 hit/mixed 仍由 dense 领先。Tessera 比 `std::unordered_map` 全部 36 点快，比 frozen 的 24 个可比点中 23 个快。
- 复用 token（同进程、普通查询 vs token）：N=256 中 `rest_url` hit 29.68→18.59 ns（−37.4%），miss 13.62→3.35 ns（−75.4%）；N=4096 中字符串 miss 降 71.8–83.5%。收益不含 token 的生成与 8 B/条存储，不能用它和普通 dense 查询直接比。
- **constexpr 只消除构造**。未知查询仍需哈希、SIMD 过滤、rank 访问和完整键比较；编译期无法替运行期做这些工作。

## 构建、测试与 CI

推荐 CMake ≥ 3.28；依赖均由 FetchContent 固定版本与 SHA256。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

选项：`TESSERA_BUILD_TESTS`（默认 ON）、`TESSERA_BUILD_DEMO`（默认 ON）、`TESSERA_BUILD_BENCHMARKS`（默认 OFF）。开启基准后用 `TESSERA_BENCHMARK_SIZES` / `TESSERA_SCENARIO_SIZES` 选择实例化规模，例如：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) 在 Ubuntu 上跑 GCC 14 的测试与 `std::print` demo、Clang 18 的测试，以及 GCC 的 Google Benchmark 烟测；Windows runner 用 MSVC 跑测试与 demo。测试是 6 个 GoogleTest 用例加编译期断言，覆盖 constexpr/运行时查询、显式花括号 1–32 元、数组/C 数组、空表、重复键、透明查询、自定义 Hash/Equal（包括类类型标记）、token、NTTP、owning `std::string`、move-only value、长字符串按字节翻转的哈希与比较、随机 rank 双射、两种 rank 布局。

本地快速迭代可用 `xmake.lua`：先执行 `xmake f -p mingw --sdk=F:/msys2/ucrt64 -m release -y`，再 `xmake build tessera_tests && xmake run tessera_tests`；SDK 路径由本机命令行指定，不写死在仓库里。跨平台规范入口是 CMake。大表会消耗大量常量求值预算：CMake 为测试显式放宽 GCC `-fconstexpr-ops-limit` / Clang `-fconstexpr-steps` / MSVC `/constexpr:steps`，不要把太多 N 塞进一个翻译单元。需要可移植的自定义 Hash 时，确保它对所有查询类型一致且 `constexpr`；`std::hash` 标准上不保证常量求值。

## 取舍与相关工作

- 只保留静态只读表、两种策略 `Hash`/`Equal` 与一种固定组宽/负载；不引入动态扩容、有序索引、第二套 `index` 类型或运行时配置面。
- [static_maps: consteval std::map and std::unordered_map](https://arxiv.org/abs/2602.22506)（Myhal & Serang）用两级 FKS 完美哈希和可窄化字段，部分变体把 value 直接放表里省掉一层 rank 访问，但多个变体不存原始 Key，缺键可能返回别的键的 value。Tessera 始终保留 Key 并验证相等；直接 value 表可能值得作为单独、明确标注安全边界的实验，不能拿正确性换吞吐。其随机种子和机器特定参数也不如这里的确定性布局易复现。
- [frozen](https://github.com/serge-sans-paille/frozen) 提供编译期不可变容器与透明查找；[Abseil Swiss Tables](https://abseil.io/about/design/swisstables) 和 [ankerl::unordered_dense](https://github.com/martinus/unordered_dense) 提供分组控制字节/指纹与抗碰撞设计。本库不采用动态表的 tombstone、rehash 和分配器。
- C++26 P3372R3 让更多标准容器 constexpr，但仍要求自定义 constexpr Hash；`std::hash` 不在此列。本库固定容量内联存储，也不依赖尚未稳定的 persistent constexpr allocation。更多完美哈希设计见 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)。

MIT License，见 [LICENSE](LICENSE)。
