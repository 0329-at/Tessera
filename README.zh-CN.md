# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26、header-only（仅头文件）的**编译期最小完美哈希表**。给定固定 Key 集合，`tessera::make_map` 会在常量求值中完成整张表的构建——PHastR 的旋转 layout 分桶、位并行放置、bump 重映射——最终只保存答案：每桶一个 8-bit seed 与少量跨层元数据。运行时一次查找只做：哈希一次、读一个 seed、算一个槽位，再校验完整 Key。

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

Tessera 把“找槽位”整体挪到编译期。它用 PHastR（rotated-layout perfect hashing）求解一种 minimal perfect hash（最小完美哈希）：N 个 Key 恰好占满 N 个槽，槽位下标就是条目下标。

- **查找是一次确定的计算。** 一次哈希、读一个 8-bit seed、按 layout 与 rotation 算一个槽位，再用完整 Key 比较收尾；少数被 bump 的 Key 会多走一层 remap。没有探测循环。
- **表里只留答案。** 每个桶只有一个 8-bit seed；后续层参数与 remap 数组也很小；求解过程用到的哈希数组、桶表和位图，都留在编译器的常量求值里。
- **没有逐桶过滤器。** 不存在的 Key 也会算出槽位、读一个条目，再由完整 Key 比较拒绝。Tessera 不用 Bloom mask 换更短路径。
- **不可变，不分配。** 表由 `std::array` 组成，没有 `operator[]`、插入或删除；查找不分配内存，值也不能在表内修改。
- **策略可替换。** `Hash` 和 `KeyEqual` 是模板参数；字符串键支持透明查询，算术键只接受精确的 Key 类型。

代价是只适用于固定 Key 集合，N 和策略进入类型，并且需要 C++26。换来的是运行期没有探测、没有空槽，也没有内存分配。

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
| 编译器 | GCC 16.2 已验证；CI 在 Ubuntu 26.04 上使用 GCC 16。目前仅支持 GCC，Clang 与 MSVC 尚未跟进 |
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

`constexpr_map<Key, Value, N, Hash, KeyEqual>` 把条目和求解出的 PHastR 布局一起按值保存在对象里：

| 性质 | 约束 |
| ---- | ---- |
| 条目 | 恰好 `N` 个互不相同的 Key；重复 Key 以及共享同一个 64 位哈希的不同 Key 都会被拒绝 |
| Key 类型 | 整数、枚举、`std::string`、`std::string_view`，或能被所选 `Hash`/`KeyEqual` 处理的类型。默认回退到 `std::hash<T>`，可用 `tessera::default_hash<T>` 特化定制 |
| 存储 | `N` 个条目，外加第一层 seed、后续层 seed、层参数和 remap 数组，都是对象内的值成员；`string_view` Key 不拥有它指向的字符 |
| 可变性 | 只读：没有 `operator[]`、插入、删除或原地修改；`iterator` 与 `const_iterator` 相同 |
| 创建 | 只能用 `make_map`（`consteval`）；没有公开的转换构造函数，拷贝/移动构造和赋值是隐式的 |
| 迭代 | 按内部槽位顺序；具体顺序未指定，不保证与输入顺序相同 |
| 比较 | `operator==` 比较 Key/Value 映射，不要求槽位顺序相同 |
| 分配 | 查找与运行期使用不分配；表本身就是一个值对象 |

### 策略与查询安全

`Hash` 和 `KeyEqual` 是 `N` 之后的模板参数，两者只需默认构造。对象不保存策略实例；每次调用使用 `Hash{}` 与 `KeyEqual{}`。

- `Hash{}` 必须能以 `const Query&` 调用，返回值能转换成 `std::uint64_t`。如果结果本身已经充分混合（至少 64 位），定义 `static constexpr bool is_avalanching = true;`，表会直接把它当作签名；否则会经过一次 SplitMix64 最终混合。内置的字符串哈希器已标记该标志；整数与枚举哈希器返回恒等值，由表负责最终混合。
- `KeyEqual{}` 必须能以 `(const Key&, const Query&)` 调用，返回值能转换成 `bool`。
- `safe_query<Key, Query, Hash, KeyEqual>` 是公开的 concept。对于算术与枚举 Key，`Query` 必须是精确的 Key 类型：`safe_query<int, long long>` 与 `safe_query<int, double>` 都为 `false`。需要转换时请显式 cast。
- 对于非算术、非枚举 Key，`Query` 可以是另一个类型，只要 `Hash` 和 `KeyEqual` 都接受它。`std::string` / `std::string_view` Key 因此接受任何可转成 `std::string_view` 的查询：字符串字面量、`const char*`、`std::string` 与 `std::string_view` 可以互通。
- 不要求策略调用是 `noexcept`；它只决定 `find`、`contains`、`count` 的条件 `noexcept(...)`。普通 `std::equal_to<>` 的比较并不全是 `noexcept`，拿它作前提会拒绝正常查询。
- `find` 没有非模板的 `find(const Key&)` 重载。那会让 `int` Key 上的 `find(1LL)` 通过隐式转换悄悄编过，正是算术键规则要关掉的口子。
- 想用默认 `Hash` 却定制某个类型的哈希，可以特化 `tessera::default_hash<T>`，也可以提供 constexpr 的 `std::hash<T>` 特化。

### 查找路径

本实现使用 [PHastR](https://arxiv.org/abs/2610.17833)（Vigna，2026）的桶布局：8-bit seed、四个 layout、slice 最长 1024 个槽、期望桶大小 4.25。少于 512 个 Key 的小表使用略密的桶因子（平均约 3.2 个 Key 一桶），以降低 seed 为零的 bump 比例。

1. **签名。** `Hash` 给出 64 位值：标记 `is_avalanching` 的哈希直接使用，其余结果经过一次 SplitMix64 最终混合；结果就是 PHastR 的 64 位签名 `h`。
2. **第一层。** 计算 128 位乘积 `h * B`：高 64 位是 bucket，低 64 位是 `lo`。读取 `first_seeds[bucket]`。
3. **seed 非零。** seed 的低 2 位在四个 layout 中选一个（取 `lo` 的对应 16 位字段），其余位是 rotation；`slice = hi(h * num_slices)`，`slot = slice + ((lo >> (16 * (seed & 3))) + (seed << scale)) & (L - 1)`。所有量在编译期已固定。
4. **seed 为零。** 这个桶被 bump。用由 `h` 派生的第二个哈希和每层不同的 salt 得到该层签名，逐层重复同样查找；找到非零 seed 后算出该层位置 `pos`，`slot = remap[offset + pos]`，映射回第一层留下的空槽。
5. **校验。** 读取 `entries_[slot]`，比较完整 Key。

没有逐桶过滤器：缺失 Key 仍会算出槽位、读一个条目，再由完整 Key 比较拒绝。

### 编译期构造

`make_map` 在常量求值中运行 PHastR 求解器；哈希数组、桶表、已用槽位位图和 remap 都是固定大小的 `std::array`，不使用堆。

- **分桶。** 第一层在 `N >= 512` 时 `B = round(N / 4.25) | 1`，更小的表用 `B = round(N / 3.2) | 1`（桶数必须为奇数，否则取 `lo` 的位不够均匀），`bucket = hi(h * B)`；`slice = hi(h * num_slices)`，其中 `num_slices = m + 1 - L`，`L = min(next_pow2(floor(m / 2) + 1), 1024)`。一个 Key 的槽位只能落在长度为 `L` 的 slice 中。
- **位并行放置。** 已用槽位按 stride 分行保存。对一个 layout，所有 Key 的 64 个 rotation 的占用位经过循环移位后 OR，取反就得到所有可行 seed；再按“槽位到桶原点的距离对数之和”选择最优者。两个 Key 在同一 layout 下固定相撞（self-collision）时尝试下一个候选。一个 layout 的全部 rotation 一次位运算判完，而不是逐个 seed 试。
- **bump 与 remap。** 放不下的桶 seed 记为 0，它的 Key 进入下一层；下一层用更少的 Key 重新分桶。第一层空出的槽（hole）按顺序写入 remap；后续层的每个槽通过 `remap[offset + pos]` 映射回这些洞。
- **最后一级。** 剩余 Key 不超过 4096 时进入最后一级：期望桶大小降到 3，输出范围略大于 Key 数，salt 每次重试改变，不再 bump，确保所有 Key 都落位。
- **排序与重排。** 桶按“桶大小权重 − 1024 × 桶下标”的优先级顺序放置。本实现用一次全局排序代替参考实现的 256 桶窗口（实测 bump 率基本相同）；条目最后按槽位重排，使槽位下标就是条目下标。
- **诊断。** 构造开始时用开放寻址表检查 64 位签名是否重复：相等 Key 抛 `keys must be unique`，不同 Key 共享同一个哈希抛 `same 64-bit hash`。

### 元数据

`metadata_bytes` 是 `sizeof(detail::phastr_layout_state<N>)`，包含第一层 `B` 个 8-bit seed、后续层 seed 的定长容量、层参数槽位和 remap 的定长容量。容量按 N 预留了固定余量，所以统计的是对象实际保存的量，比“刚好用掉”的略大。`metadata_bits_per_key()` 返回 `metadata_bytes * 8 / N`，空表为 0。

实测：N=100,000 时 `metadata_bytes = 31,696`，即 **2.54 bits/key**。构造需要把 `-fconstexpr-ops-limit` 提到 1e9（500M 不够）；`100k` 约 108 s，`150k` 在 1e9 下仍超限。

### 自检与布局指纹

`verify()` 是 `consteval`，只能在编译期调用：它把每个存储的 Key 再查一遍，要求每个都恰好落在自己的槽位。可以用 `static_assert(table.verify())` 作为求解结果的额外检查。

`digest()` 是 64 位布局指纹，混合第一层 seed、后续层参数、remap 以及按槽位顺序排列的每个 Key 的表哈希。它可在 `static_assert` 中固定由当前实现产生的布局；不覆盖映射值，也不应当作跨编译器、跨版本稳定的序列化格式。

### 与其他静态 map 的差异

Tessera 属于静态完美哈希家族，和 [PTHash](https://arxiv.org/abs/2102.11686)、[Frozen](https://github.com/serge-sans-paille/frozen)、[PtrHash](https://arxiv.org/abs/2502.15539)、[static_maps](https://arxiv.org/abs/2602.22506) 处在同一类问题里。下面的表比较 API 取舍。

| | **Tessera** | [Frozen](https://github.com/serge-sans-paille/frozen) | [static_maps](https://arxiv.org/abs/2602.22506) |
|---|---|---|---|
| 哈希方案 | PHastR：每桶 8-bit seed，四种 layout × rotation，bump 到后续层 | CHD 风格的并行完美哈希 | Fredman 主表 + 次表 |
| 持久状态 | `std::array` 条目、第一层 seed、层参数与 remap 数组 | 固定数组 | `RaggedArray` |
| 构造 | `consteval make_map(std::array)`，C++26 | `constexpr` 构造函数与 `make_unordered_map`，C++14 | 工厂与构造函数，C++23 |
| 策略 | `Hash`、`KeyEqual` 模板参数 | hasher（`elsa`）与相等比较模板 | 可配置 size/space/salt；只覆盖部分 `std::unordered_map` 参数 |
| 查询 Key | Key，或通过 `safe_query` 的透明 Query | 模板化 Key 类型 + 比较器 | 类似 `std::unordered_map` |
| `operator[]` | 故意不提供 | 不提供 | 提供（drop-in API） |
| 映射值 | 不可变 | 非 const 表上可变 | 可变 |
| 异常 | 派生自标准类型，可用于常量求值 | 可配置 throw/abort | 未讨论 |

与 Frozen 相比，Tessera 不提供可变的映射值；与 `static_maps` 相比，它不试图保留 `std::unordered_map` 的插入和修改接口。它的目标是“固定 Key 集合 + 编译期构造 + 极简只读查找”这一种用法，而不是完整替代 `std::unordered_map`。

## API 速查

按用途分组，只列关键签名。模板参数按 `Key, Value, N, Hash, KeyEqual` 的顺序；后两个有默认值。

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

没有公开的转换构造函数，一律用 `make_map` 创建（拷贝/移动构造和赋值是隐式的）。空 map 用 `make_map<Key, Value>()`。

| 调用 | 说明 |
| ---- | ---- |
| `tessera::make_map(items)` | `items` 是 `std::array<std::pair<Key, Value>, N>`，全部模板参数自动推导 |
| `tessera::make_map<Key, Value>(items)` | `N` 自动推导，`Hash`/`KeyEqual` 用默认值 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | 策略全部显式指定 |
| `tessera::make_map(c_array)` | `std::pair<Key, Value>` 的 C 数组，`N` 自动推导 |
| `tessera::make_map<Key, Value>()` | 空 map，`N == 0` |

数组按值传入，左值被拷贝，右值被移动。`make_map` 是 `consteval`：运行时创建的数组传不进去。若显式指定策略，需要把前面的模板参数一并写出。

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
static constexpr size_type metadata_bytes;               // 对象内的元数据字节数
static constexpr double metadata_bits_per_key() noexcept;
constexpr std::uint64_t digest() const noexcept;         // 已解布局的指纹
consteval bool verify() const;                           // 每个 Key 都找得到，且各占一个槽
```

`verify()` 是 `consteval`，只能在编译期运行：`static_assert(table.verify())` 可以复查求解出的布局。`digest()` 混合第一层 seed、后续层参数、remap 以及按槽位顺序排列的每个 Key 的表哈希，可用 `static_assert` 固定布局；它是指纹布局，不覆盖映射值。

### 默认哈希与查询约束

```cpp
template <class T>
struct default_hash;

template <class Key, class Query,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
concept safe_query = /* ... */;
```

`default_hash<T>` 对整数和枚举给出恒等哈希（由表完成最终混合），对 `std::string` / `std::string_view` 使用自己已经充分混合的 64 位字符串哈希，其余类型回退到 `std::hash<T>`。它可以被特化；自定义 `Hash` 返回已经充分混合的 64 位值时，声明 `static constexpr bool is_avalanching = true;` 即可跳过 SplitMix64 最终混合。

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

`operator==` 通过 `KeyEqual` 比较映射，不要求槽位顺序相同，`Value` 必须支持 `==`。只有模板参数完全相同的两张表才能比较。

### 异常

| 类型 | 基类 | 抛出时机 |
| ---- | ---- | ---- |
| `tessera::construction_error` | `std::logic_error` | `make_map` 失败：重复 Key、相同的 64 位 hash，或元数据容量不足 |
| `tessera::out_of_range` | `std::out_of_range` | `at()` 查询不存在 |

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404}});

// N 之后的 Hash、KeyEqual 可替换；PHastR layout 由求解器自动决定。
constexpr auto compact = tessera::make_map<std::string_view, int, 3,
    tessera::default_hash<std::string_view>, std::equal_to<>>(items);
static_assert(compact.verify());

int main() {
    std::println("{} keys, {} metadata bytes, {:.2f} bits/key",
                 compact.size(),
                 decltype(compact)::metadata_bytes,
                 decltype(compact)::metadata_bits_per_key());
}
// 输出：
// 3 keys, 616 metadata bytes, 1642.67 bits/key
```

C++26 里这两种异常都能在常量求值中抛出和捕获；未捕获的 throw 会让编译失败。

## 常见坑

1. **需要 C++26。** 测试依赖编译期异常处理；目前验证的是 GCC 16.2，CI 使用 Ubuntu 26.04 上的 GCC 16。目前仅支持 GCC，Clang 和 MSVC 尚未跟进。使用 `std::println` 的示例在 GCC 下还要链接 `stdc++exp`。
2. **`make_map` 只能用于常量表达式。** 运行时创建的数组传不进去；花括号列表推不出 `N`，先建 `std::array`（例如 `std::to_array`）。需要堆分配的长 `std::string` 和 `std::unique_ptr` 值无法持久地留在 C++26 常量表达式里；`std::string_view` Key 只引用外部字符，那些字符必须比表活得久。
3. **表是不可变的，也没有 `operator[]`。** 不能插入、删除或修改值；`iterator` 与 `const_iterator` 相同，解引用得到 const 引用。查找未命中时 `find` 返回 `end()`，需要异常语义时用 `at()`。
4. **算术和枚举 Key 不接受隐式转换后的查询。** `int` Key 上的 `find(1LL)` 或 `find(1.0)` 会编译失败，请先 `static_cast<Key>(...)`。字符串 Key 则接受可转成 `std::string_view` 的查询类型。
5. **重复 Key 和 64 位哈希碰撞会让构表失败。** `make_map` 在开始求解前检查 64 位签名：相等 Key 抛重复 Key 错误，不同 Key 共享同一签名抛“same 64-bit hash”错误。自定义 `Hash` 也受这条规则约束。
6. **常量求值额度。** N=100,000 需要把 GCC 的 `-fconstexpr-ops-limit` 提到 1e9（默认 2^25；500M 仍不够；150,000 在 1e9 下还会超限）。本实现的后续层与 remap 容量按 N 预留；超出会抛 `construction_error`。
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

`TESSERA_BUILD_TESTS` 与 `TESSERA_BUILD_DEMO` 默认开启。CMake 为测试目标打开 `-fconstexpr-ops-limit=1000000000`。

`tests/tessera_tests.cpp` 用 `static_assert` 固定编译期契约，并用 GoogleTest 覆盖公共 API 及其边界：空表/单元素表、异常与条件 `noexcept`、策略回退与抛异常策略、嵌入 NUL 与高位字节的字符串键、跨 0..320 长度的键表、511/512 桶几何边界、不可赋值值的构造与删除检查，以及桶公式与层几何的穷举不变量。

`tests/hash_verification_test.cpp` 独立验证哈希算法本身：边界黄金向量（编译期与运行期一致）、与明文 short/medium 参考模型（0..288 B）及标准 XXH64 参考实现（>288 B）的差分对比、完备小域碰撞检查（全部 0/1/2 字节键以及四字节字母表长度 3..5）、全零/高位键的跨长度区分、逐位雪崩、`keys_equal` 在完备小字母表域上与 `std::string_view` 的等价性穷举，以及 secret 表的编译期不变量。

## 项目结构

```text
include/tessera/tessera.hpp    公共入口：constexpr_map、make_map 与默认哈希
include/tessera/exceptions.hpp  construction_error 与 out_of_range
include/tessera/detail/        构表求解（PHastR）、哈希、策略与配置
src/main.cpp                   std::print 演示：元素表、密码子表、股票表
src/datasets.hpp               演示使用的数据集
tests/tessera_tests.cpp        GoogleTest API/边界契约与编译期断言
tests/hash_verification_test.cpp  哈希参考模型、穷举与不变量验证
CMakeLists.txt                 CMake 构建、测试与演示
xmake.lua                      可选的本地 xmake 构建
```

## 许可证

[MITNC-1.0](LICENSE)（MIT + NO CLAUDE）：除 Anthropic, PBC 及其关联方以外的任何人和实体，都享有 MIT 风格的宽松许可；Anthropic, PBC 及其关联方被排除在许可范围之外，第 2 节（NO CLAUDE EXCLUSION）明确保留了对它们的全部权利。MITNC-1.0 是从 MIT 派生的 source-available 许可证，不是 OSI 认可的开源许可证。完整条款（含声明保留与向下传递要求）见 [LICENSE](LICENSE)。
