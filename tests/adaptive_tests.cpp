#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
using namespace std::literals;

constexpr auto dense_map = tessera::make_map<int, int>({
    {-2, 20}, {-1, 10}, {0, 0}, {1, 11}, {2, 22}});
constexpr auto hole_map = tessera::make_map<int, int>({
    {3, 30}, {-2, -20}, {0, 100}, {1, 10}});
constexpr auto extreme_map = tessera::make_map<std::int64_t, int>({
    {std::numeric_limits<std::int64_t>::min(), 1},
    {std::numeric_limits<std::int64_t>::max(), 2}, {-1, 3}, {0, 4}});
constexpr auto unsigned_map = tessera::make_map<std::uint64_t, int>({
    {0, 7}, {std::numeric_limits<std::uint64_t>::max(), 9}});
constexpr auto empty_map = tessera::make_map<int, int>();
constexpr auto singleton_map = tessera::make_map<int, int>({{-17, 42}});

static_assert(dense_map.verify() && hole_map.verify());
static_assert(extreme_map.verify() && unsigned_map.verify());
static_assert(empty_map.verify() && singleton_map.verify());
static_assert(dense_map.size() == 5);
static_assert(dense_map.at(-2) == 20 && dense_map.at(2) == 22);
static_assert(hole_map.find(-1) == hole_map.end());
static_assert(hole_map.find(2) == hole_map.end());
static_assert(hole_map.find(3)->second == 30);
static_assert(extreme_map.at(std::numeric_limits<std::int64_t>::min()) == 1);
static_assert(extreme_map.at(std::numeric_limits<std::int64_t>::max()) == 2);
static_assert(unsigned_map.at(std::numeric_limits<std::uint64_t>::max()) == 9);
static_assert(empty_map.size() == 0 && empty_map.begin() == empty_map.end());
static_assert(empty_map.find(0) == empty_map.end());
static_assert(!empty_map.contains(0) && empty_map.count(0) == 0);
static_assert(singleton_map.find(-17)->second == 42);
static_assert(singleton_map.find(17) == singleton_map.end());
static_assert(std::is_same_v<decltype(dense_map.at(0)), const int&>);
static_assert(std::is_same_v<decltype(dense_map.value_assume_present(0)), const int&>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(*dense_map.begin())>>);
static_assert(noexcept(dense_map.find(0)));
static_assert(noexcept(dense_map.contains(0)));
static_assert(noexcept(dense_map.count(0)));
static_assert(noexcept(dense_map.begin()) && noexcept(dense_map.end()));
static_assert(noexcept(dense_map.size()) && noexcept(dense_map.report()));
static_assert(!noexcept(dense_map.at(0)));
static_assert(std::is_same_v<decltype(dense_map.report()), tessera::build_report>);

TEST(AdaptiveMap, DenseAndHolesExposeConsistentIteratorLookup) {
    for (int query = -100; query <= 100; ++query) {
        const auto found = hole_map.find(query);
        auto expected = hole_map.end();
        for (auto it = hole_map.begin(); it != hole_map.end(); ++it)
            if (it->first == query) expected = it;
        EXPECT_EQ(found, expected) << query;
        EXPECT_EQ(hole_map.contains(query), expected != hole_map.end()) << query;
        EXPECT_EQ(hole_map.count(query), expected != hole_map.end() ? 1u : 0u) << query;
        if (found != hole_map.end()) {
            EXPECT_EQ(&hole_map.at(query), &found->second);
            EXPECT_EQ(&hole_map.value_assume_present(query), &found->second);
        }
    }
}

TEST(AdaptiveMap, ExtremeIntegerMissesDoNotOverflowDirectRangeChecks) {
    constexpr auto lo = std::numeric_limits<std::int64_t>::min();
    constexpr auto hi = std::numeric_limits<std::int64_t>::max();
    for (const auto query : std::array<std::int64_t, 5>{lo + 1, hi - 1, -2, 1, 42}) {
        EXPECT_EQ(extreme_map.find(query), extreme_map.end());
        EXPECT_FALSE(extreme_map.contains(query));
    }
    EXPECT_EQ(unsigned_map.find(std::uint64_t{1}), unsigned_map.end());
    EXPECT_EQ(unsigned_map.find(std::numeric_limits<std::uint64_t>::max() - 1),
              unsigned_map.end());
    EXPECT_EQ(dense_map.find(std::numeric_limits<int>::min()), dense_map.end());
    EXPECT_EQ(dense_map.find(std::numeric_limits<int>::max()), dense_map.end());
}

TEST(AdaptiveMap, EmptySingletonAndAtExceptions) {
    EXPECT_EQ(empty_map.begin(), empty_map.end());
    EXPECT_THROW((void)empty_map.at(0), tessera::out_of_range);
    EXPECT_EQ(singleton_map.count(-17), 1u);
    EXPECT_EQ(singleton_map.count(-18), 0u);
    EXPECT_EQ(singleton_map.at(-17), 42);
    EXPECT_THROW((void)singleton_map.at(-18), tessera::out_of_range);
    EXPECT_THROW((void)hole_map.at(-1), tessera::out_of_range);
    EXPECT_NO_THROW((void)hole_map.at(-2));
}

constexpr auto string_map = tessera::make_map<std::string_view, int>({
    {"shared-prefix-0000-A"sv, 11}, {"shared-prefix-0000-B"sv, 22},
    {"shared-prefix-0000-C"sv, 33}});
constexpr auto binary_map = tessera::make_map<std::string_view, int>({
    {""sv, 0}, {"a\0b"sv, 1}, {"a\0c"sv, 2},
    {"\x80\xff"sv, 3}, {"\xff\x80"sv, 4}, {"a"sv, 5}});
static_assert(string_map.verify() && binary_map.verify());
static_assert(binary_map.at("a\0b"sv) == 1);
static_assert(binary_map.at("\x80\xff"sv) == 3);
static_assert(binary_map.at(""sv) == 0);
static_assert(binary_map.find("a\0"sv) == binary_map.end());
static_assert(binary_map.find("a\0b\0"sv) == binary_map.end());
static_assert(noexcept(string_map.find("shared-prefix-0000-A"sv)));

TEST(AdaptiveMap, StringLengthsEmbeddedNulAndHighBytesRemainExact) {
    for (const auto& entry : binary_map) {
        const auto found = binary_map.find(entry.first);
        ASSERT_NE(found, binary_map.end());
        EXPECT_EQ(found->second, entry.second);
        EXPECT_EQ(binary_map.count(entry.first), 1u);
    }
    EXPECT_EQ(binary_map.find("a\0d"sv), binary_map.end());
    EXPECT_EQ(binary_map.find("\x80"sv), binary_map.end());
    EXPECT_EQ(binary_map.find("\x80\xff\0"sv), binary_map.end());
    EXPECT_EQ(binary_map.at("a"sv), 5);
    EXPECT_EQ(binary_map.at("a\0b"sv), 1);
}

TEST(AdaptiveMap, EverySingleByteMutationMatchesFullStringEquality) {
    // Mutating unselected bytes must still pass through complete key equality.
    // Some mutations become another stored key, so compare with a linear oracle.
    const auto exercise = [](const auto& table) {
        for (const auto& entry : table) {
            std::string query(entry.first);
            for (std::size_t position = 0; position < query.size(); ++position) {
                const char original = query[position];
                for (unsigned byte = 0; byte < 256; ++byte) {
                    query[position] = static_cast<char>(byte);
                    const std::string_view view(query);
                    auto expected = table.end();
                    for (auto it = table.begin(); it != table.end(); ++it)
                        if (it->first == view) expected = it;
                    const auto actual = table.find(view);
                    ASSERT_EQ(actual, expected) << position << "/" << byte;
                    EXPECT_EQ(table.contains(view), expected != table.end());
                    EXPECT_EQ(table.count(view), expected != table.end() ? 1u : 0u);
                }
                query[position] = original;
            }
        }
    };
    exercise(string_map);
    exercise(binary_map);
}

TEST(AdaptiveMap, DefaultReportsShowSpecializedDenseAndStringBackends) {
    EXPECT_EQ(dense_map.report().algorithm, tessera::backend::direct);
    EXPECT_EQ(hole_map.report().algorithm, tessera::backend::direct);
    EXPECT_EQ(string_map.report().algorithm, tessera::backend::selected_bytes);
    EXPECT_NE(dense_map.report().algorithm, tessera::backend::phastr);
    EXPECT_NE(string_map.report().algorithm, tessera::backend::phastr);
    EXPECT_EQ(dense_map.report().key_count, dense_map.size());
    EXPECT_EQ(string_map.report().key_count, string_map.size());
    EXPECT_EQ(empty_map.report().key_count, 0u);
    EXPECT_EQ(singleton_map.report().key_count, 1u);
}

constexpr auto sparse_entries = [] {
    std::array<std::pair<std::uint64_t, int>, 48> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {std::uint64_t{1000003} * (i + 1) * (i + 7), static_cast<int>(i)};
    return entries;
}();
constexpr auto sparse_map = tessera::make_map(sparse_entries);
static_assert(sparse_map.verify());
constexpr auto fallback_map = tessera::make_map<
    std::uint64_t, int, sparse_entries.size(), tessera::default_hash<std::uint64_t>,
    std::equal_to<>, tessera::build_options{.search_budget = 0}>(sparse_entries);
static_assert(fallback_map.verify());

TEST(AdaptiveMap, TenThousandMissesAndAllHitsMatchLinearOracle) {
    for (const auto& entry : sparse_entries) {
        const auto found = sparse_map.find(entry.first);
        ASSERT_NE(found, sparse_map.end());
        EXPECT_EQ(found->second, entry.second);
        const auto fallback_found = fallback_map.find(entry.first);
        ASSERT_NE(fallback_found, fallback_map.end());
        EXPECT_EQ(fallback_found->second, entry.second);
    }
    // Every stored key is divisible by 1000003 and every generated query is not.
    for (std::uint64_t i = 0; i < 10000; ++i) {
        const auto query = i * std::uint64_t{1000003} + 1;
        auto expected = sparse_map.end();
        for (auto it = sparse_map.begin(); it != sparse_map.end(); ++it)
            if (it->first == query) expected = it;
        EXPECT_EQ(expected, sparse_map.end());
        EXPECT_EQ(sparse_map.find(query), expected) << query;
        EXPECT_FALSE(sparse_map.contains(query)) << query;
        EXPECT_EQ(sparse_map.count(query), 0u) << query;
        EXPECT_EQ(fallback_map.find(query), fallback_map.end()) << query;
        EXPECT_FALSE(fallback_map.contains(query)) << query;
        EXPECT_EQ(fallback_map.count(query), 0u) << query;
    }
}

TEST(AdaptiveMap, ZeroSearchBudgetReportsPhastrFallback) {
    EXPECT_EQ(fallback_map.report().algorithm, tessera::backend::phastr);
    EXPECT_EQ(fallback_map.report().key_count, sparse_entries.size());
    EXPECT_EQ(fallback_map.report().search_attempts, 0u);
}

struct non_default_value {
    int value;
    non_default_value() = delete;
    constexpr explicit non_default_value(int n) noexcept : value(n) {}
};
constexpr std::array<std::pair<int, non_default_value>, 3> non_default_entries{{
    {-3, non_default_value{7}}, {8, non_default_value{19}}, {1001, non_default_value{29}}}};
constexpr auto non_default_map = tessera::make_map(non_default_entries);
static_assert(non_default_map.verify());
static_assert(non_default_map.at(8).value == 19);
static_assert(std::is_same_v<decltype(non_default_map.value_assume_present(8)),
                             const non_default_value&>);

TEST(AdaptiveMap, ArrayOverloadSupportsNonDefaultConstructibleValues) {
    ASSERT_NE(non_default_map.find(-3), non_default_map.end());
    EXPECT_EQ(non_default_map.find(-3)->second.value, 7);
    EXPECT_EQ(non_default_map.value_assume_present(1001).value, 29);
    EXPECT_EQ(non_default_map.find(9), non_default_map.end());
}

TEST(AdaptiveMap, CopiesAndMovesKeepIteratorsAttachedToTheirOwnStorage) {
    auto copy = string_map;
    auto moved = std::move(copy);
    auto assigned = string_map;
    assigned = moved;
    auto move_assigned = string_map;
    move_assigned = std::move(assigned);
    for (const auto& entry : string_map) {
        const auto found = moved.find(entry.first);
        ASSERT_NE(found, moved.end());
        EXPECT_EQ(found->second, entry.second);
        EXPECT_NE(&found->second, &string_map.find(entry.first)->second);
        EXPECT_EQ(&moved.value_assume_present(entry.first), &found->second);
        const auto other = move_assigned.find(entry.first);
        ASSERT_NE(other, move_assigned.end());
        EXPECT_EQ(other->second, entry.second);
        EXPECT_NE(&other->second, &found->second);
    }
    EXPECT_EQ(moved.find("missing"sv), moved.end());
    EXPECT_EQ(move_assigned.find("missing"sv), move_assigned.end());
    auto values_copy = non_default_map;
    auto values_moved = std::move(values_copy);
    EXPECT_EQ(values_moved.at(8).value, 19);
}

struct throwing_string_query {
    operator std::string_view() const { throw 47; }
};
static_assert(!noexcept(string_map.find(throwing_string_query{})));
static_assert(!noexcept(string_map.contains(throwing_string_query{})));
static_assert(!noexcept(string_map.count(throwing_string_query{})));

TEST(AdaptiveMap, ThrowingStringConversionPropagatesThroughLookupAndAt) {
    EXPECT_THROW((void)string_map.find(throwing_string_query{}), int);
    EXPECT_THROW((void)string_map.contains(throwing_string_query{}), int);
    EXPECT_THROW((void)string_map.count(throwing_string_query{}), int);
    EXPECT_THROW((void)string_map.at(throwing_string_query{}), int);
}

struct once_query {
    mutable int conversions = 0;
    operator std::string_view() const {
        if (++conversions > 1) throw 99;
        return "POST";
    }
};
TEST(AdaptiveMap, TransparentQueryConvertsExactlyOnce) {
    constexpr auto table = tessera::make_map<std::string_view, int>({
        {"GET", 1}, {"POST", 2}});
    once_query query;
    ASSERT_NE(table.find(query), table.end());
    EXPECT_EQ(query.conversions, 1);
}

} // namespace
