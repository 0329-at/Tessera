# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Tessera is a zero-dependency, header-only, C++26 compile-time read-only hash map.

## Quick start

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

## Copy the header directly

```cpp
// Add path/to/tessera/include to the include path
#include <tessera/tessera.hpp>
```

### CMake

With FetchContent:

```cmake
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)
FetchContent_MakeAvailable(tessera)

target_link_libraries(my_app PRIVATE tessera::tessera)
```

### xmake

```lua
target("tessera")
    set_kind("headeronly")
    set_languages("c++26")
    add_headerfiles("include/(tessera/**.hpp)")
    add_includedirs("include", {public = true})
    add_cxflags("-freflection", {public = true, force = true})

target("my_app")
    set_kind("binary")
    set_languages("c++26")
    add_files("src/main.cpp")
    add_deps("tessera")
```

## Examples

The examples use the data in [`src/datasets.hpp`](src/datasets.hpp), covering three demonstration scenarios (element atomic masses, RNA codons, and stock tickers).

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
| `find(query)` | Returns a `const_iterator`; returns `end()` when the key is not in the table |
| `contains(query)` / `count(query)` | Whether the key exists; when present, `count` returns `1` |
| `operator[](query)` | Returns a read-only reference to the value; throws `tessera::out_of_range` when not found, and never inserts |
| `operator==(other)` | Compares mappings through the policies and `Value ==`, independent of declaration order |
| `size()` / `empty()` / `begin()` / `end()` / `cbegin()` / `cend()` | Element count, emptiness, and read-only iteration in declaration order |

## Build and test

Build the repository's demo and tests from the Tessera repository root:

CMake:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/tessera_demo
```

xmake:

```bash
xmake f -m release -y
xmake build tessera_demo tessera_tests
xmake run tessera_demo
xmake run tessera_tests
```

Tests use GoogleTest 1.17.0: CMake fetches it at configure time with FetchContent, and xmake uses the matching `gtest` package.
The test target passes `-fconstexpr-ops-limit=1000000000`.

## References

1. **PHastR:** Sebastiano Vigna, *PHastR: Faster Minimal Perfect Hashing with Rotated Layouts*, arXiv:2610.17833. <https://arxiv.org/abs/2610.17833>

2. **static_maps:** Isaac D. Myhal, Oliver Serang, *`static_maps`: consteval std::map and std::unordered_map Implementations in C++23*, arXiv:2602.22506. <https://arxiv.org/abs/2602.22506>

## License

[MITNC-1.0](LICENSE) is a source-available license derived from MIT. Anthropic, PBC and its affiliates are not licensed under it; see [LICENSE](LICENSE) for the full terms.
