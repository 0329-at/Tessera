// Multi-dimensional, workload-shaped comparisons for Tessera.
//
// The synthetic suite in tessera_benchmarks.cpp isolates integer and fixed-size
// string keys with uniform hit/miss traffic. This suite adds realistic key
// shapes, variable lengths, and a skewed mixed hit/miss request stream.
//
// Every dataset is deterministic and self-contained; these are modelled access
// patterns, not traces captured from a production service. One executable per
// TESSERA_SCENARIO_N bounds constexpr and template-instantiation work.
#include <benchmark/benchmark.h>

#include <tessera/tessera.hpp>

#include <frozen/bits/elsa_std.h>
#include <frozen/unordered_map.h>

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef TESSERA_SCENARIO_N
#define TESSERA_SCENARIO_N 1024
#endif
#ifndef TESSERA_SCENARIO_WITH_FROZEN
#define TESSERA_SCENARIO_WITH_FROZEN 1
#endif

namespace scenario_bench {

constexpr std::size_t N = TESSERA_SCENARIO_N;
static_assert(N >= 32 && N <= 16384, "the field dataset has 16384 distinct names");
using value_type = std::uint32_t;

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

template <class Key>
constexpr std::array<std::pair<Key, value_type>, N>
make_items(const std::array<Key, N>& keys) {
    std::array<std::pair<Key, value_type>, N> items{};
    for (std::size_t i = 0; i < N; ++i) {
        items[i] = {keys[i], static_cast<value_type>(i + 1)};
    }
    return items;
}

// ---- 64-bit numeric identifiers ------------------------------------------------
// splitmix64 is a bijection. Inputs [0, N) and [N, 2N) therefore give two
// disjoint sets of pseudo-random 64-bit identifiers.
constexpr std::array<std::uint64_t, N> make_id64_keys() {
    std::array<std::uint64_t, N> keys{};
    for (std::size_t i = 0; i < N; ++i) {
        keys[i] = splitmix64(i);
    }
    return keys;
}

constexpr std::array<std::uint64_t, N> make_id64_misses() {
    std::array<std::uint64_t, N> keys{};
    for (std::size_t i = 0; i < N; ++i) {
        keys[i] = splitmix64(N + i);
    }
    return keys;
}

// ---- canonical 36-byte UUID-shaped request identifiers ------------------------
template <std::size_t Width, std::size_t Count>
constexpr std::array<std::string_view, Count>
make_fixed_views(const std::array<std::array<char, Width>, Count>& storage) {
    std::array<std::string_view, Count> views{};
    for (std::size_t i = 0; i < Count; ++i) {
        views[i] = std::string_view{storage[i].data(), Width};
    }
    return views;
}

constexpr std::array<std::array<char, 36>, N> make_uuid_storage() {
    constexpr char hex[] = "0123456789abcdef";
    std::array<std::array<char, 36>, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        // An odd multiplier is a bijection modulo 2^32, so the first eight
        // hex digits make every generated identifier unique.
        const auto tag = static_cast<std::uint32_t>(i) * 2654435761U;
        for (std::size_t p = 0; p < 8; ++p) {
            out[i][p] = hex[(tag >> (28 - 4 * p)) & 15U];
        }
        std::uint64_t random = splitmix64(0x243f6a8885a308d3ULL ^ i);
        for (std::size_t p = 0; p < 36; ++p) {
            if (p < 8) continue;
            if (p == 8 || p == 13 || p == 18 || p == 23) {
                out[i][p] = '-';
                continue;
            }
            random = splitmix64(random + 0x9e3779b97f4a7c15ULL);
            const auto nibble = static_cast<unsigned>(random & 15U);
            if (p == 14) {
                out[i][p] = '4';
            } else if (p == 19) {
                out[i][p] = hex[8U + (nibble & 3U)];
            } else {
                out[i][p] = hex[nibble];
            }
        }
    }
    return out;
}

constexpr auto make_uuid_missing_storage(
    const std::array<std::array<char, 36>, N>& source) {
    auto out = source;
    for (std::size_t i = 0; i < N; ++i) {
        // Original identifiers all have version nibble 4. No generated identifier
        // uses 5, so these are guaranteed misses (not claimed valid RFC UUIDv5s).
        out[i][14] = '5';
    }
    return out;
}

// ---- variable-length text: API paths and dotted configuration names -----------
template <std::size_t Width>
struct text_storage_type {
    std::array<std::array<char, Width>, N> bytes{};
    std::array<std::uint16_t, N> lengths{};
};

template <std::size_t Width>
constexpr std::array<std::string_view, N>
make_text_views(const text_storage_type<Width>& storage) {
    std::array<std::string_view, N> views{};
    for (std::size_t i = 0; i < N; ++i) {
        views[i] = std::string_view{storage.bytes[i].data(), storage.lengths[i]};
    }
    return views;
}

inline constexpr std::array<std::string_view, 12> tenants{
    "acme", "globex", "initech", "umbrella", "stark", "wayne",
    "cyberdyne", "soylent", "hooli", "piedpiper", "contoso", "northwind"};
inline constexpr std::array<std::string_view, 8> domains{
    "orders", "invoices", "customers", "shipments",
    "inventory", "catalog", "payments", "subscriptions"};
inline constexpr std::array<std::string_view, 6> resources{
    "items", "events", "documents", "records", "history", "search"};
inline constexpr std::array<std::string_view, 4> regions{
    "us-east-1", "eu-west-1", "ap-southeast-2", "ca-central-1"};
inline constexpr std::array<std::string_view, 4> views{
    "summary", "detail", "history", "compact"};

using url_storage_type = text_storage_type<96>;

constexpr url_storage_type make_url_storage() {
    url_storage_type out{};
    for (std::size_t i = 0; i < N; ++i) {
        std::size_t length = 0;
        const auto append = [&](std::string_view part) {
            for (char c : part) out.bytes[i][length++] = c;
        };
        append("/api/v1/");
        append(tenants[i % tenants.size()]);
        append("/");
        append(domains[(i / tenants.size()) % domains.size()]);
        append("/");
        append(resources[(i / (tenants.size() * domains.size())) % resources.size()]);
        append("/");

        unsigned id = static_cast<unsigned>(i + 1);
        char reversed[10]{};
        std::size_t digits = 0;
        while (id != 0) {
            reversed[digits++] = static_cast<char>('0' + id % 10);
            id /= 10;
        }
        while (digits != 0) out.bytes[i][length++] = reversed[--digits];

        append("?region=");
        append(regions[(i / (tenants.size() * domains.size() * resources.size())) %
                       regions.size()]);
        append("&view=");
        append(views[(i / (tenants.size() * domains.size() * resources.size() *
                            regions.size())) %
                     views.size()]);
        out.lengths[i] = static_cast<std::uint16_t>(length);
    }
    return out;
}

constexpr url_storage_type make_url_missing_storage(const url_storage_type& source) {
    auto out = source;
    for (std::size_t i = 0; i < N; ++i) {
        // Every key starts with "/api/v1/"; none starts with "/api/v9/".
        out.bytes[i][6] = '9';
    }
    return out;
}

inline constexpr std::array<std::string_view, 16> teams{
    "payments", "shopping", "identity", "logistics", "catalog", "messaging",
    "analytics", "advertising", "search", "media", "gaming", "learning",
    "support", "fraud", "recommendations", "infrastructure"};
inline constexpr std::array<std::string_view, 16> services{
    "checkout", "orders", "billing", "accounts", "sessions", "shipping",
    "inventory", "products", "notifications", "email", "reporting", "experiments",
    "ranking", "streaming", "catalog", "recommender"};
inline constexpr std::array<std::string_view, 8> components{
    "api", "database", "cache", "queue", "worker", "http", "storage", "scheduler"};
inline constexpr std::array<std::string_view, 8> settings{
    "timeout_ms", "max_retries", "pool_size", "batch_size", "enabled",
    "compression", "keepalive_seconds", "concurrency_limit"};

using field_storage_type = text_storage_type<80>;

constexpr field_storage_type make_field_storage() {
    field_storage_type out{};
    for (std::size_t i = 0; i < N; ++i) {
        // All 16*16*8*8 = 16384 combinations are distinct. Visit them through an
        // odd permutation so a prefix of the dataset spans all vocabulary parts.
        const auto p = (static_cast<std::uint32_t>(i) * 4051U) & 16383U;
        std::size_t length = 0;
        const auto append = [&](std::string_view part) {
            for (char c : part) out.bytes[i][length++] = c;
        };
        append(teams[p % teams.size()]);
        append(".");
        append(services[(p / teams.size()) % services.size()]);
        append(".");
        append(components[(p / (teams.size() * services.size())) % components.size()]);
        append(".");
        append(settings[(p / (teams.size() * services.size() * components.size())) %
                        settings.size()]);
        out.lengths[i] = static_cast<std::uint16_t>(length);
    }
    return out;
}

constexpr field_storage_type make_field_missing_storage(const field_storage_type& source) {
    auto out = source;
    for (std::size_t i = 0; i < N; ++i) {
        // Every real name starts with a lowercase letter.
        out.bytes[i][0] = static_cast<char>(out.bytes[i][0] - 'a' + 'A');
    }
    return out;
}

// ---- dataset descriptions -----------------------------------------------------
struct id64_tag {
    static constexpr std::string_view name() noexcept { return "id64"; }
};
struct uuid_tag {
    static constexpr std::string_view name() noexcept { return "uuid36"; }
};
struct url_tag {
    static constexpr std::string_view name() noexcept { return "rest_url"; }
};
struct field_tag {
    static constexpr std::string_view name() noexcept { return "dotted_key"; }
};

template <class Tag>
struct dataset;

template <>
struct dataset<id64_tag> {
    using key_type = std::uint64_t;
    inline static constexpr auto keys = make_id64_keys();
    inline static constexpr auto misses = make_id64_misses();
    inline static constexpr auto items = make_items(keys);
};

template <>
struct dataset<uuid_tag> {
    using key_type = std::string_view;
    inline static constexpr auto storage = make_uuid_storage();
    inline static constexpr auto keys = make_fixed_views<36>(storage);
    inline static constexpr auto missing_storage = make_uuid_missing_storage(storage);
    inline static constexpr auto misses = make_fixed_views<36>(missing_storage);
    inline static constexpr auto items = make_items(keys);
};

template <>
struct dataset<url_tag> {
    using key_type = std::string_view;
    inline static constexpr auto storage = make_url_storage();
    inline static constexpr auto keys = make_text_views(storage);
    inline static constexpr auto missing_storage = make_url_missing_storage(storage);
    inline static constexpr auto misses = make_text_views(missing_storage);
    inline static constexpr auto items = make_items(keys);
};

template <>
struct dataset<field_tag> {
    using key_type = std::string_view;
    inline static constexpr auto storage = make_field_storage();
    inline static constexpr auto keys = make_text_views(storage);
    inline static constexpr auto missing_storage = make_field_missing_storage(storage);
    inline static constexpr auto misses = make_text_views(missing_storage);
    inline static constexpr auto items = make_items(keys);
};

// ---- tables -------------------------------------------------------------------
template <class Tag>
struct compile_tables {
    inline static constexpr auto tessera_map = tessera::make_map(dataset<Tag>::items);
#if TESSERA_SCENARIO_WITH_FROZEN
    inline static constexpr auto frozen_map = frozen::make_unordered_map(dataset<Tag>::items);
#endif
};

template <class Key>
using dense_map_type = ankerl::unordered_dense::map<Key, value_type>;
template <class Key>
using std_map_type = std::unordered_map<Key, value_type>;

template <class Table, class Items>
Table make_dense(const Items& items) {
    Table table;
    table.reserve(N);
    for (const auto& [key, value] : items) table.emplace(key, value);
    return table;
}

template <class Table, class Items>
Table make_std_map(const Items& items) {
    Table table;
    table.max_load_factor(1.0F);
    table.reserve(N);
    for (const auto& [key, value] : items) table.emplace(key, value);
    return table;
}

template <class Tag>
struct runtime_tables {
    using key_type = typename dataset<Tag>::key_type;
    inline static const auto dense_map =
        make_dense<dense_map_type<key_type>>(dataset<Tag>::items);
    inline static const auto std_map =
        make_std_map<std_map_type<key_type>>(dataset<Tag>::items);
};

// ---- query streams ------------------------------------------------------------
template <class Tag>
struct query_sets {
    using key_type = typename dataset<Tag>::key_type;
    std::array<key_type, N> hit{};
    std::array<key_type, N> miss{};
    std::array<key_type, N> mixed{};
    std::array<unsigned char, N> mixed_is_hit{};
    double top_ten_hit_share = 0.0; // percent of hit probability mass in the top 10% ranks
    std::size_t mixed_hits = 0;
};

template <class Tag>
void init_query_sets(query_sets<Tag>& queries) {
    using ds = dataset<Tag>;
    std::uint64_t state = 0x6a09e667f3bcc909ULL;
    const auto next_random = [&state]() -> std::uint64_t {
        state = splitmix64(state);
        return state;
    };

    std::vector<std::size_t> order(N);
    for (std::size_t i = 0; i < N; ++i) order[i] = i;
    for (std::size_t i = N; i > 1; --i) {
        const std::size_t j = static_cast<std::size_t>(next_random() % i);
        std::swap(order[i - 1], order[j]);
    }
    for (std::size_t i = 0; i < N; ++i) {
        queries.hit[i] = ds::keys[order[i]];
        queries.miss[i] = ds::misses[order[i]];
    }
    for (std::size_t i = N; i > 1; --i) {
        const std::size_t j = static_cast<std::size_t>(next_random() % i);
        std::swap(queries.miss[i - 1], queries.miss[j]);
    }

    // Zipf(1.1) over hit keys, plus uniform misses. This models a request stream
    // where a small hot set receives most successful lookups and some requests
    // ask for keys that are not in the read-only table.
    constexpr double exponent = 1.1;
    std::vector<double> cumulative(N);
    double total_weight = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        total_weight += 1.0 / std::pow(static_cast<double>(i + 1), exponent);
        cumulative[i] = total_weight;
    }
    const std::size_t top_count = std::max<std::size_t>(1, N / 10);
    double top_weight = 0.0;
    for (std::size_t i = 0; i < top_count; ++i) {
        top_weight += 1.0 / std::pow(static_cast<double>(i + 1), exponent);
    }
    queries.top_ten_hit_share = 100.0 * top_weight / total_weight;

    const std::size_t miss_count = N / 10;
    const std::size_t hit_count = N - miss_count;
    queries.mixed_hits = hit_count;
    for (std::size_t i = 0; i < hit_count; ++i) {
        constexpr double unit = 1.0 / 9007199254740992.0; // 2^53
        const double u = static_cast<double>(next_random() >> 11) * unit;
        const auto it = std::lower_bound(cumulative.begin(), cumulative.end(),
                                         u * total_weight);
        const auto rank = static_cast<std::size_t>(it - cumulative.begin());
        queries.mixed[i] = ds::keys[rank == N ? N - 1 : rank];
        queries.mixed_is_hit[i] = 1;
    }
    for (std::size_t i = hit_count; i < N; ++i) {
        queries.mixed[i] = ds::misses[next_random() % N];
        queries.mixed_is_hit[i] = 0;
    }
    for (std::size_t i = N; i > 1; --i) {
        const std::size_t j = static_cast<std::size_t>(next_random() % i);
        std::swap(queries.mixed[i - 1], queries.mixed[j]);
        std::swap(queries.mixed_is_hit[i - 1], queries.mixed_is_hit[j]);
    }
}

template <class Tag>
const query_sets<Tag>& get_query_sets() {
    static query_sets<Tag> queries{};
    static const bool initialized = [] {
        init_query_sets(queries);
        return true;
    }();
    (void)initialized;
    return queries;
}

// ---- timed lookup loops -------------------------------------------------------
template <class Table, class Queries>
void lookup_sequence(benchmark::State& state, const Table& table, const Queries& queries) {
    std::uint64_t checksum = 0;
    for (auto _ : state) {
        for (std::size_t i = 0; i < N; ++i) {
            const auto it = table.find(queries[i]);
            if (it != table.end()) {
                checksum += static_cast<std::uint64_t>(it->second);
            }
        }
        benchmark::DoNotOptimize(checksum);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(N));
}

// Precomputed-token lookup: hashing happens once in setup, the timed loop still
// evaluates the bucket word, Bloom bit and full key.  Tokens are opaque and map-bound;
// this is the opt-in fast path for clients that reuse the same queries.
template <class Table, class Queries>
void lookup_sequence_prehashed(benchmark::State& state, const Table& table, const Queries& queries) {
    using token_type = typename Table::hashed_key;
    std::vector<token_type> tokens;
    tokens.reserve(N);
    for (std::size_t i = 0; i < N; ++i) {
        tokens.push_back(table.hash_for(queries[i]));
    }
    std::uint64_t checksum = 0;
    for (auto _ : state) {
        for (std::size_t i = 0; i < N; ++i) {
            const auto it = table.find(queries[i], tokens[i]);
            if (it != table.end()) {
                checksum += static_cast<std::uint64_t>(it->second);
            }
        }
        benchmark::DoNotOptimize(checksum);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(N));
}

// W: 0 uniform hit, 1 uniform miss, 2 mixed 90% Zipf hits + 10% misses.
template <int W, class Table, class Queries>
void lookup_workload(benchmark::State& state, const Table& table, const Queries& queries) {
    if constexpr (W == 0) {
        lookup_sequence(state, table, queries.hit);
    } else if constexpr (W == 1) {
        lookup_sequence(state, table, queries.miss);
    } else {
        lookup_sequence(state, table, queries.mixed);
    }
}

// L: 0 Tessera, 1 unordered_dense, 2 std::unordered_map, 3 frozen.
template <class Tag, int W, int L>
void run_scenario(benchmark::State& state) {
    const auto& queries = get_query_sets<Tag>();
    if constexpr (L == 0) {
        lookup_workload<W>(state, compile_tables<Tag>::tessera_map, queries);
    } else if constexpr (L == 1) {
        lookup_workload<W>(state, runtime_tables<Tag>::dense_map, queries);
    } else if constexpr (L == 2) {
        lookup_workload<W>(state, runtime_tables<Tag>::std_map, queries);
#if TESSERA_SCENARIO_WITH_FROZEN
    } else if constexpr (L == 3) {
        lookup_workload<W>(state, compile_tables<Tag>::frozen_map, queries);
#endif
    }
}

template <class Tag, int W>
void run_prehashed(benchmark::State& state) {
    const auto& queries = get_query_sets<Tag>();
    const auto& table = compile_tables<Tag>::tessera_map;
    if constexpr (W == 0) {
        lookup_sequence_prehashed(state, table, queries.hit);
    } else if constexpr (W == 1) {
        lookup_sequence_prehashed(state, table, queries.miss);
    } else {
        lookup_sequence_prehashed(state, table, queries.mixed);
    }
}

template <class Tag>
void register_dataset() {
    const std::string base = std::string(Tag::name()) + "/";
    benchmark::RegisterBenchmark("tessera/" + base + "hit", &run_scenario<Tag, 0, 0>);
    benchmark::RegisterBenchmark("tessera/" + base + "miss", &run_scenario<Tag, 1, 0>);
    benchmark::RegisterBenchmark("tessera/" + base + "mixed90_zipf", &run_scenario<Tag, 2, 0>);
    // Tessera-only extension: the same queries via a reusable opaque hash token.
    benchmark::RegisterBenchmark("tessera_prehashed/" + base + "hit", &run_prehashed<Tag, 0>);
    benchmark::RegisterBenchmark("tessera_prehashed/" + base + "miss", &run_prehashed<Tag, 1>);
    benchmark::RegisterBenchmark("tessera_prehashed/" + base + "mixed90_zipf", &run_prehashed<Tag, 2>);
    benchmark::RegisterBenchmark("unordered_dense/" + base + "hit", &run_scenario<Tag, 0, 1>);
    benchmark::RegisterBenchmark("unordered_dense/" + base + "miss", &run_scenario<Tag, 1, 1>);
    benchmark::RegisterBenchmark("unordered_dense/" + base + "mixed90_zipf", &run_scenario<Tag, 2, 1>);
    benchmark::RegisterBenchmark("std/unordered_map/" + base + "hit", &run_scenario<Tag, 0, 2>);
    benchmark::RegisterBenchmark("std/unordered_map/" + base + "miss", &run_scenario<Tag, 1, 2>);
    benchmark::RegisterBenchmark("std/unordered_map/" + base + "mixed90_zipf", &run_scenario<Tag, 2, 2>);
#if TESSERA_SCENARIO_WITH_FROZEN
    benchmark::RegisterBenchmark("frozen/" + base + "hit", &run_scenario<Tag, 0, 3>);
    benchmark::RegisterBenchmark("frozen/" + base + "miss", &run_scenario<Tag, 1, 3>);
    benchmark::RegisterBenchmark("frozen/" + base + "mixed90_zipf", &run_scenario<Tag, 2, 3>);
#endif
}

template <class Tag, class Table>
bool validate_table(const Table& table) {
    using ds = dataset<Tag>;
    const auto& queries = get_query_sets<Tag>();
    for (std::size_t i = 0; i < N; ++i) {
        const auto it = table.find(ds::keys[i]);
        if (it == table.end() || it->second != static_cast<value_type>(i + 1)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (table.find(ds::misses[i]) != table.end()) return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
        const bool found = table.find(queries.mixed[i]) != table.end();
        if (found != (queries.mixed_is_hit[i] != 0)) return false;
    }
    return true;
}

template <class Tag>
void report_dataset() {
    using ds = dataset<Tag>;
    using key_type = typename ds::key_type;
    const auto& queries = get_query_sets<Tag>();
    std::size_t min_bytes = 0;
    std::size_t max_bytes = 0;
    double mean_bytes = 0.0;
    if constexpr (std::is_integral_v<key_type>) {
        min_bytes = max_bytes = sizeof(key_type);
        mean_bytes = static_cast<double>(sizeof(key_type));
    } else {
        min_bytes = static_cast<std::size_t>(-1);
        std::size_t total = 0;
        for (const auto key : ds::keys) {
            min_bytes = std::min(min_bytes, key.size());
            max_bytes = std::max(max_bytes, key.size());
            total += key.size();
        }
        mean_bytes = static_cast<double>(total) / static_cast<double>(N);
    }
    const std::string name(Tag::name());
    std::printf("\n[%s] N=%zu; key bytes min=%zu max=%zu mean=%.2f\n",
                name.c_str(), N, min_bytes, max_bytes, mean_bytes);
    std::printf("  mixed workload: %zu/%zu hits (%.1f%%), Zipf exponent 1.1; "
                "top 10%% of hit ranks receive %.1f%% of hit mass\n",
                queries.mixed_hits, N, 100.0 * static_cast<double>(queries.mixed_hits) / N,
                queries.top_ten_hit_share);

    const auto& ct = compile_tables<Tag>{};
    const auto& tm = ct.tessera_map;
    std::printf("  tessera        object=%zu entries=%zu metadata=%zu buckets=%zu bucket_word_bytes=%zu\n",
                sizeof(tm), sizeof(tm.entries_), sizeof(tm) - sizeof(tm.entries_),
                tm.bucket_words_.size(), sizeof(typename std::decay_t<decltype(tm)>::bucket_word_type));
#if TESSERA_SCENARIO_WITH_FROZEN
    std::printf("  frozen         object=%zu\n", sizeof(ct.frozen_map));
#endif
    const auto& dm = runtime_tables<Tag>::dense_map;
    const std::size_t dense_values = dm.values().capacity() * sizeof(typename dense_map_type<key_type>::value_type);
    std::printf("  unordered_dense object=%zu index=%zu values=%zu total=%zu\n",
                sizeof(dm), dm.index_bytes(), dense_values, sizeof(dm) + dm.index_bytes() + dense_values);
    const auto& sm = runtime_tables<Tag>::std_map;
    std::printf("  std::unordered_map object=%zu buckets=%zu (heap not counted)\n",
                sizeof(sm), sm.bucket_count());

    bool valid = validate_table<Tag>(ct.tessera_map) &&
                 validate_table<Tag>(runtime_tables<Tag>::dense_map) &&
                 validate_table<Tag>(runtime_tables<Tag>::std_map);
#if TESSERA_SCENARIO_WITH_FROZEN
    valid = valid && validate_table<Tag>(ct.frozen_map);
#endif
    std::printf("  validated all tables: %s\n", valid ? "yes" : "NO");
    if (!valid) std::abort();
}

} // namespace scenario_bench

int main(int argc, char** argv) {
    using namespace scenario_bench;
    std::printf("Tessera workload-shaped scenarios: N=%zu, keys=%s\n", N,
                TESSERA_SCENARIO_WITH_FROZEN ? "4 libraries" : "3 libraries");
    report_dataset<id64_tag>();
    report_dataset<uuid_tag>();
    report_dataset<url_tag>();
    report_dataset<field_tag>();
    std::printf("\n");

    register_dataset<id64_tag>();
    register_dataset<uuid_tag>();
    register_dataset<url_tag>();
    register_dataset<field_tag>();

    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}
