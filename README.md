# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++26 compile-time, read-only hash map. When the key set is known at compile time, `make_map` builds a PHastR minimal perfect hash table during constant evaluation. A runtime lookup performs one hash, a constant number of memory accesses and one full key check; it never allocates, resizes or probes. The algorithm core follows PHastR (Vigna, [arXiv:2610.17833](https://arxiv.org/abs/2610.17833)); the discussion of compile-time construction and the three demonstration scenarios draw on Myhal and Serang's `static_maps` ([arXiv:2602.22506](https://arxiv.org/abs/2602.22506)).

## Quick start

Requires C++26, GCC 16.2 and GCC's `-freflection` option (`std::define_static_array` in `<meta>` is still gated behind it). Tessera is header-only; when consumed through the CMake or xmake target, C++26 and `-freflection` propagate automatically. The examples use `std::print`, which needs `-lstdc++exp` with GCC 16.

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

Compile and run manually (replace `-Iinclude` with Tessera's `include` directory):

```bash
g++ -std=c++26 -freflection -O2 -Iinclude example.cpp -lstdc++exp -o example
./example
```

## Adding Tessera to your project

### CMake: add_subdirectory and FetchContent

Tessera exports the header-only target `tessera::tessera`, which carries the include directory, `cxx_std_26` and `-freflection`; consumers only link that target. With Tessera vendored as a subdirectory or git submodule (for example `third_party/Tessera`):

```cmake
add_subdirectory(third_party/Tessera)
target_link_libraries(my_app PRIVATE tessera::tessera)
```

With FetchContent:

```cmake
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)  # pin a commit or tag for reproducible builds
FetchContent_MakeAvailable(tessera)

target_link_libraries(my_app PRIVATE tessera::tessera)
```

When embedded, `TESSERA_BUILD_DEMO` and `TESSERA_BUILD_TESTS` default to OFF, so GoogleTest is not fetched and no demo is built; in a top-level build of this repository both default to ON. CMake 3.30 or newer is required.

### CMake: install and find_package

Install from the Tessera repository into a prefix:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTESSERA_BUILD_DEMO=OFF -DTESSERA_BUILD_TESTS=OFF
cmake --install build --prefix /path/to/tessera
```

In the consumer project:

```cmake
find_package(Tessera CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE tessera::tessera)
```

Configure the consumer with `-DCMAKE_PREFIX_PATH=/path/to/tessera` (or `-DTessera_DIR=/path/to/tessera/lib/cmake/Tessera`). The installation contains the headers under `include/tessera/` and the package files under `lib/cmake/Tessera/`.

### Manual compilation

Tessera has no library binary to link; add the include directory and enable C++26 with `-freflection`:

```bash
g++ -std=c++26 -freflection -O2 -I/path/to/Tessera/include main.cpp -o my_app
```

Add `-lstdc++exp` only when the program uses `<print>` (as the Quick start example does on GCC 16). For large tables add `-fconstexpr-ops-limit=1000000000`; see [Compile-time budget and limits](#compile-time-budget-and-limits).

### xmake

Tessera's `xmake.lua` provides the header-only target `tessera`, which publishes its include directory and `-freflection`. Include the repository and depend on the target:

```lua
includes("third_party/Tessera")

target("my_app")
    set_kind("binary")
    set_languages("c++26")
    add_files("src/main.cpp")
    add_deps("tessera")
```

Alternatively, leave the repository script out and configure the target directly:

```lua
target("my_app")
    set_kind("binary")
    set_languages("c++26")
    add_files("src/main.cpp")
    add_includedirs("third_party/Tessera/include")
    add_cxflags("-freflection", {force = true})
```

### Compile-time options

- **Large tables:** add `-fconstexpr-ops-limit=1000000000`. In CMake use `target_compile_options(my_app PRIVATE -fconstexpr-ops-limit=1000000000)`; in xmake use `add_cxflags("-fconstexpr-ops-limit=1000000000")`.
- **`<print>` on GCC 16:** only executables using `std::print` need to link `stdc++exp` (CMake: `target_link_libraries(my_app PRIVATE stdc++exp)`; xmake: `add_syslinks("stdc++exp")`). The Tessera library itself links nothing.

## Examples

The programs below use the full data in [`src/datasets.hpp`](src/datasets.hpp); the three scenarios (atomic masses, RNA codons, stock tickers) correspond to the demonstration use cases in the `static_maps` paper. Compile from the repository root with `-I.`; the rest of the command is the same as in Quick start.

### Element atomic masses

92 element symbols mapped to atomic masses. The program looks up Fe, Au and the nonexistent Xx.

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

Integer and enum keys can only be queried with the exact same type, even with a custom policy. With the default string policy of `phastr_map`, a query is converted to `std::string_view` once: a `std::string_view` key accepts anything convertible to `std::string_view`, and a `std::string` key accepts string literals, `const char*`, `std::string_view` and `std::string`. Both compare by view contents. With a custom `Hash` / `Equal`, those two policies decide which query types are accepted and how they compare; a query may be converted more than once. The default hash covers integers and enums up to 64 bits; wider numeric keys need their own hash.

A `std::string_view` key does not own its characters, so the source buffer must stay valid for the lifetime of the map. A `std::string` key does own its characters, but long dynamically allocated strings generally cannot be kept in a persistent `constexpr` object.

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
| `cmake/TesseraConfig.cmake.in` | Package config template for `find_package(Tessera CONFIG)` after installation |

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

- `default_hash<Key>` covers integers and enums up to 64 bits, `std::string_view` and `std::string`; wider numeric keys need a `default_hash` specialization or a custom `Hash`. A custom `Hash` must be default constructible and constexpr-invocable. It can declare its result already mixed with `static constexpr bool is_avalanching = true` or a nested `is_avalanching` type; the 64-bit result then becomes the signature directly.
- String hashing: keys up to 16 bytes use one 128-bit multiply (MUM) covering every byte; 17–288 bytes fold independent 16-byte blocks and finish with one MUM; longer keys use XXH64. `std::string` and `std::string_view` hash equal contents identically.
- Key comparison: the default `std::equal_to<>` compares strings with length-tiered inline block loads (inline for 33–60 bytes, `memcmp` on the interior for longer keys), still covering every byte; a custom `Equal` is always invoked as-is.
- Query types: integer and enum keys only accept the exact key type, even with custom policies. The default string policy normalizes transparent queries to `std::string_view` once; with custom `Hash` / `Equal`, those two policies decide which query types are accepted.
- Every non-empty map uses the same PHastR construction regardless of key type; an empty map skips the search.

## Compile-time budget and limits

When the keys are already part of the program, there is no need to rebuild the table on every run. The cost moves from runtime to compile time: bucket assignment, seed search, levels and remapping all happen during constant evaluation, and runtime lookups do no initialization, resizing, or allocation.

- **`-fconstexpr-ops-limit`:** GCC 16.2 defaults to 33,554,432 constant-evaluation operations. Large tables can exceed it: for example, a table of 16,384 random 64-bit keys fails with `constexpr evaluation operation count exceeds limit of 33554432` under the default limit and compiles with `-fconstexpr-ops-limit=1000000000`.
- **Fixed metadata capacity:** the solver's working space is a fixed-size compile-time array, and freezing keeps only the live prefix. If a hash distribution departs badly from the mixing assumption and a following level exceeds the reserved seed or remap capacity, or the last level cannot finish within 1000 attempts, construction throws `tessera::construction_error`.
- **Difference from the paper:** the paper allows distinct keys sharing a first-level 64-bit hash to be bumped and separated by the second hash at following levels. Tessera rejects such a collision up front (`two keys share the same 64-bit hash`), which keeps first-level signatures unique; duplicate keys are rejected at construction as well.
- **Compiler extensions:** the source uses `unsigned __int128` for the 64×64→128-bit product, marked with `__extension__` to pass `-Wpedantic`. `std::define_static_array` needs `<meta>` and `-freflection`.

## Build and test

The commands below build the repository's demo and tests from the repository root (not needed when Tessera is consumed as a dependency):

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

Tests use GoogleTest 1.17.0: CMake fetches it at configure time with FetchContent, and xmake uses the matching `gtest` package. The repository's test target passes `-fconstexpr-ops-limit=1000000000`.

## References

The implementation and documentation draw on two papers:

1. **PHastR:** Sebastiano Vigna, *PHastR: Faster Minimal Perfect Hashing with Rotated Layouts*, arXiv:2610.17833. <https://arxiv.org/abs/2610.17833>
   - Supplies the algorithm: bucket partition, four rotated layouts, 8-bit seeds, bit-parallel placement, bumping to following levels with hole remapping, the last-level policy and retry limits. This repository implements the paper's single-threaded in-memory variant with four layouts, 8-bit seeds, slices up to 1024 slots, a 4096-key last-level threshold and at most 1000 last-level attempts.

2. **static_maps:** Isaac D. Myhal, Oliver Serang, *`static_maps`: consteval std::map and std::unordered_map Implementations in C++23*, arXiv:2602.22506. <https://arxiv.org/abs/2602.22506>
   - Builds `std::map` (sorted array plus `lower_bound`) and `std::unordered_map` at compile time with C++23 `consteval`. Its unordered map uses Fredman-style two-stage perfect hashing: a primary table assigns keys to heterogeneous secondary tables packed into a `RaggedArray`, and primary and secondary multipliers `k` are searched at compile time.
   - It splits functionality across several classes (`DangerousUnorderedMap`, `unordered_map_small_values`, the iterable `unordered_map`, and `unordered_map_mutable_values`): `at()` validates lookups, while `[]` skips full key checks for speed. Other design points include a consteval xorshift generator, fast modulo by primes close to the type maximum, a flexible `SIZE_TYPE`, skipping secondary hashing for single-key primary buckets, `USE_SALT`, the `make_unordered_map` factory and a runtime `cache()` warm-up.

### Design comparison with Tessera

| Aspect | Tessera (this repository) | static_maps (paper) |
| --- | --- | --- |
| Language | C++26; `-freflection` enables `std::define_static_array` from `<meta>` | C++23 |
| Perfect hashing | PHastR: single-level bucket placement with rotated layouts; buckets that do not fit are bumped to following levels and remapped into first-level holes; the first level has exactly N slots | Fredman-style two-stage hashing: a primary table plus heterogeneous secondary tables (RaggedArray) |
| Metadata | Inline 8-bit first-level seeds; following-level seeds, level parameters and remap frozen as static arrays; `sources` indices are 8/16/32 bits by N | Arrays for the primary and secondary multipliers, RaggedArray offsets and sizes |
| Miss behavior | Always verifies the full key; misses return `end()`, `operator[]` throws `tessera::out_of_range` | `at()` checks primary bin validity but may still hit a valid key and return a wrong value; `[]` does not verify the full key |
| Mutability | Read-only map with declaration-order iteration | Multiple classes, including mutable values (`constinit`, `unordered_map_mutable_values`) |
| Lookup hot path | One hash, `mulhi`, seed read, slot computation, `sources` and entry loads, full key comparison | Primary hash, primary-bin check, secondary hash (skipped for single-key bins), secondary-table read |
| Construction knobs | Paper defaults fixed (four layouts, 8-bit seeds, slices up to 1024 slots, last-level threshold 4096) | Template knobs such as `DELTA_PRIMARY`, `USE_SALT`, `SIZE_TYPE` |

## License

[MITNC-1.0](LICENSE) is a source-available license derived from MIT. Anthropic, PBC and its affiliates are not licensed under it; see [LICENSE](LICENSE) for the full terms.
