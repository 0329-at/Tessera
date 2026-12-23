# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26、header-only 的**编译期最小完美哈希表**。对一组固定 Key，`tessera::make_map` 在常量求值中求解 CHD 布局；返回的 `tessera::constexpr_map` 用 `std::array` 成员保存布局，查找时只执行解出来的路径：一次哈希、一次种子乘法、一次 bucket word 加载、一次折叠 Bloom 检查，以及完整 Key 校验。

没有探测循环、空槽或运行时分配。`make_map` 是 `consteval`，所以实例总是在编译期构造。

## 快速开始

需要支持 constexpr `std::vector` 和 constexpr 异常的 C++26 编译器及标准库（已测试 GCC 16.2）。完整项目需要 CMake 3.30+。GCC 下使用 `std::print` 的示例需要 `-lstdc++exp`。

### 第一个 map

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

// A fixed HTTP status vocabulary.
constexpr auto status_items = std::array{
    std::pair{"OK"sv, 200},
    std::pair{"CREATED"sv, 201},
    std::pair{"NOT FOUND"sv, 404},
};
constexpr auto status_codes = tessera::make_map(status_items);

int main() {
    for (std::string_view name : std::array{"CREATED"sv, "TEAPOT"sv}) {
        if (const auto it = status_codes.find(name); it != status_codes.end())
            std::println("{} -> {}", name, it->second);
        else
            std::println("{} -> unknown", name);
    }
}
// Output:
// CREATED -> 201
// TEAPOT -> unknown
```

`make_map` 从 `std::array` 推导 `Key`、`Value` 和 `N`；花括号列表无法推导 `N`。这个调用是 `consteval`，所以数组必须是常量表达式。

### CMake

把仓库作为子目录加入，并链接接口目标：

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

### 从数组构建

| 调用 | 说明 |
|------|------|
| `tessera::make_map(items)` | `items` 是 `std::array<std::pair<Key, Value>, N>`；全部模板参数自动推导 |
| `tessera::make_map<Key, Value>(items)` | `N` 自动推导，`Hash`/`KeyEqual` 用默认值 |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | 策略全部显式指定 |
| `tessera::make_map(c_array)` | `std::pair<Key, Value>` 的 C 数组，`N` 自动推导 |
| `tessera::make_map<Key, Value>()` | 空 map，`N == 0` |

数组按值传入，左值会被拷贝，右值会被移动。`std::to_array` 可以避免重复写 pair 类型：

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto mime_items = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"html", "text/html"},
    {"json", "application/json"},
    {"svg", "image/svg+xml"},
});
constexpr auto mime_types = tessera::make_map(mime_items);

constexpr std::pair<std::string_view, std::size_t> buffer_items[] = {
    {"header", 512}, {"body", 65536},
};
constexpr auto buffer_sizes = tessera::make_map(buffer_items);
constexpr auto no_entries = tessera::make_map<int, int>();

int main() {
    std::println("{}", mime_types.at("json"sv));
    std::println("{}", buffer_sizes.at("body"));
    std::println("{}", no_entries.empty());
}
// Output:
// application/json
// 65536
// true
```

`make_map` 是 `consteval`：不能传入运行时创建的数组。

## 典型用法

### 编译期 enum 到字符串表

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstdint>
#include <print>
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
    std::println("{}", method_names.at(method::del));
}
// Output:
// DELETE
```

### 固定词汇表的运行时分发

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstdint>
#include <print>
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
        if (route.body_limit != 0)
            std::println("{} -> {} (body limit {})", request, route.handler, route.body_limit);
        else
            std::println("{} -> {}", request, route.handler);
    }
}
// Output:
// POST /users -> create_user (body limit 4096)
// DELETE /nope -> not_found
```

## 自定义哈希与相等

`Hash` 和 `KeyEqual` 是 `N` 之后的模板参数，两者都默认构造。下面的表把 HTTP 字段名映射到规范拼写；RFC 9110 中字段名不区分大小写。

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
// Output:
// Content-Type
// x-missing -> not found
```

- `Hash` 被默认构造，并以 Key（或被接受的查询）调用；返回值必须可转换为 `std::uint64_t`。如果结果已经充分混合，定义 `static constexpr bool is_avalanching = true;` 可跳过额外的 MUM 归一化。
- `KeyEqual` 被默认构造，以 `KeyEqual{}(key, query)` 调用。两个策略都不存储在 map 中。
- 使用默认 `Hash` 时，要为某个类型定制哈希，可特化 `tessera::default_hash<T>`，或提供 constexpr 的 `std::hash<T>` 特化。

## API 速查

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

没有公开的转换构造函数：用 `make_map` 创建（拷贝/移动构造和赋值是隐式的）。空 map 用 `make_map<Key, Value>()`。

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

迭代顺序是未指定的内部槽位顺序，不是插入顺序。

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

`contains` 返回 `find(query) != end()`；`count` 返回 0 或 1；不存在时 `find` 返回 `end()`，`at` 抛出 `tessera::out_of_range`。没有 `operator[]`。

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` 接受精确的 Key；对非算术 Key，接受两个策略都接受的任意 `Query`；对字符串 Key，接受可转换为 `std::string_view` 的任意 `Query`。算术与枚举 Key 只接受精确的 Key 类型，所以 `int` Key 上的 `find(1LL)` 会被拒绝；需要时请显式 cast。不存在非模板的 `find(const Key&)` 重载。不要求 nothrow；它只控制条件 `noexcept`。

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
// Output:
// same mapping
```

`operator==` 通过 `KeyEqual` 比较映射，不要求相同的槽位顺序。

### 异常

| 类型 | 基类 | 抛出时机 |
|------|------|----------|
| `tessera::construction_error` | `std::logic_error` | `make_map` 失败：重复 Key、相同的 64 位哈希或 seed 预算耗尽 |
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
// Output:
// out_of_range: tessera::constexpr_map::at: key not found
```

在 C++26 中，两种异常都可用于常量求值；未捕获的 throw 会使编译失败。

## 注意事项

- `make_map` 只在编译期使用。Key 和 mapped value 必须是常量表达式友好的类型；需要堆分配的长 `std::string` 值和 `std::unique_ptr` 值无法持久放进 C++26 常量表达式。
- `std::string_view` Key 不拥有字符；被引用的文本必须比 map 活得久。
- 重复 Key 和共享同一个 64 位哈希的不同 Key 都会以 `tessera::construction_error` 拒绝。
- 迭代顺序未指定。大表可能需要提高常量求值预算（`-fconstexpr-ops-limit`、`-fconstexpr-steps` 或 `/constexpr:steps`）。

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
