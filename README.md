# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++26, header-only **compile-time minimal perfect hash map**. For a fixed key set, `tessera::make_map` solves a CHD layout during constant evaluation; the returned `tessera::constexpr_map` stores it in `std::array` members and runs only the solved lookup: one hash, one seeded multiply, one bucket-word load, a folded Bloom test, and a full key check.

There is no probe loop, empty slot, or runtime allocation. `make_map` is `consteval`, so instances are always constructed at compile time.

## Quick start

Requires C++26 with constexpr `std::vector` and constexpr exceptions (GCC 16.2 tested). The full project requires CMake 3.30+. With GCC, examples using `std::print` need `-lstdc++exp`.

### First map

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

`make_map` deduces `Key`, `Value`, and `N` from the `std::array`; a braced list cannot deduce `N`. The call is `consteval`, so the array must be a constant expression.

### CMake

Add the checkout as a subdirectory and link the interface target:

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

### Building from arrays

| Call | Notes |
|------|-------|
| `tessera::make_map(items)` | `items` is a `std::array<std::pair<Key, Value>, N>`; all template arguments are deduced |
| `tessera::make_map<Key, Value>(items)` | `N` is deduced, `Hash`/`KeyEqual` default |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | every policy explicit |
| `tessera::make_map(c_array)` | C array of `std::pair<Key, Value>`; `N` is deduced |
| `tessera::make_map<Key, Value>()` | empty map, `N == 0` |

The array is passed by value, so lvalues are copied and rvalues moved. `std::to_array` avoids repeating the pair type:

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

`make_map` is `consteval`: runtime-created arrays cannot be passed to it.

## Typical use cases

### Compile-time enum-to-string table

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

### Runtime dispatch over a fixed vocabulary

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

## Custom hash and equality

`Hash` and `KeyEqual` are template parameters after `N`; both are default-constructed. This table maps HTTP field names to canonical spelling; RFC 9110 field names are case-insensitive.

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

- `Hash` is default-constructed and called with the key (or an accepted query); its result must be convertible to `std::uint64_t`. Add `static constexpr bool is_avalanching = true;` if the result is already well mixed, to skip the extra MUM normalizer.
- `KeyEqual` is default-constructed and called as `KeyEqual{}(key, query)`. Neither policy is stored in the map.
- To customize hashing for a type with the default `Hash`, specialize `tessera::default_hash<T>` or provide a constexpr `std::hash<T>` specialization.

## API reference

### Type and factory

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

There is no public converting constructor: use `make_map` (copy/move construction and assignment are implicit). Empty maps use `make_map<Key, Value>()`.

### Member types

| Member | Definition |
|--------|------------|
| `key_type` | `Key` |
| `mapped_type` | `Value` |
| `value_type` | `std::pair<Key, Value>` |
| `size_type` | `std::size_t` |
| `difference_type` | `std::ptrdiff_t` |
| `hasher` / `key_equal` | `Hash` / `KeyEqual` |
| `iterator` | same type as `const_iterator` |
| `const_iterator` | const iterator of the underlying `std::array<value_type, N>` |
| `const_reference` | `const value_type&` |

### Capacity and iteration

```cpp
constexpr size_type size() const noexcept;      // == N
constexpr bool empty() const noexcept;          // N == 0
constexpr const_iterator begin() const noexcept;
constexpr const_iterator end() const noexcept;
constexpr const_iterator cbegin() const noexcept;
constexpr const_iterator cend() const noexcept;
```

Iteration order is an unspecified internal slot order, not insertion order.

### Lookup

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

`contains` returns `find(query) != end()`; `count` returns 0 or 1; `find` returns `end()` when absent. `at` throws `tessera::out_of_range` when absent. There is no `operator[]`.

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` accepts the exact Key, any `Query` accepted by both policies for non-arithmetic keys, and any string-view-convertible `Query` for string keys. Arithmetic and enum keys accept only the exact Key type, so `find(1LL)` on an `int` key is rejected; cast explicitly. There is no non-template `find(const Key&)` overload. Nothrow is not required and only controls conditional `noexcept`.

### Equality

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

`operator==` compares the mapping through `KeyEqual` and does not require the same slot order.

### Exceptions

| Type | Base | Thrown by |
|------|------|-----------|
| `tessera::construction_error` | `std::logic_error` | failed `make_map`: duplicate key, equal 64-bit hash, or seed budget exhausted |
| `tessera::out_of_range` | `std::out_of_range` | `at()` for an absent query |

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

In C++26 both exception types can be used during constant evaluation; an uncaught throw fails compilation.

## Notes

- `make_map` is compile-time only. Mapped values and keys must be constant-expression-friendly; long owning `std::string` values and `std::unique_ptr` values cannot persist in a C++26 constant expression.
- A `std::string_view` key does not own its characters; the referenced text must outlive the map.
- Duplicate keys and distinct keys with the same 64-bit hash are rejected with `tessera::construction_error`.
- Iteration order is unspecified. Large tables may need a larger constant-evaluation budget (`-fconstexpr-ops-limit`, `-fconstexpr-steps`, or `/constexpr:steps`).

## Building and testing

CMake 3.30+ and a C++26 compiler are required. Tests fetch GoogleTest.

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

## License

This project is source-available under the [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE): MIT-style terms for everyone except Anthropic, PBC and its affiliates.
