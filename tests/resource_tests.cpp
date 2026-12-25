#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace {

constexpr std::size_t string_count = 128;
constexpr std::size_t string_length = 64;

// Views refer to static storage, including during constant evaluation.
constexpr auto string_storage = [] {
    std::array<std::array<char, string_length>, string_count> storage{};
    constexpr char digits[] = "0123456789abcdef";
    for (std::size_t i = 0; i < storage.size(); ++i) {
        storage[i].fill('p');
        storage[i][string_length - 2] = digits[i / 16];
        storage[i][string_length - 1] = digits[i % 16];
    }
    return storage;
}();

constexpr auto string_entries = [] {
    std::array<std::pair<std::string_view, int>, string_count> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {std::string_view{string_storage[i].data(), string_length},
                      static_cast<int>(i * 3 + 1)};
    return entries;
}();

// These declarations must also compile with GCC's default constexpr operation
// limit of 33554432. Each table is a separate constant expression.
constexpr auto default_string_map = tessera::make_map(string_entries);
constexpr auto zero_feature_string_map = tessera::make_map<
    std::string_view, int, string_count, tessera::default_hash<std::string_view>,
    std::equal_to<>, tessera::build_options{.feature_search_budget = 0}>(string_entries);
constexpr auto tiny_feature_string_map = tessera::make_map<
    std::string_view, int, string_count, tessera::default_hash<std::string_view>,
    std::equal_to<>, tessera::build_options{.feature_search_budget = 1}>(string_entries);

static_assert(default_string_map.verify());
static_assert(zero_feature_string_map.verify());
static_assert(tiny_feature_string_map.verify());
static_assert(default_string_map.at(string_entries[127].first) == 382);
static_assert(zero_feature_string_map.report().feature_work == 0);
static_assert(tiny_feature_string_map.report().feature_work <= 1);

template <class Map>
void expect_exact_string_lookup(const Map& table) {
    ASSERT_EQ(table.size(), string_entries.size());
    for (const auto& [key, value] : string_entries) {
        const auto found = table.find(key);
        ASSERT_NE(found, table.end());
        EXPECT_EQ(found->first, key);
        EXPECT_EQ(found->second, value);
        EXPECT_EQ(table.at(key), value);
        EXPECT_EQ(table.count(key), 1u);

        // Prefix mutations preserve the distinguishing suffix and length,
        // exercising complete equality after a sampled candidate is found.
        std::string query(key);
        for (std::size_t position = 0; position < string_length - 2; ++position) {
            query[position] = position % 2 == 0 ? 'q' : '\0';
            const std::string_view view{query.data(), query.size()};
            EXPECT_EQ(table.find(view), table.end()) << position;
            EXPECT_FALSE(table.contains(view)) << position;
            EXPECT_EQ(table.count(view), 0u) << position;
            query[position] = key[position];
        }
        EXPECT_EQ(table.find(key.substr(0, key.size() - 1)), table.end());
        query.push_back('\0');
        EXPECT_EQ(table.find(std::string_view{query.data(), query.size()}), table.end());
    }
    EXPECT_EQ(table.find(std::string_view{}), table.end());
}

TEST(ResourceBudgets, Default128LongStringsRemainWithinFeatureBudget) {
    EXPECT_LE(default_string_map.report().feature_work,
              tessera::build_options{}.feature_search_budget);
    EXPECT_LE(default_string_map.report().fallback_attempts,
              tessera::build_options{}.phastr_attempt_budget);
    expect_exact_string_lookup(default_string_map);
}

TEST(ResourceBudgets, ZeroFeatureBudgetUsesFullHashWithoutFeatureWork) {
    EXPECT_EQ(zero_feature_string_map.report().algorithm, tessera::backend::perfect_hash);
    EXPECT_EQ(zero_feature_string_map.report().feature_work, 0u);
    EXPECT_EQ(zero_feature_string_map.report().selected_byte_count, 0u);
    expect_exact_string_lookup(zero_feature_string_map);
}

TEST(ResourceBudgets, TinyFeatureBudgetFallsBackWithExactStringEquality) {
    EXPECT_NE(tiny_feature_string_map.report().algorithm, tessera::backend::selected_bytes);
    EXPECT_LE(tiny_feature_string_map.report().feature_work, 1u);
    EXPECT_EQ(tiny_feature_string_map.report().selected_byte_count, 0u);
    expect_exact_string_lookup(tiny_feature_string_map);
}

constexpr auto sparse_entries = [] {
    std::array<std::pair<std::uint64_t, int>, 48> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {std::uint64_t{1000003} * (i + 1) * (i + 7), static_cast<int>(i)};
    return entries;
}();

constexpr auto zero_seed_map = tessera::make_map<
    std::uint64_t, int, sparse_entries.size(), tessera::default_hash<std::uint64_t>,
    std::equal_to<>, tessera::build_options{.search_budget = 0}>(sparse_entries);
static_assert(zero_seed_map.verify());

TEST(ResourceBudgets, ZeroSeedBudgetUsesBoundedPhastrConstruction) {
    EXPECT_EQ(zero_seed_map.report().algorithm, tessera::backend::phastr);
    EXPECT_EQ(zero_seed_map.report().search_attempts, 0u);
    EXPECT_LE(zero_seed_map.report().fallback_attempts,
              tessera::build_options{}.phastr_attempt_budget);
    for (const auto& [key, value] : sparse_entries) {
        ASSERT_NE(zero_seed_map.find(key), zero_seed_map.end());
        EXPECT_EQ(zero_seed_map.at(key), value);
        EXPECT_EQ(zero_seed_map.find(key + 1), zero_seed_map.end());
    }
}

consteval bool zero_phastr_budget_is_bounded() {
    for (std::uint64_t trial = 0; trial < 16; ++trial) {
        auto entries = sparse_entries;
        for (auto& entry : entries) entry.first += trial * 7919;
        try {
            const auto table = tessera::make_map<
                std::uint64_t, int, sparse_entries.size(), tessera::default_hash<std::uint64_t>,
                std::equal_to<>, tessera::build_options{
                    .search_budget = 0, .phastr_attempt_budget = 0}>(entries);
            if (table.report().algorithm != tessera::backend::phastr ||
                table.report().search_attempts != 0 ||
                table.report().fallback_attempts != 0) return false;
            for (const auto& [key, value] : entries) {
                const auto found = table.find(key);
                if (found == table.end() || found->second != value ||
                    table.find(key + 1) != table.end()) return false;
            }
        } catch (const tessera::construction_error&) {
            // Only a first-level completion can succeed with no retry budget.
        } catch (...) {
            return false;
        }
    }
    return true;
}
constexpr bool zero_phastr_budget_checked = zero_phastr_budget_is_bounded();
static_assert(zero_phastr_budget_checked);

TEST(ResourceBudgets, ZeroPhastrBudgetEitherFinishesFirstLevelOrThrowsCatchableError) {
    EXPECT_TRUE(zero_phastr_budget_checked);
}

constexpr auto dense_entries = [] {
    std::array<std::pair<int, int>, 512> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {static_cast<int>(i) - 256, static_cast<int>(i * 5)};
    return entries;
}();
constexpr auto dense_map = tessera::make_map<
    int, int, dense_entries.size(), tessera::default_hash<int>, std::equal_to<>,
    tessera::build_options{.search_budget = 0, .feature_search_budget = 0,
                           .phastr_attempt_budget = 0}>(dense_entries);
static_assert(dense_map.verify());
static_assert(dense_map.report().algorithm == tessera::backend::direct);

TEST(ResourceBudgets, Dense512KeysUseDirectBackendWithoutSearchOrFallbackWork) {
    EXPECT_EQ(dense_map.report().algorithm, tessera::backend::direct);
    EXPECT_EQ(dense_map.report().search_attempts, 0u);
    EXPECT_EQ(dense_map.report().feature_work, 0u);
    EXPECT_EQ(dense_map.report().fallback_attempts, 0u);
    for (const auto& [key, value] : dense_entries) {
        ASSERT_NE(dense_map.find(key), dense_map.end());
        EXPECT_EQ(dense_map.at(key), value);
    }
    EXPECT_EQ(dense_map.find(-257), dense_map.end());
    EXPECT_EQ(dense_map.find(256), dense_map.end());
}

struct forbidden_hash {
    constexpr std::uint64_t operator()(std::uint64_t) const {
        throw 17;
    }
};

consteval bool metadata_limit_precedes_hash_policy() {
    auto entries = sparse_entries;
    try {
        (void)tessera::make_map<
            std::uint64_t, int, sparse_entries.size(), forbidden_hash, std::equal_to<>,
            tessera::build_options{.max_table_bytes = 0}>(entries);
    } catch (const tessera::construction_error&) {
        return true;
    } catch (...) {
        // Calling the hash policy first would throw the integer sentinel.
        return false;
    }
    return false;
}
constexpr bool metadata_limit_checked = metadata_limit_precedes_hash_policy();
static_assert(metadata_limit_checked);

TEST(ResourceBudgets, MetadataLimitIsCheckedBeforeCallingHashPolicy) {
    EXPECT_TRUE(metadata_limit_checked);
}

} // namespace
