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
  - [预哈希查找](#预哈希查找)
  - [策略与相等](#策略与相等)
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

Tessera 是单头文件库。把 `include` 加入头文件搜索路径，然后 `#include <tessera/tessera.hpp>`。

在 CMake 中把它作为子项目加入并链接导出的接口目标：

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

或者直接抓取：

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

使用 xmake 时加入头文件目录：

```lua
add_includedirs("path/to/Tessera/include", { public = true })
```

仓库目前没有打包安装目标；头文件本身就是库。

### 第一个示例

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

因为 `http` 是 `constexpr`，这张表在常量求值期间建好。同一个工厂和查找函数也可在运行时调用，表本身永远不变。

### 环境要求

| 要求 | 版本 / 说明 |
|------|-------------|
| 语言 | C++23 |
| CI 测试的编译器 | GCC 14、Clang 18、`windows-latest` 上的 MSVC |
| 测试构建的 CMake | 3.28 或更新 |
| 第三方运行时依赖 | 无；测试抓取 GoogleTest，基准抓取 Google Benchmark、Frozen 和 `unordered_dense` |
| Demo | C++23 `std::print`；CMake 为 GCC 和 GNU 前端 Clang 链接 `stdc++exp` |
| 大表 | 需要提高编译器常量求值预算，见[成本与限制](#成本与限制) |

不依赖 CMake 或包管理器也能使用：只需要这个头文件和一个 C++23 编译器。

## 典型用法

### 完全存在于编译期的表

常量可用 `static_assert` 检查；Key 是常量时，整次查询在编译期求值。

```cpp
constexpr auto limits = tessera::make_map<std::string_view, int>(
    {"request", 1024}, {"response", 4096}, {"event", 512});

static_assert(limits.at("response"sv) == 4096);
static_assert(limits.find("unknown"sv) == limits.end());
```

### 固定词汇表的运行时分发

Key 可以到运行时才知道，只要 key 集在编译期固定。查找不分配内存、不加锁。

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

### 把表作为非类型模板参数

Key 和 Value 都是 structural 类型时，表本身可以作模板参数。编译期代码可以直接索引同一张已求解的表，不必通过全局名字引用它。

```cpp
inline constexpr auto route_ids = tessera::make_map<int, int>(
    {1, 100}, {2, 101}, {4, 104}, {5, 105});

template <auto Routes>
consteval int route_id(int path)
{
    const auto it = Routes.find(path);
    return it == Routes.end() ? -1 : it->second;
}

static_assert(route_id<route_ids>(4) == 104);
static_assert(route_id<route_ids>(9) == -1);
```

### 缓存预哈希查询

如果某个热查询的哈希很贵，可以缓存 `hash_for(query)` 并把不透明 token 传给查找。token 只省去用户哈希；分桶求解、Bloom 过滤和 Key 校验仍然执行。

```cpp
constexpr auto token = routes.hash_for("/health"sv);
static_assert(routes.contains("/health"sv, token));
```

## 设计说明

### 类型与约束

`tessera::map<Key, Value, N, Hash, Equal>` 不可变，没有默认构造函数。`N` 是精确条目数。

| 属性 | 行为 |
|------|------|
| 条目 | `N` 个唯一 Key；重复 Key 被拒绝 |
| 迭代 | 完美哈希槽位顺序，不是插入顺序；不同 key 集可能不同 |
| 修改 | 无；`iterator` 就是 `const_iterator` |
| 存储 | 三个公开数据成员：`entries_`、`bucket_words_`、`seed_` |
| 分配 | 查找和运行时构造都不分配堆内存；所有数组都在对象内 |
| NTTP | Key 和 Value 为 structural 时可用作 `template<auto Map>` |
| 布局确定性 | 同一 key 集与策略生成的布局与输入顺序无关 |

公开数据成员是 structural 类型的语言要求。请用 `make_map` 构造实例，把这些成员当作只读内部实现。

### 编译期求解器

设 `h` 是某个 Key 的 64 位表哈希，`seed_` 是一个奇数 64 位乘子。

1. **只哈希一次。** 每个 Key 只哈希成 64 位值；重试 seed 时复用这个数组。
2. **拆分并计数。** 一次 seed 尝试中 `mixed = h * seed_`：高 32 位选 bucket，低 32 位选 base。随后按键的 bucket 计数排序。
3. **大桶优先放置。** 如果同一桶内两个 Key 的 base 相同，这个 seed 直接淘汰。每个桶寻找循环位移 `d ∈ [0, N)`，使桶内所有 `(base + d) mod N` 槽位互不相同且未被占用。单键桶用后继并查集直接跳到下一个空槽；多键桶从 0 扫描 `d`。
4. **压缩结果。** 所有桶放好后，按槽位重排 `entries_`，把位移和桶的 Bloom 掩码压进一个 bucket word。放不下就试下一个确定性 seed，最多 256 个。

如果第一个 seed 失败，构建器会区分重复 Key 和两个不同 Key 共用同一 64 位哈希，并抛 `tessera::construction_error`（在常量求值中表现为编译错误）。

求解器的临时数组只存在于常量求值期间；存入表中的只有求解完的布局。

### 运行时查找

设查询的表哈希为 `h`：

```cpp
mixed  = h * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (Bloom bit for h is absent from word) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

`reduce32(x, N)` 在 N 是 2 的幂时取高 `log2(N)` 位，否则做 Lemire fast-range 归约 `floor(x * N / 2^32)`。没有取模指令、探测循环或额外的索引数组。

Bloom 掩码是桶内每个 Key 各贡献一个 hash 派生 bit 后按位 OR 的结果。空桶掩码为 0，永远不会放行。false positive 只会多一次 `entries_` 访问和完整 Key 比较；不会出现 false negative。相比没有过滤的最小完美哈希，这就是不存在的查询通常能跳过条目访问的原因。

### 布局与内存

| 成员 | 内容 |
|------|------|
| `entries_` | `std::array<std::pair<Key, Value>, N>`，直接用求解出的槽位下标访问 |
| `bucket_words_` | N 条压缩记录：循环位移 + Bloom 掩码 |
| `seed_` | 编译期选出的奇数 64 位乘子 |

当 `N <= 65536` 时，bucket word 是 `uint32_t`：低 `bit_width(N - 1)` 位是位移，接着是 16 位 Bloom 掩码；更大时为 `uint64_t`，Bloom 掩码扩成 32 位。`bucket_count()` 总是 `N`。

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(map)` 约为 `sizeof(entries_) + sizeof(bucket_words_) + 8` 加以对齐填充，不含 Key/Value 自身拥有的堆资源。没有全局 rank 数组、空槽或旁路表。每个桶的元数据也只读一次：同一个 word 同时提供位移与 Bloom 过滤。

### 成本与限制

- **编译时间就是求解时间。** 一次 seed 尝试是 O(N)；多键桶的位移扫描在最坏情况下每桶 O(N)，因此极坏情况可达 O(N²)。开发机（i7-4700MQ，GCC 16.2，`-O2 -DNDEBUG`）上单个 N=16384 的表约需 28 秒。多张大表请拆到独立翻译单元。
- **常量求值预算。** CMake 为测试和基准放宽：GCC `-fconstexpr-ops-limit=1000000000`、Clang `-fconstexpr-steps=1000000000`、MSVC `/constexpr:steps1000000000`。自己实例化大表也需要同样的选项。
- **编译期查询不是自动的。** 运行时查询仍要哈希并校验完整 Key；只有查询本身是常量时，编译器才可能折叠整次查找。
- **哈希质量很重要。** 两个不同 Key 共用同一 64 位表哈希时，换 seed 也无法分开，构造会以带 `same 64-bit hash` 信息的错误失败。常量 hasher 会被拒绝，不会退化成运行时探测表。
- **标准基线。** 库使用 C++23，不依赖 C++26 的 constexpr 异常或持久化动态分配；GCC 16.2 目前仍拒绝把 constexpr 中的 `std::vector` 分配提升为常量对象。

## 性能

2026-12-23 在 i7-4700MQ、GCC 16.2、`-O2 -DNDEBUG` 下测量。同一进程内交替比较旧分组指纹后端与当前后端，值为中位数（ns/查询）。

| N | Key | hit：旧 → 新 | miss：旧 → 新 |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

命中改善约 **14%–41%**，未命中改善约 **26%–42%**。完整数据、对象大小与被淘汰的实验见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)，调研笔记见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)。这些是共享 CPU 上的本地微基准，不是跨库普遍排名。

## API 速查

唯一容器是 `map`。所有查找与访问函数都是 `const`；`const_iterator` 就是底层 `std::array<value_type, N>` 的迭代器类型。

### 构造

```cpp
// 空表
template <class Key, class Value, class Hash = ..., class Equal = ...>
constexpr auto make_map() -> map<Key, Value, 0, Hash, Equal>;

// 1–32 个显式类型的花括号条目（每个 arity 一个重载）
template <class Key, class Value, class Hash = ..., class Equal = ...>
constexpr auto make_map(/* 1-32 braced entries */)
    -> map<Key, Value, /*arity*/, Hash, Equal>;

// std::pair<Key, Value> 的 C 数组或 std::array
template <class Key, class Value, class Hash = ..., class Equal = ...,
          std::size_t N>
constexpr auto make_map(const std::pair<Key, Value> (&items)[N])
    -> map<Key, Value, N, Hash, Equal>;

template <class Key, class Value, class Hash = ..., class Equal = ...,
          std::size_t N>
constexpr auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> map<Key, Value, N, Hash, Equal>;
```

C 数组会被复制；`std::array` 按值传入，所以左值复制、右值移动。预先构造好的 `std::pair` 不能作为花括号实参传入；请显式写 `{Key, Value}` 或传数组。自定义策略写在 Key、Value 之后：

```cpp
auto table = tessera::make_map<Key, Value, MyHash, MyEqual>(items);
```

`map` 还有一个接收三个已求解数组的公开构造函数。它是 `make_map` 的内部细节，用户不应手工构造这些数组。

### 容量与迭代

```cpp
static constexpr size_type size() noexcept;          // == N
static constexpr bool empty() noexcept;              // N == 0
static constexpr size_type bucket_count() noexcept;  // == N
constexpr const_iterator begin() const noexcept;
constexpr const_iterator end() const noexcept;       // 另有 cbegin/cend
```

`begin()` / `end()` 按槽位顺序遍历 `entries_`。没有插入、删除、rehash 或可变迭代器。

### 查找

```cpp
constexpr const_iterator find(const key_type& key) const noexcept(...);

template <class Query>
constexpr const_iterator find(const Query& query) const noexcept(...);  // 透明查找

constexpr bool contains(const key_type& key) const noexcept(...);
constexpr size_type count(const key_type& key) const noexcept(...);
constexpr const Value& at(const key_type& key) const;

constexpr const Value& operator[](const key_type& key) const noexcept(...);
```

`contains` 等价于 `find(key) != end()`；`count` 返回 0 或 1。`at` 在 Key 不存在时抛 `tessera::out_of_range`。`operator[]` 要求 Key 存在；缺键时是未定义行为——它不会插入。

`find`、`contains`、`count`、`at` 都有透明 `Query` 重载，条件是 Hash 和 Equal 接受该类型。例外是 `operator[]` 只有 `key_type` 重载。

```cpp
constexpr auto found = table.find(query);       // key 或透明 Query
constexpr bool present = table.contains(query); // 同样的重载集合
constexpr auto n = table.count(query);          // 0 或 1
constexpr const Value& v = table.at(query);     // 缺键抛 out_of_range
```

### 预哈希查找

```cpp
template <class Query>
static constexpr hashed_key hash_for(const Query& query) noexcept(...);
```

`hashed_key` 是 8 B 的不透明类型，不能从整数构造。把它放在 Query 之后传给 `find`、`contains`、`count` 或 `at`：

```cpp
const auto token = table.hash_for(query);
auto it = table.find(query, token);
```

token 只缓存用户哈希；seed 乘法、bucket 查找、Bloom 过滤和完整 Key 校验仍会执行。前提是 token 由同一个 Key/Hash/N 的表对相等查询调用 `hash_for` 得到。错误 token 最多导致未找到，不会返回 Key 不等的条目。`operator[]` 没有 token 重载。

### 策略与相等

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
class tessera::map;
```

`Hash`、`Equal` 必须是空类型、默认可构造，并对所有接受的 Query `noexcept` 可调用。默认 Hash 支持整数、枚举、`std::string_view`、`std::string`；其它类型回退到 `std::hash`（其 constexpr 可用性由实现决定）。默认整数/枚举哈希直接进入 seed 乘法。返回至少 64 位且已经 avalanche 的自定义 Hash 可声明 `static constexpr bool is_avalanching = true` 或 `using is_avalanching = void;` 来跳过 MUM 归一化。

`operator==` 比较键值映射，不要求槽位布局相同：

```cpp
constexpr auto a = tessera::make_map<int, int>({1, 10}, {2, 20});
constexpr auto b = tessera::make_map<int, int>({2, 20}, {1, 10});
static_assert(a == b);
```

## 常见陷阱

1. **大表需要常量求值预算。** N=16384 不是免费的（本机约 28 秒），编译器默认限制低于 CMake 为测试设置的预算。把大表拆到独立翻译单元，并按需提高 `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps`。
2. **不同 Key 不能共用 64 位表哈希。** 常量或低熵 hasher 无法靠 seed 搜索补救；构建会报 `tessera::construction_error`（在 `constexpr` 中为编译错误）。请提供更强的 constexpr Hash；重复 Key 另有单独诊断。
3. **`operator[]` 不做检查。** 缺键是未定义行为；需要异常用 `at`，需要判断存在用 `find`。没有插入接口。
4. **token 绑定到表类型和相等查询。** `hash_for` 不是全局哈希函数。来自不同 Hash/N 或不等查询的 token 可能未命中，但绝不会返回 Key 不等的条目。
5. **`N` 是类型的一部分。** 没有增删容量操作。`map<K, V, 3>` 与 `map<K, V, 4>` 是不同类型；作 NTTP 时 Key 和 Value 必须是 structural。
6. **迭代按槽位顺序。** 不要依赖插入顺序；相同键集的两张表即使 `operator==` 为真，槽位顺序也可能不同。

## 构建与测试

完整项目需要 CMake ≥ 3.28。测试依赖固定版本并通过 SHA256 抓取。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

选项：`TESSERA_BUILD_TESTS`（默认 ON）、`TESSERA_BUILD_DEMO`（默认 ON）、`TESSERA_BUILD_BENCHMARKS`（默认 OFF）。基准规模由 `TESSERA_BENCHMARK_SIZES` 和 `TESSERA_SCENARIO_SIZES` 选择：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) 在 Ubuntu 运行 GCC 14 与 Clang 18 测试，在 Windows 运行 MSVC 测试与 demo，并有 Google Benchmark 烟测。测试覆盖 constexpr 与运行时查询、1–32 元花括号条目、数组与空表、重复 Key、透明查询、自定义 Hash/Equal、token、NTTP、owning `std::string`、move-only value、长字符串逐字节哈希，以及精确的布局不变量（每个 Key 唯一落槽、槽位全覆盖、bucket word 编码正确）。`xmake.lua` 可用于本地快速迭代；CMake 是规范入口。

基准记录在 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)，调研笔记在 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)（均为中文）。

## 项目布局

```text
include/tessera/tessera.hpp   单头文件库
src/main.cpp                  std::print demo
tests/tessera_tests.cpp       GoogleTest 测试与编译期断言
benchmarks/                   合成与场景基准、RESULTS.md
docs/                         编译期完美哈希调研笔记
CMakeLists.txt                CMake 构建、CTest 和基准目标
xmake.lua                     可选的本地迭代构建
```

## 取舍与相关工作

- **CHD 家族，单层布局。** 求解器使用桶、大桶优先放置和循环位移。与压缩 CHD 不同，Tessera 不保留 rank 位向量、二次位移或压缩 pilot 表；一个 bucket word 加槽位数组就是全部运行时布局。
- **始终保存并校验 Key。** [static_maps](https://arxiv.org/abs/2602.22506) 包含不保存 Key 的更快变体，但那些变体可能对不存在的 Key 返回另一个 Key 的 value。Tessera 不用正确性换查找速度。
- **没有动态容器接口。** 没有扩容、墓碑、rehash、allocator、有序索引或运行时配置。动态负载请用运行时哈希表；固定词汇表则让编译器求解布局。
- **相关实现。** [Frozen](https://github.com/serge-sans-paille/frozen) 和 [Rust phf](https://github.com/rust-phf/rust-phf) 是采用不同桶/位移与策略取舍的编译期哈希表；[PTHash](https://arxiv.org/abs/2102.11686) 和 [PtrHash](https://arxiv.org/abs/2502.15539) 是侧重大规模与内存的静态 MPHF 库。更多设计见 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)。

## 许可

MIT License，见 [LICENSE](LICENSE)。