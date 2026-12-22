// Google Benchmark lookup comparison for tessera::map and other hash tables.
//
// One executable instantiates one TESSERA_BENCH_N (see CMakeLists.txt). This
// keeps template instantiation and constexpr work bounded while producing the
// same workloads for every library.
#include <benchmark/benchmark.h>

#include <tessera/tessera.hpp>

#include <frozen/bits/elsa_std.h>
#include <frozen/unordered_map.h>

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <unordered_map>
#include <utility>

#ifndef TESSERA_BENCH_N
#define TESSERA_BENCH_N 1024
#endif
#ifndef TESSERA_BENCH_WITH_FROZEN
#define TESSERA_BENCH_WITH_FROZEN 1
#endif

namespace bench {

constexpr std::size_t N = TESSERA_BENCH_N;
using int_key = std::uint32_t;
using value_type = std::uint32_t;
using string_key = std::string_view;

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

template <std::size_t M>
constexpr auto make_int_keys() {
    std::array<int_key, M> keys{};
    for (std::size_t i = 0; i < M; ++i) {
        // Multiplication by an odd number is a bijection modulo 2^32.
        keys[i] = static_cast<int_key>(i * 2654435761U + 0x12345678U);
    }
    return keys;
}

template <std::size_t M>
inline constexpr auto int_keys = make_int_keys<M>();

template <std::size_t M>
constexpr auto make_int_items() {
    std::array<std::pair<int_key, value_type>, M> items{};
    for (std::size_t i = 0; i < M; ++i) {
        items[i] = {int_keys<M>[i], static_cast<value_type>(i)};
    }
    return items;
}

template <std::size_t M>
inline constexpr auto int_items = make_int_items<M>();

// 16-byte keys with an index-encoding suffix so all keys are distinct.
template <std::size_t M>
constexpr auto make_string_storage() {
    static_assert(M <= 26 * 26 * 26, "three base-26 digits encode the index");
    std::array<std::array<char, 16>, M> out{};
    for (std::size_t i = 0; i < M; ++i) {
        std::uint64_t h = splitmix64(0x5bd1e9955bd1e995ULL + i * 0x9e3779b97f4a7c15ULL);
        for (std::size_t j = 0; j < 13; ++j) {
            h = splitmix64(h);
            out[i][j] = static_cast<char>('A' + h % 26);
        }
        std::uint32_t code = static_cast<std::uint32_t>(i);
        for (std::size_t j = 0; j < 3; ++j) {
            out[i][15 - j] = static_cast<char>('A' + code % 26);
            code /= 26;
        }
    }
    return out;
}

template <std::size_t M>
inline constexpr auto string_storage = make_string_storage<M>();

template <std::size_t M>
constexpr auto make_string_keys() {
    std::array<string_key, M> keys{};
    for (std::size_t i = 0; i < M; ++i) {
        keys[i] = string_key{string_storage<M>[i].data(), string_storage<M>[i].size()};
    }
    return keys;
}

template <std::size_t M>
inline constexpr auto string_keys = make_string_keys<M>();

template <std::size_t M>
constexpr auto make_string_items() {
    std::array<std::pair<string_key, value_type>, M> items{};
    for (std::size_t i = 0; i < M; ++i) {
        items[i] = {string_keys<M>[i], static_cast<value_type>(i)};
    }
    return items;
}

template <std::size_t M>
inline constexpr auto string_items = make_string_items<M>();

// Change one character to lowercase; generated keys contain uppercase only, so
// these queries are guaranteed absent and distinct.
template <std::size_t M>
constexpr auto make_missing_string_storage() {
    auto out = string_storage<M>;
    for (std::size_t i = 0; i < M; ++i) {
        out[i][0] = static_cast<char>('a' + i % 26);
    }
    return out;
}

template <std::size_t M>
inline constexpr auto missing_string_storage = make_missing_string_storage<M>();

template <std::size_t M>
constexpr auto make_missing_strings() {
    std::array<string_key, M> out{};
    for (std::size_t i = 0; i < M; ++i) {
        out[i] = string_key{missing_string_storage<M>[i].data(), missing_string_storage<M>[i].size()};
    }
    return out;
}

template <std::size_t M>
inline constexpr auto missing_strings = make_missing_strings<M>();

template <std::size_t M>
std::array<std::size_t, M> make_shuffled_order() {
    std::array<std::size_t, M> out{};
    for (std::size_t i = 0; i < M; ++i) {
        out[i] = i;
    }
    std::uint64_t state = 0x6a09e667f3bcc909ULL;
    for (std::size_t i = M; i > 1; --i) {
        state = splitmix64(state);
        std::size_t j = static_cast<std::size_t>(state % i);
        std::swap(out[i - 1], out[j]);
    }
    return out;
}

template <std::size_t M>
const std::array<std::size_t, M>& shuffled_order() {
    static const auto value = make_shuffled_order<M>();
    return value;
}

template <std::size_t M>
std::array<int_key, M> make_missing_ints() {
    std::array<int_key, M> out{};
    std::size_t found = 0;
    for (std::uint64_t c = 0; found < M; ++c) {
        const int_key candidate = static_cast<int_key>(splitmix64(c) ^ 0xd1b54a32d192ed03ULL);
        bool exists = false;
        for (const auto& entry : int_items<M>) {
            if (entry.first == candidate) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            out[found++] = candidate;
        }
    }
    return out;
}

template <std::size_t M>
const std::array<int_key, M>& missing_ints() {
    static const auto value = make_missing_ints<M>();
    return value;
}

template <std::size_t M>
struct compile_time_tables {
    inline static constexpr auto tessera_int = tessera::make_map(int_items<M>);
#if TESSERA_BENCH_WITH_FROZEN
    inline static constexpr auto frozen_int = frozen::make_unordered_map(int_items<M>);
#endif
    inline static constexpr auto tessera_string = tessera::make_map(string_items<M>);
#if TESSERA_BENCH_WITH_FROZEN
    inline static constexpr auto frozen_string = frozen::make_unordered_map(string_items<M>);
#endif
};

using dense_int_table = ankerl::unordered_dense::map<int_key, value_type>;
using dense_string_table = ankerl::unordered_dense::map<string_key, value_type>;
using std_int_table = std::unordered_map<int_key, value_type>;
using std_string_table = std::unordered_map<string_key, value_type>;

template <class Table, class Items>
Table make_dense(const Items& items) {
    Table table;
    table.reserve(N);
    for (const auto& [key, value] : items) {
        table.emplace(key, value);
    }
    return table;
}

template <class Table, class Items>
Table make_std_map(const Items& items) {
    Table table;
    table.max_load_factor(1.0F);
    table.reserve(N);
    for (const auto& [key, value] : items) {
        table.emplace(key, value);
    }
    return table;
}

template <std::size_t M>
struct runtime_tables {
    inline static const dense_int_table dense_int = make_dense<dense_int_table>(int_items<M>);
    inline static const dense_string_table dense_string = make_dense<dense_string_table>(string_items<M>);
    inline static const std_int_table std_int = make_std_map<std_int_table>(int_items<M>);
    inline static const std_string_table std_string = make_std_map<std_string_table>(string_items<M>);
};

template <class Table, class Keys>
void find_hit(benchmark::State& state, const Table& table, const Keys& keys) {
    const auto& order = shuffled_order<N>();
    std::uint64_t sum = 0;
    for (auto _ : state) {
        for (std::size_t j = 0; j < N; ++j) {
            const auto it = table.find(keys[order[j]]);
            if (it != table.end()) {
                sum += static_cast<std::uint64_t>(it->second);
            }
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(N));
}

template <class Table, class Keys>
void find_miss(benchmark::State& state, const Table& table, const Keys& keys) {
    const auto& order = shuffled_order<N>();
    std::uint64_t found = 0;
    for (auto _ : state) {
        for (std::size_t j = 0; j < N; ++j) {
            const auto it = table.find(keys[order[j]]);
            if (it != table.end()) {
                ++found;
            }
        }
        benchmark::DoNotOptimize(found);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(N));
}

void tessera_int_hit(benchmark::State& state) {
    find_hit(state, compile_time_tables<N>::tessera_int, int_keys<N>);
}
void tessera_int_miss(benchmark::State& state) {
    find_miss(state, compile_time_tables<N>::tessera_int, missing_ints<N>());
}
#if TESSERA_BENCH_WITH_FROZEN
void frozen_int_hit(benchmark::State& state) {
    find_hit(state, compile_time_tables<N>::frozen_int, int_keys<N>);
}
void frozen_int_miss(benchmark::State& state) {
    find_miss(state, compile_time_tables<N>::frozen_int, missing_ints<N>());
}
#endif
void dense_int_hit(benchmark::State& state) {
    find_hit(state, runtime_tables<N>::dense_int, int_keys<N>);
}
void dense_int_miss(benchmark::State& state) {
    find_miss(state, runtime_tables<N>::dense_int, missing_ints<N>());
}
void std_int_hit(benchmark::State& state) {
    find_hit(state, runtime_tables<N>::std_int, int_keys<N>);
}
void std_int_miss(benchmark::State& state) {
    find_miss(state, runtime_tables<N>::std_int, missing_ints<N>());
}

void tessera_string_hit(benchmark::State& state) {
    find_hit(state, compile_time_tables<N>::tessera_string, string_keys<N>);
}
void tessera_string_miss(benchmark::State& state) {
    find_miss(state, compile_time_tables<N>::tessera_string, missing_strings<N>);
}
#if TESSERA_BENCH_WITH_FROZEN
void frozen_string_hit(benchmark::State& state) {
    find_hit(state, compile_time_tables<N>::frozen_string, string_keys<N>);
}
void frozen_string_miss(benchmark::State& state) {
    find_miss(state, compile_time_tables<N>::frozen_string, missing_strings<N>);
}
#endif
void dense_string_hit(benchmark::State& state) {
    find_hit(state, runtime_tables<N>::dense_string, string_keys<N>);
}
void dense_string_miss(benchmark::State& state) {
    find_miss(state, runtime_tables<N>::dense_string, missing_strings<N>);
}
void std_string_hit(benchmark::State& state) {
    find_hit(state, runtime_tables<N>::std_string, string_keys<N>);
}
void std_string_miss(benchmark::State& state) {
    find_miss(state, runtime_tables<N>::std_string, missing_strings<N>);
}

void register_benchmarks() {
    using namespace benchmark;
    RegisterBenchmark("tessera/int/hit", tessera_int_hit);
    RegisterBenchmark("tessera/int/miss", tessera_int_miss);
#if TESSERA_BENCH_WITH_FROZEN
    RegisterBenchmark("frozen/int/hit", frozen_int_hit);
    RegisterBenchmark("frozen/int/miss", frozen_int_miss);
#endif
    RegisterBenchmark("unordered_dense/int/hit", dense_int_hit);
    RegisterBenchmark("unordered_dense/int/miss", dense_int_miss);
    RegisterBenchmark("std/unordered_map/int/hit", std_int_hit);
    RegisterBenchmark("std/unordered_map/int/miss", std_int_miss);

    RegisterBenchmark("tessera/string16/hit", tessera_string_hit);
    RegisterBenchmark("tessera/string16/miss", tessera_string_miss);
#if TESSERA_BENCH_WITH_FROZEN
    RegisterBenchmark("frozen/string16/hit", frozen_string_hit);
    RegisterBenchmark("frozen/string16/miss", frozen_string_miss);
#endif
    RegisterBenchmark("unordered_dense/string16/hit", dense_string_hit);
    RegisterBenchmark("unordered_dense/string16/miss", dense_string_miss);
    RegisterBenchmark("std/unordered_map/string16/hit", std_string_hit);
    RegisterBenchmark("std/unordered_map/string16/miss", std_string_miss);
}

template <class Table>
bool validate_hits(const Table& table, const auto& keys) {
    for (std::size_t i = 0; i < N; ++i) {
        const auto it = table.find(keys[i].first);
        if (it == table.end() || it->second != i) {
            return false;
        }
    }
    return true;
}

template <class Table>
bool validate_misses(const Table& table, const auto& keys) {
    for (std::size_t i = 0; i < N; ++i) {
        if (table.find(keys[i]) != table.end()) {
            return false;
        }
    }
    return true;
}

void print_memory_report() {
    const auto& ct = compile_time_tables<N>{};
    std::printf("\n=== storage and correctness, N=%zu ===\n", N);
    std::printf("tessera<int>: object=%zu entries=%zu metadata=%zu buckets=%zu bucket_word_bytes=%zu\n",
                sizeof(ct.tessera_int), sizeof(ct.tessera_int.entries_),
                sizeof(ct.tessera_int) - sizeof(ct.tessera_int.entries_),
                ct.tessera_int.bucket_words_.size(), sizeof(decltype(ct.tessera_int)::bucket_word_type));
    std::printf("tessera<string16>: object=%zu entries=%zu metadata=%zu buckets=%zu bucket_word_bytes=%zu\n",
                sizeof(ct.tessera_string), sizeof(ct.tessera_string.entries_),
                sizeof(ct.tessera_string) - sizeof(ct.tessera_string.entries_),
                ct.tessera_string.bucket_words_.size(), sizeof(decltype(ct.tessera_string)::bucket_word_type));
#if TESSERA_BENCH_WITH_FROZEN
    std::printf("frozen<int>: object=%zu; frozen<string16>: object=%zu\n",
                sizeof(ct.frozen_int), sizeof(ct.frozen_string));
#else
    std::printf("frozen: skipped at this size (constant-evaluation memory budget)\n");
#endif
    const auto& di = runtime_tables<N>::dense_int;
    const auto& ds = runtime_tables<N>::dense_string;
    const std::size_t di_bytes = sizeof(di) + di.index_bytes() +
        di.values().capacity() * sizeof(typename dense_int_table::value_type);
    const std::size_t ds_bytes = sizeof(ds) + ds.index_bytes() +
        ds.values().capacity() * sizeof(typename dense_string_table::value_type);
    std::printf("unordered_dense<int>: object=%zu index=%zu total=%zu\n",
                sizeof(di), di.index_bytes(), di_bytes);
    std::printf("unordered_dense<string16>: object=%zu index=%zu total=%zu\n",
                sizeof(ds), ds.index_bytes(), ds_bytes);
    std::printf("std::unordered_map<int>: object=%zu buckets=%zu;\n", sizeof(std_int_table),
                runtime_tables<N>::std_int.bucket_count());
    std::printf("std::unordered_map<string16>: object=%zu buckets=%zu (heap not counted)\n",
                sizeof(std_string_table), runtime_tables<N>::std_string.bucket_count());

    const bool valid =
        validate_hits(ct.tessera_int, int_items<N>) && validate_misses(ct.tessera_int, missing_ints<N>()) &&
#if TESSERA_BENCH_WITH_FROZEN
        validate_hits(ct.frozen_int, int_items<N>) && validate_misses(ct.frozen_int, missing_ints<N>()) &&
#endif
        validate_hits(runtime_tables<N>::dense_int, int_items<N>) &&
        validate_misses(runtime_tables<N>::dense_int, missing_ints<N>()) &&
        validate_hits(runtime_tables<N>::std_int, int_items<N>) &&
        validate_misses(runtime_tables<N>::std_int, missing_ints<N>()) &&
        validate_hits(ct.tessera_string, string_items<N>) &&
        validate_misses(ct.tessera_string, missing_strings<N>) &&
#if TESSERA_BENCH_WITH_FROZEN
        validate_hits(ct.frozen_string, string_items<N>) &&
        validate_misses(ct.frozen_string, missing_strings<N>) &&
#endif
        validate_hits(runtime_tables<N>::dense_string, string_items<N>) &&
        validate_misses(runtime_tables<N>::dense_string, missing_strings<N>) &&
        validate_hits(runtime_tables<N>::std_string, string_items<N>) &&
        validate_misses(runtime_tables<N>::std_string, missing_strings<N>);
    std::printf("all hit/miss answers validated: %s\n\n", valid ? "yes" : "NO");
    if (!valid) {
        std::abort();
    }
}

} // namespace bench

int main(int argc, char** argv) {
    bench::print_memory_report();
    bench::register_benchmarks();
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv)) {
        return 1;
    }
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}
