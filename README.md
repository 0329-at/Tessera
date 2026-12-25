# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a C++26, header-only **compile-time minimal perfect hash map**. Given a fixed key set, `tessera::make_map` builds the whole table during constant evaluation — PHastR rotated-layout bucketing, bit-parallel placement, bump remapping — and stores only the answer: an 8-bit seed per bucket and a little cross-level metadata. At run time a lookup hashes the key once, reads one seed, computes one slot and verifies the complete key.

This README is organised for getting started and understanding the design; signatures by purpose are in [API quick reference](#api-quick-reference). Every example that shows its output is a complete, runnable program.

## Contents

- [Why it exists](#why-it-exists)
- [Quick start](#quick-start)
- [Typical use cases](#typical-use-cases)
- [Design notes](#design-notes)
- [API quick reference](#api-quick-reference)
- [Common pitfalls](#common-pitfalls)
- [Building and testing](#building-and-testing)
- [Project layout](#project-layout)
- [License](#license)

## Why it exists

With a fixed key set, it is still common to carry a `std::unordered_map` into run time: nodes are allocated, hashes are computed, collisions are handled. Even a table built in `constexpr` can keep bucket arrays, control bytes and empty slots around at run time. A fixed key set needs none of that.

Tessera moves “find the slot” entirely into compile time. It uses PHastR (rotated-layout perfect hashing) to solve a minimal perfect hash: N keys fill exactly N slots, and the slot index is the entry index.

- **A lookup is one deterministic calculation.** One hash, one 8-bit seed read, one slot computation from its layout and rotation, and a final full-key comparison; the few bumped keys take one remap step per level. There is no probe loop.
- **The table keeps only the answer.** Each bucket stores one 8-bit seed; following-level parameters and a small remap array are the only extra state. The hash array, bucket table and bitmaps used by the solver stay inside the compiler's constant evaluation.
- **There is no per-bucket filter.** An absent key still computes a slot, reads one entry and is rejected by the full key comparison. Tessera does not trade a Bloom mask for a shorter path.
- **Immutable and allocation-free.** The table is made of `std::array`s; there is no `operator[]`, insertion or erasure. Lookups do not allocate, and values cannot be modified in place.
- **Replaceable policies.** `Hash` and `KeyEqual` are template parameters. String keys support transparent lookup; arithmetic keys accept only the exact key type.

The cost is a fixed key set, with N and the policies baked into the type, plus a C++26 requirement. What you get in return is no probing, no empty slots and no allocation on the lookup path.

## Quick start

### Installation

Header-only: there is no library to build and no installation step. Just put `include` on the compiler's include path.

#### Copy the header

```cpp
// Add path/to/Tessera/include to the include path, then:
#include <tessera/tessera.hpp>
```

#### xmake

```lua
set_languages("c++26")
add_includedirs("path/to/Tessera/include", { public = true })
```

#### CMake

```cmake
set(TESSERA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TESSERA_BUILD_DEMO OFF CACHE BOOL "" FORCE)
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)  # pin a commit in real projects
FetchContent_MakeAvailable(tessera)

target_link_libraries(app PRIVATE tessera::tessera)
```

`add_subdirectory(path/to/Tessera)` works the same way. `tessera::tessera` is an `INTERFACE` target carrying a `cxx_std_26` usage requirement. The two `TESSERA_BUILD_*` options above turn off tests and the demo when Tessera is consumed as a dependency; they default to `ON` when Tessera itself is built. The demo links `stdc++exp` for `<print>` on GCC; if your own target uses `std::println`, link `stdc++exp` to it as well — see [Requirements](#requirements).

### First example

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

`make_map` deduces `Key`, `Value` and `N` from the `std::array`. A braced list cannot deduce `N`, so build the array first, for example with `std::to_array` or `std::array`. The call is `consteval`: the array and its elements must be constant expressions.

### Requirements

| Item | Requirement |
| ---- | ----------- |
| Language standard | C++26; the tests rely on compile-time exception handling |
| Compiler | GCC 16.2 verified; CI runs GCC 16 on Ubuntu 26.04. GCC is currently the only supported compiler; Clang and MSVC are not tracked yet |
| Building the project | CMake 3.30+; xmake is an optional local path |
| Third-party dependencies | None at run time; CMake fetches GoogleTest 1.17.0 for the tests |

The examples use `std::println` from `<print>`. With GCC, link `stdc++exp`, for example `g++ -std=c++26 -O2 example.cpp -lstdc++exp`. The `tessera::tessera` target propagates the language requirement through `cxx_std_26`.

## Typical use cases

All three examples are complete programs that use only the standard library. The first two use the default policies for string keys; the third replaces `Hash` and `KeyEqual`.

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

All 64 codons are in the table at compile time. `find` accepts `std::string_view`, so `mrna.substr(at, 3)` does not allocate or construct a `std::string`; translation stops at a stop codon.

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

A query does not need to own the key: `std::string`, `std::string_view`, a string literal and `const char*` all work. The default policies view them as `std::string_view`, and nothing allocates.

### Case-insensitive HTTP header fields

`Hash` and `KeyEqual` are template parameters after `N`, and both are default-constructed. The table below maps HTTP field names to their canonical spelling; RFC 9110 defines field names case-insensitively.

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

Both `ci_hash` and `ci_equal` read only `std::string_view`, so a query such as `"CONTENT-TYPE"sv` does not need a `std::string` first. The full contract for custom policies is in [Policies and query safety](#policies-and-query-safety).

## Design notes

This section explains what the table stores, why lookup is short, and which limits come from solving the table at compile time.

### Types and constraints

`constexpr_map<Key, Value, N, Hash, KeyEqual>` stores the entries and the solved PHastR layout by value in one object:

| Property | Constraint |
| -------- | ---------- |
| Entries | Exactly `N` distinct keys; duplicate keys and distinct keys sharing one 64-bit hash are rejected |
| Key types | Integers, enums, `std::string`, `std::string_view`, or types handled by the chosen `Hash`/`KeyEqual`. The default falls back to `std::hash<T>` and can be customised by specialising `tessera::default_hash<T>` |
| Storage | `N` entries, first-level seeds, following-level seeds, level parameters and a remap array, all stored by value; a `string_view` key does not own the characters it refers to |
| Mutability | Read-only: no `operator[]`, insertion, erasure or in-place modification; `iterator` is `const_iterator` |
| Creation | Only through `make_map` (`consteval`); there is no public converting constructor, while copy/move construction and assignment are implicit |
| Iteration | Internal slot order; the exact order is unspecified and is not the input order |
| Comparison | `operator==` compares the key/value mapping, not slot order |
| Allocation | Lookup and run-time use do not allocate; the table itself is a value object |

### Policies and query safety

`Hash` and `KeyEqual` are template parameters after `N`; both only need to be default-constructible. Instances are not stored in the map: each call uses `Hash{}` and `KeyEqual{}`.

- `Hash{}` must be invocable with `const Query&` and return something convertible to `std::uint64_t`. If its result is already well mixed (at least 64 bits), define `static constexpr bool is_avalanching = true;` so the table uses it directly as the signature; otherwise one SplitMix64 finalizer step is applied. The built-in string hashers set the flag; integer and enum hashers return the identity value and are finalized by the table.
- `KeyEqual{}` must be invocable with `(const Key&, const Query&)` and return something convertible to `bool`.
- `safe_query<Key, Query, Hash, KeyEqual>` is a public concept. For arithmetic and enum keys, `Query` must be exactly the key type: `safe_query<int, long long>` and `safe_query<int, double>` are both `false`. Cast explicitly when a conversion is intended.
- For non-arithmetic, non-enum keys, `Query` may be another type when both policies accept it. A `std::string` or `std::string_view` key therefore accepts any query convertible to `std::string_view`: string literals, `const char*`, `std::string` and `std::string_view` interoperate.
- Policies do not have to be `noexcept`. That property only controls the conditional `noexcept(...)` of `find`, `contains` and `count`. Ordinary `std::equal_to<>` comparisons are not all `noexcept`; requiring it would reject ordinary lookups.
- `find` has no non-template `find(const Key&)` overload. That overload would accept `find(1LL)` for an `int` key through an implicit conversion, which is exactly what the arithmetic rule closes.
- To customise hashing for a type while keeping the default `Hash`, specialise `tessera::default_hash<T>` or provide a `constexpr` `std::hash<T>` specialisation.

### The lookup path

This implementation uses [PHastR](https://arxiv.org/abs/2610.17833) (Vigna, 2026) bucket placement: 8-bit seeds, four layouts, slices of at most 1024 slots, and an expected bucket size of 4.25. Tables with fewer than 512 keys use a slightly denser bucket factor (about 3.2 keys per bucket) to cut the seed-zero bump rate.

1. **Signature.** `Hash` produces 64 bits. A hash marked `is_avalanching` is used directly; every other result passes through one SplitMix64 finalizer. The result is the PHastR 64-bit signature `h`.
2. **First level.** Take the 128-bit product `h * B`: its high half is the bucket and its low half is `lo`. Read `first_seeds[bucket]`.
3. **Non-zero seed.** The low two bits of the seed choose one of four layouts (the corresponding 16-bit field of `lo`), and the remaining bits are the rotation: `slice = hi(h * num_slices)` and `slot = slice + ((lo >> (16 * (seed & 3))) + (seed << scale)) & (L - 1)`.
4. **Seed zero.** The bucket was bumped. Use the second hash derived from `h` and a per-level salt to obtain the level signature, repeat the lookup for each following level, and when its seed is non-zero map the level position `pos` through `slot = remap[offset + pos]` back to a hole of the first level.
5. **Verify.** Read `entries_[slot]` and compare the complete key.

With no per-bucket filter, an absent key still computes a slot, reads one entry and is rejected by the full key comparison.

### Compile-time construction

`make_map` runs the PHastR solver during constant evaluation. Hash arrays, bucket tables, the used-slot bitmap and the remap are fixed-size `std::array` objects; the solver performs no heap allocation.

- **Bucketing.** The first level has `B = round(N / 4.25) | 1` buckets for `N >= 512` and `B = round(N / 3.2) | 1` for smaller tables (the count must be odd so that the bits of `lo` are uniform), with `bucket = hi(h * B)`. `slice = hi(h * num_slices)` with `num_slices = m + 1 - L` and `L = min(next_pow2(floor(m / 2) + 1), 1024)`. A key's slot can only lie in its slice of length `L`.
- **Bit-parallel placement.** Used slots are stored by stride rows. For one layout, the occupied-slot bit of each of a key's 64 rotations is cyclically shifted and ORed across the keys; the complement is the set of feasible seeds. Among them, the solver picks the seed minimising the sum of logarithms of the slot distances from the bucket origin. A self-collision (two keys collide for every rotation of one layout) makes it try the next candidate. All rotations of a layout are evaluated by one bit operation instead of a seed-by-seed search.
- **Bumping and remapping.** An unplaceable bucket gets seed zero and its keys enter the next level, which is solved over fewer keys. The holes left by the first level are written to the remap in order; every slot of a following level maps back to one of these holes through `remap[offset + pos]`.
- **Last level.** Once at most 4096 keys remain, the last level uses smaller buckets (expected size 3), an output range slightly larger than the key count, a new salt on each retry, and no bumping, so every key is placed.
- **Ordering and permutation.** Buckets are placed by the priority `size weight − 1024 × bucket index`. This implementation replaces the reference's 256-bucket window by one global sort (measured bump rates are about the same); entries are finally permuted into slot order so the slot index is the entry index.
- **Diagnosis.** Before solving, an open-addressed table checks whether any 64-bit signature repeats. Equal keys throw `keys must be unique`; distinct keys sharing one hash throw `same 64-bit hash`.

### Metadata

`metadata_bytes` is `sizeof(detail::phastr_layout_state<N>)`: it includes the first level's `B` 8-bit seeds, fixed capacity for following-level seeds, slots for level parameters, and fixed capacity for the remap. The capacity reserves a margin for N, so the reported size is what the object actually stores and is slightly larger than the live data. `metadata_bits_per_key()` returns `metadata_bytes * 8 / N`, or 0 for an empty map.

Measured: N=100,000 gives `metadata_bytes = 31,696`, i.e. **2.54 bits/key**. Construction requires `-fconstexpr-ops-limit` to be raised to 1e9 (500M is not enough); 100k takes about 108 s, and 150k still exceeds 1e9.

### Self-check and layout fingerprint

`verify()` is `consteval` and can only run at compile time: it looks up every stored key again and requires each one to land in its own slot. Use `static_assert(table.verify())` as an extra check on a solved layout.

`digest()` is a 64-bit fingerprint mixing the first-level seeds, following-level parameters, the remap, and the table hash of every key in slot order. It can pin a layout produced by this implementation in a `static_assert`; it does not cover mapped values and is not a stable serialization format across compilers or versions.

### Differences from other static maps

Tessera belongs to the static perfect-hashing family, next to [PTHash](https://arxiv.org/abs/2102.11686), [Frozen](https://github.com/serge-sans-paille/frozen), [PtrHash](https://arxiv.org/abs/2502.15539) and [static_maps](https://arxiv.org/abs/2602.22506). The table below compares API choices.

| | **Tessera** | [Frozen](https://github.com/serge-sans-paille/frozen) | [static_maps](https://arxiv.org/abs/2602.22506) |
|---|---|---|---|
| Hash scheme | PHastR: 8-bit seed per bucket, four layouts × rotation, bump to following levels | CHD-style parallel perfect hashing | Fredman primary + secondary tables |
| Persistent state | `std::array` entries, first-level seeds, level parameters and a remap array | Fixed arrays | `RaggedArray` |
| Construction | `consteval make_map(std::array)`, C++26 | `constexpr` constructors and `make_unordered_map`, C++14 | Factory and constructors, C++23 |
| Policies | `Hash` and `KeyEqual` templates | hasher (`elsa`) and equality templates | Configurable size/space/salt; covers only part of the `std::unordered_map` parameter set |
| Query keys | Key, or a transparent Query via `safe_query` | Templated key types + comparator | `std::unordered_map`-like |
| `operator[]` | Intentionally absent | Absent | Present (drop-in API) |
| Mapped values | Immutable | Mutable when the map is non-const | Mutable |
| Exceptions | Types derived from the standard ones; usable during constant evaluation | Configurable throw/abort | Not discussed |

Unlike Frozen, Tessera does not offer mutable mapped values; unlike `static_maps`, it does not try to preserve the insertion and mutation interface of `std::unordered_map`. Its target is one use case — a fixed key set, a compile-time-built table and a very small read-only lookup surface — not a complete `std::unordered_map` replacement.

## API quick reference

Grouped by purpose; only key signatures are listed. Template parameters are ordered `Key, Value, N, Hash, KeyEqual`; the last two default.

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

There is no public converting constructor: create tables through `make_map` only. Copy/move construction and assignment are implicit, and an empty map is `make_map<Key, Value>()`.

| Call | Meaning |
| ---- | ------- |
| `tessera::make_map(items)` | `items` is `std::array<std::pair<Key, Value>, N>`; all template parameters are deduced |
| `tessera::make_map<Key, Value>(items)` | `N` is deduced; `Hash` and `KeyEqual` use their defaults |
| `tessera::make_map<Key, Value, N, Hash, KeyEqual>(items)` | All policies are explicit |
| `tessera::make_map(c_array)` | A C array of `std::pair<Key, Value>`; `N` is deduced |
| `tessera::make_map<Key, Value>()` | An empty map, `N == 0` |

The array is passed by value: an lvalue is copied and an rvalue is moved. `make_map` is `consteval`, so an array created at run time cannot be passed. If you specify policies explicitly, spell out the preceding template parameters as well.

### Member types

| Member | Definition |
| ------ | ---------- |
| `key_type` | `Key` |
| `mapped_type` | `Value` |
| `value_type` | `std::pair<Key, Value>` |
| `size_type` | `std::size_t` |
| `difference_type` | `std::ptrdiff_t` |
| `hasher` / `key_equal` | `Hash` / `KeyEqual` |
| `iterator` | Same as `const_iterator` |
| `const_iterator` | Const iterator of the underlying `std::array<value_type, N>` |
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

Iteration follows unspecified internal slot order, not insertion order.

### Compile-time introspection

```cpp
static constexpr size_type metadata_bytes;               // metadata bytes stored in the object
static constexpr double metadata_bits_per_key() noexcept;
constexpr std::uint64_t digest() const noexcept;         // fingerprint of the solved layout
consteval bool verify() const;                           // every key found, each at its own slot
```

`verify()` is `consteval` and can run only at compile time: `static_assert(table.verify())` re-checks the solved layout. `digest()` mixes the first-level seeds, following-level parameters, the remap, and the table hash of every key in slot order; it can pin a layout in a `static_assert`, but it is a layout fingerprint and does not cover mapped values.

### Hashing and query constraints

```cpp
template <class T>
struct default_hash;

template <class Key, class Query,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
concept safe_query = /* ... */;
```

`default_hash<T>` gives the identity hash for integers and enums (the table finalizes them), uses its own already-mixed 64-bit string hash for `std::string` and `std::string_view`, and falls back to `std::hash<T>` otherwise. It can be specialised. If a custom `Hash` returns an already well-mixed 64-bit value, define `static constexpr bool is_avalanching = true;` so the table uses it directly without the SplitMix64 finalizer.

`safe_query` accepts the exact `Key`; for non-arithmetic, non-enum keys it also accepts any `Query` handled by both `Hash` and `KeyEqual`. A `std::string` or `std::string_view` key can therefore be queried by any type convertible to `std::string_view`. Arithmetic and enum keys accept only the exact type: `find(1LL)` on an `int` key does not compile. See [Policies and query safety](#policies-and-query-safety) for the details.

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

`contains` is equivalent to `find(query) != end()`; `count` returns 0 or 1; a missing key makes `find` return `end()` and `at` throw `tessera::out_of_range`. There is no `operator[]`. All queries go through the same function template constrained by `safe_query`; there is no non-template `find(const Key&)` overload, so an implicit conversion cannot surprise the lookup.

### Equality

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

`operator==` compares the mapping through `KeyEqual`, without requiring the same slot order; `Value` must support `==`. Only tables with identical template arguments can be compared.

### Exceptions

| Type | Base | Thrown when |
| ---- | ---- | ----------- |
| `tessera::construction_error` | `std::logic_error` | `make_map` fails: duplicate keys, equal 64-bit hashes, or the metadata capacity is exceeded |
| `tessera::out_of_range` | `std::out_of_range` | `at()` is called for a missing key |

```cpp
#include <tessera/tessera.hpp>
#include <array>
#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NOT FOUND", 404}});

// Hash and KeyEqual can be replaced after N; the PHastR layout is solved automatically.
constexpr auto compact = tessera::make_map<std::string_view, int, 3,
    tessera::default_hash<std::string_view>, std::equal_to<>>(items);
static_assert(compact.verify());

int main() {
    std::println("{} keys, {} metadata bytes, {:.2f} bits/key",
                 compact.size(),
                 decltype(compact)::metadata_bytes,
                 decltype(compact)::metadata_bits_per_key());
}
// Output:
// 3 keys, 616 metadata bytes, 1642.67 bits/key
```

In C++26 both exception types can be thrown and caught during constant evaluation; an uncaught throw makes compilation fail.

## Common pitfalls

1. **C++26 is required.** The tests rely on compile-time exception handling; GCC 16.2 is verified and CI uses GCC 16 on Ubuntu 26.04. GCC is currently the only supported compiler; Clang and MSVC are not tracked yet. Examples that print need `stdc++exp` with GCC.
2. **`make_map` works only in constant expressions.** An array created at run time cannot be passed; a braced list cannot deduce `N`, so build an `std::array` first (for example with `std::to_array`). Long `std::string` values that need heap allocation and `std::unique_ptr` values cannot persist in C++26 constant expressions; a `std::string_view` key only refers to external characters, which must outlive the map.
3. **The table is immutable and has no `operator[]`.** You cannot insert, erase or modify a value; `iterator` is `const_iterator` and dereferences to a const reference. For a missing key `find` returns `end()`; use `at()` when you want exception semantics.
4. **Arithmetic and enum keys reject converted queries.** `find(1LL)` or `find(1.0)` on an `int` key fails to compile; cast with `static_cast<Key>(...)` first. String keys accept any query convertible to `std::string_view`.
5. **Duplicate keys and 64-bit hash collisions fail construction.** Before solving, `make_map` checks the 64-bit signatures: equal keys throw a duplicate-key error and distinct keys sharing a signature throw “same 64-bit hash”. A custom `Hash` is subject to the same rule.
6. **Constant-evaluation budget.** N=100,000 requires GCC's `-fconstexpr-ops-limit` to be raised to 1e9 (the default is 2^25; 500M is not enough, and 150,000 still exceeds 1e9). This implementation reserves following-level and remap capacity from N; exceeding it throws `construction_error`.
7. **A missing key still gets a full comparison.** There is no Bloom mask or additional filter: an absent query computes its slot, reads one entry and compares the complete key. Do not treat this as a structure that rejects without a comparison.
8. **Iteration order is not insertion order.** Collect and sort keys yourself if order matters. `digest()` is a layout fingerprint, not a substitute for `operator==` when comparing mappings.
9. **There is no CMake package configuration.** Follow [Installation](#installation) and copy the headers, use `add_subdirectory` / `FetchContent`, or use xmake.

## Building and testing

The repository provides both CMake and xmake builds: CMake is the primary cross-platform path and xmake is for quick local iteration. GoogleTest 1.17.0 is obtained by the build system.

With xmake:

```bash
xmake f -y
xmake build tessera_demo tessera_tests
xmake run tessera_demo
xmake run tessera_tests
```

With CMake:

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

`TESSERA_BUILD_TESTS` and `TESSERA_BUILD_DEMO` default to `ON`. CMake passes `-fconstexpr-ops-limit=1000000000` to the test target.

`tests/tessera_tests.cpp` pins the compile-time contract with `static_assert` and uses GoogleTest to cover the public API and its boundaries: empty/singleton maps, exceptions and conditional `noexcept`, policy fallbacks and throwing policies, embedded NUL and high-bit string keys, a table spanning key lengths 0..320, the 511/512 bucket-geometry boundary, exhaustion/deletion checks for non-assignable values, and exhaustive bucket-formula and level-geometry invariants.

`tests/hash_verification_test.cpp` verifies the hash algorithm itself: pinned boundary vectors (compile-time and run-time), differential comparison against an independent short/medium model (0..288 bytes) and the standard XXH64 reference (over 288 bytes), collision checks over complete small domains (all 0/1/2-byte keys, four-byte alphabet up to length 5), all-zero/high-bit cross-length separation, every-bit avalanche, exhaustive `keys_equal` equivalence against `std::string_view` on a complete small alphabet domain, and compile-time invariants on the secret table.

## Project layout

```text
include/tessera/tessera.hpp    public entry point: constexpr_map, make_map and default hashing
include/tessera/exceptions.hpp construction_error and out_of_range
include/tessera/detail/        PHastR solver, hashing, policies and configuration
src/main.cpp                   std::print demo: elements, codons and tickers
src/datasets.hpp               datasets used by the demo
tests/tessera_tests.cpp        GoogleTest API/boundary contracts and compile-time assertions
tests/hash_verification_test.cpp  Hash reference-model, exhaustive and invariant verification
CMakeLists.txt                 CMake build, tests and demo
xmake.lua                      optional local xmake build
```

## License

[MITNC-1.0](LICENSE) (MIT + NO CLAUDE): MIT-style permissive terms for everyone except Anthropic, PBC and its affiliates, who are excluded from the license and whose rights are expressly reserved by Section 2 (NO CLAUDE EXCLUSION). MITNC-1.0 is a source-available license derived from MIT, not an OSI-approved open-source license. The full terms, including notice and flow-down requirements, are in [LICENSE](LICENSE).
