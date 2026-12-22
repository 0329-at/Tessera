# Tessera

Tessera 是一个 C++23、header-only 的**编译期只读哈希表**，带完美哈希查询。名字来自马赛克拼片 *tessera*：每个键的短指纹嵌在固定宽度的组中，组拼成一张无需修改的常量表。命名空间为 `tessera`，唯一的容器是 `tessera::map`；它在常量求值中构建，也支持 `constexpr` 查询。运行时查询不改表、不插入、不 rehash、不分配新桶（Key/Value 自身持有的资源另计）。

实现是一个 **Swiss-table 风格的 grouped fingerprint table**：16 通道的连续指纹组、运行时 SSE2 匹配、三角探测和密集 rank。它是从 [ankerl::unordered_dense](https://github.com/martinus/unordered_dense) 的设计出发，为编译期构造和不可变数据重新实现的；不是 Abseil Swiss Table 的逐字节控制块移植。Abseil 的版本主要解决动态插入/删除、tombstone 和扩容，本库不需要这些状态。

## 快速开始

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200},
    {"CREATED", 201},
    {"NO CONTENT", 204},
    {"NOT FOUND", 404});

static_assert(http.size() == 4);
static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());
static_assert(http.contains("NOT FOUND"sv));
```

`std::print` 可以直接使用（GCC 需要链接 `stdc++exp`，构建配置已处理）：

```cpp
#include <print>
std::print("{} -> {}\n", "CREATED", http.at("CREATED"sv));
```

## API

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = /* constexpr-friendly default for Key */,
          class Equal = std::equal_to<>>
class tessera::map;
```

- `N` 是精确的条目数，必须是编译期常量。所有键唯一；重复键在构造时抛出 `tessera::construction_error`。
- 只有 `Hash` 和 `Equal` 是可替换策略，均为空类型、默认可构造。默认哈希在编译期支持整数、枚举、`std::string_view`、`std::string`；其它类型回退 `std::hash<Key>`（不保证 constexpr），要编译期建表请传自己的 constexpr Hash。等值比较默认为透明的 `std::equal_to<>`，也可传自定义透明 `Equal`。
- 只读 STL 风格接口：`size()`、`empty()`、`begin/end/cbegin/cend`、`find`、`contains`、`count`、`at`、`operator[]`（前置条件：键存在）。`iterator == const_iterator`，迭代顺序是实现相关的密集 rank 顺序，不保证插入顺序。默认 `Equal` 的字符串键使用精确的快速等值验证（逐字节覆盖），自定义 `Equal` 始终调用传入的策略。
- 透明查找：`Hash` / `Equal` 接受时，`find / contains / count / at` 可直接接收字符串字面量、`std::string_view`、`std::string` 等查询类型，不需要临时构造 Key。
- 标准别名 `key_type`、`mapped_type`、`value_type`、`size_type`、`difference_type`、`hasher`、`key_equal`、`iterator`、`const_iterator`、`const_reference`。
- `operator==` 是映射语义：键值对集合相同即相等，与输入顺序和内部布局无关（要求 `Value` 可比较，并复用 `Hash/Equal`）。没有默认构造函数，也不提供插入、擦除、rehash 或 allocator。
- 对于 structural 的 `Key/Value`，`map` 可作 `template<auto Map>` 的非类型模板参数。例如整数键表：

```cpp
constexpr auto ids = tessera::make_map<int, int>({1, 10}, {2, 20}, {4, 40});
template<auto Map> consteval int lookup(int key) {
    const auto it = Map.find(key);
    return it == Map.end() ? -1 : it->second;
}
static_assert(lookup<ids>(4) == 40);
```

**已主动移除** `tessera::index`、`tessera::fixed_string`、`tessera::hash`、`tessera::map_config` 和按表配置的模板参数；`make_index` 也删除了。需要只存键的一侧时直接使用 `map<Key, int>`；需要结构字符串键时使用编译期 `std::string_view`（它不是 NTTP，键类型本身可用自定义 structural key）。需要多个条目时用 `std::array<std::pair<Key, Value>, N>` 或 C 数组，并通过 `Hash/Equal` 模板参数定制哈希或相等。组宽、目标和负载现在由实现固定，不再把调参表面暴露给调用者。

## 构造方式

### 显式类型加花括号

1–32 条各有一个固定元数重载，条目数自动推导：

```cpp
constexpr auto status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NO CONTENT", 204}, {"NOT FOUND", 404});
```

花括号形参是库内私有聚合入口，刻意不接受 `std::pair` 对象直传，也没有字面量后缀 DSL。更多条目或已有 pair 数据时用数组：

```cpp
constexpr std::array entries{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto a = tessera::make_map(entries);              // 按值：左值复制
constexpr std::pair<int, int> raw[]{{3, 30}, {4, 40}};
constexpr auto b = tessera::make_map(raw);                  // C 数组被复制
std::array<std::pair<int, std::unique_ptr<int>>, 2> movable = /* ... */;
auto c = tessera::make_map(std::move(movable));             // 支持 move-only Value
```

数组工厂按值接收：右值移动、左值复制；花括号重载也把条目移入表。空表写 `tessera::make_map<Key, Value>()`。自定义策略写在 `Key, Value` 之后，例如 `tessera::make_map<Key, Value, MyHash, MyEqual>(items)`。自定义 Hash 可声明 `static constexpr bool is_avalanching = true`；此时若 Key 的返回类型至少 64 位，则跳过默认的 MUM 归一化。声明必须对所有支持的查询类型都返回至少 64 位、彼此一致的结果，否则有 `static_assert`。默认整数哈希是恒等映射，交给表归一化。

## 数据结构与查询

- `entries_`：公开的 `std::array<std::pair<Key, Value>, N>`，按密集 rank 排列（保持 structural；与 `groups_` 一样不应由用户修改）。
- `groups_`：固定 16 lane 一组，每组 16 个 `uint8_t` 指纹，并按条目数自适应存 rank。`N < 4096` 时每组直接保存 16 个 `entry_indices`（`uint16_t`，48 B/组）；`N ≥ 4096` 时改存 `base` 加 16 个 `uint8_t local_ranks`，用 `base + local_ranks[lane]` 得到 dense rank（`Index` 为 16 位时 34 B/组；`N > 65535` 时 `Index` 为 32 位、36 B/组）。没有额外的全局 rank 表。
- 目标负载 4/5：先需要 `ceil(N · 5/4)` 个槽，再按 16 向上取整，最后将组数向上取到 2 的幂。三角探测 `g_delta = (g0 + delta) & (group_count - 1)` 因而遍历全部组。由于组数取到 2 的幂，实际负载常约 0.5；这是用少量空间换更短查找路径的非最小完美哈希取舍。
- `N ≤ UINT32_MAX`；内部 rank 为 32 位。整张表的大小就是 `sizeof(map)`。

查询在运行期只需要：

1. `Hash{}` 得到 64 位结果。默认 string/string_view 按长度：≤16 B 用首尾重叠字 + 两次 MUM；17–144 B 把首尾和受限范围内的独立 16 B 块用不同 secret 做 MUM，XOR 折叠后再做一次 MUM；>144 B 保留 XXH64 流式结构。17 B 以上先进入独立的 `noinline` 分派函数，短键热路径不携带这些块。默认整数哈希是恒等，随后做一次 64×64→128 的 MUM（高、低 64 位异或）；没有 `is_avalanching` 的自定义哈希同样被归一化。
2. 低 8 位为指纹（0 重映射为 8），高 `log2(group_count)` 位选起始组。
3. 载入该组的 16 个指纹，运行时用 SSE2 `_mm_cmpeq_epi8` 加 `movemask` 找候选；无 SSE2 或其它宽度走标量。常量求值不能使用 intrinsics，改用精确的 SWAR：每字 8 个 lane 并行比较，再用乘法收集 mask。
4. 对每个同指纹 lane，取组内 dense rank（两种表示见上），访问 `entries_[rank].first` 并验证相等：默认 `Equal` + 字符串 Key/可转 `string_view` 的 Query 用精确快速路径（>16 字节 `memcmp`，短串按长度比较覆盖全部字节的首尾字/字节）；其它情况调用 `Equal`。命中返回迭代器。指纹只过滤，不代替 key 比较。
5. 当前组没有匹配且有空 lane，说明探测链终止，返回 `end()`；否则继续三角探测，最多 `group_count` 组。
6. `at` 找不到抛 `tessera::out_of_range`；`operator[]` 不检查，缺键是未定义行为。

内部 `detail::matching_byte_mask` 是比较的精确字节掩码（不会把零后面的 `0x01` 误当零），避免朴素借位公式误判空 lane。该函数和内部哈希函数一样不是公共 API。

## 编译期构建与数据规模

在常量求值中，构建器逐个键哈希、探测组并写入第一个空 lane；同指纹候选与已占键用 `Equal` 检查重复。放入后按组、lane 顺序赋 dense rank，并重排 `entries_`。成功后不保存种子、工作表或运行期构建状态。固定配置总有 `slot_count ≥ N`，不同键一定能放入；坏的哈希只会增加探测和编译时间，除重复键外正常输入不会构造失败。实现保留 `table has no free slot` 的防御性错误信息，正常输入不可达。

构建循环是常量求值热点，所以不能只优化运行时：编译器会解释每一条常量指令。这次把常量路径的逐 lane 循环换成了上述 SWAR，并保持运行期 SSE2 路径不变。独立 `uint32_t` 仿射键探针在 GCC 16.2.0 MinGW x64、`-O1 -fsyntax-only`、**默认常量操作上限**下：

- N=4096：约 3.86 秒，成功；
- N=16384：约 49.76 秒，成功（优化前这一规模会触发 GCC 默认 `-fconstexpr-ops-limit=33554432`）。

这些是单机探针时间，随编译器、Key/Hash/探测分布和机器变化。更大的 benchmark target 给 GCC 设置 `-fconstexpr-ops-limit=1000000000`（Clang 用 `-fconstexpr-steps` 对应设置）；总模板实例化时间还包括第三方对照库和编译优化，不建议把所有规模塞进同一个翻译单元。合成基准目标覆盖 N=64、256、1024、4096、16384（第 6 轮结果已归档在 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)）；当前真实负载的全量结果见 [benchmarks/SCENARIO_RESULTS.md](benchmarks/SCENARIO_RESULTS.md)。

## 性能与内存

第 8 轮优化的是**表的布局**：`N ≥ 4096` 的每组用 `base + uint8_t local_ranks[lane]` 指向 dense rank，取代 16 个宽 `entry_indices`。组从 48 B 降到 34 B，4096/16384 的 metadata 减少 29.17%；小表保留直接索引，因为全尺寸紧凑布局在 N=1024 合成整数 hit 上曾观测到约 16% 回退。VEX 128、AVX2 32-lane 及 32-lane+紧凑组的尝试都没有稳定收益，未进入库（本机支持 AVX2，但当前构建仍是可移植的 SSE2 路径）。数据布局审计、配对收益与所有淘汰实验见 [第 8 轮优化报告](benchmarks/OPTIMIZATION_ROUND8.md)；第 7 轮的中长键哈希优化见 [第 7 轮报告](benchmarks/OPTIMIZATION_ROUND7.md)。

**最终真实形态全量结果（第 8 轮代码，ns / 查询，中位数）** 位于 [场景结果报告](benchmarks/SCENARIO_RESULTS.md)，包括 3 个 N × 4 数据集 × hit/miss/mixed90_zipf × 4 库；原始中位数在 [`scenario_results.csv`](benchmarks/scenario_results.csv)。N=16384 的均匀 hit 摘要：

| 数据集 | Tessera | unordered_dense | std::unordered_map |
|---|---:|---:|---:|
| id64 | 6.29 | 7.16 | 31.62 |
| uuid36 | 49.89 | 37.38 | 94.19 |
| rest_url | 67.96 | 51.00 | 118.17 |
| dotted_key | 51.42 | 43.60 | 108.36 |

- **布局收益（候选紧凑组与第 7 轮最终二进制交替配对）**：N=16384 的 12 个 Tessera 点全部改善，`real_time` 改善 6.0–21.1%（中位数 12.55%），`cpu_time` 改善 7.7–24.7%（中位数 10.76%）；N=4096 只有 id64 稳健改善，hit/miss/mixed 为 +17.2% / +25.4% / +19.9%，长字符串的变动在噪声附近。配对数字是同一实现内部的新旧比较，不能加到与 dense 的对照上。
- **竞争力仍要直说**：最终全量表里 unordered_dense 在 36 点中的 29 点更低。Tessera 的 7 个胜点包括 N=16384 id64 的 hit/miss/mixed（6.29/3.30/6.00 对 7.16/3.82/6.14 ns）与 4096/16384 的 id64 miss，以及 16384 的 uuid36、dotted_key miss；除 id64 外，长字符串只有部分 miss 略胜，hit/mixed 多数仍落后。Tessera 比 `std::unordered_map` 全部 36 点快，比 frozen 的可比 24 点中 23 点快（N=16384 的 frozen 因 constexpr 预算未构建）。
- **内存**：Tessera `map<uint64_t,uint32_t>` / `map<string_view,uint32_t>` 对象为 N=256 的 5632/7680 B、N=4096 的 82944/115712 B、N=16384 的 331776/462848 B；metadata 分别为 1536/17408/69632 B，对应 48 B×32、34 B×512、34 B×2048 个组。N=256 保留直接索引，N≥4096 用紧凑局部 rank。dense 的场景对象+索引/值堆总计为 6976/9024 B、110656/143424 B、442432/573504 B；Tessera 对象较小，但总体仍较慢，字节数不是单独的速度理由。N>65535 的 32 位紧凑组只验证了类型大小，未测大规模性能。
- **噪声**：本轮全量扫描的 10 个样本 CV 中位数在 N=256 / 4096 / 16384 为 5.76% / 2.98% / 3.99%；仍不把约 5% 以内的排名当稳定结论。优化收益以配对样本为准，绝对值不要跨扫描拼接。

编译期只消除了运行时建表、分配和重试；未知查询仍要做哈希 → 指纹/组载入 → SIMD 比较 → 取 rank → 随机访问键和验证。**constexpr 不保证运行期最快**：它不能预先算未知查询的哈希，也不能跳过验证。本轮把密集 rank 放进已是热数据的组里并压成局部偏移，减少 metadata 占用和解码的加载宽度；但每命中一个候选仍必须访问 `entries_` 比对完整键，长字符串的哈希/比较和随机访问仍在，所以 dense 在长键 hit/mixed 上继续领先。

## 构建与测试

需要支持 C++23 的编译器；本机验证为 GCC 16.2.0 MinGW-w64 x64 / Windows。GCC 的 `std::print` 需要 `stdc++exp`：xmake 的 demo 和 CMake 的 GNU 分支已连接。

```bash
# xmake：gtest、benchmark、frozen、unordered_dense 均用 xmake-repo 固定版本
/f/xmake/xmake f -m release -y
/f/xmake/xmake build tessera_tests && /f/xmake/xmake run tessera_tests
/f/xmake/xmake run tessera_demo
/f/xmake/xmake build tessera_benchmark && /f/xmake/xmake run tessera_benchmark \
    --benchmark_filter='^tessera/' --benchmark_repetitions=5
# 场景基准的 xmake 目标使用 N=1024，适合快速烟测；完整表来自上面的 CMake 目标
/f/xmake/xmake build tessera_scenarios && /f/xmake/xmake run tessera_scenarios \
    --benchmark_filter='^tessera/(rest_url|dotted_key)/hit$'

# CMake + Ninja + CTest：测试用 GoogleTest 1.17.0（SHA256 固定）
cmake -S . -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake -j 4
ctest --test-dir build/cmake --output-on-failure

# Google Benchmark 对比程序（默认 OFF；依赖由 FetchContent 固定 SHA256）
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench --target tessera_bench_16384 -j 4

# 场景基准：默认 TESSERA_SCENARIO_SIZES=256;4096;16384（xmake 另有 N=1024 烟测目标）
cmake --build build/bench --target tessera_scenarios_256 -j 4
./build/bench/tessera_scenarios_256.exe --benchmark_min_time=0.15s \
  --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

测试在 `tests/tessera_tests.cpp`，使用 GoogleTest 的 **6 个测试**和自备 `main`（xmake 的 gtest 包不带 `gtest_main`）。除 constexpr 建表/查询、显式花括号 1–32 元、数组/C 数组、空表、重复键、透明查询、自定义 Hash/Equal、整数 NTTP、owning `std::string`、长键、move-only Value、复制/无序 equality、随机 257 键 rank 双射和 SWAR/SSE2 对拍外，`FastStringEqualityCoversEveryByte` 对长度 0–95 的每个字节位置翻转位，覆盖 view/view、string/string、混合 Key/Query 四种组合和字符串字面量；`StringHashCoversEveryByteThroughEveryBlock` 对长度 0–320 逐字节翻位，覆盖所有 medium 块阈值，并确保 `std::string` / `std::string_view` 哈希一致。第 8 轮新增 `SizeAdaptiveRankRepresentation`：`static_assert` 覆盖 1024 的直接组、4096 与 65536 的紧凑组大小，并用 4096 个随机 uint64 键检查每组 rank 合法且覆盖全部 rank、所有查询值正确、额外的不存在键返回 `end()`。CMake 的 `TESSERA_BUILD_TESTS` 默认 ON；`TESSERA_BUILD_BENCHMARKS` 默认 OFF，`TESSERA_BENCHMARK_SIZES` 可覆盖默认的 `64;256;1024;4096;16384`，`TESSERA_SCENARIO_SIZES` 可覆盖场景基准默认的 `256;4096;16384`。离线时可以用 `FETCHCONTENT_SOURCE_DIR_*` 指向预解压源码。

## 设计来源

- [ankerl::unordered_dense v5.4.0](https://github.com/martinus/unordered_dense)：grouped fingerprints、三角探测、MUM 哈希、avalanching 协议、运行期广播表。
- [Abseil Swiss Tables](https://abseil.io/about/design/swisstables)：同属分组控制字节/指纹与 SIMD 搜索家族；动态表的 tombstone、扩容和 polymorphic allocator 不适用于不可变表。
- [frozen](https://github.com/serge-sans-paille/frozen) 与 Google Benchmark 是基准对照和框架。
- [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)：完美哈希设计背景。
- P3372R3（C++26 constexpr containers）仍不保证标准 `std::hash` 可在常量求值中使用；P1974R1 的持久 constexpr 分配也仍在推进，所以本库使用内联固定数组，并提供自己的 constexpr 默认哈希。
