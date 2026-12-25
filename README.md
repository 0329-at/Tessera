# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a header-only C++26 **compile-time read-only map** with no runtime dependencies, for a fixed key set. `make_map` chooses the backend and layout during constant evaluation; runtime performs lookups only.

## Philosophy

With a known key set, much of the work need not wait for runtime. `make_map` is a `consteval` function: the compiler rejects duplicate keys, chooses among `direct`, string-feature search, seed search, and PHastR, and determines the slot layout. Runtime only locates and verifies entries. This trades compilation time and compiler memory for a shorter query path. `build_options` caps construction work; these are not hard compiler-resource limits—see [adjusting compile-time budgets](#adjusting-compile-time-budgets).

## Compile-time algorithms

The builder first detects duplicate keys. Under the default policies it chooses a dedicated path from the key type and compile-time budgets; custom policies and other multi-key configurations use the `phastr` fallback.

| Path | Compile-time work |
| --- | --- |
| `direct` | Compute the range and span of an integer or enum key set. If compact enough, address by offset; an ordered contiguous range can use the declaration index directly without a slot table. |
| `selected_bytes` | For default-policy strings with `N <= 256`: sort and group by current features, score byte positions with a counting histogram, and choose up to seven; combine them with length and search for slots. |
| `perfect_hash` | Try seeds for key signatures, mix them, and map to a power-of-two slot count; adopt a collision-free candidate. |
| `phastr` | Fallback: use 8-bit seeds, rotated layouts, and bucket placement; bump unplaceable keys to later levels and remap. |

These searches are driven by `consteval`; candidate enumeration does not run at runtime. `report()` gives the chosen backend, logical slot count, metadata size, and counters for seed search, feature scoring, and fallback attempts. [Build budgets](#adjusting-compile-time-budgets) limit some of this work.

## Quick start

Requires C++26 and GCC 16.2. Add the `include` directory to the compiler search path. Examples use `std::print`, which requires linking `stdc++exp` with GCC 16.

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
static_assert(methods.at("POST") == "create");
static_assert(!methods.contains("DELETE"));
static_assert(methods.verify());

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

```bash
g++ -std=c++26 -O2 -Iinclude example.cpp -lstdc++exp -o example
./example
```

`find` returns a const iterator, equal to `end()` on a miss. `static_assert(methods.verify())` checks during constant evaluation that every member key locates its own entry. Structured bindings unpack entries into named keys and values.

## Build from an array

A `std::array<std::pair<Key, Value>, N>` can be passed directly to the factory; use `make_map<Key, Value>()` for an empty map.

```cpp
#include <tessera/tessera.hpp>

#include <array>
#include <print>
#include <string_view>
#include <utility>

constexpr auto responses = std::to_array<std::pair<int, std::string_view>>({
    {200, "OK"},
    {404, "Not Found"},
    {500, "Internal Error"},
});
constexpr auto status_text = tessera::make_map(responses);

int main() {
  constexpr auto status = 404;
  if (const auto it = status_text.find(status); it != status_text.end()) {
    const auto& [code, text] = *it;
    std::println("{} {}", code, text);
  }
}
```

## Real-world examples

The complete tables below use the repository's `src/datasets.hpp`; compile from the repository root with `-I.` and the quick-start command linking `stdc++exp`. The data is evaluated at compile time; runtime only queries.

### Element atomic mass

Element symbol to standard atomic weight, 92 entries; unknown symbols miss.

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

constexpr auto atomic_mass = tessera::make_map(tessera_datasets::elements);
static_assert(atomic_mass.size() == tessera_datasets::element_count);
static_assert(atomic_mass.verify());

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

### RNA codon translation

Complete table of 64 RNA codons; `*` marks a stop. The program translates `AUGUUUUGGUAA` to `MFW`.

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

### Stock ticker lookup

135 stock ticker sample quotes, including varied key lengths and the dotted `BRK.B`. Prices are illustrative values from `src/datasets.hpp`, not live market data.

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

## Adjust compile-time budgets

`adaptive_map` template arguments are `Key, Value, N, Hash, Equal, Options`. When passing custom `build_options`, use the array overload with its full template arguments.

```cpp
#include <tessera/tessera.hpp>

#include <array>
#include <functional>
#include <print>
#include <string_view>
#include <utility>

constexpr auto responses = std::to_array<std::pair<int, std::string_view>>({
    {404, "Not Found"},
    {429, "Too Many Requests"},
    {500, "Internal Error"},
});
constexpr tessera::build_options options{
    .search_budget = 4096,
    .max_table_bytes = 16 * 1024,
    .feature_search_budget = 100'000,
    .phastr_attempt_budget = 256,
};
constexpr auto errors =
    tessera::make_map<int, std::string_view, responses.size(), tessera::default_hash<int>,
                      std::equal_to<>, options>(responses);

static_assert(errors.verify());

int main() {
  const auto report = errors.report();
  std::println("backend={} metadata={} feature_work={}", tessera::backend_name(report.algorithm),
               report.metadata_bytes, report.feature_work);
  for (const auto& [code, message] : errors) {
    std::println("{} {}", code, message);
  }
}
```

| Option | Default | Limit |
| --- | --- | --- |
| `optimize` | `objective::lookup_latency` | Construction preference; also `table_size` |
| `search_budget` | `100'000` | Seed candidates attempted |
| `feature_search_budget` | `1'000'000` | Keys scanned for feature scoring, `N` per candidate position |
| `phastr_attempt_budget` | `1000` | PHastR last-level placement attempts |
| `max_table_bytes` | `65'536` | Persistent lookup state including reserved capacity; checked before search |

Setting `feature_search_budget` or `search_budget` to `0` skips that search. `direct` can still succeed; other configurations may fall back to PHastR. The PHastR budget counts last-level attempts only. These budgets do not guarantee total compilation time or compiler memory; also set the compiler's constant-evaluation operation limit and external timeouts.

## API at a glance

| Operation | Behavior |
| --- | --- |
| `find(query)` | Returns `const_iterator`; `end()` on a miss |
| `contains(query)` / `count(query)` | Membership check; hit count is `1` |
| `at(query)` | Returns `const Value&`; throws `out_of_range` on a miss |
| `value_assume_present(query)` | Returns a const value reference; caller guarantees the key exists, full equality check omitted |
| `begin()` / `end()` | Read-only iteration in declaration order; `size()` and `empty()` report its size |
| `verify()` | `consteval` validation |
| `report()` | Backend, slot count, metadata size, and search counters |

With default policies, integer and enum queries require the exact key type. `std::string_view` and `std::string` keys accept string literals, `const char*`, `std::string_view`, and `std::string`. A `std::string_view` borrows characters and the referenced storage must outlive the map. Dynamic `std::string` allocations generally cannot become persistent `constexpr` objects.

## Build and test

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/tessera_demo
```

Tests fetch GoogleTest 1.17.0 through CMake. Source style uses the repository's `.clang-format` and can be applied with `clice format --workspace . <file>`.

## License

[MITNC-1.0](LICENSE) is a source-available license derived from MIT. Anthropic, PBC and its affiliates are excluded from the license; see [LICENSE](LICENSE) for the complete terms.