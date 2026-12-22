# Tessera

![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)

English | [简体中文](README.zh-CN.md)

A C++23 header-only **compile-time minimal perfect hash map**. For a fixed key set, Tessera performs seed search, bucketing, displacement solving, and slot reordering during constant evaluation. Runtime lookup only executes the solved layout:

```
hash -> one 64-bit seed multiply -> bucket word -> Bloom bit -> entries_[slot] -> full Key check
```

There is no probe loop, auxiliary rank array, empty slot, or runtime allocation. The namespace is `tessera`; the container is `tessera::map`.

## Quick start

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

using namespace std::literals;

constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404});

static_assert(http.at("OK"sv) == 200);
static_assert(http.find("TEAPOT"sv) == http.end());

// Reuse a prehashed token for repeated queries; the full Key is still checked.
constexpr auto not_found_hash = http.hash_for("NOT FOUND"sv);
static_assert(http.at("NOT FOUND"sv, not_found_hash) == 404);
```

## API

```cpp
template <class Key, class Value, std::size_t N,
          class Hash = /* constexpr-friendly default */,
          class Equal = std::equal_to<>>
class tessera::map;
```

- `N` is the exact number of entries; Keys must be unique. The read-only interface is `find`, `contains`, `count`, `at`, and `operator[]`. `at` throws `tessera::out_of_range` for a missing Key; `operator[]` requires the Key to exist (otherwise undefined behavior).
- `size()` and `empty()` are constant expressions. `begin/end` iterate in perfect-hash slot order, not input order. `operator==` compares the key/value mapping independently of layout.
- Heterogeneous lookup: a `std::string_view`-keyed map accepts literals, `const char*`, and `std::string`. The default string comparison covers every byte; a custom `Equal` is always called.
- `Hash` and `Equal` must be empty, default-constructible, and `noexcept`-invocable. The default Hash handles integers, enums, `std::string_view`, and `std::string`; other types fall back to `std::hash` (not guaranteed constexpr).
- Default integer/enum hashes go directly into the seed multiply without MUM normalization. A custom Hash that returns at least 64 bits and already avalanches may declare `static constexpr bool is_avalanching = true` or `using is_avalanching = void;`; otherwise the table applies one MUM step. Two distinct Keys that share the same 64-bit table hash cannot be repaired, so construction fails.
- When Key and Value are structural types, the map can be a non-type template parameter: `template<auto Map>`.
- Prehashing: `auto token = map.hash_for(query);` returns an 8-byte opaque `hashed_key` that can be cached with the query. `find/contains/count/at(query, token)` skips the user hash; all other checks still run. A token must come from a map with the same Key/Hash/N and correspond to an equal query.

### Construction

```cpp
// 1-32 entries: write Key/Value explicitly; the count is deduced.
constexpr auto status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201});

// More entries or existing pair data: std::array / C array; lvalues copy, rvalues move.
constexpr std::array entries{std::pair{1, 10}, std::pair{2, 20}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
```

Passing pre-built `std::pair` objects directly to `make_map` is intentionally unsupported, and there is no string-literal DSL. Write explicit `{key, value}` braces or pass an array. Custom policies follow Key and Value: `make_map<Key, Value, MyHash, MyEqual>(items)`.

## Design

### Compile-time solving

1. Each Key is hashed once to a 64-bit table hash; retries reuse it.
2. Each attempt uses an **odd 64-bit seed** `seed_`: `mixed = hash * seed_`; the high 32 bits select the bucket and the low 32 bits select the base.
3. Buckets are placed in descending size order. If two keys in a bucket share a base, the seed is rejected. A singleton bucket uses a **successor disjoint-set** to jump to the next free slot; a multi-key bucket searches for a cyclic displacement `d` until all of its slots are distinct and free.
4. On success, entries are reordered into slot order and each displacement and bucket Bloom mask is packed into `bucket_words_`. Up to 256 deterministic seeds are tried. The failure path distinguishes duplicate Keys from a 64-bit hash collision.

The solver's temporary arrays exist only during constant evaluation. The same key set and policies produce a deterministic layout independent of input order.

### Runtime lookup

```cpp
mixed  = hash * seed_;
bucket = reduce32(high32(mixed), N);
base   = reduce32(low32(mixed), N);
word   = bucket_words_[bucket];
if (bloom bit for hash is absent) return end;
slot   = (base + (word & displacement_mask)) mod N;
if (entries_[slot].first != query) return end;
return &entries_[slot];
```

- `reduce32(x, N)`: when N is a power of two, take the top `log2(N)` bits. Otherwise use Lemire fast-range reduction: `floor(x*N/2^32)`.
- Bucket word: `uint32_t` for `N <= 65536` (displacement + 16-bit Bloom mask); `uint64_t` with a 32-bit Bloom mask above that. The Bloom mask is the OR of one hash-derived bit per Key in the bucket; an empty bucket has mask 0. Bloom may only produce a false positive, never a false negative.
- `entries_` has exactly N items filling exactly N slots. `sizeof(map)` is the size of the table object (excluding heap resources owned by Key/Value). The public data members exist for structural NTTP support; do not modify them.

### Cost and constraints

- Compile time is solving time: O(N) per seed attempt, with a worst-case O(N²) displacement scan for a multi-key bucket. On this machine with GCC 16.2 `-O2`, a single N=16384 table takes about 28 seconds.
- CMake raises constant-evaluation limits for tests and benchmarks: GCC `-fconstexpr-ops-limit=1000000000`, Clang `-fconstexpr-steps=1000000000`, MSVC `/constexpr:steps1000000000`. Split large tables into separate translation units.
- A runtime query must still hash and verify the full Key. Only when the query itself is a compile-time constant can the entire lookup fold to a constant.
- Hash must be well distributed. A constant hasher is rejected instead of degrading into runtime probing.
- The baseline is C++23. The layout does not rely on C++26 constexpr exceptions or persistent dynamic allocation.

## Performance

Measured on 2026-12-23 on an i7-4700MQ with GCC 16.2 and `-O2 -DNDEBUG`. The table compares the previous grouped-fingerprint backend with the current backend in the same process, alternating order; medians in ns/query:

| N | Key | hit: old → new | miss: old → new |
|---:|---|---:|---:|
| 1024 | `uint64_t` | 5.55 → 3.28 | 4.01 → 2.33 |
| 1024 | 16 B `string_view` | 10.24 → 7.20 | 6.51 → 3.75 |
| 4096 | `uint64_t` | 5.17 → 3.74 | 3.41 → 2.49 |
| 4096 | 16 B `string_view` | 11.53 → 8.53 | 6.97 → 4.40 |
| 16384 | `uint64_t` | 6.49 → 5.58 | 3.78 → 2.66 |
| 16384 | 16 B `string_view` | 18.32 → 14.66 | 9.56 → 7.08 |

Hits improve by about **14%-41%** and misses by **26%-42%**. Full measurements, object sizes, and rejected experiments are in [benchmarks/RESULTS.md](benchmarks/RESULTS.md); research notes are in [docs/compile-time-perfect-hash-research.md](docs/compile-time-perfect-hash-research.md) (both in Chinese). These are local microbenchmarks on a shared CPU, not a blanket ranking against other libraries.

## Build and test

Requires CMake >= 3.28. Dependencies are pinned by SHA256 through FetchContent.

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo        # Windows: build/ci/tessera_demo.exe
```

Options: `TESSERA_BUILD_TESTS` (ON by default), `TESSERA_BUILD_DEMO` (ON), `TESSERA_BUILD_BENCHMARKS` (OFF). Benchmark sizes use `TESSERA_BENCHMARK_SIZES` / `TESSERA_SCENARIO_SIZES`:

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_BENCHMARKS=ON \
  -DTESSERA_BENCHMARK_SIZES=1024 -DTESSERA_SCENARIO_SIZES=256
cmake --build build/bench --target tessera_scenarios_256 --parallel 4
./build/bench/tessera_scenarios_256 --benchmark_min_time=0.12s --benchmark_repetitions=5
```

[CI](.github/workflows/ci.yml) runs tests, the demo, and benchmark smoke tests on Ubuntu (GCC 14 and Clang 18) and Windows (MSVC). `xmake.lua` is available for quick local iteration; CMake is the canonical build entry point.

## Trade-offs and related work

- The implementation belongs to the CHD family (buckets + cyclic displacements, largest buckets first), but has no rank bitvector, secondary displacement, or compressed pilot table. It is in the same static perfect-hashing family as [PTHash](https://arxiv.org/abs/2102.11686), [Frozen](https://github.com/serge-sans-paille/frozen), [Rust phf](https://github.com/rust-phf/rust-phf), and [PtrHash](https://arxiv.org/abs/2502.15539).
- We do not use the [static_maps](https://arxiv.org/abs/2602.22506) variant that omits Keys: it can return another Key's value for an absent Key. Tessera always stores Keys and verifies equality.
- No dynamic growth, tombstones, rehashing, allocators, or runtime configuration. More design references: [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536).

MIT License, see [LICENSE](LICENSE).
