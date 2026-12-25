# Tessera

Tessera is a header-only C++26 library for read-only maps over a fixed set of keys. It has no external library dependencies and uses standard-library key types, including `std::string_view` and `std::string`. GCC 16 with C++26 is the supported build environment.

The public entry point is `<tessera/tessera.hpp>`. Create maps with the STL-style `make_map` factory shown below. Backend selection is automatic.

## STL-style initialization

Specify the key and value types once and supply ordinary braced pairs. The factory deduces the number of elements. Construction and backend selection take place during constant evaluation.

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

constexpr auto codes = tessera::make_map<int, std::string_view>({
    {200, "OK"},
    {404, "Not Found"},
    {500, "Internal Error"}
});
static_assert(codes.at(200) == "OK");

constexpr auto methods = tessera::make_map<std::string_view, int>({
    {"GET", 1},
    {"POST", 2},
    {"PATCH", 3}
});
static_assert(methods.contains("GET"));

auto found = methods.find("POST");
if (found != methods.end()) {
    int code = found->second;
    // Use code.
}
```

The result is an `adaptive_map<Key, Value, N>`. The map stores its pairs in declaration order and exposes const iterators. Values need no default constructor. The map is read-only and provides no insertion, erasure, `operator[]`, or value mutation.

### Array construction

An existing `std::array<std::pair<Key, Value>, N>` can also supply the pairs. Its contents must be available during constant evaluation. Use the zero-argument factory for an empty map.

```cpp
#include <array>
#include <utility>

constexpr std::array<std::pair<int, int>, 2> entries{{
    {10, 100}, {11, 200}
}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
static_assert(numbers.at(10) == 100);
static_assert(empty.empty());
```

`adaptive_map` can be constructed directly from the same array. Its template parameters are `Key`, `Value`, `N`, `Hash`, `Equal`, and `Options`, with defaults for the last three. The array factory exposes the same template parameters. A custom hash and equality policy must support constant evaluation during construction.

## Lookup and string keys

The public lookup and inspection API includes the following operations.

| Operation | Result |
| --- | --- |
| `find(query)` | Const iterator to the pair, or `end()` on a miss |
| `contains(query)` | Membership as `bool` |
| `count(query)` | `1` for a hit, `0` for a miss |
| `at(query)` | Const reference to the value, throws `tessera::out_of_range` on a miss |
| `value_assume_present(query)` | Const reference to the value, with a precondition that the key exists |
| `size()`, `empty()` | Element count and emptiness |
| `begin()`, `end()`, `cbegin()`, `cend()` | Const iteration in declaration order |
| `verify()` | Compile-time verification that every stored key is found |
| `report()` | Construction and metadata statistics |

With the default policies, string-keyed maps accept string literals, `const char*`, `std::string_view`, and `std::string` queries. Ordinary string queries are converted to a view once per lookup and that view is reused for lookup and equality checking. Integer and enum queries must have the key type. Unsupported queries are rejected by compile-time constraints.

`std::string_view` keys borrow their character storage. String literals have sufficient lifetime. Other referenced storage must outlive the map. `std::string` keys own their characters, subject to the standard library and constant-evaluation rules. In particular, dynamically allocated string storage cannot generally escape constant evaluation into a persistent `constexpr` object. Tessera provides no separate string class.

## Build report

`report()` returns a `build_report`. `backend_name(report.algorithm)` gives the selected backend name.

| Field | Meaning |
| --- | --- |
| `algorithm` | Selected lookup backend |
| `key_count` | Number of stored pairs |
| `slot_count` | Logical slot count of the selected layout |
| `metadata_bytes` | `sizeof` the persistent lookup state, excluding stored pairs |
| `search_attempts` | Seed candidates tried across slot sizes |
| `selected_byte_count` | String-byte positions retained by the selected layout |
| `feature_work` | Keys scanned while scoring candidate string-byte positions |
| `fallback_attempts` | PHastR last-level placement attempts |

The builder selects among the following internal paths.

- `empty` and `singleton` handle zero and one key.
- `direct` handles integer ranges, including supported layouts with holes or reordered declarations. An identity range can calculate the declaration position directly.
- `selected_bytes` selects at most seven string-byte positions, combines them with length, and searches for a collision-free slot mapping.
- `perfect_hash` performs the general single-candidate seed search.
- `phastr` retains PHastR as the internal fallback and comparison baseline when the other search paths are unavailable or unsuccessful.

For `selected_bytes` and `perfect_hash`, lookup computes a candidate slot and checks the complete key. String length or prefix checks can reject a query earlier. The direct path validates the range mapping. Backend choice is an implementation detail and provides no universal speed guarantee.

The three work counters describe separate construction stages. They are not compiler operation counts or elapsed-time estimates. `feature_work` increases by `N` for each candidate byte position scored. It excludes sorting, signature updates, duplicate validation, and other setup. `fallback_attempts` counts last-level attempts, excluding earlier PHastR placement and hashing work. Counters retain work spent on unsuccessful search paths before the final backend is selected.

The object type and storage capacity depend on template parameters. With the default policies, fast slot capacity is `bit_ceil(16 * N)` for integer, enum, and standard string keys when `2 <= N <= 256`. Integer and enum maps use `bit_ceil(2 * N)` when `257 <= N <= 4096`, so `direct` remains available when the range fits that capacity and the metadata budget. Other configurations have no fast slot storage and use PHastR for two or more keys. String feature selection is available for up to 256 keys.

Fast storage and fallback storage share a variant whose size accommodates its largest alternative. A small logical layout therefore retains the capacity reserved by the map type, including when direct lookup needs no source-slot table. `metadata_bytes` includes the description, reserved capacity, alignment, and variant overhead. Use it together with `sizeof(map)` when assessing storage. `slot_count` alone does not describe object size.

## Build options and limits

Pass a constant `build_options` value through the `Options` template parameter of `adaptive_map` or the array factory.

| Option | Default | Scope |
| --- | --- | --- |
| `optimize` | `objective::lookup_latency` | Construction objective, alternatively `objective::table_size` |
| `search_budget` | `100'000` | Seed candidates across slot sizes |
| `feature_search_budget` | `1'000'000` | Key scans used to score candidate string-byte positions |
| `phastr_attempt_budget` | `1000` | PHastR last-level placement attempts |
| `max_table_bytes` | `65'536` | Persistent lookup metadata, including reserved capacity |

```cpp
constexpr tessera::build_options options{
    .search_budget = 4096,
    .feature_search_budget = 100'000,
    .phastr_attempt_budget = 1000
};
constexpr auto tuned = tessera::make_map<
    int, int, 2, tessera::default_hash<int>, std::equal_to<>, options>(entries);
```

The example reuses `entries` from the array example. Each budget applies independently.

- `feature_search_budget = 0` skips greedy feature selection. If a full candidate-position scan would exceed the remaining budget, selection stops and the builder uses full-key signatures for seed search.
- `search_budget = 0` skips seed search. Direct layouts can still succeed. Other inputs may require PHastR.
- PHastR construction fails if it needs further last-level placement attempts after exhausting `phastr_attempt_budget`. A zero budget permits no such attempts.
- `max_table_bytes` is checked against the map type's persistent lookup state before search begins. Exceeding it fails constant evaluation. Selecting a smaller logical layout cannot shrink fixed storage.
- These options do not bound total compilation time or compiler memory. Duplicate checking, sorting, hashing, earlier PHastR placement, and compiler overhead also consume resources. Use compiler constant-evaluation limits, external timeouts, and controlled build parallelism for resource protection.
- Construction is `consteval`. Keys and values must be suitable for constant evaluation, and duplicate keys are rejected during construction.
- Runtime lookup reads the backend parameters stored in the map object. Compile-time construction alone does not guarantee that a compiler folds every lookup into constants.

## Building

Include `<tessera/tessera.hpp>` and make the repository's `include` directory available to the compiler, or link the CMake interface target `tessera::tessera`. The library itself requires no external package or linked binary. The demo uses `<print>` and requires `stdc++exp` with GCC. The test configuration downloads GoogleTest.

Direct compilation of the demo uses the following commands.

```bash
g++ -std=c++26 -O2 -Iinclude src/main.cpp -o tessera_demo -lstdc++exp
./tessera_demo
```

Build and run the test suite with CMake 3.30 or later.

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

The optional benchmark target can be built separately.

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_DEMO=OFF -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench --parallel 4 --target tessera_lookup_benchmark
./build/bench/tessera_lookup_benchmark
```

See [the measurement guide](benchmarks/PERFORMANCE.md) for the runtime matrix, compile-resource probes, measurement boundaries, and the status of before/after results.

## Demo

The demo uses ordinary braced pairs for HTTP methods, RNA codons, and dense integer keys. It prints backend reports and demonstrates iterator-returning `find`, `at`, and membership checks.

## License

[MITNC-1.0](LICENSE) is a source-available license derived from MIT. Anthropic, PBC and its affiliates are excluded as described by the license. See [LICENSE](LICENSE) for the complete terms.
