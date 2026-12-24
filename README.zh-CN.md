# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

一个 C++26、header-only 的**编译期最小完美哈希表**。给它一组固定 Key，`tessera::make_map` 会在常量求值里把整张表解出来 —— 分桶、位移搜索、打包 —— 对象里只存答案：每个桶一个位移对。运行期一次查找只做：hash 一次、乘以表的种子、读一个 bucket word、把位移对算成槽位，最后校验完整 Key。

- **没有探测循环、没有空槽、没有运行时分配。** `make_map` 是 `consteval`，表在程序启动前就存在。
- **minimal。** N 个 Key 正好占满 N 个槽，槽位下标就是 entry 下标 —— 没有 rank 数组、没有间接寻址。
- **对缺键诚实。** 布局里不存任何过滤器，不存在的 Key 绝不会被报告成存在：完整 Key 比较说了算。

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

**CMake，用 FetchContent：**

```cmake
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)  # 自己的工程里请钉到发布 tag
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

## 快速开始

### 环境要求

需要支持 constexpr `std::vector` 与 constexpr 异常的 C++26 编译器及标准库。已测试 GCC 16.2，CI 跑 Ubuntu 26.04 上的 GCC 16。Clang 与 MSVC 目前未验证：它们的标准库尚未提供 constexpr 异常（P3372 / P3068）。构建本项目本身需要 CMake 3.30+，只使用头文件则不需要。

### 第一个 map

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

// 元素符号 -> 标准原子量。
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

1. **算 Key 的 hash。** `Hash` 产出 64 位。默认的整数、枚举和字符串 hasher 都带 `is_avalanching`，表会跳过额外的 MUM 归一化。
2. **一次种子乘法。** `mixed = hash * seed`，`seed` 是编译期选出的奇数 64 位乘子。高半部既选桶、也充当加法分量 `f2`；低半部是乘法分量 `f1`。
3. **读一个 bucket word。** 里面是这一桶的位移对：一个 offset 和一个 multiplier。
4. **算出槽位。** `slot = reduce(f1 * multiplier + f2 + (offset << shift))`，reduce 把 32 位值映射到 `[0, N)`。offset 特意放在 reduce 之内：32 位回绕自动完成取模，省掉一次条件减法。
5. **校验。** 读 `entries_[slot]`，比较完整 Key。

### 编译期构造

`make_map` 在常量求值里跑 CHD —— hash、displace、compress —— 只把结果存下来：

- **hash。** 每个 Key 只 hash 一次，结果在所有 seed 尝试之间复用；一个 seed 把每个 Key 拆成桶和两个槽位分量。
- **displace。** 桶按大小降序放置，同大小按桶下标。单键桶不需要搜索：multiplier 取 `0` 会把 `f1` 项消掉，一个 offset 就放好了。多键桶取第一个能让所有 Key 落在互异空槽上的位移对，并且是走空槽来枚举候选的 —— 第一个成员锚在空槽上。
- **compress。** 位移对按两个字段允许的最窄宽度打包进一个 word，元素类型取能装下的最小者。

一个 seed 走不通就整表放弃，换下一个确定性的 seed。重复 Key、以及「两个不同 Key 共享同一 64 位 hash」只在 seed 因此被拒时才诊断 —— 那正是它们唯一可能出现的时刻。

### 桶数

`Buckets` 是表里存多少个位移对，所以 `N / Buckets` 就是平均每桶 Key 数，默认取最接近 `N / 3` 的 2 的幂。取 2 的幂对查找路径有实际影响：选桶变成移位，其他任何桶数都要做一次 fast-range 乘法。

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
    {"AUG", 'M'}, {"UAA", '*'}, {"UAG", '*'}, {"UGA", '*'},
    {"UGG", 'W'}, {"GGU", 'G'}, {"GGC", 'G'}, {"GGA", 'G'}, {"GGG", 'G'},
    // ... 其余 51 个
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

`verify()` 是 `consteval`，只能在编译期跑：`static_assert(table.verify())` 等于免费复查一遍解出来的布局。`digest()` 覆盖 seed、bucket word 与槽位顺序上的 Key，用 `static_assert` 就能把布局钉住。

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

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` 接受精确的 Key；对非算术 Key，接受两个策略都接受的任意 `Query`；对字符串 Key，接受任何可转成 `std::string_view` 的 `Query`。算术与枚举 Key 只接受精确的 Key 类型，所以 `int` Key 上的 `find(1LL)` 会被拒绝，需要时请显式 cast。没有非模板的 `find(const Key&)` 重载。不要求 nothrow，它只决定条件 `noexcept`。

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

## 桶数

尾置的 `Buckets` 参数决定表里存多少个位移对。

```cpp
constexpr auto items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404}});

// 三个 Key 配两个位移对。
constexpr auto compact = tessera::make_map<std::string_view, int, 3,
                                           tessera::default_hash<std::string_view>,
                                           std::equal_to<>, 2>(items);
static_assert(decltype(compact)::bucket_count == 2);
```

N=1024、`uint64_t` Key 的独立微基准，交替五轮：

| Buckets | hit | miss |
|---|---:|---:|
| 256（默认，2 的幂） | 3.08 ns | 2.78 ns |
| 255 | 3.43 ns | 3.14 ns |
| 257 | 3.42 ns | 3.14 ns |

**桶数取 2 的幂时，选桶就是一次移位**；其他任何桶数都要做一次 fast-range 乘法 —— 上表约 10% 的差距就是这么来的。所以默认值取最接近 `N / 3` 的 2 的幂，手写 `Buckets` 时也应该取 2 的幂。

`Buckets` 小到 `N / 4` 都能稳定建成 —— 整数 Key 一直验到 N=131072，变长字符串 Key 在 N=1024 与 N=4096 上也都求解成功。再稀疏就会耗尽 work budget，几秒内抛出带明确建议的 `construction_error`，而不是把常量求值额度烧光。`Buckets` 大于 `N` 也合法，但只是徒增空桶。

### 为什么 miss 和 hit 差不多贵

CHD 只存位移对，没有桶级过滤器：缺键会读一次 entry，再由完整 Key 比较拒掉。对 minimal 表来说这也是唯一的拒绝方式 —— 没有「算出的位置落在未用尾部」这种便宜路径，那是留了空槽的 2 的幂表才有的。这是 minimal 的代价，也是下面基准里 miss 一列贴近 hit 一列的原因。

## 基准测试

### 真实词汇表

`benchmarks/tessera_datasets.cpp` 在三个真实词汇表上与其他库对比（各自的自然规模）：元素（92 个 1~2 字符键）、密码子（64 个 3 字符键）、股票代码（135 个 1~5 字符键）。Google Benchmark，GCC 16.2 `-O2`，2394 MHz 机器，三轮取最小，单位 ns/query：

| 数据集 | | tessera | frozen | unordered_dense | std::unordered_map | std::map |
|---|---|---:|---:|---:|---:|---:|
| elements | hit | 10.10 | **9.01** | 12.45 | 25.26 | 34.70 |
| elements | miss | 7.07 | **4.61** | 7.20 | 19.71 | 22.72 |
| codons | hit | **8.59** | 12.02 | 12.89 | 27.59 | 36.38 |
| codons | miss | 6.83 | **6.55** | 7.38 | 23.34 | 29.69 |
| tickers | hit | **8.86** | 11.70 | 13.31 | 27.07 | 42.04 |
| tickers | miss | 5.70 | **4.76** | 6.96 | 21.90 | 26.06 |

hit 路径上 Tessera 在较大的词汇表上领先，92 个元素的表上略输 frozen。miss 路径上全面落后于 frozen，原因就是上面那条结构性说明；frozen 付出的代价是体积。

### 合成键

`benchmarks/tessera_benchmarks.cpp`，N=1024，均匀 hit/miss 流量，单位 ns/query：

| 键 | hit | miss |
|---|---:|---:|
| `uint32_t` | 2.54 | 2.33 |
| 16 字节 `string_view` | 8.73 | 7.15 |

### 对象大小

N=1024，完整 `sizeof(map)`：

| 键 | tessera | frozen | unordered_dense（对象 + 索引） |
|---|---:|---:|---:|
| `int` → `int` | 9224 | 24584 | 19520 |
| 16 字节 `string_view` → `int` | 25608 | 40968 | 35904 |

Tessera 的元数据是 `Buckets * sizeof(bucket word) + 8`：256 个 2 字节的 bucket word 加一个 seed。entry 本身是 `N * sizeof(std::pair<Key, Value>)`。

## 编译期成本

建表是常量求值，而且它就是编译时间的主体：大表在 `-O0` 与 `-O2` 下耗时几乎相同，因为活儿在构造里，不在代码生成里。GCC 16.2 `-O2` 下单张 16384 键整数表约 17 s。hashing 不是瓶颈 —— 16384 次 `table_hash` 只占 1.6 s，其余时间都在求解器的 scratch 数组上搬数据。

大表可能需要放宽常量求值额度：GCC 用 `-fconstexpr-ops-limit`，Clang 用 `-fconstexpr-steps`，MSVC 用 `/constexpr:steps`。

## 限制

- `make_map` 只能在编译期用。Key 和 mapped value 必须是常量表达式友好的类型；需要堆分配的长 `std::string` 值和 `std::unique_ptr` 值无法持久放进 C++26 常量表达式。
- `std::string_view` Key 不拥有字符，被引用的文本必须比 map 活得久。
- 重复 Key，以及共享同一个 64 位 hash 的不同 Key，都会以 `tessera::construction_error` 拒绝。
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

benchmark 套件是 opt-in 的，会拉取固定版本的第三方源码：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_DEMO=OFF -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench --target tessera_datasets tessera_bench_1024 --parallel 4
./build/bench/tessera_datasets
./build/bench/tessera_bench_1024 --benchmark_filter='^tessera/'
```

## 许可

本项目以 [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE) 作为源码可用许可：除 Anthropic, PBC 及其关联方外，均按 MIT 风格条款授权。
