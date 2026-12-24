# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26、header-only（仅头文件）的**编译期最小完美哈希表**。给定固定 Key 集合，`tessera::make_map` 会在常量求值中完成整张表的构建——分桶、位移搜索、打包——最终只保存答案：每个桶一个位移对。运行时一次查找只做：哈希一次、乘以表的 seed、读取一个 bucket word、由位移对算出槽位，再校验完整 Key。

本文按上手与理解组织，签名按用途汇总在 [API 速查](#api-速查)。凡是标出“输出”的示例，都是可以直接编译运行的完整程序。

## 目录

- [为什么需要它](#为什么需要它)
- [快速开始](#快速开始)
- [典型场景](#典型场景)
- [设计要点](#设计要点)
- [API 速查](#api-速查)
- [常见坑](#常见坑)
- [构建与测试](#构建与测试)
- [项目结构](#项目结构)
- [许可证](#许可证)

## 为什么需要它

Key 集合固定时，常见选择仍是把 `std::unordered_map` 带到运行期：分配节点、计算哈希、处理冲突。即使整张表在 `constexpr` 中构造，运行时也可能带着桶数组、控制字节和空槽。固定的键集合并不需要这些。

Tessera 把“找槽位”整体挪到编译期。它用 CHD（displacement-based perfect hashing，基于位移的完美哈希）求解一种 minimal perfect hash（最小完美哈希）：N 个 Key 恰好占满 N 个槽，槽位下标就是条目下标。

- **查找是一次确定的计算。** 一次哈希、一次种子乘法、读一个 bucket word、做一次归约，再用完整 Key 比较收尾；没有探测循环，也没有回退。
- **表里只留答案。** 每个桶只有一个打包的位移对；求解过程用到的哈希数组、桶表和空槽位图，都留在编译器的常量求值里。
- **没有逐桶过滤器。** 不存在的 Key 也会算出槽位、读一个条目，再由完整 Key 比较拒绝。Tessera 不用 Bloom mask 或额外的 rank 数组换更短路径。
- **不可变，不分配。** 表由 `std::array` 组成，没有 `operator[]`、插入或删除；查找不分配内存，值也不能在表内修改。
- **策略可替换。** `Hash` 和 `KeyEqual` 是模板参数；字符串键支持透明查询，算术键只接受精确的 Key 类型。

代价是只适用于固定 Key 集合，N、桶数和策略都进入类型，并且需要 C++26。换来的是运行期没有探测、没有空槽，也没有内存分配。

## 快速开始

### 安装

header-only（仅头文件）：没有需要构建的库，也没有安装步骤。把 `include` 路径交给编译器即可。

#### 直接复制头文件

```cpp
// 把 path/to/Tessera/include 加入包含路径，然后：
#include <tessera/tessera.hpp>
```

#### xmake

```lua
set_languages("c++26")
add_includedirs("path/to/Tessera/include", { public = true })
```

#### CMake

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)  # 实际项目里请固定到某个 commit
FetchContent_MakeAvailable(tessera)

target_link_libraries(app PRIVATE tessera::tessera)
```

`add_subdirectory(path/to/Tessera)` 的用法相同。`tessera::tessera` 是带 `cxx_std_26` 使用要求的 `INTERFACE` target。上面的两个 `TESSERA_BUILD_*` 选项用于在把 Tessera 当作依赖时关闭测试与示例；直接构建 Tessera 本身时，它们默认为 `ON`。演示程序在 GCC 下为 `<print>` 链接了 `stdc++exp`；如果你的 target 也使用 `std::println`，需要自行给它链接 `stdc++exp`，见[环境要求](#环境要求)。

### 第一个例子

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

// 部分化学元素：符号 -> 标准原子量。
constexpr auto elements = std::to_array<std::pair<std::string_view, double>>({
    {"H", 1.008}, {"He", 4.0026}, {"C", 12.011}, {"N", 14.007}, {"O", 15.999},
    {"Na", 22.990}, {"Mg", 24.305}, {"Fe", 55.845}, {"Cu", 63.546}, {"Au", 196.97},
});
constexpr auto atomic_mass = tessera::make_map(elements);

int main() {
    for (std::string_view symbol : std::array{"Fe"sv, "Au"sv, "Xx"sv}) {
        if (const auto it = atomic_mass.find(symbol); it != atomic_mass.end())
            std::println("{} -> {} u", symbol, it->second);
        else
            std::println("{} -> unknown element", symbol);
    }
}
// 输出：
// Fe -> 55.845 u
// Au -> 196.97 u
// Xx -> unknown element
```

`make_map` 从 `std::array` 推导 `Key`、`Value` 和 `N`。花括号列表推不出 `N`，所以先用 `std::to_array` 或 `std::array` 建好数组。这个调用是 `consteval`：传入的数组及其元素必须是常量表达式。

### 环境要求

| 项目 | 要求 |
| ---- | ---- |
| 语言标准 | C++26；测试使用编译期异常处理 |
| 编译器 | GCC 16.2 已验证；CI 在 Ubuntu 26.04 上使用 GCC 16。Clang 与 MSVC 尚未验证：其标准库目前还不支持所需的编译期异常处理 |
| 构建本项目 | CMake 3.30+；xmake 是可选的本地构建路径 |
| 第三方依赖 | 没有运行期依赖；测试由 CMake 获取 GoogleTest 1.17.0 |

示例使用 `<print>` 中的 `std::println`。GCC 下需要链接 `stdc++exp`，例如 `g++ -std=c++26 -O2 example.cpp -lstdc++exp`。`tessera::tessera` target 会通过 `cxx_std_26` 传播语言标准。

## 典型场景

下面三个例子都是只依赖标准库的完整程序。前两个使用默认策略处理字符串键，第三个替换 `Hash` 与 `KeyEqual`。

### 翻译 RNA 密码子

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <print>
#include <string>
#include <string_view>

using namespace std::literals;

// 标准遗传密码：64 个密码子，其中 3 个是终止密码子。
constexpr auto codons = std::to_array<std::pair<std::string_view, char>>({
    {"UUU", 'F'}, {"UUC", 'F'}, {"UUA", 'L'}, {"UUG", 'L'},
    {"CUU", 'L'}, {"CUC", 'L'}, {"CUA", 'L'}, {"CUG", 'L'},
    {"AUU", 'I'}, {"AUC", 'I'}, {"AUA", 'I'}, {"AUG", 'M'},
    {"GUU", 'V'}, {"GUC", 'V'}, {"GUA", 'V'}, {"GUG", 'V'},
    {"UCU", 'S'}, {"UCC", 'S'}, {"UCA", 'S'}, {"UCG", 'S'},
    {"CCU", 'P'}, {"CCC", 'P'}, {"CCA", 'P'}, {"CCG", 'P'},
    {"ACU", 'T'}, {"ACC", 'T'}, {"ACA", 'T'}, {"ACG", 'T'},
    {"GCU", 'A'}, {"GCC", 'A'}, {"GCA", 'A'}, {"GCG", 'A'},
    {"UAU", 'Y'}, {"UAC", 'Y'}, {"UAA", '*'}, {"UAG", '*'},
    {"CAU", 'H'}, {"CAC", 'H'}, {"CAA", 'Q'}, {"CAG", 'Q'},
    {"AAU", 'N'}, {"AAC", 'N'}, {"AAA", 'K'}, {"AAG", 'K'},
    {"GAU", 'D'}, {"GAC", 'D'}, {"GAA", 'E'}, {"GAG", 'E'},
    {"UGU", 'C'}, {"UGC", 'C'}, {"UGA", '*'}, {"UGG", 'W'},
    {"CGU", 'R'}, {"CGC", 'R'}, {"CGA", 'R'}, {"CGG", 'R'},
    {"AGU", 'S'}, {"AGC", 'S'}, {"AGA", 'R'}, {"AGG", 'R'},
    {"GGU", 'G'}, {"GGC", 'G'}, {"GGA", 'G'}, {"GGG", 'G'},
});
constexpr auto codon_table = tessera::make_map(codons);

std::string translate(std::string_view mrna) {
    std::string protein;
    for (std::size_t at = 0; at + 3 <= mrna.size(); at += 3) {
        const auto it = codon_table.find(mrna.substr(at, 3));
        if (it == codon_table.end()) return protein + '?';
        if (it->second == '*') break;
        protein += it->second;
    }
    return protein;
}

int main() {
    std::println("{}", translate("AUGUUUUGGUAA"sv));  // Met-Phe-Trp，然后终止
}
// 输出：
// MFW
```

64 个密码子全部在编译期入表。`find` 接受 `std::string_view`，所以 `mrna.substr(at, 3)` 不需要分配或构造 `std::string`；遇到终止密码子就停止翻译。

### 查股票代码表

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string>
#include <string_view>

using namespace std::literals;

// 股票代码 -> 股价。价格是示意用的样本值。
constexpr auto tickers = std::to_array<std::pair<std::string_view, double>>({
    {"AAPL", 228.35}, {"MSFT", 442.10}, {"NVDA", 141.90}, {"BRK.B", 462.80},
    {"COST", 942.70}, {"GOOGL", 191.45},
});
constexpr auto ticker_price = tessera::make_map(tickers);

int main() {
    // 拥有所有权的查询类型也能用，查找过程不分配内存。
    const std::string symbol = "NVDA";
    for (std::string_view query : {std::string_view{symbol}, "MSFT"sv, "NOPE"sv}) {
        if (const auto it = ticker_price.find(query); it != ticker_price.end())
            std::println("{:<6} -> {:.2f}", query, it->second);
        else
            std::println("{:<6} -> not listed", query);
    }
}
// 输出：
// NVDA   -> 141.90
// MSFT   -> 442.10
// NOPE   -> not listed
```

查找不要求查询拥有 Key 的所有权：`std::string`、`std::string_view`、字符串字面量和 `const char*` 都能作为查询。默认策略把它们统一视为 `std::string_view`，整个过程不分配内存。

### 大小写不敏感的 HTTP 头字段

`Hash` 和 `KeyEqual` 是 `N` 之后的模板参数，两者都默认构造。下面这张表把 HTTP 字段名映射到规范拼写；RFC 9110 里字段名不区分大小写。

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <print>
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

constexpr auto header_items = std::array{
    std::pair{"content-type"sv, "Content-Type"sv},
    std::pair{"content-length"sv, "Content-Length"sv},
    std::pair{"user-agent"sv, "User-Agent"sv},
};
constexpr auto canonical_headers =
    tessera::make_map<std::string_view, std::string_view, 3, ci_hash, ci_equal>(header_items);

int main() {
    std::println("{}", canonical_headers.at("CONTENT-TYPE"sv));
    if (canonical_headers.find("x-missing"sv) == canonical_headers.end())
        std::println("x-missing -> not found");
    else
        std::println("x-missing -> found");
}
// 输出：
// Content-Type
// x-missing -> not found
```

`ci_hash` 与 `ci_equal` 都只读 `std::string_view`；查询 `"CONTENT-TYPE"sv` 不需要先构造 `std::string`。自定义策略的完整契约见[策略与查询安全](#策略与查询安全)。

## 设计要点

这一节解释表里存了什么、查找为什么这么短，以及哪些限制来自“在编译期求解”本身。

### 类型与约束

`constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets>` 把条目和求解出的布局一起按值保存在对象里：

| 性质 | 约束 |
| ---- | ---- |
| 条目 | 恰好 `N` 个互不相同的 Key；重复 Key 以及共享同一个 64 位哈希的不同 Key 都会被拒绝 |
| Key 类型 | 整数、枚举、`std::string`、`std::string_view`，或能被所选 `Hash`/`KeyEqual` 处理的类型。默认回退到 `std::hash<T>`，可用 `tessera::default_hash<T>` 特化定制 |
| 存储 | `N` 个条目、`Buckets` 个 bucket word 和一个 seed，都是对象内的值成员；`string_view` Key 不拥有它指向的字符 |
| 可变性 | 只读：没有 `operator[]`、插入、删除或原地修改；`iterator` 与 `const_iterator` 相同 |
| 创建 | 只能用 `make_map`（`consteval`）；没有公开的转换构造函数，拷贝/移动构造和赋值是隐式的 |
| 迭代 | 按内部槽位顺序；具体顺序未指定，不保证与输入顺序相同 |
| 比较 | `operator==` 比较 Key/Value 映射，不要求槽位顺序相同；`Buckets` 不同的表是不同类型 |
| 分配 | 查找与运行期使用不分配；表本身就是一个值对象 |

### 策略与查询安全

`Hash` 和 `KeyEqual` 是 `N` 之后的模板参数，两者只需默认构造。对象不保存策略实例；每次调用使用 `Hash{}` 与 `KeyEqual{}`。

- `Hash{}` 必须能以 `const Query&` 调用，返回值能转换成 `std::uint64_t`。如果结果本身已经充分混合，定义 `static constexpr bool is_avalanching = true;` 即可跳过额外的 MUM 归一化；否则会先做一次归一化。内置的整数、枚举和字符串哈希器已标记该标志。
- `KeyEqual{}` 必须能以 `(const Key&, const Query&)` 调用，返回值能转换成 `bool`。
- `safe_query<Key, Query, Hash, KeyEqual>` 是公开的 concept。对于算术与枚举 Key，`Query` 必须是精确的 Key 类型：`safe_query<int, long long>` 与 `safe_query<int, double>` 都为 `false`。需要转换时请显式 cast。
- 对于非算术、非枚举 Key，`Query` 可以是另一个类型，只要 `Hash` 和 `KeyEqual` 都接受它。`std::string` / `std::string_view` Key 因此接受任何可转成 `std::string_view` 的查询：字符串字面量、`const char*`、`std::string` 与 `std::string_view` 可以互通。
- 不要求策略调用是 `noexcept`；它只决定 `find`、`contains`、`count` 的条件 `noexcept(...)`。普通 `std::equal_to<>` 的比较并不全是 `noexcept`，拿它作前提会拒绝正常查询。
- `find` 没有非模板的 `find(const Key&)` 重载。那会让 `int` Key 上的 `find(1LL)` 通过隐式转换悄悄编过，正是算术键规则要关掉的口子。
- 想用默认 `Hash` 却定制某个类型的哈希，可以特化 `tessera::default_hash<T>`，也可以提供 constexpr 的 `std::hash<T>` 特化。

### 查找路径

1. **计算 Key 的哈希。** `Hash` 产生 64 位。默认的整数、枚举和字符串哈希器标记为 `is_avalanching`，因此表会跳过额外的 MUM 归一化。
2. **一次种子乘法。** `mixed = hash * seed`，其中 `seed` 是编译期选出的奇数 64 位乘数。高 32 位用于选桶，并作为加法分量 `f2`；低 32 位作为乘法分量 `f1`。
3. **一个 bucket word。** 它保存该桶的位移对：一个偏移量和一个乘数。
4. **一个槽位。** `slot = reduce(f1 * multiplier + f2 + (offset << shift))`，`reduce` 把 32 位值映射到 `[0, N)`。偏移量被放进归约内部是刻意的：32 位回绕会自动完成取模，不需要条件减法。
5. **校验。** 读取 `entries_[slot]`，比较完整 Key。

没有逐桶过滤器：缺失 Key 仍会计算槽位、读取一个条目，再由完整 Key 比较拒绝。

### 编译期构造

`make_map` 在常量求值中运行 CHD 求解器，只把结果写进表里。哈希数组、桶表和空槽位图等临时状态都使用固定大小的 `std::array`：求解器自身不分配堆内存。

- **哈希。** 每个 Key 只通过 `Hash` 哈希一次；所有 seed 尝试复用这份结果。seed（奇数 64 位乘数）把每个 Key 拆成桶选择和两个槽位分量。
- **分桶。** 高 32 位决定桶；桶按大小降序放置，同大小按桶下标。求解器会丢弃任何迫使同桶两个 Key 共用同一槽位分量的 seed。
- **位移放置。** 单键桶无需搜索：乘数取 0 消去 `f1` 项，一个偏移量即可放置。多键桶最多尝试 16 个乘数；对每个乘数，偏移量由“让第一个成员落到下一个空槽”求出，再检查桶内其余 Key。桶内每个 Key 都必须落到互不相同的空槽。
- **压缩。** 位移对按两个字段所需的最窄宽度打包进一个 bucket word；word 的元素类型取能容纳它的最小无符号整数类型。条目按槽位排名重排，使槽位下标就是条目下标。
- **重试与诊断。** 一个 seed 放置失败就换下一个确定性 seed，最多 256 个。若某个 seed 因两个 Key 的 split 相同而失败，求解器会检查它们是相等的 Key，还是仅共享同一个 64 位哈希，并抛出对应的 `construction_error`。放置搜索另有 `256 * N` 次候选检查的工作预算；耗尽时错误信息会提示提高 `Buckets` 或编译器常量求值上限。

### 桶数与元数据

`Buckets` 是表中保存的位移对数量，因此 `N / Buckets` 是平均每桶的 Key 数。默认取最接近 `N / 3` 的 2 的幂。桶数为 2 的幂时，选桶只需移位；其他数量需要一次 fast-range 乘法。桶更少意味着元数据更小、编译期搜索更难；桶更多意味着元数据更大、搜索更容易。`Buckets` 可以大于 `N`；非空表至少需要一个桶。搜索耗尽工作预算时，`make_map` 会抛出 `construction_error`，并提示提高 `Buckets` 或编译器上限。

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto a = tessera::make_map(std::array{
    std::pair{"GET"sv, 1}, std::pair{"POST"sv, 2}});
constexpr auto b = tessera::make_map(std::array{
    std::pair{"POST"sv, 2}, std::pair{"GET"sv, 1}});
static_assert(a == b);

int main() {
    std::println("{}", a == b ? "same mapping" : "different mapping");
}
// 输出：
// same mapping
```

bucket word 取能容纳该桶偏移量（`bit_width(N - 1)` 位）和 8 位乘数的最小类型（`uint8_t`、`uint16_t`、`uint32_t`、`uint64_t` 之一）。`metadata_bytes = Buckets * sizeof(bucket word) + 8`，其中多出的 8 字节是 seed；`metadata_bits_per_key()` 返回元数据每 Key 的位数，空表为 0。

### 自检与布局指纹

`verify()` 是 `consteval`，只能在编译期调用：它把每个存储的 Key 再查一遍，要求每个都恰好落在自己的槽位。可以用 `static_assert(table.verify())` 作为求解结果的额外检查。

`digest()` 是 64 位布局指纹，混合 seed、bucket word 以及按槽位顺序排列的每个 Key 的表哈希。它可在 `static_assert` 中固定由当前实现产生的布局；不覆盖映射值，也不应当作跨编译器、跨版本稳定的序列化格式。

### 与其他静态 map 的差异

Tessera 属于静态完美哈希家族，和 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[PtrHash](https://arxiv.org/abs/2502.15539)、[static_maps](https://arxiv.org/abs/2602.22506) 处在同一类问题里。下面的表比较 API 取舍；更长的设计调研见 [`docs/compile-time-perfect-hash-research.md`](docs/compile-time-perfect-hash-research.md)。

| | **Tessera** | [Frozen](https://github.com/serge-sans-paille/frozen) | [static_maps](https://arxiv.org/abs/2602.22506) |
|---|---|---|---|
| 哈希方案 | CHD 桶位移对 | CHD 风格的并行完美哈希 | Fredman 主表 + 次表 |
| 持久状态 | `std::array` 条目、bucket word 与一个 seed | 固定数组 | `RaggedArray` |
| 构造 | `consteval make_map(std::array)`，C++26 | `constexpr` 构造函数与 `make_unordered_map`，C++14 | 工厂与构造函数，C++23 |
| 策略 | `Hash`、`KeyEqual` 模板参数 | hasher（`elsa`）与相等比较模板 | 可配置 size/space/salt；只覆盖部分 `std::unordered_map` 参数 |
| 查询 Key | Key，或通过 `safe_query` 的透明 Query | 模板化 Key 类型 + 比较器 | 类似 `std::unordered_map` |
| `operator[]` | 故意不提供 | 不提供 | 提供（drop-in API） |
| 映射值 | 不可变 | 非 const 表上可变 | 可变 |
| 异常 | 派生自标准类型，可用于常量求值 | 可配置 throw/abort | 未讨论 |

与 Frozen 相比，Tessera 不提供可变的映射值；与 `static_maps` 相比，它不试图保留 `std::unordered_map` 的插入和修改接口。它的目标是“固定 Key 集合 + 编译期构造 + 极简只读查找”这一种用法，而不是完整替代 `std::unordered_map`。

## API 速查

按用途分组，只列关键签名。模板参数按 `Key, Value, N, Hash, KeyEqual, Buckets` 的顺序；`Buckets` 的默认值由 `N` 推导。

### 类型与工厂

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
class tessera::constexpr_map;

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
consteval auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets>;

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
consteval auto make_map(const std::pair<Key, Value> (&items)[N])
    -> constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets>;

template <class Key, class Value,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = 0>
consteval auto make_map() -> constexpr_map<Key, Value, 0, Hash, KeyEqual, Buckets>;
```

没有公开的转换构造函数，一律用 `make_map` 创建（拷贝/移动构造和赋值是隐式的）。空 map 用 `make_map<Key, Value>()`。

| 调用 | 说明 |
| ---- | ---- |
| `tessera::make_map(items)` | `items` 是 `std::array<std::pair<Key, Value>, N>`，全部模板参数自动推导 |
| `tessera::make_map<Key, Value>(items)` | `N` 自动推导，`Hash`/`KeyEqual`/`Buckets` 用默认值 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | 策略全部显式指定，桶数用默认 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual, Buckets>(items)` | 显式指定桶数 |
| `tessera::make_map(c_array)` | `std::pair<Key, Value>` 的 C 数组，`N` 自动推导 |
| `tessera::make_map<Key, Value>()` | 空 map，`N == 0` |

数组按值传入，左值被拷贝，右值被移动。`make_map` 是 `consteval`：运行时创建的数组传不进去。若显式指定 `Buckets`，也必须一并写出前面的 `Hash` 与 `KeyEqual`。

### 成员类型

| 成员 | 定义 |
| ---- | ---- |
| `key_type` | `Key` |
| `mapped_type` | `Value` |
| `value_type` | `std::pair<Key, Value>` |
| `size_type` | `std::size_t` |
| `difference_type` | `std::ptrdiff_t` |
| `hasher` / `key_equal` | `Hash` / `KeyEqual` |
| `iterator` | 与 `const_iterator` 相同 |
| `const_iterator` | 底层 `std::array<value_type, N>` 的 const 迭代器 |
| `const_reference` | `const value_type&` |
| `bucket_count` | `static constexpr` 成员，值等于 `Buckets` |

### 容量与迭代

```cpp
constexpr size_type size() const noexcept;      // == N
constexpr bool empty() const noexcept;          // N == 0
constexpr const_iterator begin() const noexcept;
constexpr const_iterator end() const noexcept;
constexpr const_iterator cbegin() const noexcept;
constexpr const_iterator cend() const noexcept;
```

迭代顺序是未指定的内部槽位顺序，不是插入顺序。

### 编译期自省

```cpp
static constexpr size_type bucket_count;                 // == Buckets
static constexpr size_type metadata_bytes;               // bucket word + seed
static constexpr double metadata_bits_per_key() noexcept;
constexpr std::uint64_t digest() const noexcept;         // 已解布局的指纹
consteval bool verify() const;                           // 每个 Key 都找得到，且各占一个槽
```

`verify()` 是 `consteval`，只能在编译期运行：`static_assert(table.verify())` 可以复查求解出的布局。`digest()` 混合 seed、bucket word 以及按槽位顺序排列的每个 Key 的表哈希，可用 `static_assert` 固定布局；它是指纹布局，不覆盖映射值。

### 默认哈希与查询约束

```cpp
template <class T>
struct default_hash;

template <class Key, class Query,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
concept safe_query = /* ... */;
```

`default_hash<T>` 对整数和枚举给出恒等哈希，对 `std::string` / `std::string_view` 使用自己的 64 位字符串哈希，其余类型回退到 `std::hash<T>`。它可以被特化；自定义 `Hash` 返回已经充分混合的值时，声明 `static constexpr bool is_avalanching = true;` 可跳过额外的 MUM 归一化。

`safe_query` 接受精确的 `Key`；对非算术、非枚举 Key，还接受 `Hash` 和 `KeyEqual` 都能处理的任意 `Query`。`std::string` 与 `std::string_view` Key 因此可以接受任何可转成 `std::string_view` 的查询类型。算术与枚举 Key 只接受精确类型，例如 `int` Key 上的 `find(1LL)` 不能编译。约束细节见[策略与查询安全](#策略与查询安全)。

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

`contains` 等价于 `find(query) != end()`；`count` 返回 0 或 1；不存在时 `find` 返回 `end()`，`at` 抛出 `tessera::out_of_range`。没有 `operator[]`。所有查询都经过同一个受 `safe_query` 约束的函数模板；没有非模板的 `find(const Key&)` 重载，因此不会发生隐式转换后查找的意外。

### 相等

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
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
        std::println("{}", status_codes.at("TEAPOT"sv));
    } catch (const std::out_of_range& e) {
        std::println("out_of_range: {}", e.what());
    }
}
// 输出：
// out_of_range: tessera::constexpr_map::at: key not found
```

`operator==` 通过 `KeyEqual` 比较映射，不要求槽位顺序相同，`Value` 必须支持 `==`。只有模板参数完全相同的两张表才能比较，所以 `Buckets` 不同的表是不同类型。

### 异常

| 类型 | 基类 | 抛出时机 |
| ---- | ---- | ---- |
| `tessera::construction_error` | `std::logic_error` | `make_map` 失败：重复 Key、相同的 64 位 hash，或搜索预算耗尽 |
| `tessera::out_of_range` | `std::out_of_range` | `at()` 查询不存在 |

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404}});

// 三个 Key 配两个桶（为了传入 Buckets，需要显式写出 Hash 和 KeyEqual）。
constexpr auto compact = tessera::make_map<std::string_view, int, 3,
    tessera::default_hash<std::string_view>, std::equal_to<>, 2>(items);
static_assert(decltype(compact)::bucket_count == 2);
static_assert(compact.verify());

int main() {
    std::println("{} buckets, {} metadata bytes, {:.2f} bits/key",
                 decltype(compact)::bucket_count,
                 decltype(compact)::metadata_bytes,
                 decltype(compact)::metadata_bits_per_key());
}
// 输出：
// 2 buckets, 12 metadata bytes, 32.00 bits/key
```

C++26 里这两种异常都能在常量求值中抛出和捕获；未捕获的 throw 会让编译失败。

## 常见坑

1. **需要 C++26。** 测试依赖编译期异常处理；目前验证的是 GCC 16.2，CI 使用 Ubuntu 26.04 上的 GCC 16。Clang 和 MSVC 尚未验证。使用 `std::println` 的示例在 GCC 下还要链接 `stdc++exp`。
2. **`make_map` 只能用于常量表达式。** 运行时创建的数组传不进去；花括号列表推不出 `N`，先建 `std::array`（例如 `std::to_array`）。需要堆分配的长 `std::string` 和 `std::unique_ptr` 值无法持久地留在 C++26 常量表达式里；`std::string_view` Key 只引用外部字符，那些字符必须比表活得久。
3. **表是不可变的，也没有 `operator[]`。** 不能插入、删除或修改值；`iterator` 与 `const_iterator` 相同，解引用得到 const 引用。查找未命中时 `find` 返回 `end()`，需要异常语义时用 `at()`。
4. **算术和枚举 Key 不接受隐式转换后的查询。** `int` Key 上的 `find(1LL)` 或 `find(1.0)` 会编译失败，请先 `static_cast<Key>(...)`。字符串 Key 则接受可转成 `std::string_view` 的查询类型。
5. **重复 Key 和 64 位哈希碰撞会让构表失败。** `make_map` 抛出 `tessera::construction_error`，并在可能时区分重复 Key 与“不同 Key、相同 64 位哈希”。自定义 `Hash` 质量差时，表现可能是搜索预算耗尽，而不是悄悄丢键。
6. **`Buckets` 太小会让编译期搜索失败。** 错误信息会提示提高 `Buckets` 或常量求值上限；也可以给编译器更大的预算（GCC `-fconstexpr-ops-limit`、Clang `-fconstexpr-steps`、MSVC `/constexpr:steps`）。`Buckets` 是类型的一部分，不同桶数的表不能互相赋值或比较。
7. **缺失的 Key 也要做完整比较。** 没有 Bloom mask 或额外过滤器：不存在的查询仍会算出槽位、读一个条目，再比较完整 Key，不要把它当成“不比较就能拒绝”的结构。
8. **迭代顺序不是插入顺序。** 需要排序时请自行收集并排序；`digest()` 是布局指纹，不能代替 `operator==` 判断映射相等。
9. **没有安装包配置。** 按[安装](#安装)一节直接复制头文件、用 `add_subdirectory` / `FetchContent` 或 xmake。

## 构建与测试

仓库同时提供 CMake 和 xmake 构建：CMake 是跨平台的主要路径，xmake 适合本地快速迭代。测试使用 GoogleTest 1.17.0，由构建系统获取。

xmake：

```bash
xmake f -y
xmake build tessera_demo tessera_tests
xmake run tessera_demo
xmake run tessera_tests
```

CMake：

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

`TESSERA_BUILD_TESTS` 与 `TESSERA_BUILD_DEMO` 默认开启；`TESSERA_BUILD_BENCHMARKS` 默认关闭，打开后才会构建 `benchmarks/` 里的可选对照套件。CMake 为测试目标打开 `-fconstexpr-ops-limit=1000000000`（GCC；其他编译器使用各自的选项）。

`tests/tessera_tests.cpp` 用 `static_assert` 固定编译期契约，并用 GoogleTest 覆盖运行期查找与异常、未命中时的完整 Key 比较、随机输入下的布局与查找、长字符串与 move-only 值、字符串哈希和相等比较的逐字节覆盖，以及不同桶数下每个 Key 都恰好被找到一次。

## 项目结构

```text
include/tessera/tessera.hpp    公共入口：constexpr_map、make_map 与默认哈希
include/tessera/exceptions.hpp  construction_error 与 out_of_range
include/tessera/detail/        构表求解、布局、哈希、策略与配置
src/main.cpp                   std::print 演示：元素表、密码子表、股票表
src/datasets.hpp               演示使用的数据集
tests/tessera_tests.cpp        GoogleTest 套件与编译期断言
benchmarks/                    可选的 Google Benchmark 对照与场景套件
docs/                          编译期完美哈希设计调研
CMakeLists.txt                 CMake 构建、测试与可选基准
xmake.lua                      可选的本地 xmake 构建
```

## 许可证

[MITNC-1.0](LICENSE)（MIT + NO CLAUDE）：除 Anthropic, PBC 及其关联方以外的任何人和实体，都享有 MIT 风格的宽松许可；Anthropic, PBC 及其关联方被排除在许可范围之外，第 2 节（NO CLAUDE EXCLUSION）明确保留了对它们的全部权利。MITNC-1.0 是从 MIT 派生的 source-available 许可证，不是 OSI 认可的开源许可证。完整条款（含声明保留与向下传递要求）见 [LICENSE](LICENSE)。
