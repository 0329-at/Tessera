# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26、header-only 的**编译期最小完美哈希表**。给定固定 Key 集合，`tessera::make_map` 会在常量求值中构建整张表——分桶、位移搜索、打包——最终只保存答案：每个桶一个位移对。运行时一次查找只做：哈希一次、乘以表的 seed、读取一个 bucket word、由位移对算出槽位，再校验完整 Key。

- **没有探测循环、空槽和运行时分配。** `make_map` 是 `consteval`，表在程序启动前已经构建完成。
- **最小。** N 个 Key 恰好占满 N 个槽位，槽位下标就是条目下标，没有 rank 数组，也没有间接寻址。
- **不虚报命中。** 布局不保存过滤器；不存在的 Key 绝不会被报告为存在，由完整 Key 比较裁决。

## 安装

header-only：不需要构建，也没有安装步骤。

**直接拷贝头文件。** 把 `include/tessera` 放进你的 include 路径。

**CMake，作为子目录：**

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

## 快速开始

### 环境要求

需要 C++26。已测试 GCC 16.2；CI 在 Ubuntu 26.04 上使用 GCC 16。MSVC 与 Clang 尚未验证：测试套件使用了编译期异常处理，撰文时这两个标准库尚不支持。构建本项目本身需要 CMake 3.30+；仅使用头文件不需要。

示例使用 `<print>` 中的 `std::println`。GCC 下需要链接 `stdc++exp`，例如 `g++ -std=c++26 -O2 example.cpp -lstdc++exp`。

### 第一个 map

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

`make_map` 从 `std::array` 推导 `Key`、`Value` 和 `N`；花括号列表推不出 `N`，所以要先建好数组。这个调用是 `consteval`，传入的数组必须是常量表达式。

## 工作原理

### 查找路径

1. **计算 Key 的哈希。** `Hash` 产生 64 位。默认的整数、枚举和字符串哈希器标记为 `is_avalanching`，因此表会跳过额外的 MUM 归一化。
2. **一次种子乘法。** `mixed = hash * seed`，其中 `seed` 是编译期选出的奇数 64 位乘数。高 32 位用于选桶，并作为加法分量 `f2`；低 32 位作为乘法分量 `f1`。
3. **一个 bucket word。** 它保存该桶的位移对：一个偏移量和一个乘数。
4. **一个槽位。** `slot = reduce(f1 * multiplier + f2 + (offset << shift))`，`reduce` 把 32 位值映射到 `[0, N)`。偏移量被放进归约内部是刻意的：32 位回绕会自动完成取模，不需要条件减法。
5. **校验。** 读取 `entries_[slot]`，比较完整 Key。

没有逐桶过滤器：缺失 Key 仍会计算槽位、读取一个条目，再由完整 Key 比较拒绝。

### 编译期构造

`make_map` 在常量求值中运行 CHD——哈希、位移放置、压缩——只保存结果：

- **哈希。** 每个 Key 只哈希一次，所有 seed 尝试复用结果；seed 把每个 Key 拆成桶和两个槽位分量。
- **位移放置。** 桶按大小降序放置，同大小按桶下标。单键桶无需搜索：乘数取 `0` 消去 `f1` 项，一个偏移量即可放置。多键桶取第一个能让所有 Key 落在互不相同的空槽上的位移对；候选偏移量通过遍历空槽产生，因此第一个成员总锚定在空槽上。
- **压缩。** 位移对按两个字段所需的最窄宽度打包进一个 word，word 的元素类型取能容纳它的最小类型。

无法完成的 seed 会整个放弃，换下一个确定性 seed。若某个 seed 因两个 Key 的 split 相同而失败，求解器会检查它们是相等的 Key，还是仅共享同一个 64 位哈希，并抛出对应的 `construction_error`。

## 构建表

| 调用 | 说明 |
|------|------|
| `tessera::make_map(items)` | `items` 是 `std::array<std::pair<Key, Value>, N>`，全部模板参数自动推导 |
| `tessera::make_map<Key, Value>(items)` | `N` 自动推导，`Hash`/`KeyEqual`/`Buckets` 用默认值 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | 策略全部显式指定，桶数用默认 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual, Buckets>(items)` | 显式指定桶数 |
| `tessera::make_map(c_array)` | `std::pair<Key, Value>` 的 C 数组，`N` 自动推导 |
| `tessera::make_map<Key, Value>()` | 空 map，`N == 0` |

数组按值传入，左值被拷贝，右值被移动。`make_map` 是 `consteval`：运行时创建的数组传不进去。

## 典型用法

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

## 自定义 Hash 与 KeyEqual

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

- `Hash` 被默认构造，以 Key（或被接受的查询）调用，返回值必须能转换成 `std::uint64_t`。如果结果本身已经充分混合，定义 `static constexpr bool is_avalanching = true;` 即可跳过额外的 MUM 归一化。
- `KeyEqual` 被默认构造，以 `KeyEqual{}(key, query)` 调用。两个策略都不存进 map。
- 想用默认 `Hash` 却定制某个类型的哈希，可以特化 `tessera::default_hash<T>`，或者提供一个 constexpr 的 `std::hash<T>` 特化。

## API 速查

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

### 成员类型

| 成员 | 定义 |
|--------|------|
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

`verify()` 是 `consteval`，只能在编译期运行：`static_assert(table.verify())` 可以免费复查求解出的布局。`digest()` 混合 seed、bucket word 以及按槽位顺序排列的每个 Key 的表哈希，可用 `static_assert` 固定布局；它是指纹布局，不覆盖映射值。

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

`contains` 等价于 `find(query) != end()`；`count` 返回 0 或 1；不存在时 `find` 返回 `end()`，`at` 抛出 `tessera::out_of_range`。没有 `operator[]`。

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` 接受精确的 Key；对非算术 Key，接受两个策略都接受的任意 `Query`。使用默认策略时，字符串 Key 因此可接受任何可转成 `std::string_view` 的 `Query`。算术与枚举 Key 只接受精确的 Key 类型，所以 `int` Key 上的 `find(1LL)` 会被拒绝，需要时请显式 cast。没有非模板的 `find(const Key&)` 重载。不要求 nothrow，它只决定条件 `noexcept`。

### 相等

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

`operator==` 通过 `KeyEqual` 比较映射，不要求槽位顺序相同。`Buckets` 不同的两张表是不同类型，彼此不能直接比较。

### 异常

| 类型 | 基类 | 抛出时机 |
|------|------|-----------|
| `tessera::construction_error` | `std::logic_error` | `make_map` 失败：重复 Key、相同的 64 位 hash，或搜索预算耗尽 |
| `tessera::out_of_range` | `std::out_of_range` | `at()` 查询不存在 |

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

C++26 里这两种异常都能在常量求值中抛出和捕获；未捕获的 throw 会让编译失败。

## 桶数与元数据

`Buckets` 是表中保存的位移对数量，因此 `N / Buckets` 是平均每桶的 Key 数。默认取最接近 `N / 3` 的 2 的幂。桶数为 2 的幂时，选桶只需移位；其他数量需要一次 fast-range 乘法。桶更少意味着元数据更小、编译期搜索更难；桶更多意味着元数据更大、搜索更容易。`Buckets` 可以大于 `N`；非空表至少需要一个桶。搜索耗尽工作预算时，`make_map` 会抛出 `construction_error`，并提示提高 `Buckets` 或编译器上限。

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

bucket word 取能容纳该桶偏移量（`bit_width(N - 1)` 位）和 8 位乘数的最小类型（`uint8_t`、`uint16_t`、`uint32_t`、`uint64_t` 之一）。`metadata_bytes = Buckets * sizeof(bucket word) + 8`，其中多出的 8 字节是 seed；`metadata_bits_per_key()` 返回元数据每 Key 的位数，空表为 0。

## 限制

- `make_map` 只能在编译期用。Key 和 mapped value 必须是常量表达式友好的类型；需要堆分配的长 `std::string` 值和 `std::unique_ptr` 值无法持久放进 C++26 常量表达式。
- `std::string_view` Key 不拥有字符，被引用的文本必须比 map 活得久。
- 重复 Key，以及共享同一个 64 位哈希的不同 Key，都会以 `tessera::construction_error` 拒绝。
- 大表可能需要提高常量求值上限：GCC 用 `-fconstexpr-ops-limit`，Clang 用 `-fconstexpr-steps`，MSVC 用 `/constexpr:steps`。
- 迭代顺序未指定。
- 没有安装包配置；按 [安装](#安装) 一节直接用头文件或 CMake target。

## 构建与测试

需要 CMake 3.30+ 和 C++26 编译器。测试会拉取 GoogleTest。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

## 许可

本项目以 [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE) 作为源码可用许可：除 Anthropic, PBC 及其关联方外，均按 MIT 风格条款授权。
