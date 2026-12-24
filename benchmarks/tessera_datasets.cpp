// Google Benchmark comparison over three real vocabularies: chemical elements,
// RNA codons and stock tickers.  The synthetic suite in tessera_benchmarks.cpp
// isolates uniform traffic over generated keys; this one measures the table
// shapes applications actually build: very short symbols, fixed three-letter
// codes and a few hundred ticker strings.
#include <benchmark/benchmark.h>

#include <tessera/tessera.hpp>

#include "datasets.hpp"

#include <frozen/bits/elsa_std.h>
#include <frozen/unordered_map.h>

#include <ankerl/unordered_dense.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace dataset_bench {

using namespace tessera_datasets;

constexpr std::size_t kMaxKeyWidth = 8;

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

// ---- query streams ----------------------------------------------------------
// Hits are the table's own keys in a deterministic shuffled order.  Misses keep
// the key's length and shape but are guaranteed absent: the first character is
// replaced by one no key in that dataset uses.

template <class Value, std::size_t N>
constexpr std::array<std::string_view, N>
keys_of(const std::pair<std::string_view, Value> (&items)[N]) {
    std::array<std::string_view, N> keys{};
    for (std::size_t i = 0; i < N; ++i) keys[i] = items[i].first;
    return keys;
}

template <std::size_t N>
constexpr std::array<std::array<char, kMaxKeyWidth>, N>
miss_storage_of(const std::array<std::string_view, N>& keys, char replacement) {
    std::array<std::array<char, kMaxKeyWidth>, N> storage{};
    for (std::size_t i = 0; i < N; ++i) {
        for (std::size_t j = 0; j < keys[i].size(); ++j) storage[i][j] = keys[i][j];
        storage[i][0] = replacement;
    }
    return storage;
}

template <std::size_t N>
constexpr std::array<std::string_view, N>
views_of(const std::array<std::array<char, kMaxKeyWidth>, N>& storage,
         const std::array<std::string_view, N>& shapes) {
    std::array<std::string_view, N> views{};
    for (std::size_t i = 0; i < N; ++i)
        views[i] = std::string_view{storage[i].data(), shapes[i].size()};
    return views;
}

template <std::size_t N>
std::array<std::size_t, N> shuffled_order() {
    std::array<std::size_t, N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = i;
    std::uint64_t state = 0x6a09e667f3bcc909ULL;
    for (std::size_t i = N; i > 1; --i) {
        state = splitmix64(state);
        std::swap(out[i - 1], out[static_cast<std::size_t>(state % i)]);
    }
    return out;
}

// ---- tables -----------------------------------------------------------------

template <class Value, std::size_t N>
constexpr auto items_array(const std::pair<std::string_view, Value> (&items)[N]) {
    return std::to_array(items);
}

// The three datasets, materialised once.
inline constexpr auto element_items = items_array(elements);
inline constexpr auto codon_items = items_array(codons);
inline constexpr auto ticker_items = items_array(tickers);

inline constexpr auto element_keys = keys_of(elements);
inline constexpr auto codon_keys = keys_of(codons);
inline constexpr auto ticker_keys = keys_of(tickers);

inline constexpr auto element_miss_storage = miss_storage_of(element_keys, 'x');
inline constexpr auto codon_miss_storage = miss_storage_of(codon_keys, 'N');
inline constexpr auto ticker_miss_storage = miss_storage_of(ticker_keys, 'x');

inline constexpr auto element_misses = views_of(element_miss_storage, element_keys);
inline constexpr auto codon_misses = views_of(codon_miss_storage, codon_keys);
inline constexpr auto ticker_misses = views_of(ticker_miss_storage, ticker_keys);

inline constexpr auto tessera_elements = tessera::make_map(element_items);
inline constexpr auto tessera_codons = tessera::make_map(codon_items);
inline constexpr auto tessera_tickers = tessera::make_map(ticker_items);

#if TESSERA_DATASETS_WITH_FROZEN
inline constexpr auto frozen_elements = frozen::make_unordered_map(element_items);
inline constexpr auto frozen_codons = frozen::make_unordered_map(codon_items);
inline constexpr auto frozen_tickers = frozen::make_unordered_map(ticker_items);
#endif

template <class Value, std::size_t N>
ankerl::unordered_dense::map<std::string_view, Value>
make_dense(const std::array<std::pair<std::string_view, Value>, N>& items) {
    ankerl::unordered_dense::map<std::string_view, Value> table;
    table.reserve(N);
    for (const auto& entry : items) table.emplace(entry.first, entry.second);
    return table;
}

template <class Value, std::size_t N>
std::unordered_map<std::string_view, Value>
make_std_unordered(const std::array<std::pair<std::string_view, Value>, N>& items) {
    std::unordered_map<std::string_view, Value> table;
    table.max_load_factor(1.0F);
    table.reserve(N);
    for (const auto& entry : items) table.emplace(entry.first, entry.second);
    return table;
}

template <class Value, std::size_t N>
std::map<std::string_view, Value>
make_std_map(const std::array<std::pair<std::string_view, Value>, N>& items) {
    std::map<std::string_view, Value> table;
    for (const auto& entry : items) table.emplace(entry.first, entry.second);
    return table;
}

inline const auto dense_elements = make_dense(element_items);
inline const auto dense_codons = make_dense(codon_items);
inline const auto dense_tickers = make_dense(ticker_items);

inline const auto std_elements = make_std_unordered(element_items);
inline const auto std_codons = make_std_unordered(codon_items);
inline const auto std_tickers = make_std_unordered(ticker_items);

inline const auto tree_elements = make_std_map(element_items);
inline const auto tree_codons = make_std_map(codon_items);
inline const auto tree_tickers = make_std_map(ticker_items);

// ---- measurement ------------------------------------------------------------

template <class Table, class Keys>
void measure_hit(benchmark::State& state, const Table& table, const Keys& keys,
                 const std::array<std::size_t, std::tuple_size_v<Keys>>& order) {
    std::uint64_t sum = 0;
    for (auto _ : state) {
        for (const std::size_t j : order) {
            const auto it = table.find(keys[j]);
            if (it != table.end()) sum += static_cast<std::uint64_t>(it->second);
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(state.iterations() *
                            static_cast<std::int64_t>(std::tuple_size_v<Keys>));
}

template <class Table, class Keys>
void measure_miss(benchmark::State& state, const Table& table, const Keys& keys,
                  const std::array<std::size_t, std::tuple_size_v<Keys>>& order) {
    std::uint64_t found = 0;
    for (auto _ : state) {
        for (const std::size_t j : order) {
            if (table.find(keys[j]) != table.end()) ++found;
        }
        benchmark::DoNotOptimize(found);
    }
    state.SetItemsProcessed(state.iterations() *
                            static_cast<std::int64_t>(std::tuple_size_v<Keys>));
}

#define TESSERA_DATASET_BENCH(lib, name, table, hits, misses, count)                    \
    void lib##_##name##_hit(benchmark::State& state) {                                  \
        measure_hit(state, table, hits, shuffled_order<count>());                       \
    }                                                                                   \
    void lib##_##name##_miss(benchmark::State& state) {                                 \
        measure_miss(state, table, misses, shuffled_order<count>());                    \
    }                                                                                   \
    BENCHMARK(lib##_##name##_hit)->Name(#lib "/" #name "/hit");                         \
    BENCHMARK(lib##_##name##_miss)->Name(#lib "/" #name "/miss")

TESSERA_DATASET_BENCH(tessera, elements, tessera_elements, element_keys, element_misses,
                      element_count);
TESSERA_DATASET_BENCH(tessera, codons, tessera_codons, codon_keys, codon_misses,
                      codon_count);
TESSERA_DATASET_BENCH(tessera, tickers, tessera_tickers, ticker_keys, ticker_misses,
                      ticker_count);

#if TESSERA_DATASETS_WITH_FROZEN
TESSERA_DATASET_BENCH(frozen, elements, frozen_elements, element_keys, element_misses,
                      element_count);
TESSERA_DATASET_BENCH(frozen, codons, frozen_codons, codon_keys, codon_misses,
                      codon_count);
TESSERA_DATASET_BENCH(frozen, tickers, frozen_tickers, ticker_keys, ticker_misses,
                      ticker_count);
#endif

TESSERA_DATASET_BENCH(dense, elements, dense_elements, element_keys, element_misses,
                      element_count);
TESSERA_DATASET_BENCH(dense, codons, dense_codons, codon_keys, codon_misses,
                      codon_count);
TESSERA_DATASET_BENCH(dense, tickers, dense_tickers, ticker_keys, ticker_misses,
                      ticker_count);

TESSERA_DATASET_BENCH(std, elements, std_elements, element_keys, element_misses,
                      element_count);
TESSERA_DATASET_BENCH(std, codons, std_codons, codon_keys, codon_misses, codon_count);
TESSERA_DATASET_BENCH(std, tickers, std_tickers, ticker_keys, ticker_misses,
                      ticker_count);

TESSERA_DATASET_BENCH(tree, elements, tree_elements, element_keys, element_misses,
                      element_count);
TESSERA_DATASET_BENCH(tree, codons, tree_codons, codon_keys, codon_misses, codon_count);
TESSERA_DATASET_BENCH(tree, tickers, tree_tickers, ticker_keys, ticker_misses,
                      ticker_count);

} // namespace dataset_bench

int main(int argc, char** argv) {
    using namespace dataset_bench;
    std::printf("=== real datasets ===\n");
    std::printf("elements: n=%zu buckets=%zu sizeof=%zu\n", element_count,
                decltype(tessera_elements)::bucket_count, sizeof(tessera_elements));
    std::printf("codons:   n=%zu buckets=%zu sizeof=%zu\n", codon_count,
                decltype(tessera_codons)::bucket_count, sizeof(tessera_codons));
    std::printf("tickers:  n=%zu buckets=%zu sizeof=%zu\n", ticker_count,
                decltype(tessera_tickers)::bucket_count, sizeof(tessera_tickers));

    // Every table must answer every hit and reject every generated miss.
    const auto check = [](const auto& table, const auto& hits, const auto& misses) {
        for (const auto key : hits)
            if (table.find(key) == table.end()) return false;
        for (const auto key : misses)
            if (table.find(key) != table.end()) return false;
        return true;
    };
    const bool ok = check(tessera_elements, element_keys, element_misses) &&
                    check(tessera_codons, codon_keys, codon_misses) &&
                    check(tessera_tickers, ticker_keys, ticker_misses);
    std::printf("all hit/miss answers validated: %s\n", ok ? "yes" : "NO");
    if (!ok) return 1;

    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}
