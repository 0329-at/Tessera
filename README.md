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
  - [Prehashed lookup](#prehashed-lookup)
  - [Policies and equality](#policies-and-equality)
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

// Repeated queries can reuse a prehashed token; the full Key is still checked.
constexpr auto not_found_hash = http.hash_for("NOT FOUND"sv);
static_assert(http.at("NOT FOUND"sv, not_found_hash) == 404);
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

### A map as a non-type template parameter

When Key and Value are structural types, the map itself can be a template argument. Compile-time code can then index the same solved map without naming it globally.

```cpp
inline constexpr auto route_ids = tessera::make_map<int, int>(
    {1, 100}, {2, 101}, {4, 104}, {5, 105});

template <auto Routes>
consteval int route_id(int path)
{
    const auto it = Routes.find(path);
    return it == Routes.end() ? -1 : it->second;
}

static_assert(route_id<route_ids>(4) == 104);
static_assert(route_id<route_ids>(9) == -1);
```

### Cached prehashed queries

For a hot query whose hash is expensive, cache `hash_for(query)` and pass the opaque token to the lookup. The token saves the user hash only; bucket solving, Bloom filtering, and Key verification still happen.

```cpp
constexpr auto token = routes.hash_for("/health"sv);
static_assert(routes.contains("/health"sv, token));
```

## Design notes

### Types and constraints

`tessera::map<Key, Value, N, Hash, Equal>` is immutable and has no default constructor. `N` is the exact number of entries.

| Property | Behavior |
|----------|----------|
| Entries | `N` unique Keys; duplicate Keys are rejected |
| Iteration | perfect-hash slot order, not insertion order; may differ for a different key set |
| Mutation | none; `iterator` is `const_iterator` |
| Storage | three public data members: `entries_`, `bucket_words_`, `seed_` |
| Allocation | none during lookup or runtime construction; all arrays live inside the object |
| NTTP | usable as `template<auto Map>` when Key and Value are structural |
| Layout determinism | the same key set and policies produce the same layout independent of input order |

The public data members exist because a structural type must expose its data. Construct instances with `make_map` and treat those members as read-only implementation details.

### The compile-time solver

Let `h` be the 64-bit table hash of a Key and let `seed_` be an odd 64-bit multiplier.

1. **Hash once.** Every Key is hashed once to 64 bits; seed retries reuse that array.
2. **Split and count.** For a seed attempt, `mixed = h * seed_`. The high 32 bits select a bucket and the low 32 bits select a base. Keys are counting-sorted into buckets.
3. **Place largest buckets first.** A seed is rejected if two Keys in one bucket share a base. For each bucket, find a cyclic displacement `d` in `[0, N)` such that all of its `(base + d) mod N` slots are distinct and unoccupied. Singleton buckets use a successor disjoint-set structure to jump to the next free slot; multi-key buckets scan `d` from zero.
4. **Pack the answer.** If all buckets fit, entries are reordered into slot order and each displacement plus its bucket Bloom mask is packed into a bucket word. Otherwise the next deterministic seed is tried, up to 256 seeds.

If the first seed fails, the builder distinguishes a duplicate Key from two distinct Keys sharing one 64-bit hash and reports either as `tessera::construction_error` (a compile error inside a constant expression).

The solver's working arrays are only alive during constant evaluation. The stored map contains only the solved layout.

### Runtime lookup

For a query with table hash `h`:

```cpp
mixed  = h * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (Bloom bit for h is absent from word) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

`reduce32(x, N)` takes the top `log2(N)` bits when N is a power of two, and otherwise performs the Lemire fast-range reduction `floor(x * N / 2^32)`. There is no modulo instruction, probe loop, or second index array.

The Bloom mask is the OR of one hash-derived bit for every Key in the bucket. An empty bucket has mask zero and can never let a query through. A false positive only causes one extra `entries_` access and a full Key comparison; a false negative is impossible. Relative to an unguarded minimal perfect hash, this is what lets an absent query usually avoid the entry access.

### Layout and memory

| Member | Contents |
|--------|----------|
| `entries_` | `std::array<std::pair<Key, Value>, N>`, indexed directly by the solved slot |
| `bucket_words_` | N packed records: cyclic displacement plus Bloom mask |
| `seed_` | the odd 64-bit multiplier selected at compile time |

For `N <= 65536`, a bucket word is `uint32_t`: `bit_width(N - 1)` displacement bits followed by a 16-bit Bloom mask. Above that, it becomes `uint64_t` with a 32-bit Bloom mask. `bucket_count()` is always `N`.

```text
bucket word, N <= 65536:  [ displacement (<= 16 bits) | Bloom mask (16 bits) ]
bucket word, N >  65536:  [ displacement (up to 32 bits) | Bloom mask (32 bits) ]
```

`sizeof(map)` is `sizeof(entries_) + sizeof(bucket_words_) + 8` plus alignment padding, excluding any heap owned by Key/Value. There is no global rank array, no empty slot, and no side table. Even the per-bucket metadata is read only once: the same word supplies the displacement and the Bloom filter.

### Cost and limits

- **Compile time is solving time.** One seed attempt is O(N); a multi-key bucket's displacement scan is O(N) per bucket in the worst case, so a table can take O(N²) attempts in the worst case. On the development machine (i7-4700MQ, GCC 16.2, `-O2 -DNDEBUG`), a single N=16384 table takes about 28 seconds. Use separate translation units for several large tables.
- **Constant-evaluation budgets.** CMake raises them for tests and benchmarks: GCC `-fconstexpr-ops-limit=1000000000`, Clang `-fconstexpr-steps=1000000000`, MSVC `/constexpr:steps1000000000`. A consumer that builds large maps needs equivalent flags.
- **Compile-time lookup is not guaranteed.** A runtime query still hashes and verifies the full Key. Only a constant query can be folded by the compiler.
- **Hash quality matters.** Two different Keys with the same 64-bit table hash cannot be separated by changing the seed; construction fails with a `same 64-bit hash` diagnostic. Constant hashers are rejected rather than falling back to a runtime-probing table.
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

## API quick reference

`map` is the only container. All lookup and access functions are `const`; `const_iterator` is the iterator type of the underlying `std::array<value_type, N>`.

### Construction

```cpp
// 0 entries
template <class Key, class Value, class Hash = ..., class Equal = ...>
constexpr auto make_map() -> map<Key, Value, 0, Hash, Equal>;

// 1-32 explicitly typed braced entries (one overload per arity)
template <class Key, class Value, class Hash = ..., class Equal = ...>
constexpr auto make_map(/* 1-32 braced entries */)
    -> map<Key, Value, /*arity*/, Hash, Equal>;

// C array or std::array of std::pair<Key, Value>
template <class Key, class Value, class Hash = ..., class Equal = ...,
          std::size_t N>
constexpr auto make_map(const std::pair<Key, Value> (&items)[N])
    -> map<Key, Value, N, Hash, Equal>;

template <class Key, class Value, class Hash = ..., class Equal = ...,
          std::size_t N>
constexpr auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> map<Key, Value, N, Hash, Equal>;
```

C arrays are copied; std::array is passed by value, so lvalues are copied and rvalues moved. A pre-built `std::pair` cannot be passed as a braced argument; write explicit `{Key, Value}` entries or pass an array. Custom policies go after Key and Value:

```cpp
auto table = tessera::make_map<Key, Value, MyHash, MyEqual>(items);
```

`map` also has a public constructor taking its three solved arrays. That constructor is an implementation detail of `make_map`; users do not construct the arrays by hand.

### Capacity and iteration

```cpp
static constexpr size_type size() noexcept;          // == N
static constexpr bool empty() noexcept;              // N == 0
static constexpr size_type bucket_count() noexcept;  // == N
constexpr const_iterator begin() const noexcept;
constexpr const_iterator end() const noexcept;       // plus cbegin/cend
```

`begin()` and `end()` traverse `entries_` in slot order. There is no insertion, erase, rehash, or mutable iterator.

### Lookup

```cpp
constexpr const_iterator find(const key_type& key) const noexcept(...);

template <class Query>
constexpr const_iterator find(const Query& query) const noexcept(...);  // heterogeneous

constexpr bool contains(const key_type& key) const noexcept(...);
constexpr size_type count(const key_type& key) const noexcept(...);
constexpr const Value& at(const key_type& key) const;

constexpr const Value& operator[](const key_type& key) const noexcept(...);
```

`contains` returns `find(key) != end()`; `count` returns 0 or 1. `at` throws `tessera::out_of_range` when the Key is absent. `operator[]` requires the Key to be present; for an absent Key it is undefined behavior—it does not insert.

The `find`, `contains`, `count`, and `at` overload families also accept a transparent Query when the Hash and Equal policies accept it. The exception is `operator[]`, which has only the `key_type` overload.

```cpp
constexpr auto found = table.find(query);       // key or transparent Query
constexpr bool present = table.contains(query); // same overload set
constexpr auto n = table.count(query);          // 0 or 1
constexpr const Value& v = table.at(query);     // throws out_of_range
```

### Prehashed lookup

```cpp
template <class Query>
static constexpr hashed_key hash_for(const Query& query) noexcept(...);
```

`hashed_key` is an 8-byte opaque type; it cannot be constructed from an integer. Pass it after the Query to `find`, `contains`, `count`, or `at`:

```cpp
const auto token = table.hash_for(query);
auto it = table.find(query, token);
```

The token caches the user hash only. The seed multiply, bucket lookup, Bloom filter, and full Key verification still run. The precondition is that the token came from `hash_for` on an equal query for a map with the same Key, Hash, and N. A wrong token can only cause a miss; it cannot return an entry whose stored Key differs from the query. `operator[]` has no token overload.

### Policies and equality

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
class tessera::map;
```

`Hash` and `Equal` must be empty, default-constructible, and `noexcept`-invocable for every accepted Query. The default Hash supports integers, enums, `std::string_view`, and `std::string`; other types fall back to `std::hash` (whose constexpr availability is implementation-defined). Default integer and enum hashes go straight into the seed multiply. A custom Hash that returns at least 64 bits and already avalanches can set `static constexpr bool is_avalanching = true` or `using is_avalanching = void;` to skip one MUM normalization.

`operator==` compares the key/value mapping and does not require equal slot layouts:

```cpp
constexpr auto a = tessera::make_map<int, int>({1, 10}, {2, 20});
constexpr auto b = tessera::make_map<int, int>({2, 20}, {1, 10});
static_assert(a == b);
```

## Common pitfalls

1. **Large maps need a constant-evaluation budget.** N=16384 is not free (about 28 seconds here), and the default compiler limits are lower than the ones CMake uses for tests. Split large maps into separate translation units and raise `-fconstexpr-ops-limit` / `-fconstexpr-steps` / `/constexpr:steps` as needed.
2. **Different keys must not share a 64-bit table hash.** A constant, low-entropy hasher cannot be repaired by a seed search. The builder reports `tessera::construction_error` (or a compile error inside `constexpr`); supply a stronger constexpr Hash. Duplicate keys are reported separately.
3. **`operator[]` is unchecked.** An absent Key is undefined behavior; use `at` to throw `out_of_range` or `find` to test presence. There is no insertion path.
4. **A token is bound to its map type and an equal query.** `hash_for` is not a global hash function. A token from a different Hash, N, or a non-equal query may miss; it will never return a mismatched Key.
5. **`N` is part of the type.** There is no grow/shrink operation. `map<K, V, 3>` and `map<K, V, 4>` are unrelated types. For NTTP use, both Key and Value must be structural.
6. **Iteration is in slot order.** Do not depend on insertion order; two maps with the same keys may have different orders even though `operator==` considers them equal.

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

[CI](.github/workflows/ci.yml) runs GCC 14 and Clang 18 tests on Ubuntu, MSVC tests and demo on Windows, and a Google Benchmark smoke job. The tests cover constexpr and runtime lookup, 1-32 braced entries, arrays and empty maps, duplicate keys, transparent queries, custom Hash/Equal, tokens, NTTPs, owning `std::string`, move-only values, byte-wise long-string hashing, and exact layout invariants (every Key has a unique slot, all slots are covered, bucket words decode correctly). `xmake.lua` is available for quick local iteration; CMake is the canonical entry point.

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
- **Related implementations.** [Frozen](https://github.com/serge-sans-paille/frozen) and [Rust phf](https://github.com/rust-phf/rust-phf) are compile-time hash maps with different bucket/displacement and policy trade-offs; [PTHash](https://arxiv.org/abs/2102.11686) and [PtrHash](https://arxiv.org/abs/2502.15539) are static MPHF libraries focused on scale and memory. More designs are surveyed in [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536).

## License

MIT License. See [LICENSE](LICENSE).