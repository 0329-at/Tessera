# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26、header-only 的**编译期最小完美哈希表**。对一组固定 Key，`tessera::make_map` 在常量求值中搜索种子并求解桶内位移；返回的 `tessera::constexpr_map` 在查找时只执行已经算好的布局：

```
Hash(key) -> 种子乘法 -> bucket word -> 折叠的 Bloom 位 -> entries_[slot] -> KeyEqual 校验
```

没有探测循环、辅助 rank 表、空槽或运行时分配。构造是 `consteval`：编译器构建整张表，对象里只保存解出来的布局。

本文先讲用法和接口背后的取舍。[API 速查](#api-速查)给出完整公开接口，不重复解释。它比可变的 `std::unordered_map` 更接近同类 `static_map` 库：固定 Key、编译期构造、只提供检查过的访问、没有 `operator[]`。

## 目录

- [为什么需要它](#为什么需要它)
- [快速开始](#快速开始)
  - [环境要求](#环境要求)
  - [第一个 map](#第一个-map)
  - [从数组构建](#从数组构建)
- [典型用法](#典型用法)
- [自定义哈希与相等](#自定义哈希与相等)
- [设计说明](#设计说明)
  - [类型与约束](#类型与约束)
  - [策略与查询安全](#策略与查询安全)
  - [编译期求解器](#编译期求解器)
  - [运行时查找与 Bloom 过滤](#运行时查找与-bloom-过滤)
  - [布局与内存](#布局与内存)
  - [成本、限制与 C++26 边界](#成本限制与-c26-边界)
- [性能](#性能)
- [API 速查](#api-速查)
  - [类型与工厂](#类型与工厂)
  - [成员类型](#成员类型)
  - [容量与迭代](#容量与迭代)
  - [查找](#查找)
  - [相等](#相等)
  - [异常](#异常)
- [常见陷阱](#常见陷阱)
- [构建与测试](#构建与测试)
- [与其他静态 map 的比较](#与其他静态-map-的比较)
- [项目布局](#项目布局)
- [许可](#许可)

## 为什么需要它

把普通哈希表放进 `constexpr`，通常只是让同一套运行时哈希表算法在编译期运行、再冻结数组。这消除了构造，但运行时仍要为冲突处理和元数据付钱。

Tessera 把**搜索**也放进编译器：它尝试种子，把 Key 分进桶，再为每个桶求一个循环位移，使 Key 恰好占据 N 个槽且互不碰撞。编译器只输出答案：按槽位重排的条目、每桶一个紧凑记录、一个 seed。运行时没有通用哈希回退。

结果是面向查询路径、而不是插入路径的固定地址表：

- 定长 `std::array` 存储，可放在 `.rodata` 或作为 `constexpr` 对象；
- 查询是编译期常量时整次查找可折叠，运行时查询走同一套代码；
- 一次哈希、一次种子乘法、一次 bucket word 访问、一次折叠 Bloom 检查，以及完整 Key 比较；
- 每次查找仍校验完整 Key，不存在的 Key 永远不会返回另一个 Key 的 value。

Tessera 属于静态完美哈希家族，与 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[PtrHash](https://arxiv.org/abs/2502.15539) 和 [static_maps](https://arxiv.org/abs/2602.22506) 相近；[比较一节](#与其他静态-map-的比较)讨论了接口选择。C++26 构建路径使用瞬态 `std::vector` 和 constexpr 异常，持久存储仍是 `std::array`（见[为什么不用 `define_static_array`](#成本限制与-c26-边界)）。

## 快速开始

### 环境要求

| 要求 | 版本 / 说明 |
|------|-------------|
| 语言 | C++26，包含 `__cpp_lib_constexpr_vector` 与 `__cpp_lib_constexpr_exceptions` |
| 编译器 | 本地验证 GCC 16.2；CI 目标是 `ubuntu-26.04` + GCC 16。MSVC 和 Clang 需要其标准库先支持 P3372/P3068。 |
| 完整项目所需 CMake | 3.30 或更新（`cxx_std_26`） |
| 第三方运行时依赖 | 无；测试拉取 GoogleTest，基准拉取 Google Benchmark、Frozen 和 `unordered_dense` |
| 示例 | C++26 `std::print`；CMake 为 GCC 和 GNU 前端的 Clang 添加 `stdc++exp` |
| 大表 | 需要提高编译器的常量求值预算；见[成本、限制与 C++26 边界](#成本限制与-c26-边界) |

不依赖 CMake 也能使用：包含 `<tessera/tessera.hpp>` 并用 C++26 编译即可。更早的语言模式无法构建这个头文件，因为 `make_map` 是 `consteval`，构建器依赖 C++26 的 constexpr 标准库支持。

### 第一个 map

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <iostream>
#include <string_view>

using namespace std::literals;

// 固定协议词汇表：一个小型 HTTP 客户端使用的状态名。
constexpr auto status_items = std::array{
    std::pair{"OK"sv, 200},
    std::pair{"CREATED"sv, 201},
    std::pair{"NOT FOUND"sv, 404},
};
constexpr auto status_codes = tessera::make_map(status_items);

int main() {
    for (std::string_view name : std::array{"CREATED"sv, "TEAPOT"sv}) {
        if (const auto it = status_codes.find(name); it != status_codes.end())
            std::cout << name << " -> " << it->second << '\n';
        else
            std::cout << name << " -> unknown\n";
    }
}
// 输出:
// CREATED -> 201
// TEAPOT -> unknown
```

`make_map` 是 `consteval`，所以 map 只作为常量表达式结果存在。它从 `std::array` 推导 `Key`、`Value` 和 `N`。花括号列表无法推导 `N`，所以先把条目放进数组。把文件当作 C++26 编译（`g++ -std=c++26 example.cpp`）；示例使用 `std::cout` 而非 `std::print`，不需要额外库。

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

### 从数组构建

| 调用 | 说明 |
|------|------|
| `tessera::make_map(items)` | `items` 是 `std::array<std::pair<Key, Value>, N>`，全部模板参数自动推导 |
| `tessera::make_map<Key, Value>(items)` | `N` 自动推导，`Hash`/`KeyEqual` 用默认值 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | 策略全部显式指定 |
| `tessera::make_map(c_array)` | `std::pair<Key, Value>` 的 C 数组，`N` 自动推导 |
| `tessera::make_map<Key, Value>()` | 空 map，`N == 0` |

数组按值传入：左值在编译期调用里被拷贝，右值可以被移动。`std::to_array` 适合长列表或由 `#include` 生成的数据：

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <iostream>
#include <string_view>

using namespace std::literals;

// 静态 MIME 表：std::to_array 一次给出 pair 类型。
constexpr auto mime_items = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"html", "text/html"},
    {"json", "application/json"},
    {"svg", "image/svg+xml"},
});
constexpr auto mime_types = tessera::make_map(mime_items);

// 来自外部生成的 C 数组（例如配置头文件）的条目。
constexpr std::pair<std::string_view, std::size_t> buffer_items[] = {
    {"header", 512}, {"body", 65536},
};
constexpr auto buffer_sizes = tessera::make_map(buffer_items);
constexpr auto no_entries = tessera::make_map<int, int>();

int main() {
    std::cout << mime_types.at("json"sv) << '\n';
    std::cout << buffer_sizes.at("body") << '\n';
    std::cout << std::boolalpha << no_entries.empty() << '\n';
}
// 输出:
// application/json
// 65536
// true
```

`make_map` 是 consteval：运行时创建的 `std::array` 不能传给它。把固定数据放在编译期构建；动态数据请用运行时容器。

## 典型用法

### 完全存在于编译期的表

常量可以用 `static_assert` 检查；Key 也是常量时，查找在编译期求值。这个例子把固定 HTTP method 枚举转成线协议名称：

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <string_view>

using namespace std::literals;

enum class method : std::uint8_t { get, post, del };

constexpr auto method_items = std::array{
    std::pair{method::get, "GET"sv},
    std::pair{method::post, "POST"sv},
    std::pair{method::del, "DELETE"sv},
};
constexpr auto method_names = tessera::make_map(method_items);

static_assert(method_names.at(method::post) == "POST"sv);
static_assert(method_names.find(method::get) != method_names.end());

int main() {
    std::cout << method_names.at(method::del) << '\n';
}
// 输出:
// DELETE
```

### 固定词汇表的运行时分发

只要 Key 的集合在编译期确定，运行时才知道具体 Key 的请求也能查表。查找不分配内存，也不加锁。

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <string_view>

using namespace std::literals;

struct endpoint {
    std::string_view handler;
    unsigned body_limit;
};

constexpr auto api_items = std::array{
    std::pair{"/health"sv, endpoint{"health", 0}},
    std::pair{"/users"sv, endpoint{"list_users", 0}},
    std::pair{"POST /users"sv, endpoint{"create_user", 4096}},
};
constexpr auto api = tessera::make_map(api_items);

endpoint find_route(std::string_view request) {
    const auto it = api.find(request);
    return it == api.end() ? endpoint{"not_found", 0} : it->second;
}

int main() {
    for (std::string_view request : std::array{"POST /users"sv, "DELETE /nope"sv}) {
        const endpoint route = find_route(request);
        std::cout << request << " -> " << route.handler;
        if (route.body_limit != 0) std::cout << " (body limit " << route.body_limit << ')';
        std::cout << '\n';
    }
}
// 输出:
// POST /users -> create_user (body limit 4096)
// DELETE /nope -> not_found
```

## 自定义哈希与相等

`constexpr_map` 在 `N` 之后还有两个策略模板参数：`Hash`（默认 `default_hash<Key>`）和 `KeyEqual`（默认 `std::equal_to<>`）。两者都必须可默认构造、可在 constexpr 中调用。它们不存储在 map 里；通过 `make_map` 的模板参数传入。下面的例子把 HTTP header 字段名映射到规范拼写；RFC 9110 规定字段名不区分大小写，所以它提供了大小写不敏感的哈希与相等策略：

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string_view>

using namespace std::literals;

constexpr char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

struct ci_hash {
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        std::uint64_t h = 1469598103934665603ULL;
        for (char c : text) {
            h ^= static_cast<unsigned char>(ascii_lower(c));
            h *= 1099511628211ULL;
        }
        return h;
    }
};

struct ci_equal {
    constexpr bool operator()(std::string_view a, std::string_view b) const noexcept {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
        return true;
    }
};

// RFC 9110 字段名不区分大小写；保留规范拼写。
constexpr auto header_items = std::array{
    std::pair{"content-type"sv, "Content-Type"sv},
    std::pair{"content-length"sv, "Content-Length"sv},
    std::pair{"user-agent"sv, "User-Agent"sv},
};
constexpr auto canonical_headers =
    tessera::make_map<std::string_view, std::string_view, 3, ci_hash, ci_equal>(header_items);

int main() {
    std::cout << canonical_headers.at("CONTENT-TYPE"sv) << '\n';
    std::cout << (canonical_headers.find("x-missing"sv) == canonical_headers.end()
                      ? "x-missing -> not found"
                      : "x-missing -> found")
              << '\n';
}
// 输出:
// Content-Type
// x-missing -> not found
```

- `Hash` 被默认构造，并以 Key（或被接受的 `Query`）调用。返回值必须可转换为 `std::uint64_t`。如果结果已经充分分散，可定义 `static constexpr bool is_avalanching = true;` 跳过额外的 MUM 归一化（也识别嵌套的 `is_avalanching` 类型标签）；否则会施加一次 MUM 步骤。
- `KeyEqual` 被默认构造，以 `KeyEqual{}(key, query)` 调用。要支持额外的查询类型，请用透明比较器。
- 要为某个类型定制哈希，特化 `tessera::default_hash<Type>`。主模板回退到 constexpr 的 `std::hash<Type>` 特化。
- 两个策略都是类型的一部分。不同策略的两张 map 是不同类型，不能用 `operator==` 比较。

## 设计说明

### 类型与约束

`tessera::constexpr_map<Key, Value, N, Hash, KeyEqual>` 不可变。新实例由 `make_map` 产生；没有公开的转换构造函数，也没有运行时构造路径（拷贝/移动构造是隐式的）。`N` 就是条目数量。

| 属性 | 行为 |
|------|------|
| 条目 | `N` 个互异的 Key；重复 Key 和相等的 64 位哈希都会被拒绝 |
| 支持的 Key | 整数、枚举、`std::string`、`std::string_view`，以及被所选 `Hash`/`KeyEqual` 接受的类型（默认是提供 constexpr `std::hash` 的类型） |
| 查询 Query | `safe_query<Key, Query, Hash, KeyEqual>`，见下 |
| 迭代 | 未指定的内部槽位顺序，不是插入顺序 |
| 修改 | 不支持；`iterator` 是 `const_iterator`，`value_type` 只通过 const 引用暴露 |
| 分配 | 查找和运行时使用都不分配；所有数组都在对象内部 |
| 布局确定性 | 同一组 Key 和策略，无论输入顺序如何，布局相同 |
| 拷贝 | 默认拷贝/移动构造与赋值；布局只由 `make_map` 构建 |

### 策略与查询安全

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` 是公开 concept：

- `Hash{}` 必须能以 `const Query&` 调用，结果可转换为 `std::uint64_t`；`KeyEqual{}` 必须能以 `(const Key&, const Query&)` 调用，结果可转换为 `bool`。
- 对算术类型和枚举 Key，`Query` 必须正好是 Key 类型。`safe_query<int, long long>` 和 `safe_query<int, double>` 为 false。需要算术转换时请先显式 cast。
- 对非算术 Key，如果两个策略都接受，`Query` 可以是其他类型。这允许自定义透明查找。
- 对 `std::string` 和 `std::string_view` Key，任何可转换为 `std::string_view` 的 `Query` 都接受；字符串字面量、`const char*`、`std::string`、`std::string_view` 可互换。
- **不**要求查询 nothrow；它只控制 `find` 的条件 `noexcept`：当两个策略调用都不抛时 `noexcept(find(q))` 为真。`std::equal_to<int>` 以及 `std::string` 与 `const char*` 的比较都不是 noexcept，若把 nothrow 当约束会误拒普通查找。

不存在非模板的 `find(const Key&)` 重载。若有，它仍会通过隐式转换接受 `int` Key 上的 `find(1LL)`，正好是算术规则要封掉的洞。`Query` 按实参的精确类型推导并受约束；确实要转换时写 `static_cast<Key>(...)`。

### 编译期求解器

`make_map` 是 `consteval`。构建器用瞬态 `std::vector` 数组保存哈希、分桶表、放置状态和位移搜索，最后把结果移进持久的 `std::array` 成员。常量表达式结束前这些分配都会释放；map 对象只保存求解后的布局。

1. **只哈希一次。** 每个 Key 通过 `Hash` 哈希成 64 位；重试 seed 时复用这个数组。
2. **切分并计数。** 对奇数 64 位 seed，令 `mixed = h * seed`。高 32 位选桶，低 32 位选 base。Key 按桶计数排序。
3. **大桶优先放置。** 同一桶里若有两个 Key 的 base 相同，该 seed 被拒绝。对每个桶，在 `[0, N)` 中找循环位移 `d`，使其所有 `(base + d) mod N` 槽位互异且空闲。单 Key 桶用后继并查集跳到下一个空槽；多 Key 桶从 0 扫描 `d`。
4. **打包答案。** 若所有桶都放下，条目按槽位重排，每个位移和对应桶的 Bloom mask 打包进 bucket word；否则尝试下一个确定性 seed，最多 256 个。

尝试耗尽，或第一个 seed 失败后的诊断，会抛出 `tessera::construction_error`；它区分重复 Key 和两个不同 Key 共享同一个 64 位哈希。因为构造是常量求值，失败的构建就是编译错误；在 C++26 中，调用方的 `consteval` 函数也可以捕获这个异常（见[异常](#异常)）。

### 运行时查找与 Bloom 过滤

对表哈希为 `h` 的查询，查找过程如下面的伪代码所示（它不是完整 C++ 程序；真实实现是 `include/tessera/tessera.hpp` 里的 `constexpr_map::find_index`）：

```text
mixed  = h * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
folded = low32(mixed) ^ high32(mixed);
if (((word >> displacement_bits) & bloom_bit(folded)) == 0) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (!KeyEqual{}(entries_[slot].first, query)) return end;
return &entries_[slot];
```

`reduce32(x, N)` 在 N 是 2 的幂时取高 `log2(N)` 位，否则做 Lemire 快速范围归约 `floor(x * N / 2^32)`。没有取模指令、探测循环或第二个索引数组。

Bloom 位来自折叠后的种子乘积，即 **`high32(mixed) XOR low32(mixed)`**，而不是 `mixed` 的高位。这对整数 Key 很关键：它们的原始哈希是恒等映射，而对 2 的幂 N，`mixed` 的高位就是桶选择位本身。若直接拿它做 Bloom，同桶所有 Key 会共享同一位，于是落入非空桶的缺失查询全部通过。折叠后留下的是 `桶位 XOR base 位`；求解器要求桶内 base 互异，所以成员会占据不同位。查询只需已有的一次种子乘法和一次 XOR，没有额外乘法。

Bloom mask 是该桶所有 Key 各一个这样的位的按位或。空桶 mask 为零，拒绝所有查询。假阳性只会多一次 `entries_` 访问和完整 Key 比较；假阴性不可能发生。**bucket word 在 Bloom 检查前仍必须读取**；Bloom 通过后才读一次 `entries_`。

### 布局与内存

| 部分 | 内容 |
|------|------|
| entries | `std::array<std::pair<Key, Value>, N>`，直接用求解出的槽位下标访问 |
| bucket words | N 个打包记录：循环位移加 Bloom mask |
| seed | 编译期选出的奇数 64 位乘数 |

当 `N <= 65536` 时 bucket word 是 `uint32_t`：先是 `bit_width(N - 1)` 位位移，然后是 16 位 Bloom mask。超过 65536 后变成 `uint64_t`，Bloom mask 为 32 位。bucket word 始终有 N 个。`Hash` 和 `KeyEqual` 不存储在布局中；不保存任何每策略状态。

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(constexpr_map)` 是 `sizeof(entries) + sizeof(bucket words) + 8` 再加对齐填充，不含 Key/Value 自己拥有的堆内存。没有全局 rank 数组、空槽或旁路表。

### 成本、限制与 C++26 边界

- **编译期就是求解期。** 一次 seed 尝试是 O(N)；多 Key 桶扫描位移最坏每桶 O(N)。大表会很快耗尽常量求值预算。CMake 为测试和基准提高了限制（GCC `-fconstexpr-ops-limit=1000000000`、Clang `-fconstexpr-steps=1000000000`、MSVC `/constexpr:steps1000000000`）；构建大表的使用者需要等效参数。非常大的表请拆到不同翻译单元。
- **`make_map` 只在编译期可用。** `consteval` 强制了设计，并保证不存在运行时构造代码路径。它不能从运行时数据或非常量参数构建。
- **C++26 常量求值仍禁止持久动态分配。** `std::vector` 只适合作为瞬态构建状态；文本长到需要分配的 `std::string` 所有权键无法持久放进 `constexpr_map`；SSO 范围内的字符串可以，指向静态存储的 `std::string_view` 也可以。`std::unique_ptr` 一类 mapped value 同样不是常量表达式值。请使用 `string_view`、定长字符串或 constexpr 友好的可移动类型。
- **没有使用 `std::define_static_array`。** 它的元素必须是结构化类型；`std::string`、`std::pair<std::string, int>` 以及（目前）`std::string_view` 并非都是结构类型。持久内存本来就已经是 `std::array` 成员，引入它只会增加 span/指针生命周期复杂性，覆盖不了主要的 owns-string 场景。未来的 `string_view` 结构化提案（[P4414](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p4414r0.html)）只会改变非所有权 Key 的情况。
- **编译期异常是模型的一部分。** C++26 允许在常量求值中 `throw`/`catch`。常量表达式里失败的 `make_map` 或缺失的 `at()` 可以被外层 `consteval` 函数捕获；未捕获时就是编译错误。运行时 `at()` 正常抛出。
- **哈希质量很重要。** 两个不同 Key 若有同一个 64 位表哈希，换 seed 也无法分开；构造会以 `same 64-bit hash` 诊断失败。使用默认哈希的自定义 Key 依赖分布良好的 constexpr `std::hash` 特化，或者使用自定义 `Hash`。
- **长字符串哈希是外部调用。** 超过 16 字节的字符串会调用 `noinline` 辅助函数，使常见的短 Key 查找路径保持紧凑。以长字符串为主的表每次查找要付一次调用；这是代码体积权衡。
- **标准基线。** 构建需要 C++26，以及支持 constexpr `std::vector`（[P3372](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2024/p3372r2.html)）、constexpr 异常（[P3068](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2024/p3068r6.html)）、constexpr `std::out_of_range`/`std::logic_error` 的标准库。GCC 16.2 + libstdc++ 支持这些；MSVC 和 Clang 的支持情况需要在加入 CI 前确认。

## 性能

运行时查找路径没有因 C++26 API 重构而改变：一次哈希、一次种子乘法、一次 bucket word 加载、折叠 Bloom 检查，Bloom 通过后加载 entry。2026-12-23 在 i7-4700MQ、GCC 16.2、`-O2 -DNDEBUG` 下测量；下表在同一进程中对比之前的分组指纹后端与当前 CHD 后端，交替顺序；数值是每次查询的中位数（ns）。

| N | Key | 命中：旧 → 新 | 未命中：旧 → 新 |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

该对比中命中提升约 **14%-41%**，未命中提升 **26%-42%**。完整数据、对象大小和被否决的实验见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)（中文）；研究笔记见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)（中文）。这些是共享 CPU 上的本地微基准，不是对其他库的全面排名。

## API 速查

`constexpr_map` 是唯一的公开容器类型；两个异常类和公开定制点（`default_hash`、`safe_query`）构成其余公开面。

这一节的代码块是声明摘要，不是可独立运行的程序；完整可运行示例见[快速开始](#快速开始)和[典型用法](#典型用法)。

### 类型与工厂

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
class tessera::constexpr_map;

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> constexpr_map<Key, Value, N, Hash, KeyEqual>;

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map(const std::pair<Key, Value> (&items)[N])
    -> constexpr_map<Key, Value, N, Hash, KeyEqual>;

template <class Key, class Value,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map() -> constexpr_map<Key, Value, 0, Hash, KeyEqual>;
```

没有公开的转换构造函数。用 `make_map`；它是创建新 `constexpr_map` 的唯一方式（拷贝/移动构造与赋值是隐式的）。空 map 写 `make_map<Key, Value>()`；自定义策略要在 `N` 后显式传入，或在零参数形式里写 `make_map<Key, Value, Hash, KeyEqual>()`。

### 成员类型

| 成员 | 定义 |
|------|------|
| `key_type` | `Key` |
| `mapped_type` | `Value` |
| `value_type` | `std::pair<Key, Value>` |
| `size_type` | `std::size_t` |
| `difference_type` | `std::ptrdiff_t` |
| `hasher` / `key_equal` | `Hash` / `KeyEqual` |
| `iterator` | 与 `const_iterator` 相同 |
| `const_iterator` | 底层 `std::array<value_type, N>` 的 const 迭代器 |
| `const_reference` | `const value_type&` |

### 容量与迭代

```cpp
constexpr size_type size() const noexcept;      // == N
constexpr bool empty() const noexcept;          // N == 0
constexpr const_iterator begin() const noexcept;
constexpr const_iterator end() const noexcept;
constexpr const_iterator cbegin() const noexcept;
constexpr const_iterator cend() const noexcept;
```

`begin()`/`end()` 按未指定的内部顺序遍历，不是插入顺序；内容相等的 map 也可能顺序不同。没有插入、删除、rehash 或可变迭代器。

### 查找

```cpp
template <class Query>
    requires safe_query<Key, Query, Hash, KeyEqual>
constexpr const_iterator find(const Query& query) const noexcept(...);
template <class Query>
    requires safe_query<Key, Query, Hash, KeyEqual>
constexpr bool contains(const Query& query) const noexcept(...);
template <class Query>
    requires safe_query<Key, Query, Hash, KeyEqual>
constexpr size_type count(const Query& query) const noexcept(...);
template <class Query>
    requires safe_query<Key, Query, Hash, KeyEqual>
constexpr const Value& at(const Query& query) const;
```

`contains` 返回 `find(query) != end()`；`count` 返回 0 或 1；`find` 对不存在的查询返回 `end()`。查询不存在时 `at` 抛出 `tessera::out_of_range`（继承 `std::out_of_range`）。没有 `operator[]`：缺失 Key 不会默认插入，也没有不检查的访问路径。不存在单独的非模板 Key 重载；原因见[策略与查询安全](#策略与查询安全)。

### 相等

`operator==` 通过 map 的 `KeyEqual` 策略比较 Key/value 映射，不要求槽位布局相同。当 `Value` 支持 `==` 时可用。

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <iostream>
#include <string_view>

using namespace std::literals;

// 两份独立列出的方法表：顺序不同，映射相同。
constexpr auto a = tessera::make_map(std::array{
    std::pair{"GET"sv, 1}, std::pair{"POST"sv, 2}});
constexpr auto b = tessera::make_map(std::array{
    std::pair{"POST"sv, 2}, std::pair{"GET"sv, 1}});
static_assert(a == b);

int main() {
    std::cout << (a == b ? "same mapping\n" : "different mapping\n");
}
// 输出:
// same mapping
```

### 异常

| 类型 | 基类 | 抛出时机 |
|------|------|----------|
| `tessera::construction_error` | `std::logic_error` | `make_map` 失败：重复 Key、相同 64 位哈希或 seed 预算耗尽 |
| `tessera::out_of_range` | `std::out_of_range` | `at()` 查询不存在 |

在 C++26 中，两者都可以用于常量求值。下面的完整程序捕获两次缺失 Key：第一次在编译期由 `consteval` 辅助函数捕获，第二次在运行时捕获：

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace std::literals;

constexpr auto status_items = std::array{
    std::pair{"OK"sv, 200},
    std::pair{"NOT FOUND"sv, 404},
};
constexpr auto status_codes = tessera::make_map(status_items);

consteval bool missing_is_reported() {
    try {
        (void)status_codes.at("TEAPOT"sv);
    } catch (const std::out_of_range&) {
        return true;
    }
    return false;
}
static_assert(missing_is_reported());

int main() {
    try {
        std::cout << status_codes.at("TEAPOT"sv) << '\n';
    } catch (const std::out_of_range& e) {
        std::cout << "out_of_range: " << e.what() << '\n';
    }
}
// 输出:
// out_of_range: tessera::constexpr_map::at: key not found
```

若未捕获，失败的常量求值就是编译错误（诊断中带有异常消息）。运行时同样的异常会正常抛出。

## 常见陷阱

1. **必须支持 C++26。** 头文件不兼容 C++23，因为 `make_map` 是 `consteval`，构建器需要瞬态 constexpr 容器和 constexpr 异常。CMake 需要 3.30+ 才能使用 `cxx_std_26`。
2. **花括号列表不能直接作为 `make_map` 参数。** 把条目放进 `std::array`（或 C 数组）；`N` 来自数组。长列表或生成表可以用 `std::to_array`。
3. **`make_map` 没有运行时报。** 数组必须是常量表达式。其元素类型也必须适合常量表达式；长所有权 `std::string` 值和 `std::unique_ptr` 值无法持久放进 C++26 常量表达式。
4. **算术与枚举 Key 不接受其他数值查询类型。** `map<int, ...>.find(1LL)` 编译期被拒绝；请显式 cast。不要在库外再加便利的 `const Key&` 重载——那会重新引入隐式转换。
5. **用 `at` 做检查访问。** 没有 `operator[]`；缺失 Key 在 `at` 中抛 `out_of_range`，在 `find` 中返回 `end()`。
6. **`string_view` Key 不拥有字符。** `constexpr_map` 保存视图并在查找时比较，所以被引用的文本必须比每次使用都活得久。字符串字面量、静态存储和生命周期匹配的缓冲区是安全的；只有确实需要所有权且在常量表达式限制内时才用 `std::string` 键。
7. **不同 Key 不能共享同一个 64 位表哈希。** 构建器会报告 `construction_error`；重复 Key 会单独报告。使用默认哈希时，请提供分布良好的 constexpr `std::hash` 特化或自定义 `Hash`。
8. **`N` 是类型的一部分。** 没有增长或缩小操作。`constexpr_map<K, V, 3>` 和 `constexpr_map<K, V, 4>` 是无关类型。
9. **迭代顺序不属于 API。** 它只是内部槽位顺序，不是插入顺序；即使 `operator==` 认为两张 map 的映射相等，也不要依赖迭代顺序。
10. **大表需要常量求值预算。** 按需提高 `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps`，并把非常大的表拆到不同翻译单元。

## 构建与测试

需要 CMake >= 3.30 和支持上述特性的 C++26 编译器。测试依赖固定版本，并用 SHA256 拉取。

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

[CI](.github/workflows/ci.yml) 面向 Ubuntu 26.04 + GCC 16（`g++-16`）：测试、示例和 Google Benchmark 冒烟任务。在标准库支持 constexpr 异常和 constexpr 容器前，MSVC 和 Clang 不在矩阵内。测试覆盖 constexpr 与运行时查找、编译期捕获缺失的 `at()` 与构造错误、重复 Key 和哈希碰撞诊断、策略与透明查询、拒绝算术查询、小整数 Key 的 Bloom 过滤、`std::string_view`/`std::string` 键、只可移动的 mapped value、字符串逐字节哈希/相等，以及查找覆盖每个槽位。`xmake.lua` 可用于本地快速迭代；CMake 是标准入口。

基准记录见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)，研究笔记见 [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md)；两者是 C++23 时期 CHD / Fredman 对比的历史中文记录。

## 与其他静态 map 的比较

| | **Tessera** | [Frozen](https://github.com/serge-sans-paille/frozen) | [static_maps](https://arxiv.org/abs/2602.22506) |
|---|---|---|---|
| 哈希方案 | CHD 桶位移 | CHD 风格的并行完美哈希 | Fredman 主表 + 二级表 |
| 持久存储 | `std::array` 成员 | 固定数组 | `RaggedArray` |
| 构造 | `consteval make_map(std::array)`，C++26 | `constexpr` 构造函数 + `make_unordered_map`，C++14 | 工厂 + 构造函数，C++23 |
| 策略 | `Hash`、`KeyEqual` 模板 | hasher（`elsa`）+ 相等模板 | 可配置 size/space/salt；不支持 `std::unordered_map` 的全部可选参数 |
| 查找 Key | Key 或通过 `safe_query` 的透明 Query | 模板 key 类型 + 比较器 | 类似 `std::unordered_map` |
| `operator[]` | 有意不提供 | 不提供 | 提供（drop-in API） |
| mapped value | 不可变 | map 非 const 时可修改 | 可修改 |
| 异常 | 继承标准类型，可用于编译期 | 可配置 throw/abort | 论文未讨论 |

Tessera 保留这些库的工厂风格和编译期构造，但使用 CHD（一次种子乘法 + 每 N 一个 bucket word），坚持 `std::array` 存储，并选择更小的只读接口：没有 `operator[]`、没有分配器、没有运行时构造。`static_maps` 面向规模和 `std::unordered_map` 形状的 API；Frozen 面向更老的标准并提供可修改的 mapped value。本库有意依赖 C++26，以换取更简单的构建器和错误模型。

## 项目布局

```text
include/tessera/tessera.hpp   the single-header library
src/main.cpp                  std::print demo (direct factory + C++26 catch example)
tests/tessera_tests.cpp       GoogleTest suite and compile-time assertions
benchmarks/                   synthetic and workload-shaped benchmarks, RESULTS.md
docs/                         compile-time perfect-hash research note
CMakeLists.txt                CMake build, CTest, and benchmark targets
xmake.lua                     optional local iteration build
```

## 许可

MIT License，见 [LICENSE](LICENSE)。
