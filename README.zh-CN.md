# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++23、header-only 的**编译期最小完美哈希表**。对一组固定 Key，编译器搜索种子并求解桶内位移，直到每个 Key 恰好拥有自己的槽位。运行时只执行已经算好的布局：

```
hash -> 一次 64 位种子乘法 -> bucket word -> Bloom 位 -> entries_[slot] -> 校验完整 Key
```

没有探测循环、辅助 rank 表、空槽或运行时分配。命名空间是 `tessera`，容器是 `tessera::map`。

本文先讲用法，再讲设计。[API 速查](#api-速查)给出完整公开接口，不重复罗列重载。

## 目录

- [为什么需要它](#为什么需要它)
- [快速开始](#快速开始)
  - [安装](#安装)
  - [第一个示例](#第一个示例)
  - [环境要求](#环境要求)
- [典型用法](#典型用法)
- [设计说明](#设计说明)
  - [类型与约束](#类型与约束)
  - [编译期求解器](#编译期求解器)
  - [运行时查找](#运行时查找)
  - [布局与内存](#布局与内存)
  - [成本与限制](#成本与限制)
- [性能](#性能)
- [API 速查](#api-速查)
  - [构造](#构造)
  - [容量与迭代](#容量与迭代)
  - [查找](#查找)
  - [相等](#相等)
- [常见陷阱](#常见陷阱)
- [构建与测试](#构建与测试)
- [项目布局](#项目布局)
- [取舍与相关工作](#取舍与相关工作)
- [许可](#许可)

## 为什么需要它

把普通哈希表放进 `constexpr`，通常只是让同一套哈希表算法在编译期运行、然后冻结数组。它消除了构造，但运行时仍要为冲突处理和元数据付钱。

Tessera 把**搜索**也放进编译器：它尝试种子、把 Key 分进桶、为每个桶求一个循环位移，使 Key 恰好占据 N 个槽且互不碰撞。编译器只输出答案：条目、每桶一个紧凑记录、一个 seed。运行时没有通用哈希回退。

结果是面向查询路径、而不是插入路径的固定地址表：

- 定长存储，可放在 `.rodata` 或作为 `constexpr` 对象；
- 查询是编译期常量时整次查找可折叠，运行时查询走同一套代码；
- 一次访问读桶记录，一次访问读条目；Bloom 过滤让多数不存在的 Key 跳过条目访问；
- 每次查找仍校验完整 Key，不存在的 Key 永远不会返回另一个 Key 的 value。

Tessera 属于静态完美哈希家族，与 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[PtrHash](https://arxiv.org/abs/2502.15539) 和 [static_maps](https://arxiv.org/abs/2602.22506) 相近；具体差异见[取舍与相关工作](#取舍与相关工作)。

## 快速开始

### 安装

Tessera 只有一个头文件。把 `include` 加入头文件搜索路径并包含 `<tessera/tessera.hpp>` 即可。

使用 CMake 时，把它作为子项目并链接导出的接口目标：

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

也可以直接拉取：

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)
FetchContent_MakeAvailable(tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

使用 xmake 时添加 include 目录：

```lua
add_includedirs("path/to/Tessera/include", { public = true })
```

项目没有打包安装目标；头文件本身就是库。

### 第一个示例

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});

static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());
static_assert(http.contains("CREATED"sv));
```

因为 `http` 是 `constexpr`，这张表在常量求值中构建。同一个工厂和查找函数也可在运行时使用；表本身从不改变。

### 环境要求

| 要求 | 版本 / 说明 |
|------|-------------|
| 语言 | C++23 |
| CI 测试的编译器 | GCC 14、Clang 18，以及 `windows-latest` 上的 MSVC |
| 测试构建所需 CMake | 3.28 或更新 |
| 第三方运行时依赖 | 无；测试拉取 GoogleTest，基准拉取 Google Benchmark、Frozen 和 `unordered_dense` |
| 示例 | C++23 `std::print`；CMake 为 GCC 和 GNU 前端的 Clang 添加 `stdc++exp` |
| 大表 | 需要提高编译器的常量求值预算；见[成本与限制](#成本与限制) |

不依赖 CMake 或任何包管理器也能使用——只需要这个头文件和 C++23 编译器。

## 典型用法

### 完全存在于编译期的表

常量可以用 `static_assert` 检查；Key 也是常量时，查找在编译期求值。

```cpp
constexpr auto limits = tessera::make_map<std::string_view, int>(
    {"request", 1024}, {"response", 4096}, {"event", 512});

static_assert(limits.at("response"sv) == 4096);
static_assert(limits.find("unknown"sv) == limits.end());
```

### 固定词汇表的运行时分发

只要 Key 的集合在编译期确定，运行时才可以知道具体 Key 的请求也能查表。查找不分配内存，也不加锁。

```cpp
struct endpoint {
    std::string_view handler;
    unsigned body_limit;
};

inline constexpr auto routes = tessera::make_map<std::string_view, endpoint>(
    {"/health", endpoint{"health", 0}},
    {"/users", endpoint{"list_users", 0}},
    {"POST /users", endpoint{"create_user", 4096}});

endpoint find_route(std::string_view request)
{
    const auto it = routes.find(request);
    return it == routes.end() ? endpoint{"not_found", 0} : it->second;
}
```

### 一张表，零配置

模板参数只有 `Key`、`Value` 和 `N`。哈希、相等、探测布局、内存布局和表的 seed 都由库选择。Key 类型只需要支持 `constexpr` 的 `std::hash` 特化（或使用内置支持的类型）以及相等比较；没有 hasher、比较器、分配器或调优参数需要传入。

## 设计说明

### 类型与约束

`tessera::map<Key, Value, N>` 不可变，没有默认构造函数。`N` 就是条目数量。它的存储是私有的，通过 `make_map` 构造对象。

| 属性 | 行为 |
|------|------|
| 条目 | `N` 个互异的 Key；重复 Key 会被拒绝 |
| 支持的 Key | 整数、枚举、`std::string`、`std::string_view`，以及提供 constexpr `std::hash` 的类型 |
| 查询 Query | Key 本身；字符串 Key 可接受任何可转换为 `std::string_view` 的类型 |
| 迭代 | 内部顺序未指定（当前是完美哈希槽位顺序），不是插入顺序 |
| 修改 | 不支持；`iterator` 就是 `const_iterator` |
| 分配 | 查找和运行时构造都不分配；所有数组都在对象内部 |
| 布局确定性 | 同一组 Key 无论输入顺序如何都会得到同一布局 |
| 拷贝 | 默认拷贝/移动语义；拷贝已有 map 会保留同一布局 |

### 编译期求解器

设 Key 的 64 位表哈希为 `h`，`seed_` 是一个奇数 64 位乘数。

1. **只哈希一次。** 每个 Key 先哈希成 64 位；重试 seed 时复用这个数组。
2. **切分并计数。** 对一次 seed 尝试，令 `mixed = h * seed_`。高 32 位选择桶，低 32 位选择 base。Key 按桶计数排序。
3. **大桶优先放置。** 同一桶里若有两个 Key 的 base 相同，这个 seed 被拒绝。对每个桶，在 `[0, N)` 中找循环位移 `d`，使它的所有 `(base + d) mod N` 槽位互异且未被占用。单 Key 桶用后继并查集跳到下一个空槽；多 Key 桶从 0 开始扫描 `d`。
4. **打包答案。** 所有桶都放入后，条目按槽位顺序重排，每个位移和对应桶的 Bloom mask 一起打包进 bucket word。否则尝试下一个确定性 seed，最多 256 个。

如果第一个 seed 失败，构建器会区分重复 Key 和两个不同 Key 共享同一个 64 位哈希，并都报告为 `tessera::construction_error`（继承 `std::logic_error`；在常量表达式中即编译错误）。

求解器的临时数组只在常量求值期间存在。保存下来的 map 只包含已经求解的布局。

### 运行时查找

对表哈希为 `h` 的查询：

```cpp
mixed  = h * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (Bloom bit for folded(mixed) is absent from word) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

`reduce32(x, N)` 在 N 是 2 的幂时取高 `log2(N)` 位，否则做 Lemire 快速范围归约 `floor(x * N / 2^32)`。没有取模指令、探测循环或第二个索引数组。

Bloom 位取自 `high32(mixed) XOR low32(mixed)` 的高位。折叠两个 32 位半部对小整数 Key 是必要的：原始表哈希的高位为零，而桶选择已经吃掉高半部，单靠原始哈希或高半部都无法区分桶内成员。mask 是该桶所有 Key 各一个这样的位的按位或。空桶 mask 为零，永远不会放查询通过。假阳性只会多一次 `entries_` 访问和完整 Key 比较；假阴性不可能发生。相对没有守卫的最小完美哈希，这正是多数不存在的查询能跳过条目访问的原因。

### 布局与内存

布局是私有的。为了说明原理，它由三部分组成：

| 部分 | 内容 |
|------|------|
| 条目 | `std::array<std::pair<Key, Value>, N>`，直接用求解出的槽位下标访问 |
| bucket words | N 个打包记录：循环位移加 Bloom mask |
| seed | 编译期选出的奇数 64 位乘数 |

当 `N <= 65536` 时 bucket word 是 `uint32_t`：先是 `bit_width(N - 1)` 位位移，然后是 16 位 Bloom mask。超过 65536 后变成 `uint64_t`，Bloom mask 为 32 位。bucket word 始终有 N 个。

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(map)` 是 `sizeof(entries) + sizeof(bucket words) + 8` 再加对齐填充，不含 Key/Value 自己拥有的堆内存。没有全局 rank 数组、空槽或旁路表。连每桶的元数据也只读一次：同一个 word 同时给出位移和 Bloom 过滤器。

### 成本与限制

- **编译期就是求解期。** 一次 seed 尝试是 O(N)；多 Key 桶扫描位移最坏 O(N) 每桶，所以一张表最坏可能到 O(N²) 次操作。开发机（i7-4700MQ、GCC 16.2、`-O2 -DNDEBUG`）上单张 N=16384 的表约需 28 秒。多张大表请拆到不同翻译单元。
- **常量求值预算。** CMake 为测试和基准提高了限制：GCC `-fconstexpr-ops-limit=1000000000`、Clang `-fconstexpr-steps=1000000000`、MSVC `/constexpr:steps1000000000`。构建大表的库使用者也需等效参数。
- **编译期查找不是保证的。** 运行时查询仍会哈希并校验完整 Key。只有常量查询可能被编译器折叠。
- **哈希质量很重要。** 两个不同的 Key 若有同一个 64 位表哈希，换 seed 也无法分开；构造会以 `same 64-bit hash` 诊断失败。自定义 Key 依赖分布良好的 constexpr `std::hash` 特化和 `operator==`。
- **长字符串哈希是外部调用。** 超过 16 字节的字符串会调用 `noinline` 辅助函数，使常见的短 Key 查找路径保持紧凑。以长字符串为主的表每次查找要付一次调用；这是有意的代码体积权衡。
- **常量求值失败是编译错误。** 在常量表达式中，`at()` 找不到 Key 或构造无效时无法抛出可捕获的异常；编译器会直接拒绝该求值。异常类只用于运行时。
- **标准基线。** 库使用 C++23。它不依赖 C++26 的 constexpr 异常或持久 constexpr 分配；GCC 16.2 仍拒绝持久化 constexpr `std::vector` 分配。

## 性能

2026-12-23 在 i7-4700MQ、GCC 16.2、`-O2 -DNDEBUG` 下测量。下表在同一进程中对比之前的分组指纹后端与当前后端，交替顺序；数值是每次查询的中位数（ns）。

| N | Key | 命中：旧 → 新 | 未命中：旧 → 新 |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

命中提升约 **14%-41%**，未命中提升 **26%-42%**。完整数据、对象大小和被否决的实验见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)（中文）；研究笔记见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)（中文）。这些是共享 CPU 上的本地微基准，不是对其他库的全面排名。

上表的整数 Key 是随机 64 位值，它们的 Bloom 位本来已经分散。之后针对小连续整数的 Bloom 修正不改变这些测量；它让小整数缺键查询也能跳过条目比较。

## API 速查

除两个异常类外，`map` 是唯一的公开类型。所有查找和访问函数都是 `const`；`const_iterator` 就是底层 `std::array<value_type, N>` 的迭代器类型。

### 构造

```cpp
template <class Key, class Value, std::size_t N>
class tessera::map;

// 0 个条目
template <class Key, class Value>
constexpr auto make_map() -> map<Key, Value, 0>;

// 1-32 个显式类型的花括号条目（每个参数个数一个重载）
template <class Key, class Value>
constexpr auto make_map(/* 1-32 braced entries */)
    -> map<Key, Value, /*arity*/>;

// std::pair<Key, Value> 的 C 数组或 std::array
template <class Key, class Value, std::size_t N>
constexpr auto make_map(const std::pair<Key, Value> (&items)[N])
    -> map<Key, Value, N>;

template <class Key, class Value, std::size_t N>
constexpr auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> map<Key, Value, N>;
```

C 数组按拷贝传入；`std::array` 按值传入，所以左值被拷贝、右值被移动。不能把已经构造好的 `std::pair` 作为花括号参数传入；请写显式的 `{Key, Value}` 条目，或传入数组。`map` 没有公开构造函数：所有实例都来自 `make_map`。

花括号条目调用必须显式写出 `<Key, Value>`：花括号列表无法推导模板参数，所以 CTAD 只适用于数组重载。32 个花括号参数个数是手写展开的，因为 C++ 无法从花括号列表推导参数包；更大的表或已有 `std::pair` 条目请传 `std::array` 或 C 数组。

```cpp
constexpr auto one = tessera::make_map<int, int>({1, 10});
constexpr std::array two_items{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto two = tessera::make_map(two_items);
constexpr auto empty = tessera::make_map<int, int>();
```

### 容量与迭代

```cpp
static constexpr size_type size() noexcept;     // == N
static constexpr bool empty() noexcept;         // N == 0
constexpr const_iterator begin() const noexcept; // also end
constexpr const_iterator cbegin() const noexcept; // also cend
```

`begin()` 和 `end()` 按未指定的内部顺序遍历（当前是槽位顺序），不是插入顺序；内容相同的两张 map 也可能迭代顺序不同。没有插入、删除、rehash 或可变迭代器。

### 查找

```cpp
template <class Query>  // Key 本身；字符串 Key 另可接受可转 string_view 的查询
constexpr const_iterator find(const Query& query) const noexcept(...);
template <class Query>
constexpr bool contains(const Query& query) const noexcept(...);
template <class Query>
constexpr size_type count(const Query& query) const noexcept(...);
template <class Query>
constexpr const Value& at(const Query& query) const;
```

`Query` 是 Key 本身时总是接受。对 `std::string` 和 `std::string_view` 键，还可接受任何可转换为 `std::string_view` 的类型，因此字符串字面量、`const char*`、`std::string` 和 `std::string_view` 可以互换。其他隐式转换在编译期被拒绝：例如 `map<int, ...>` 不接受 `find(1LL)`。确实需要算术转换时请显式 cast；这样哈希的值和比较的值始终一致。

`contains` 返回 `find(key) != end()`；`count` 返回 0 或 1；`find` 对不存在的查询返回 `end()`。查询不存在时 `at` 抛出 `tessera::out_of_range`（继承 `std::out_of_range`）。没有 `operator[]`：缺失 Key 不会默认插入，也没有不检查的访问路径。

```cpp
constexpr auto found = table.find(query);
constexpr bool present = table.contains(query);
constexpr auto n = table.count(query);          // 0 或 1
constexpr const Value& v = table.at(query);     // 可能抛出 tessera::out_of_range
```

### 相等

`operator==` 比较 Key/value 映射，不要求槽位布局相同：

```cpp
constexpr auto a = tessera::make_map<int, int>({1, 10}, {2, 20});
constexpr auto b = tessera::make_map<int, int>({2, 20}, {1, 10});
static_assert(a == b);
```

## 常见陷阱

1. **大表需要常量求值预算。** N=16384 并不便宜（这里约 28 秒），编译器默认上限比 CMake 给测试用的低。请把大表拆进不同翻译单元，并按需提高 `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps`。
2. **不同 Key 不能共享同一个 64 位表哈希。** 构建器会报告 `tessera::construction_error`（在 `constexpr` 中即编译错误）；重复 Key 会单独报告。自定义 Key 请提供分布良好的 constexpr `std::hash` 特化和 `operator==`。
3. **`string_view` Key 不拥有字符。** map 保存这个视图并在查找时比较它，所以被引用的文本必须比每次使用都活得久。字符串字面量、静态存储和生命周期匹配的缓冲区是安全的；需要 map 拥有文本时请用 `std::string` 键。
4. **常量求值中的 `at()` 无法被捕获。** 构建 `constexpr` 值时若走到不存在的查询，编译会失败；编译期没有 `try/catch`。运行时 `at()` 抛出继承自 `std::out_of_range` 的 `tessera::out_of_range`。
5. **`N` 是类型的一部分。** 没有增长或缩小操作。`map<K, V, 3>` 和 `map<K, V, 4>` 是无关类型。
6. **迭代顺序不属于 API。** 它只是内部槽位顺序，不是插入顺序；即使 `operator==` 认为两张 map 的映射相等，也不要依赖迭代顺序。

## 构建与测试

完整项目需要 CMake >= 3.28。测试依赖固定版本，并用 SHA256 拉取。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

选项：`TESSERA_BUILD_TESTS`（默认 ON）、`TESSERA_BUILD_DEMO`（ON）、`TESSERA_BUILD_BENCHMARKS`（OFF）。基准规模由 `TESSERA_BENCHMARK_SIZES` 和 `TESSERA_SCENARIO_SIZES` 选择：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) 在 Ubuntu 上跑 GCC 14、Clang 18 测试，在 Windows 上跑 MSVC 测试和示例，并跑一个 Google Benchmark 冒烟任务。测试覆盖 constexpr 和运行时查找、1-32 个花括号条目、数组和空 map、重复 Key、哈希碰撞诊断、标准异常基类、透明字符串查询、拒绝窄化查询、小整数 Key 的 Bloom 过滤、拥有所有权的 `std::string`、只可移动的 value、长字符串逐字节哈希，以及查找覆盖每个槽位。`xmake.lua` 可用于本地快速迭代；CMake 是标准入口。

基准记录见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)，研究笔记见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)；两者目前都是中文。

## 项目布局

```text
include/tessera/tessera.hpp   the single-header library
src/main.cpp                  std::print demo
tests/tessera_tests.cpp       GoogleTest suite and compile-time assertions
benchmarks/                   synthetic and workload-shaped benchmarks, RESULTS.md
docs/                         compile-time perfect-hash research note
CMakeLists.txt                CMake build, CTest, and benchmark targets
xmake.lua                     optional local iteration build
```

## 取舍与相关工作

- **CHD 家族、单层。** 求解器使用桶、大桶优先放置和循环位移。与压缩 CHD 布局不同，Tessera 不保留 rank bitvector、第二层位移或压缩 pilot 表。bucket word 和槽位数组就是全部运行时布局。
- **Key 总是保存并校验。** [static_maps](https://arxiv.org/abs/2602.22506) 有更快的无 Key 变体，但 Key 不存在时可能返回另一个 Key 的 value。Tessera 不会为了查找速度牺牲正确性。
- **没有动态容器接口。** 没有增长、墓碑、rehash、分配器、有序索引或运行时配置。动态负载请用运行时哈希表；固定词汇表交给编译器求解布局。
- **固定哈希，没有策略模板。** 与 `std::unordered_map` 不同，`map` 没有 `Hash`、`KeyEqual` 或分配器模板参数。Key 类型只需要 constexpr `std::hash` 特化和 `operator==`；其余一切都是内部实现。
- **相关工作。** [Frozen](https://github.com/serge-sans-paille/frozen) 和 [Rust phf](https://github.com/rust-phf/rust-phf) 也是编译期哈希表，但桶、位移和策略取舍不同；[PTHash](https://arxiv.org/abs/2102.11686) 和 [PtrHash](https://arxiv.org/abs/2502.15539) 是侧重规模与内存的静态 MPHF 库。更多设计见 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)。

## 许可

MIT License，见 [LICENSE](LICENSE)。
