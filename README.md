# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++26, header-only **compile-time minimal perfect hash map**. For a fixed key set, `tessera::make_map` searches a seed and solves bucket displacements during constant evaluation; the returned `tessera::constexpr_map` only executes the solved layout at lookup time:

```
Hash(key) -> seed multiply -> bucket word -> folded Bloom bit -> entries_[slot] -> KeyEqual check
```

There is no probe loop, auxiliary rank table, empty slot, or runtime allocation. Construction is `consteval`: the compiler builds the map, and the object contains only the completed layout.

This guide starts with usage and the choices behind the interface. The [API quick reference](#api-quick-reference) lists the public surface without repeating every explanation. The interface is deliberately closer to its `static_map` peers than to a mutable `std::unordered_map`: fixed keys, compile-time construction, checked access only, and no `operator[]`.

## Contents

- [Why it exists](#why-it-exists)
- [Quick start](#quick-start)
  - [Requirements](#requirements)
  - [First map](#first-map)
  - [Building from arrays](#building-from-arrays)
- [Typical use cases](#typical-use-cases)
- [Custom hash and equality](#custom-hash-and-equality)
- [Design notes](#design-notes)
  - [Types and constraints](#types-and-constraints)
  - [Policies and query safety](#policies-and-query-safety)
  - [The C++26 solver](#the-c26-solver)
  - [Runtime lookup and Bloom filtering](#runtime-lookup-and-bloom-filtering)
  - [Layout and memory](#layout-and-memory)
  - [Cost, limits, and C++26 boundaries](#cost-limits-and-c26-boundaries)
- [Performance](#performance)
- [API quick reference](#api-quick-reference)
  - [Type and factory](#type-and-factory)
  - [Member types](#member-types)
  - [Capacity and iteration](#capacity-and-iteration)
  - [Lookup](#lookup)
  - [Equality](#equality)
  - [Exceptions](#exceptions)
- [Common pitfalls](#common-pitfalls)
- [Building and testing](#building-and-testing)
- [Comparison with other static maps](#comparison-with-other-static-maps)
- [Project layout](#project-layout)
- [License](#license)

## Why it exists

A `constexpr` container usually runs the same runtime hash-table algorithm during constant evaluation and freezes its arrays. That removes construction cost, but runtime still pays for collision handling and its metadata.

Tessera moves the **search** into the compiler as well. It tries seeds, assigns keys to buckets, and finds one cyclic displacement per bucket so that the keys occupy exactly N slots with no collisions. The compiler emits only the answer: entries in slot order, one compact record per bucket, and a seed. There is no generic hashing fallback at lookup time.

The result is a fixed-address table designed for the query path, not for insertion:

- fixed-size `std::array` storage, usable in `.rodata` or as a `constexpr` object;
- compile-time lookup when the query is constant, and the same code for runtime queries;
- one hash, one seeded multiply, one bucket-word access, one folded Bloom test, and a full key check;
- every lookup still verifies the complete Key, so an absent Key can never return another Key’s value.

Tessera sits in the static perfect-hashing family next to [PTHash](https://arxiv.org/abs/2102.11686), [Frozen](https://github.com/serge-sans-paille/frozen), [PtrHash](https://arxiv.org/abs/2502.15539), and [static_maps](https://arxiv.org/abs/2602.22506). The [comparison](#comparison-with-other-static-maps) covers the API choices. The C++26 build path uses transient `std::vector` state and constexpr exceptions; persistent storage remains `std::array` (see [why `define_static_array` is not used](#cost-limits-and-c26-boundaries)).

## Quick start

### Requirements

| Requirement | Version / note |
|-------------|----------------|
| Language | C++26, including `__cpp_lib_constexpr_vector` and `__cpp_lib_constexpr_exceptions` |
| Compiler | GCC 16.2 verified locally; CI targets `ubuntu-26.04` with GCC 16. MSVC and Clang need P3372/P3068 support in their libraries. |
| CMake for the full project | 3.30 or newer (`cxx_std_26`) |
| Third-party runtime dependency | none; tests fetch GoogleTest, benchmarks fetch Google Benchmark, Frozen and `unordered_dense` |
| Demo | C++26 `std::print`; CMake adds `stdc++exp` for GCC and GNU-frontend Clang |
| Large tables | raise the compiler’s constant-evaluation budget; see [Cost, limits, and C++26 boundaries](#cost-limits-and-c26-boundaries) |

The map is usable without CMake: include `<tessera/tessera.hpp>` and compile as C++26. Earlier language modes cannot build the header because `make_map` is `consteval` and the builder relies on C++26 constexpr library support.

### First map

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <iostream>
#include <string_view>

using namespace std::literals;

// A fixed protocol vocabulary: status names used by a small HTTP client.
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
// Output:
// CREATED -> 201
// TEAPOT -> unknown
```

`make_map` is `consteval`, so the map exists only because this is a constant expression. It deduces `Key`, `Value`, and `N` from the `std::array`. A braced list cannot deduce `N`, so put the entries in an array first. Compile the file as C++26 (`g++ -std=c++26 example.cpp`); no extra library is needed because the example uses `std::cout`, not `std::print`.

With CMake, use Tessera as a subproject and link the exported interface target:

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/Tessera)
target_link_libraries(app PRIVATE tessera::tessera)
```

Or fetch it directly:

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

### Building from arrays

| Call | Notes |
|------|-------|
| `tessera::make_map(items)` | `items` is a `std::array<std::pair<Key, Value>, N>`; all template arguments are deduced |
| `tessera::make_map<Key, Value>(items)` | `N` is deduced, `Hash`/`KeyEqual` default |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | every policy explicit |
| `tessera::make_map(c_array)` | C array of `std::pair<Key, Value>`; `N` is deduced |
| `tessera::make_map<Key, Value>()` | empty map, `N == 0` |

The array is taken by value: an lvalue is copied into the compile-time call, while an rvalue can be moved. `std::to_array` is convenient for long lists or input generated by `#include`:

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <cstddef>
#include <iostream>
#include <string_view>

using namespace std::literals;

// Static MIME table: std::to_array supplies the pair type once.
constexpr auto mime_items = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"html", "text/html"},
    {"json", "application/json"},
    {"svg", "image/svg+xml"},
});
constexpr auto mime_types = tessera::make_map(mime_items);

// Entries from an externally generated C array, e.g. a config header.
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
// Output:
// application/json
// 65536
// true
```

`make_map` is consteval: a runtime-created `std::array` cannot be passed to it. Build fixed data at compile time; for dynamic data use a runtime container.

## Typical use cases

### Tables that exist entirely at compile time

Constants can be checked with `static_assert`; queries with constant keys are evaluated while compiling. This example turns a fixed HTTP-method enum into its wire name:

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
// Output:
// DELETE
```

### Runtime dispatch over a fixed vocabulary

Keys may be unknown until runtime as long as the key set is fixed at compile time. Lookup does not allocate or take a lock.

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
// Output:
// POST /users -> create_user (body limit 4096)
// DELETE /nope -> not_found
```

## Custom hash and equality

`constexpr_map` has two policy template parameters after `N`: `Hash` (default `default_hash<Key>`) and `KeyEqual` (default `std::equal_to<>`). Both must be default constructible and constexpr-callable. They are not stored in the map; pass them as template arguments to `make_map`. The example below maps HTTP header field names to their canonical spelling; RFC 9110 makes field names case-insensitive, so it supplies a case-insensitive hash and equality:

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

// RFC 9110 field names are case-insensitive; retain the canonical spelling.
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
// Output:
// Content-Type
// x-missing -> not found
```

- `Hash` is default-constructed and called with a `Key` (or an accepted `Query`). Its result must be convertible to `std::uint64_t`. If the result is already well dispersed, define `static constexpr bool is_avalanching = true;` to skip the extra MUM normalizer (a nested `is_avalanching` type tag is also recognized). Otherwise one MUM step is applied.
- `KeyEqual` is default-constructed and called as `KeyEqual{}(key, query)`. Use a transparent comparator to support extra query types.
- To customize hashing for a type, specialize `tessera::default_hash<Type>`. The generic template falls back to a constexpr `std::hash<Type>` specialization.
- Both policies are part of the type. Two maps with different policies have different types and do not compare with `operator==`.

## Design notes

### Types and constraints

`tessera::constexpr_map<Key, Value, N, Hash, KeyEqual>` is immutable. New instances are produced by `make_map`; there is no public converting constructor and no runtime construction path (copy/move construction is implicit). `N` is the exact number of entries.

| Property | Behavior |
|----------|----------|
| Entries | `N` unique Keys; duplicate Keys and equal 64-bit hashes are rejected |
| Supported Keys | integers, enums, `std::string`, `std::string_view`, and types usable by the chosen `Hash`/`KeyEqual` (by default types with a constexpr `std::hash`) |
| Lookup Query | `safe_query<Key, Query, Hash, KeyEqual>`; see below |
| Iteration | unspecified internal slot order, not insertion order |
| Mutation | none; `iterator` is `const_iterator` and `value_type` is exposed through const references |
| Allocation | none during lookup or runtime use; all arrays live inside the object |
| Layout determinism | the same key set and policies produce the same layout independent of input order |
| Copy | default copy/move construction and assignment; the layout is only built by `make_map` |

### Policies and query safety

`safe_query<Key, Query, Hash = default_hash<Key>, KeyEqual = std::equal_to<>>` is a public concept:

- `Hash{}` must be invocable with `const Query&` and produce something convertible to `std::uint64_t`; `KeyEqual{}` must be invocable with `(const Key&, const Query&)` and produce something convertible to `bool`.
- For arithmetic and enum keys, `Query` must be exactly the Key type. `safe_query<int, long long>` and `safe_query<int, double>` are false. Cast explicit arithmetic conversions before looking up.
- For non-arithmetic keys, `Query` may be another type when both policies accept it. This allows custom transparent lookups.
- For `std::string` and `std::string_view` keys, any `Query` convertible to `std::string_view` is accepted; string literals, `const char*`, `std::string`, and `std::string_view` interoperate.
- Nothrow is **not** required for a query to be accepted. It only controls the conditional `noexcept` of `find`; `noexcept(find(q))` is true exactly when both policy calls are non-throwing. `std::equal_to<int>` and comparisons of `std::string` with `const char*` are not noexcept, so requiring it would reject ordinary lookups.

There is no non-template `find(const Key&)` overload. Such an overload would still accept `find(1LL)` on an `int` key via an implicit conversion, which is exactly the hazard the arithmetic rule closes. `Query` is deduced as the exact argument type and constrained; pass `static_cast<Key>(...)` when a conversion is intended.

### The C++26 solver

`make_map` is `consteval`. Its builder uses transient `std::vector` arrays for hashes, bucket tables, placement and displacement search, then moves the result into the persistent `std::array` members. The allocation is gone before the constant expression returns; the map object contains only the solved layout.

1. **Hash once.** Every Key is hashed once to 64 bits through `Hash`. Seed retries reuse this array.
2. **Split and count.** For an odd 64-bit seed, `mixed = h * seed`. The high 32 bits select a bucket and the low 32 bits select a base. Keys are counting-sorted into buckets.
3. **Place largest buckets first.** A seed is rejected if two Keys in one bucket share a base. For each bucket, find a cyclic displacement `d` in `[0, N)` such that all of its `(base + d) mod N` slots are distinct and unoccupied. Singleton buckets use a successor disjoint-set structure to jump to the next free slot; multi-key buckets scan `d` from zero.
4. **Pack the answer.** If all buckets fit, entries are reordered into slot order and each displacement plus its bucket Bloom mask is packed into a bucket word. Otherwise the next deterministic seed is tried, up to 256 seeds.

When attempts run out, or when the first seed fails, construction throws `tessera::construction_error`. It distinguishes duplicate Keys from two distinct Keys sharing the same 64-bit hash. Because construction is a constant evaluation, a failed build is a compiler error; in C++26 the throw can also be caught inside a calling `consteval` function (see [Exceptions](#exceptions)).

### Runtime lookup and Bloom filtering

For a query with table hash `h`, the lookup is shown below as pseudocode (it is not a complete C++ program; the real implementation is `constexpr_map::find_index` in `include/tessera/tessera.hpp`):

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

`reduce32(x, N)` takes the top `log2(N)` bits when N is a power of two, and otherwise performs the Lemire fast-range reduction `floor(x * N / 2^32)`. There is no modulo instruction, probe loop, or second index array.

The Bloom bit is derived from the folded seeded product, **`high32(mixed) XOR low32(mixed)`**, not from the top of `mixed`. This matters for integer keys: their raw hash is identity, and for a power-of-two N the top bits of `mixed` are the bucket selector itself. Using those bits would make every Key in a bucket share a Bloom bit, so every absent query in a non-empty bucket would pass. Folding leaves `bucket bits XOR base bits`; since the solver requires distinct bases within a bucket, members differ. A query takes one seeded multiply and one XOR—no extra multiply.

The Bloom mask is the OR of one such bit per Key in the bucket. An empty bucket has mask zero and rejects every query. A false positive only causes one extra `entries_` access and a full key comparison; a false negative is impossible. The bucket word is still read before the Bloom test; a passing lookup reads `entries_` once.

### Layout and memory

| Part | Contents |
|------|----------|
| entries | `std::array<std::pair<Key, Value>, N>`, indexed directly by the solved slot |
| bucket words | N packed records: cyclic displacement plus Bloom mask |
| seed | the odd 64-bit multiplier selected at compile time |

For `N <= 65536`, a bucket word is `uint32_t`: `bit_width(N - 1)` displacement bits followed by a 16-bit Bloom mask. Above that it is `uint64_t` with a 32-bit Bloom mask. There are always N bucket words. `Hash` and `KeyEqual` are not stored in the layout; no per-policy state is stored.

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(constexpr_map)` is `sizeof(entries) + sizeof(bucket words) + 8` plus alignment padding, excluding any heap owned by Key/Value. There is no global rank array, empty slot, or side table.

### Cost, limits, and C++26 boundaries

- **Compile time is solving time.** One seed attempt is O(N); a multi-key bucket’s displacement scan is O(N) in the worst case. Larger tables consume constant-evaluation budget quickly. CMake raises the limit for tests and benchmarks (GCC `-fconstexpr-ops-limit=1000000000`, Clang `-fconstexpr-steps=1000000000`, MSVC `/constexpr:steps1000000000`); a consumer building large maps needs equivalent flags. Split very large maps across translation units.
- **`make_map` is compile-time only.** `consteval` enforces the design and ensures no runtime construction code path exists. It cannot build from runtime data or non-constant arguments.
- **C++26 constant evaluation still forbids persistent dynamic allocation.** `std::vector` is useful as transient builder state, but an owning `std::string` whose text is long enough to allocate cannot persist inside a `constexpr_map`; SSO-sized strings work, as do `std::string_view` keys into static storage. `std::unique_ptr`-style mapped values are likewise not constant-expression values. Use `string_view`, fixed-size strings, or a constexpr-friendly move-only type.
- **`std::define_static_array` is not used.** Its elements must be structural; `std::string`, `std::pair<std::string, int>`, and (at the time of writing) `std::string_view` are not all structural. Persistent memory is already the `std::array` members, so `define_static_array` would add span/pointer lifetime complexity without covering the main owning-string case. A future `string_view` structural proposal ([P4414](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/p4414r0.html)) may change that for non-owning keys only.
- **Compile-time exceptions are part of the model.** C++26 allows `throw`/`catch` during constant evaluation. A failed `make_map` or a missing `at()` inside a constant expression can be caught by a surrounding `consteval` function; if uncaught, it is a compiler error. At runtime, `at()` throws normally.
- **Hash quality matters.** Two different Keys with the same 64-bit table hash cannot be separated by changing the seed; construction fails with a `same 64-bit hash` diagnostic. A user-defined Key with the default hasher relies on a constexpr `std::hash` specialization with good distribution, or on a custom `Hash`.
- **Long-string hashing is out of line.** Strings longer than 16 bytes call a `noinline` helper so the common short-key path stays compact. Tables dominated by long string keys pay a call per lookup; this is a code-size trade-off.
- **Standard baseline.** The build requires C++26 and a standard library with constexpr `std::vector` ([P3372](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2024/p3372r2.html)), constexpr exceptions ([P3068](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2024/p3068r6.html)), and constexpr `std::out_of_range`/`std::logic_error`. GCC 16.2 with libstdc++ supports these; MSVC and Clang support must be checked before adding them to CI.

## Performance

The runtime lookup path is unchanged by the C++26 API redesign: one hash, one seeded multiply, one bucket-word load, the folded Bloom check, and an entry load on a passing filter. Measured on 2026-12-23 on an i7-4700MQ with GCC 16.2 and `-O2 -DNDEBUG`; the table compares the previous grouped-fingerprint backend with the current CHD backend in the same process, alternating order; values are medians in ns/query.

| N | Key | hit: old → new | miss: old → new |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

Hits improved by about **14%-41%** and misses by **26%-42%** in that comparison. Full data, object sizes, and rejected experiments are in [benchmarks/RESULTS.md](benchmarks/RESULTS.md) (Chinese); research notes are in [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md) (Chinese). These are local microbenchmarks on a shared CPU, not a blanket ranking against other libraries.

## API quick reference

`constexpr_map` is the only public container type; the two exception classes and the policy customization points (`default_hash`, `safe_query`) complete the public surface.

The blocks in this section are declaration summaries, not standalone programs. Complete runnable programs appear in [Quick start](#quick-start) and [Typical use cases](#typical-use-cases).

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

There is no public converting constructor. Use `make_map`; it is the only way to create a new `constexpr_map` (copy/move construction and assignment are implicit). For an empty map write `make_map<Key, Value>()`; with custom policies pass them explicitly after `N`, or specify them on zero-argument `make_map<Key, Value, Hash, KeyEqual>()`.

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

`begin()`/`end()` traverse the map in an unspecified internal order, not insertion order; content-equal maps can iterate differently. There is no insertion, erase, rehash, or mutable iterator.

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

`contains` returns `find(query) != end()`; `count` returns 0 or 1; `find` returns `end()` for an absent query. `at` throws `tessera::out_of_range` (derived from `std::out_of_range`) when the query is absent. There is no `operator[]`: a missing key never default-inserts, and there is no unchecked access path. There is no separate non-template Key overload; see [Policies and query safety](#policies-and-query-safety).

### Equality

`operator==` compares the key/value mapping through the map’s `KeyEqual` policy and does not require equal slot layouts. It is available when `Value` supports `==`.

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <iostream>
#include <string_view>

using namespace std::literals;

// Two independently listed method tables: order differs, mapping is identical.
constexpr auto a = tessera::make_map(std::array{
    std::pair{"GET"sv, 1}, std::pair{"POST"sv, 2}});
constexpr auto b = tessera::make_map(std::array{
    std::pair{"POST"sv, 2}, std::pair{"GET"sv, 1}});
static_assert(a == b);

int main() {
    std::cout << (a == b ? "same mapping\n" : "different mapping\n");
}
// Output:
// same mapping
```

### Exceptions

| Type | Base | Thrown by |
|------|------|-----------|
| `tessera::construction_error` | `std::logic_error` | failed `make_map`: duplicate key, equal 64-bit hash, or seed budget exhausted |
| `tessera::out_of_range` | `std::out_of_range` | `at()` for an absent query |

In C++26 both can be used in constant evaluation. The complete program below catches a missing key twice: first during compilation inside a `consteval` helper, then at runtime:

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
// Output:
// out_of_range: tessera::constexpr_map::at: key not found
```

If uncaught, the failed constant evaluation is a compiler error (with the exception message in the diagnostic). At runtime the same exceptions are thrown normally.

## Common pitfalls

1. **C++26 compiler support is mandatory.** The header is not C++23-compatible because `make_map` is `consteval` and the builder needs transient constexpr containers and constexpr exceptions. CMake requires 3.30+ for `cxx_std_26`.
2. **A braced list cannot be a `make_map` argument.** Put entries in a `std::array` (or C array); `N` then comes from the array. `std::to_array` is handy for long lists or generated tables.
3. **`make_map` has no runtime form.** The array must be a constant expression. Its element type must be constant-expression-friendly; long owned `std::string` values and `std::unique_ptr` values cannot persist in a C++26 constant expression.
4. **Arithmetic and enum keys do not accept other numeric query types.** `map<int, ...>.find(1LL)` is rejected at compile time; cast explicitly. Do not add a convenience `const Key&` overload outside the library—it would reintroduce the implicit conversion.
5. **Use `at` for checked access.** There is no `operator[]`; a missing key throws `out_of_range` in `at`, or returns `end()` in `find`.
6. **A `string_view` key does not own its characters.** The `constexpr_map` stores the view and compares it on lookup, so the referenced text must outlive every use. Literals, static storage, and buffers with matching lifetime are safe; use `std::string` keys only when they stay within constant-expression limits.
7. **Different keys must not share a 64-bit table hash.** The builder reports `construction_error`; duplicate keys are reported separately. With the default hasher, provide a well-distributed constexpr `std::hash` specialization or a custom `Hash`.
8. **`N` is part of the type.** There is no grow/shrink operation. `constexpr_map<K, V, 3>` and `constexpr_map<K, V, 4>` are unrelated types.
9. **Iteration order is not part of the API.** It is an internal slot order, not insertion order; do not rely on it even though `operator==` treats maps with the same mapping as equal.
10. **Large tables need a constant-evaluation budget.** Raise `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps` as needed and split very large maps into separate translation units.

## Building and testing

Requires CMake >= 3.30 and a C++26 compiler with the features listed above. Test dependencies are pinned and fetched by SHA256.

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

Options: `TESSERA_BUILD_TESTS` (ON by default), `TESSERA_BUILD_DEMO` (ON), and `TESSERA_BUILD_BENCHMARKS` (OFF). Benchmark sizes are selected with `TESSERA_BENCHMARK_SIZES` and `TESSERA_SCENARIO_SIZES`:

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) targets Ubuntu 26.04 with GCC 16 (`g++-16`): tests, demo, and a Google Benchmark smoke job. MSVC and Clang are not in the matrix until their standard libraries provide constexpr exceptions and constexpr containers. The tests cover constexpr and runtime lookup, compile-time catch of missing `at()` and construction errors, duplicate keys and hash-collision diagnostics, policies and transparent queries, rejected arithmetic queries, Bloom filtering for small integer keys, `std::string_view`/`std::string` keys, move-only mapped values, byte-wise string hash/equality checks, and lookup coverage of every slot. `xmake.lua` is available for quick local iteration; CMake is the canonical entry point.

The benchmark record is [benchmarks/RESULTS.md](benchmarks/RESULTS.md), with a research note in [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md); both are historical Chinese notes from the C++23 CHD / Fredman comparisons.

## Comparison with other static maps

| | **Tessera** | [Frozen](https://github.com/serge-sans-paille/frozen) | [static_maps](https://arxiv.org/abs/2602.22506) |
|---|---|---|---|
| Hash scheme | CHD bucket displacements | CHD-style parallel perfect hash | Fredman primary + secondary tables |
| Persistent storage | `std::array` members | fixed arrays | `RaggedArray` |
| Construction | `consteval make_map(std::array)`, C++26 | `constexpr` constructors + `make_unordered_map`, C++14 | factory + constructors, C++23 |
| Policies | `Hash`, `KeyEqual` templates | hasher (`elsa`) + equality templates | configurable size/space/salt; not full `std::unordered_map` optional parameters |
| Lookup keys | Key or transparent Query via `safe_query` | templated key types + comparator | `std::unordered_map`-like |
| `operator[]` | intentionally absent | absent | present (drop-in API) |
| Mapped values | immutable | mutable when map is non-const | mutable |
| Exceptions | derive from standard types; usable at compile time | configurable throw/abort | not discussed |

Tessera keeps the factory style and compile-time construction of these libraries but uses CHD (one seeded multiply and a bucket word per N), keeps `std::array` storage, and chooses a smaller read-only surface: no `operator[]`, no allocator, no runtime construction. `static_maps` is optimized for scale and a `std::unordered_map`-shaped API; Frozen targets older standards and offers mutable mapped values. This library is intentionally C++26-dependent to keep the builder and error model simpler.

## Project layout

```text
include/tessera/tessera.hpp   the single-header library
src/main.cpp                  std::print demo (direct factory + C++26 catch example)
tests/tessera_tests.cpp       GoogleTest suite and compile-time assertions
benchmarks/                   synthetic and workload-shaped benchmarks, RESULTS.md
docs/                         compile-time perfect-hash research note
CMakeLists.txt                CMake build, CTest, and benchmark targets
xmake.lua                     optional local iteration build
```

## License

MIT License. See [LICENSE](LICENSE).
