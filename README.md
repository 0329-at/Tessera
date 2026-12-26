# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++26 compile-time, read-only hash map. When the key set is known at compile time, `make_map` builds a PHastR minimal perfect hash table during constant evaluation. A runtime lookup performs one hash, a constant number of memory accesses, and one full key check; the table is immutable after construction, never allocates, never resizes, and has no probe loop.

## Quick start

Requires C++26, GCC 16.2, and GCC's `-freflection` option (propagated automatically by the CMake and xmake targets; `std::define_static_array` in `<meta>` is still gated behind it). Add `include` to the include path and link the CMake target `tessera::tessera`, or use the repository's xmake build. The examples use `std::print`, which needs `-lstdc++exp` with GCC 16.

```cpp
#include <tessera/tessera.hpp>

#include <print>
#include <string_view>

constexpr auto methods = tessera::make_map<std::string_view, std::string_view>({
    {"GET", "read"},
    {"POST", "create"},
    {"PATCH", "partial update"},
});

static_assert(methods.size() == 3);
static_assert(methods["POST"] == "create");
static_assert(!methods.contains("DELETE"));

int main() {
  for (const auto& [method, action] : methods) {
    std::println("{} -> {}", method, action);
  }

  if (const auto it = methods.find("POST"); it != methods.end()) {
    const auto& [method, action] = *it;
    std::println("runtime lookup: {} -> {}", method, action);
  }
}
```

Compile and run:

```bash
g++ -std=c++26 -freflection -O2 -Iinclude example.cpp -lstdc++exp -o example
./example
```

API conventions:

- `find(query)` returns a read-only iterator that equals `end()` on a miss.
- `make_map` returns `phastr_map<Key, Value, N, Hash, Equal>`. It accepts a `std::array` or a built-in array; an empty map is `make_map<Key, Value>()`. Custom policies passed to the array overloads follow `Key, Value, N, Hash, Equal`.
- `operator[](query)` returns a read-only reference to the value and throws `tessera::out_of_range` on a miss; it never inserts.
- `begin()`/`end()` iterate in declaration order; the map is read-only and has no insert or erase.

## Implementation

### Files

| File | Responsibility |
| --- | --- |
| `include/tessera/phastr_map.hpp` | Public `phastr_map`, `make_map`, lookup and iteration API; `build()` moves the solved data into the map |
| `include/tessera/detail/hash.hpp` | 64-bit hash primitives: 128-bit multiply and MUM, single-MUM short strings, folded medium blocks, XXH64 for long keys |
| `include/tessera/detail/policy.hpp` | `default_hash`, query concept `safe_query`, string comparison fast path, hash normalization |
| `include/tessera/detail/layout.hpp` | Level geometry, layout parameters, runtime layout state and the `phastr_lookup_source` lookup core |
| `include/tessera/detail/placement.hpp` | Single-level construction: window scheduling, bit-parallel rotation search, cost evaluation and slot marking |
| `include/tessera/detail/solver.hpp` | Constant-evaluation driver: collision checks, levels, last-level retries, remap rewrite and metadata freezing |
| `include/tessera/exceptions.hpp` | `construction_error` and `out_of_range` |

### Compile-time construction

`make_map` is `consteval`; the whole table is built once during constant evaluation:

1. **Signatures and collision checks.** Each key is hashed to a 64-bit signature; hashers that do not declare `is_avalanching` go through one SplitMix64 finalizer. An open-addressed table then checks collisions: a repeated key reports `duplicate key`, while distinct keys sharing a 64-bit hash report `same 64-bit hash`; both throw `tessera::construction_error`.
2. **First-level partition.** The bucket count is `round(N / 4.25) | 1` (odd), and `mulhi(h, buckets)` selects the bucket. Slice lengths are powers of two up to 1024, and the slice start is `mulhi(h, num_slices)`. The four 16-bit fields of `lo(h * buckets)` give the in-slice offsets for the four layouts. The first level has `N` slots; each following level has as many slots as keys it receives.
3. **Sweep.** Buckets enter a sliding window of 256 buckets and are kept in size-indexed FIFO queues, prioritized by a size weight minus `1024 * bucket index`. For each bucket, used slots are stored as rows modulo the stride; shifting each key's ring word and OR-ing all of them yields the free rotations in the four layouts. With more than 32 free candidates only the first free rotation of each wrap-delimited interval is kept. Candidate cost is the base-2 logarithm of the product of slot distances from the bucket origin, summed from a 24-bit fixed-point log2 table. The cheapest feasible 8-bit seed wins (low 2 bits select the layout, high 6 bits the rotation); if no seed fits, the seed stays 0 and the bucket's keys are bumped to the next level.
4. **Following levels and the last level.** Bumped keys are rehashed with a second hash and a per-level salt using the level signature `mum_pair(h ^ salt, h' ^ c)`. Slots occupied at following levels are mapped in order to the holes left by the first level, forming the remap. When at most 4096 keys remain, the last level does not bump: expected bucket size 3, output range `floor(5k/4) + 16`, a new salt on failure, the range growing every 8 attempts, for at most 1000 attempts.
5. **Freezing and rewrite.** Each declaration index is mapped to its first-level slot, and every remap entry is rewritten to a declaration index so bumped runtime lookups index `entries_` directly. Only the live metadata prefix is frozen into exact-size static arrays with `std::define_static_array`; the first-level seeds and the `sources` table stay inline in the map object.

### Runtime lookup

- **First-level hit:** hash → one `mulhi` for the bucket → read the first-level seed → select the layout and compute the slot → read `sources[slot]` → load `entries_[source]` → compare the full key. No loop, no probing, no function call.
- **Bumped-key hit:** when the seed is 0, compute the second hash and read `extra_seeds` level by level; a matching level gives the declaration index directly through the remap. Each level costs one `mulhi` and one seed read.
- **Miss:** if no level yields a nonzero seed, or the candidate entry's key differs, the lookup returns `end()`.

A map object holds `entries_[N]` followed by the inline `lookup_state`: the first-level seed array, the level count, three pointers to static following-level metadata, and `sources[N]`. The `sources` index type is 8 bits for `N <= 256`, 16 bits for `N <= 65536`, and 32 bits otherwise. Following-level seeds, level parameters and the remap live in static storage, not inline.

### Hashing and query policies

- `default_hash<Key>` covers integers and enums up to 64 bits, `std::string_view`, and `std::string`; wider numeric keys need a `default_hash` specialization or a custom `Hash`. A custom `Hash` must be default constructible and constexpr-invocable. It can declare its result already mixed with `static constexpr bool is_avalanching = true` or a nested `is_avalanching` type; the 64-bit result then becomes the signature directly.
- String hashing: keys up to 16 bytes use one 128-bit multiply (MUM) covering every byte; 17–288 bytes fold independent 16-byte blocks and finish with one MUM; longer keys use XXH64. `std::string` and `std::string_view` hash equal contents identically.
- Key comparison: the default `std::equal_to<>` compares strings with length-tiered inline block loads (inline for 33–60 bytes, `memcmp` on the interior for longer keys), still covering every byte; a custom `Equal` is always invoked as-is.
- Query types: integer and enum keys only accept the exact key type, even with custom policies. The default string policy normalizes transparent queries to `std::string_view` once; with custom `Hash` / `Equal`, those two policies decide which query types are accepted.
- Every non-empty map uses the same PHastR construction regardless of key type; an empty map skips the search.

## Compile-time budget and limits

When the keys are already part of the program, there is no need to rebuild the table on every run. The cost moves from runtime to compile time: bucket assignment, seed search, levels and remapping all happen during constant evaluation, and runtime lookups do no initialization, resizing, or allocation.

- **`-fconstexpr-ops-limit`:** GCC 16.2 defaults to 33,554,432 constant-evaluation operations. Large tables can exceed it: for example, a table of 16,384 random 64-bit keys fails with `constexpr evaluation operation count exceeds limit of 33554432` under the default limit and compiles with `-fconstexpr-ops-limit=1000000000`. The repository's test target already passes that limit.
- **Fixed metadata capacity:** the solver's working space is a fixed-size compile-time array, and freezing keeps only the live prefix. If a hash distribution departs badly from the mixing assumption and a following level exceeds the reserved seed or remap capacity, or the last level cannot finish within 1000 attempts, construction throws `tessera::construction_error`.
- **Difference from the paper:** the paper allows distinct keys sharing a first-level 64-bit hash to be bumped and separated by the second hash at following levels. Tessera rejects such a collision up front (`two keys share the same 64-bit hash`), which keeps first-level signatures unique; duplicate keys are rejected at construction as well.
- **Compiler extensions:** the source uses `unsigned __int128` for the 64×64→128-bit product, marked with `__extension__` to pass `-Wpedantic`. `std::define_static_array` needs `<meta>` and `-freflection`.

## Examples

The programs below use the full data in [`src/datasets.hpp`](src/datasets.hpp). Compile from the repository root with `-I.`; the rest of the command is the same as in Quick start.

### Element atomic masses

92 element symbols mapped to atomic masses. The program looks up Fe, Au, and the nonexistent Xx.

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

constexpr auto atomic_mass = tessera::make_map(tessera_datasets::elements);
static_assert(atomic_mass.size() == tessera_datasets::element_count);

int main() {
  for (const std::string_view symbol : {"Fe", "Au", "Xx"}) {
    if (const auto it = atomic_mass.find(symbol); it != atomic_mass.end()) {
      const auto& [name, mass] = *it;
      std::println("{}: {:.3f} u", name, mass);
    } else {
      std::println("{}: unknown element", symbol);
    }
  }
}
```

### RNA codons

64 codons mapped to amino acids, where `*` is a stop codon. `AUGUUUUGGUAA` translates to `MFW`.

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <cstddef>
#include <print>
#include <string>
#include <string_view>

constexpr auto codon_table = tessera::make_map(tessera_datasets::codons);
static_assert(codon_table.size() == tessera_datasets::codon_count);

std::string translate(std::string_view rna) {
  std::string protein;
  for (std::size_t offset = 0; offset + 3 <= rna.size(); offset += 3) {
    const auto it = codon_table.find(rna.substr(offset, 3));
    if (it == codon_table.end()) {
      protein += '?';
      continue;
    }
    if (it->second == '*')
      break;
    protein += it->second;
  }
  return protein;
}

int main() {
  if (const auto it = codon_table.find("AUG"); it != codon_table.end()) {
    const auto& [codon, amino] = *it;
    std::println("{} -> {}", codon, amino);
  }
  std::println("AUGUUUUGGUAA -> {}", translate("AUGUUUUGGUAA"));
}
```

### Stock tickers

135 ticker symbols, including `BRK.B` with its dot. Prices are illustrative values from the dataset, not live quotes.

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto quotes = tessera::make_map(tessera_datasets::tickers);

int main() {
  for (const auto symbol : {"NVDA"sv, "BRK.B"sv, "NOPE"sv}) {
    if (const auto it = quotes.find(symbol); it != quotes.end()) {
      const auto& [ticker, price] = *it;
      std::println("{}: {:.2f}", ticker, price);
    } else {
      std::println("{}: not listed", symbol);
    }
  }
}
```

## API at a glance

| Call | Result |
| --- | --- |
| `find(query)` | Returns a read-only iterator; `end()` when the key is missing |
| `contains(query)` / `count(query)` | Whether the key exists; `count` returns `1` when present |
| `operator[](query)` | Read-only value reference; throws `tessera::out_of_range` when missing. Never inserts |
| `operator==(other)` | Mapping equality through the policies and `Value ==`, independent of declaration order |
| `size()` / `empty()` / `begin()` / `end()` / `cbegin()` / `cend()` | Element count, emptiness, and read-only iteration in declaration order |

Integer and enum keys can only be queried with the exact same type, even with a custom policy. With the default string policy of `phastr_map`, a query is converted to `std::string_view` once: a `std::string_view` key accepts anything convertible to `std::string_view`, and a `std::string` key accepts string literals, `const char*`, `std::string_view`, and `std::string`. Both compare by view contents. With a custom `Hash` / `Equal`, those two policies decide which query types are accepted and how they compare; a query may be converted more than once. The default hash covers integers and enums up to 64 bits; wider numeric keys need their own hash.

A `std::string_view` key does not own its characters, so the source buffer must stay valid for the lifetime of the map. A `std::string` key does own its characters, but long dynamically allocated strings generally cannot be kept in a persistent `constexpr` object.

## Build and test

With CMake:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/tessera_demo
```

With xmake:

```bash
xmake f -m release -y
xmake build tessera_demo tessera_tests
xmake run tessera_demo
xmake run tessera_tests
```

On Windows/MSYS2, if xmake cannot find the compiler, point it at the MinGW platform and SDK first: `xmake f -p mingw -a x86_64 --sdk=<MSYS2 ucrt64 prefix> -m release -y`.

Tests use GoogleTest 1.17.0: CMake fetches it at configure time with FetchContent, and xmake uses the matching `gtest` package. The demo and tests are built with GCC 16.2, C++26, and `-freflection`.

## License

[MITNC-1.0](LICENSE) is a source-available license derived from MIT. Anthropic, PBC and its affiliates are not licensed under it; see [LICENSE](LICENSE) for the full terms.
