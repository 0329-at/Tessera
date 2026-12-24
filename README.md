# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

A C++26, header-only **compile-time minimal perfect hash map**. Give it a fixed key set and `tessera::make_map` solves the whole table during constant evaluation — bucketing, displacement search, packing — and stores only the answer: one displacement pair per bucket. At run time a lookup hashes the key once, multiplies by the table's seed, reads one bucket word, turns that pair into a slot and verifies the complete key.

- **No probe loop, no empty slot, no runtime allocation.** `make_map` is `consteval`, so every table exists before the program starts.
- **Minimal.** N keys occupy exactly N slots, so the slot index *is* the entry index — no rank array, no indirection.
- **Honest about absent keys.** The layout stores no filter, and a key that is not in the table is never reported as present: the complete key comparison decides.

## Install

Header-only: there is nothing to build and nothing to install.

**Copy the headers.** Put `include/tessera` on your include path.

**CMake, as a subdirectory:**

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

## Quick start

### Requirements

C++26. Tested with GCC 16.2; CI runs GCC 16 on Ubuntu 26.04. MSVC and Clang are not verified yet: the test suite uses compile-time exception handling that their standard libraries did not support at the time of writing. Building the project itself needs CMake 3.30+; using the header alone does not.

The examples use `std::println` from `<print>`. With GCC, link `stdc++exp`, for example `g++ -std=c++26 -O2 example.cpp -lstdc++exp`.

### First map

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

// A subset of chemical elements: symbol -> standard atomic weight.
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
// Output:
// Fe -> 55.845 u
// Au -> 196.97 u
// Xx -> unknown element
```

`make_map` deduces `Key`, `Value` and `N` from the `std::array`; a braced list cannot deduce `N`, so build the array first. The call is `consteval`, so the array must be a constant expression.

## How it works

### The lookup path

1. **Hash the key.** `Hash` produces 64 bits. The default integer, enum and string hashers are marked `is_avalanching`, so the table skips its extra MUM normalizer for them.
2. **One seeded multiply.** `mixed = hash * seed`, where `seed` is an odd 64-bit multiplier chosen at compile time. The high half selects the bucket and is the additive component `f2`; the low half is the multiplicative component `f1`.
3. **One bucket word.** It holds that bucket's displacement pair: an offset and a multiplier.
4. **One slot.** `slot = reduce(f1 * multiplier + f2 + (offset << shift))`, where the reduction maps a 32-bit value into `[0, N)`. The offset sits inside the reduction on purpose: the 32-bit wrap-around then takes care of the modulus, so there is no conditional subtract.
5. **Verify.** Read `entries_[slot]` and compare the complete key.

There is no per-bucket filter: an absent key still computes a slot, reads one entry, and is rejected by the complete key comparison.

### The compile-time construction

`make_map` runs CHD — hash, displace, compress — in constant evaluation and stores only its result:

- **Hash.** Every key is hashed once and the hash is cached across seed attempts. A seed splits each key into a bucket and the two slot components.
- **Displace.** Buckets are placed largest first, ties by bucket index. A single-key bucket needs no search: multiplier `0` collapses the `f1` term and one offset places it. A multi-key bucket takes the first displacement pair that lands all of its keys on distinct free slots, walking the free slots so the first member is anchored on a free one.
- **Compress.** The pair is packed into one word as narrow as its two fields allow, and the element type is the smallest that holds them.

A seed that cannot be completed is abandoned whole and the next deterministic seed is tried. If a seed fails because two keys share the same split, the solver checks whether they are equal keys or distinct keys with the same 64-bit hash and reports the matching `construction_error`.

## Building tables

| Call | Notes |
|------|-------|
| `tessera::make_map(items)` | `items` is a `std::array<std::pair<Key, Value>, N>`; all template arguments are deduced |
| `tessera::make_map<Key, Value>(items)` | `N` is deduced, `Hash`/`KeyEqual`/`Buckets` default |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | every policy explicit, default bucket count |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual, Buckets>(items)` | explicit bucket count |
| `tessera::make_map(c_array)` | C array of `std::pair<Key, Value>`; `N` is deduced |
| `tessera::make_map<Key, Value>()` | empty map, `N == 0` |

The array is passed by value, so lvalues are copied and rvalues moved. `make_map` is `consteval`: runtime-created arrays cannot be passed to it.

## Typical use cases

### Translating RNA codons

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <print>
#include <string>
#include <string_view>

using namespace std::literals;

// The standard genetic code: 64 codons, three of them stop codons.
// The standard genetic code: 64 codons, three of them stop codons.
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
    std::println("{}", translate("AUGUUUUGGUAA"sv));  // Met-Phe-Trp, stop
}
// Output:
// MFW
```

### Looking up a ticker table

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string>
#include <string_view>

using namespace std::literals;

// Ticker -> share price.  Prices are illustrative sample values.
constexpr auto tickers = std::to_array<std::pair<std::string_view, double>>({
    {"AAPL", 228.35}, {"MSFT", 442.10}, {"NVDA", 141.90}, {"BRK.B", 462.80},
    {"COST", 942.70}, {"GOOGL", 191.45},
});
constexpr auto ticker_price = tessera::make_map(tickers);

int main() {
    // An owning query type works too, and the lookup does not allocate.
    const std::string symbol = "NVDA";
    for (std::string_view query : {std::string_view{symbol}, "MSFT"sv, "NOPE"sv}) {
        if (const auto it = ticker_price.find(query); it != ticker_price.end())
            std::println("{:<6} -> {:.2f}", query, it->second);
        else
            std::println("{:<6} -> not listed", query);
    }
}
// Output:
// NVDA   -> 141.90
// MSFT   -> 442.10
// NOPE   -> not listed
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
| `bucket_count` | `static constexpr` member, `== Buckets` |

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

### Compile-time introspection

```cpp
static constexpr size_type bucket_count;                 // == Buckets
static constexpr size_type metadata_bytes;               // bucket words + seed
static constexpr double metadata_bits_per_key() noexcept;
constexpr std::uint64_t digest() const noexcept;         // fingerprint of the solved layout
consteval bool verify() const;                           // every key found, each at its own slot
```

`verify()` is `consteval`, so it can only run at compile time: `static_assert(table.verify())` re-checks a solved layout for free. `digest()` mixes the seed, the bucket words and the per-key table hashes in slot order, so a `static_assert` on it pins a layout down. It fingerprints the layout, not the mapped values.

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

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` accepts the exact Key and, for non-arithmetic keys, any `Query` accepted by both policies. With the default policies, string keys therefore accept anything convertible to `std::string_view`. Arithmetic and enum keys accept only the exact Key type, so `find(1LL)` on an `int` key is rejected; cast explicitly. There is no non-template `find(const Key&)` overload. Nothrow is not required and only controls conditional `noexcept`.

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

`operator==` compares the mapping through `KeyEqual` and does not require the same slot order. Maps with different `Buckets` are different types and are not comparable with each other.

### Exceptions

| Type | Base | Thrown by |
|------|------|-----------|
| `tessera::construction_error` | `std::logic_error` | failed `make_map`: duplicate key, equal 64-bit hash, or the search budget running out |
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

## Bucket count and metadata

`Buckets` is the number of displacement pairs stored, so `N / Buckets` is the average number of keys per bucket. It defaults to the power of two nearest `N / 3`. A power-of-two bucket count turns bucket selection into a shift; any other count uses a fast-range multiply. Fewer buckets means less metadata and a harder compile-time search; more buckets means more metadata and an easier search. `Buckets` may be larger than `N`; a non-empty map needs at least one bucket. If the search exhausts its work budget, `make_map` throws `construction_error` and suggests raising `Buckets` or the compiler limit.

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404}});

// Two buckets for three keys (Hash and KeyEqual are named to reach Buckets).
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
// Output:
// 2 buckets, 12 metadata bytes, 32.00 bits/key
```

A bucket word is the smallest of `uint8_t`, `uint16_t`, `uint32_t`, `uint64_t` that holds the bucket’s offset (`bit_width(N - 1)` bits) and an 8-bit multiplier. `metadata_bytes = Buckets * sizeof(bucket word) + 8`; the extra 8 bytes are the seed. `metadata_bits_per_key()` reports that metadata in bits per key, or 0 for an empty map.

## Limitations

- `make_map` is compile-time only. Keys and mapped values must be constant-expression-friendly; long owning `std::string` values and `std::unique_ptr` values cannot persist in a C++26 constant expression.
- A `std::string_view` key does not own its characters; the referenced text must outlive the map.
- Duplicate keys, and distinct keys that share a 64-bit hash, are rejected with `tessera::construction_error`.
- Large tables may need a larger constant-evaluation allowance: `-fconstexpr-ops-limit` (GCC), `-fconstexpr-steps` (Clang) or `/constexpr:steps` (MSVC).
- Iteration order is unspecified.
- There is no installed package configuration; consume the headers or the CMake target as shown under [Install](#install).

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
