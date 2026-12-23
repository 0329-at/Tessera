# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++23, header-only **compile-time minimal perfect hash map**. For a fixed key set, the compiler searches for a seed and solves bucket displacements until every key has its own slot. Runtime lookup merely executes the solved layout:

```
hash -> one 64-bit seed multiply -> bucket word -> Bloom bit -> entries_[slot] -> full Key check
```

There is no probe loop, auxiliary rank table, empty slot, or runtime allocation. The namespace is `tessera`; the container is `tessera::map`.

This guide starts with usage and the design behind it. The [API quick reference](#api-quick-reference) lists the public surface without repeating every overload.

## Contents

- [Why it exists](#why-it-exists)
- [Quick start](#quick-start)
  - [Installation](#installation)
  - [First example](#first-example)
  - [Requirements](#requirements)
- [Typical use cases](#typical-use-cases)
- [Design notes](#design-notes)
  - [Types and constraints](#types-and-constraints)
  - [The compile-time solver](#the-compile-time-solver)
  - [Runtime lookup](#runtime-lookup)
  - [Layout and memory](#layout-and-memory)
  - [Cost and limits](#cost-and-limits)
- [Performance](#performance)
- [API quick reference](#api-quick-reference)
  - [Construction](#construction)
  - [Capacity and iteration](#capacity-and-iteration)
  - [Lookup](#lookup)
  - [Equality](#equality)
- [Common pitfalls](#common-pitfalls)
- [Building and testing](#building-and-testing)
- [Project layout](#project-layout)
- [Trade-offs and related work](#trade-offs-and-related-work)
- [License](#license)

## Why it exists

A `constexpr` container normally means the same hash table algorithm is evaluated at compile time and its arrays are frozen. That removes construction, but runtime still pays for collision handling and its metadata.

Tessera moves the **search** into the compiler too. It tries seeds, assigns keys to buckets, and finds one cyclic displacement per bucket so that the keys occupy exactly N slots with no collisions. The compiler emits only the answer: the entries, one compact record per bucket, and a seed. There is no generic hashing fallback at lookup time.

The result is a fixed-address table designed for the query path, not for insertion:

- fixed-size storage, usable in `.rodata` or as a `constexpr` object;
- compile-time lookup when the query is constant, and the same code for runtime queries;
- one table access for the bucket record and one for the entry, plus a Bloom-filter test that lets most absent keys skip the entry access;
- every lookup still verifies the complete Key, so an absent Key can never return another Key's value.

This places Tessera in the static perfect-hashing family, next to [PTHash](https://arxiv.org/abs/2102.11686), [Frozen](https://github.com/serge-sans-paille/frozen), [PtrHash](https://arxiv.org/abs/2502.15539), and [static_maps](https://arxiv.org/abs/2602.22506). Choices and differences are summarized under [Trade-offs and related work](#trade-offs-and-related-work).

## Quick start

### Installation

Tessera is a single header. Add `include` to the include path and include `<tessera/tessera.hpp>`.

With CMake, use it as a subproject and link the exported interface target:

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

With xmake, add the include directory:

```lua
add_includedirs("path/to/Tessera/include", { public = true })
```

There is no packaged install target; the header is the library.

### First example

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});

static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());
static_assert(http.contains("CREATED"sv));
```

The map is built during constant evaluation because `http` is `constexpr`. The same factory and lookup functions also work at runtime; the map itself never changes.

### Requirements

| Requirement | Version / note |
|-------------|----------------|
| Language | C++23 |
| Compilers tested by CI | GCC 14, Clang 18, MSVC on `windows-latest` |
| CMake for the test build | 3.28 or newer |
| Third-party runtime dependency | none; tests fetch GoogleTest, benchmarks fetch Google Benchmark, Frozen and `unordered_dense` |
| Demo | C++23 `std::print`; CMake adds `stdc++exp` for GCC and GNU-frontend Clang |
| Large tables | raise the compiler's constant-evaluation budget; see [Cost and limits](#cost-and-limits) |

The map is usable without CMake or any package manager—only the header and a C++23 compiler are needed.

## Typical use cases

### Tables that exist entirely at compile time

Constants can be checked with `static_assert`; queries with constant keys are evaluated while compiling.

```cpp
constexpr auto limits = tessera::make_map<std::string_view, int>(
    {"request", 1024}, {"response", 4096}, {"event", 512});

static_assert(limits.at("response"sv) == 4096);
static_assert(limits.find("unknown"sv) == limits.end());
```

### Runtime dispatch over a fixed vocabulary

Keys may be unknown until runtime as long as the key set is fixed at compile time. A lookup does not allocate or take a lock.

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

### One map, no configuration

`Key`, `Value`, and `N` are the only template arguments. Hashing, equality, probe layout, memory layout, and the table seed are chosen by the library. A key type needs only a `constexpr` `std::hash` specialization (or one of the built-in types) and equality; there is no hasher, comparator, allocator, or tuning parameter to supply.

## Design notes

### Types and constraints

`tessera::map<Key, Value, N>` is immutable and has no default constructor. `N` is the exact number of entries. Its storage is private; construct instances with `make_map`.

| Property | Behavior |
|----------|----------|
| Entries | `N` unique Keys; duplicate Keys are rejected |
| Supported Keys | integers, enums, `std::string`, `std::string_view`, and types with a constexpr `std::hash` |
| Lookup Query | the Key itself; for string keys, any type convertible to `std::string_view` |
| Iteration | unspecified internal order (currently perfect-hash slot order), not insertion order |
| Mutation | none; `iterator` is `const_iterator` |
| Allocation | none during lookup or runtime construction; all arrays live inside the object |
| Layout determinism | the same key set produces the same layout independent of input order |
| Copy | default copy/move semantics; copy an existing map to keep the same layout |

### The compile-time solver

Let `h` be the 64-bit table hash of a Key and let `seed_` be an odd 64-bit multiplier.

1. **Hash once.** Every Key is hashed once to 64 bits; seed retries reuse that array.
2. **Split and count.** For a seed attempt, `mixed = h * seed_`. The high 32 bits select a bucket and the low 32 bits select a base. Keys are counting-sorted into buckets.
3. **Place largest buckets first.** A seed is rejected if two Keys in one bucket share a base. For each bucket, find a cyclic displacement `d` in `[0, N)` such that all of its `(base + d) mod N` slots are distinct and unoccupied. Singleton buckets use a successor disjoint-set structure to jump to the next free slot; multi-key buckets scan `d` from zero.
4. **Pack the answer.** If all buckets fit, entries are reordered into slot order and each displacement plus its bucket Bloom mask is packed into a bucket word. Otherwise the next deterministic seed is tried, up to 256 seeds.

If the first seed fails, the builder distinguishes a duplicate Key from two distinct Keys sharing one 64-bit hash and reports either as `tessera::construction_error` (derived from `std::logic_error`; a compile error inside a constant expression).

The solver's working arrays are only alive during constant evaluation. The stored map contains only the solved layout.

### Runtime lookup

For a query with table hash `h`:

```cpp
mixed  = h * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (Bloom bit for folded(mixed) is absent from word) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

`reduce32(x, N)` takes the top `log2(N)` bits when N is a power of two, and otherwise performs the Lemire fast-range reduction `floor(x * N / 2^32)`. There is no modulo instruction, probe loop, or second index array.

The Bloom bit is taken from the top bits of `high32(mixed) XOR low32(mixed)`. Folding the two lanes is essential for small integer keys: their raw table hash has zero high bits, and the bucket selector already consumes the high half, so neither the raw hash nor the high half alone can distinguish keys in a bucket. The mask is the OR of one such bit for every Key in the bucket. An empty bucket has mask zero and can never let a query through. A false positive only causes one extra `entries_` access and a full Key comparison; a false negative is impossible. Relative to an unguarded minimal perfect hash, this is what lets an absent query usually avoid the entry access.

### Layout and memory

The layout is private. For explanation, its three parts are:

| Part | Contents |
|------|----------|
| entries | `std::array<std::pair<Key, Value>, N>`, indexed directly by the solved slot |
| bucket words | N packed records: cyclic displacement plus Bloom mask |
| seed | the odd 64-bit multiplier selected at compile time |

For `N <= 65536`, a bucket word is `uint32_t`: `bit_width(N - 1)` displacement bits followed by a 16-bit Bloom mask. Above that, it becomes `uint64_t` with a 32-bit Bloom mask. There are always `N` bucket words.

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(map)` is `sizeof(entries) + sizeof(bucket words) + 8` plus alignment padding, excluding any heap owned by Key/Value. There is no global rank array, no empty slot, and no side table. Even the per-bucket metadata is read only once: the same word supplies the displacement and the Bloom filter.

### Cost and limits

- **Compile time is solving time.** One seed attempt is O(N); a multi-key bucket's displacement scan is O(N) per bucket in the worst case, so a table can take O(N²) attempts in the worst case. On the development machine (i7-4700MQ, GCC 16.2, `-O2 -DNDEBUG`), a single N=16384 table takes about 28 seconds. Use separate translation units for several large tables.
- **Constant-evaluation budgets.** CMake raises them for tests and benchmarks: GCC `-fconstexpr-ops-limit=1000000000`, Clang `-fconstexpr-steps=1000000000`, MSVC `/constexpr:steps1000000000`. A consumer that builds large maps needs equivalent flags.
- **Compile-time lookup is not guaranteed.** A runtime query still hashes and verifies the full Key. Only a constant query can be folded by the compiler.
- **Hash quality matters.** Two different Keys with the same 64-bit table hash cannot be separated by changing the seed; construction fails with a `same 64-bit hash` diagnostic. A user-defined Key relies on a constexpr `std::hash` specialization with good distribution.
- **Long-string hashing is out of line.** Strings longer than 16 bytes call a `noinline` helper so that the common short-key lookup path stays compact. Tables dominated by long string keys pay a call per lookup; this is a deliberate code-size trade-off.
- **Constant-evaluation failure is a compile error.** In a constant expression, a missing `at()` or an invalid construction cannot throw a catchable exception; the compiler rejects that evaluation. The exception classes are for runtime use.
- **Standard baseline.** The library is C++23. It does not rely on C++26 constexpr exceptions or persistent constexpr allocation; GCC 16.2 still rejects persistent constexpr `std::vector` allocations.

## Performance

Measured on 2026-12-23 on an i7-4700MQ with GCC 16.2 and `-O2 -DNDEBUG`. The table compares the previous grouped-fingerprint backend with the current backend in the same process, alternating order; values are medians in ns/query.

| N | Key | hit: old → new | miss: old → new |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

Hits improve by about **14%-41%** and misses by **26%-42%**. Full data, object sizes, and rejected experiments are in [benchmarks/RESULTS.md](benchmarks/RESULTS.md) (Chinese); research notes are in [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md) (Chinese). These are local microbenchmarks on a shared CPU, not a blanket ranking against other libraries.

The integer keys in this table are random 64-bit values, so their Bloom bits were already spread. The later Bloom correction for small consecutive integers does not change these measurements; it makes absent small-integer queries skip the entry comparison as well.

## API quick reference

`map` is the only public type besides the two exception classes. All lookup and access functions are `const`; `const_iterator` is the iterator type of the underlying `std::array<value_type, N>`.

### Construction

```cpp
template <class Key, class Value, std::size_t N>
class tessera::map;

// 0 entries
template <class Key, class Value>
constexpr auto make_map() -> map<Key, Value, 0>;

// 1-32 explicitly typed braced entries (one overload per arity)
template <class Key, class Value>
constexpr auto make_map(/* 1-32 braced entries */)
    -> map<Key, Value, /*arity*/>;

// C array or std::array of std::pair<Key, Value>
template <class Key, class Value, std::size_t N>
constexpr auto make_map(const std::pair<Key, Value> (&items)[N])
    -> map<Key, Value, N>;

template <class Key, class Value, std::size_t N>
constexpr auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> map<Key, Value, N>;
```

C arrays are copied; `std::array` is passed by value, so lvalues are copied and rvalues moved. A pre-built `std::pair` cannot be passed as a braced argument; write explicit `{Key, Value}` entries or pass an array. `map` has no public constructor: all instances come from `make_map`.

Braced-entry calls must name `<Key, Value>` explicitly: a braced list cannot deduce template arguments, so CTAD works only on the array overloads. The 32 braced arities are written out because C++ cannot deduce a parameter pack from a braced list; pass a `std::array` or C array for larger tables or pre-built `std::pair` entries.

```cpp
constexpr auto one = tessera::make_map<int, int>({1, 10});
constexpr std::array two_items{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto two = tessera::make_map(two_items);
constexpr auto empty = tessera::make_map<int, int>();
```

### Capacity and iteration

```cpp
static constexpr size_type size() noexcept;     // == N
static constexpr bool empty() noexcept;         // N == 0
constexpr const_iterator begin() const noexcept; // also end
constexpr const_iterator cbegin() const noexcept; // also cend
```

`begin()` and `end()` traverse the map in an unspecified internal order (currently slot order), not insertion order; two maps with equal contents can iterate differently. There is no insertion, erase, rehash, or mutable iterator.

### Lookup

```cpp
template <class Query>  // Key itself, or a string_view-convertible query for string keys
constexpr const_iterator find(const Query& query) const noexcept(...);
template <class Query>
constexpr bool contains(const Query& query) const noexcept(...);
template <class Query>
constexpr size_type count(const Query& query) const noexcept(...);
template <class Query>
constexpr const Value& at(const Query& query) const;
```

`Query` is always accepted when it is the Key itself. For `std::string` and `std::string_view` keys it may also be any type convertible to `std::string_view`, so string literals, `const char*`, `std::string`, and `std::string_view` work interchangeably. Other implicit conversions are rejected at compile time: for example, a map<int, ...> does not accept `find(1LL)`. Cast explicitly when an arithmetic conversion is intended; this keeps the hashed value and the compared value identical.

`contains` returns `find(key) != end()`; `count` returns 0 or 1; `find` returns `end()` for an absent query. `at` throws `tessera::out_of_range` (derived from `std::out_of_range`) when the query is absent. There is no `operator[]`: a missing key never default-inserts, and there is no unchecked access path.

```cpp
constexpr auto found = table.find(query);
constexpr bool present = table.contains(query);
constexpr auto n = table.count(query);          // 0 or 1
constexpr const Value& v = table.at(query);     // throws tessera::out_of_range
```

### Equality

`operator==` compares the key/value mapping and does not require equal slot layouts:

```cpp
constexpr auto a = tessera::make_map<int, int>({1, 10}, {2, 20});
constexpr auto b = tessera::make_map<int, int>({2, 20}, {1, 10});
static_assert(a == b);
```

## Common pitfalls

1. **Large maps need a constant-evaluation budget.** N=16384 is not free (about 28 seconds here), and the default compiler limits are lower than the ones CMake uses for tests. Split large maps into separate translation units and raise `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps` as needed.
2. **Different keys must not share a 64-bit table hash.** The builder reports `tessera::construction_error` (or a compile error inside `constexpr`); duplicate keys are reported separately. For a user-defined key, provide a well-distributed constexpr `std::hash` specialization and `operator==`.
3. **A `string_view` key does not own its characters.** The map stores the view and compares it on lookup, so the referenced text must outlive every use of the map. String literals, static storage, and buffers with matching scope are safe; use `std::string` keys when the map must own the text.
4. **`at()` in a constant evaluation is not catchable.** If a query is absent while building a `constexpr` value, compilation fails when that branch is reached; there is no compile-time `try/catch`. Runtime `at()` throws `tessera::out_of_range`, which derives from `std::out_of_range`.
5. **`N` is part of the type.** There is no grow/shrink operation. `map<K, V, 3>` and `map<K, V, 4>` are unrelated types.
6. **Iteration order is not part of the API.** It is an internal slot order, not insertion order; do not rely on it even though `operator==` treats maps with the same mapping as equal.

## Building and testing

Requires CMake >= 3.28 for the full project. Test dependencies are pinned and fetched by SHA256.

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

[CI](.github/workflows/ci.yml) runs GCC 14 and Clang 18 tests on Ubuntu, MSVC tests and demo on Windows, and a Google Benchmark smoke job. The tests cover constexpr and runtime lookup, 1-32 braced entries, arrays and empty maps, duplicate keys, hash-collision diagnostics, standard exception bases, transparent string queries, rejected narrowing queries, Bloom rejection for small integer keys, owning `std::string`, move-only values, byte-wise long-string hashing, and lookup coverage of every slot. `xmake.lua` is available for quick local iteration; CMake is the canonical entry point.

The benchmark record is [benchmarks/RESULTS.md](benchmarks/RESULTS.md), with a research note in [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md); both are currently in Chinese.

## Project layout

```text
include/tessera/tessera.hpp   the single-header library
src/main.cpp                  std::print demo
tests/tessera_tests.cpp       GoogleTest suite and compile-time assertions
benchmarks/                   synthetic and workload-shaped benchmarks, RESULTS.md
docs/                         compile-time perfect-hash research note
CMakeLists.txt                CMake build, CTest, and benchmark targets
xmake.lua                     optional local iteration build
```

## Trade-offs and related work

- **CHD family, single level.** The solver uses buckets, largest-first placement, and cyclic displacements. Unlike compressed CHD layouts, Tessera keeps no rank bitvector, secondary displacement, or compressed pilot table. A bucket word and the slot array are the complete runtime layout.
- **Keys are always stored and verified.** [static_maps](https://arxiv.org/abs/2602.22506) includes faster variants without Keys, but those can return another Key's value for an absent Key. Tessera does not trade correctness for lookup speed.
- **No dynamic container surface.** There is no growth, tombstone, rehash, allocator, ordered index, or runtime configuration. For dynamic workloads use a runtime hash table; for a fixed vocabulary let the compiler solve the layout.
- **Fixed hashing, no policy templates.** Unlike `std::unordered_map`, `map` has no `Hash`, `KeyEqual`, or allocator parameters. A key type needs only a constexpr `std::hash` specialization and `operator==`; everything else is internal by design.
- **Related implementations.** [Frozen](https://github.com/serge-sans-paille/frozen) and [Rust phf](https://github.com/rust-phf/rust-phf) are compile-time hash maps with different bucket/displacement and policy trade-offs; [PTHash](https://arxiv.org/abs/2102.11686) and [PtrHash](https://arxiv.org/abs/2502.15539) are static MPHF libraries focused on scale and memory. More designs are surveyed in [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536).

## License

MIT License. See [LICENSE](LICENSE).
