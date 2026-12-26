// Edge coverage for the compile-time, read-only PHastR map.
//
// Uses only the new tessera::make_map / tessera::phastr_map surface: misses
// are observed through find/contains/count, successful reads through
// operator[] (which throws tessera::out_of_range on a miss), and policy
// errors through construction_error.

#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
using namespace std::literals;

// ---------------------------------------------------------------------------
// Test helpers
// ---------------------------------------------------------------------------

template <class Map, class Query>
concept lookup_accepts = requires(const Map& map, const Query& query) {
    map.find(query);
    map.contains(query);
    map.count(query);
    map[query];
};

template <class Map>
concept supports_equality = requires(const Map& lhs, const Map& rhs) { lhs == rhs; };

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

template <class Table, class Items>
constexpr bool all_entries_found(const Table& table, const Items& items) {
    const std::size_t count = std::size(items);
    if (table.size() != count) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const auto found = table.find(items[i].first);
        if (found == table.end()) return false;
        if (found->second != items[i].second) return false;
        if (table.count(items[i].first) != 1) return false;
        if (!table.contains(items[i].first)) return false;
        if (&table[items[i].first] != &found->second) return false;
    }
    return true;
}

template <class Table, class Item, std::size_t N>
void expect_all_hits(const Table& table, const std::array<Item, N>& items) {
    std::array<bool, N> seen{};
    for (std::size_t i = 0; i < N; ++i) {
        const auto found = table.find(items[i].first);
        ASSERT_NE(found, table.end()) << i;
        EXPECT_EQ(found->second, items[i].second) << i;
        const auto rank = static_cast<std::size_t>(found - table.begin());
        ASSERT_LT(rank, table.size()) << i;
        EXPECT_FALSE(seen[rank]) << i;
        seen[rank] = true;
        EXPECT_EQ(&table[items[i].first], &found->second) << i;
        EXPECT_EQ(table.count(items[i].first), 1u) << i;
        EXPECT_TRUE(table.contains(items[i].first)) << i;
    }
    for (const bool present : seen) EXPECT_TRUE(present);
}

static_assert(std::derived_from<tessera::out_of_range, std::out_of_range>);
static_assert(std::derived_from<tessera::construction_error, std::logic_error>);

// ---------------------------------------------------------------------------
// C-array and std::array overloads, deduced and explicit policies
// ---------------------------------------------------------------------------

// Built-in array: entries are copied out of the array, including when the
// array has static storage and the map must not alias it.
inline constexpr std::pair<int, int> c_array_items[] = {
    {-2, 20}, {-1, 10}, {0, 0}, {1, 11}, {2, 22}};
inline constexpr auto c_array_map = tessera::make_map(c_array_items);

// std::array overload with Key, Value and N all deduced.
inline constexpr std::array<std::pair<int, int>, 5> std_array_items{
    std::pair<int, int>{3, 30}, std::pair<int, int>{-2, -20},
    std::pair<int, int>{0, 100}, std::pair<int, int>{1, 10},
    std::pair<int, int>{2, 20}};
inline constexpr auto std_array_map = tessera::make_map(std_array_items);

static_assert(std::is_same_v<decltype(c_array_map), const tessera::phastr_map<int, int, 5>>);
static_assert(std::is_same_v<decltype(std_array_map), const tessera::phastr_map<int, int, 5>>);
static_assert(c_array_map.size() == 5 && !c_array_map.empty());
static_assert(c_array_map.begin()->first == -2);
static_assert((c_array_map.end() - 1)->first == 2);
static_assert(c_array_map[0] == 0 && c_array_map[2] == 22);
static_assert(c_array_map.find(-1)->second == 10);
static_assert(c_array_map.find(99) == c_array_map.end());
static_assert(std_array_map.begin()->first == 3);
static_assert(std_array_map[3] == 30 && std_array_map[1] == 10);
static_assert(std_array_map.find(4) == std_array_map.end());
static_assert(!std_array_map.contains(4) && std_array_map.count(4) == 0);
static_assert(all_entries_found(c_array_map, c_array_items));
static_assert(all_entries_found(std_array_map, std_array_items));

using plain_map_type = decltype(c_array_map);
static_assert(std::same_as<plain_map_type::key_type, int>);
static_assert(std::same_as<plain_map_type::mapped_type, int>);
static_assert(std::same_as<plain_map_type::value_type, std::pair<int, int>>);
static_assert(std::same_as<plain_map_type::iterator, plain_map_type::const_iterator>);
static_assert(std::same_as<plain_map_type::hasher, tessera::default_hash<int>>);
static_assert(std::same_as<plain_map_type::key_equal, std::equal_to<>>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(*c_array_map.begin())>>);
static_assert(std::is_same_v<decltype(c_array_map[0]), const int&>);
static_assert(lookup_accepts<decltype(c_array_map), int>);
static_assert(!lookup_accepts<decltype(c_array_map), long long>);
static_assert(!lookup_accepts<decltype(c_array_map), double>);
static_assert(!lookup_accepts<decltype(c_array_map), short>);
static_assert(!lookup_accepts<decltype(c_array_map), unsigned>);

// Integer keys at the limits: misses near INT64_MIN/MAX and UINT64_MAX must
// stay misses without overflow in any range check.
inline constexpr auto extreme_int_map = tessera::make_map<std::int64_t, int>(
    std::array<std::pair<std::int64_t, int>, 4>{
        std::pair<std::int64_t, int>{std::numeric_limits<std::int64_t>::min(), 1},
        std::pair<std::int64_t, int>{std::numeric_limits<std::int64_t>::max(), 2},
        std::pair<std::int64_t, int>{-1, 3},
        std::pair<std::int64_t, int>{0, 4}});
inline constexpr auto extreme_unsigned_map = tessera::make_map<std::uint64_t, int>(
    std::array<std::pair<std::uint64_t, int>, 2>{
        std::pair<std::uint64_t, int>{0, 7},
        std::pair<std::uint64_t, int>{std::numeric_limits<std::uint64_t>::max(), 9}});
static_assert(extreme_int_map[std::numeric_limits<std::int64_t>::min()] == 1);
static_assert(extreme_int_map[std::numeric_limits<std::int64_t>::max()] == 2);
static_assert(extreme_int_map[std::int64_t{-1}] == 3);
static_assert(extreme_int_map[std::int64_t{0}] == 4);
static_assert(extreme_unsigned_map[std::uint64_t{0}] == 7);
static_assert(extreme_unsigned_map[std::numeric_limits<std::uint64_t>::max()] == 9);
static_assert(extreme_int_map.find(std::numeric_limits<std::int64_t>::min() + 1) ==
              extreme_int_map.end());
static_assert(extreme_unsigned_map.find(std::numeric_limits<std::uint64_t>::max() - 1) ==
              extreme_unsigned_map.end());

// ---------------------------------------------------------------------------
// Custom key/hash/equal policies and transparent queries
// ---------------------------------------------------------------------------

struct custom_key {
    int value;
};
struct custom_hash {
    constexpr std::uint64_t operator()(const custom_key& key) const noexcept {
        return static_cast<std::uint64_t>(key.value) * 0x123456789abcdefULL;
    }
};
struct custom_equal {
    constexpr bool operator()(const custom_key& lhs, const custom_key& rhs) const noexcept {
        return lhs.value == rhs.value;
    }
};
inline constexpr auto custom_key_map = tessera::make_map<custom_key, int, 2, custom_hash, custom_equal>(
    std::array<std::pair<custom_key, int>, 2>{
        std::pair<custom_key, int>{custom_key{1}, 10},
        std::pair<custom_key, int>{custom_key{2}, 20}});
static_assert(custom_key_map[custom_key{2}] == 20);
static_assert(custom_key_map.find(custom_key{3}) == custom_key_map.end());
static_assert(custom_key_map.contains(custom_key{1}) && custom_key_map.count(custom_key{1}) == 1);
static_assert(lookup_accepts<decltype(custom_key_map), custom_key>);
static_assert(!lookup_accepts<decltype(custom_key_map), int>);
static_assert(supports_equality<decltype(custom_key_map)>);

// A transparent query that is neither the key type nor a string: the custom
// hash and equality overloads are the only way to look it up.
struct wrapped_key {
    int value;
};
struct wrapped_query {
    int value;
};
struct wrapped_hash {
    constexpr std::uint64_t operator()(const wrapped_key& key) const noexcept {
        return static_cast<std::uint64_t>(key.value) * 0x9e3779b97f4a7c15ULL;
    }
    constexpr std::uint64_t operator()(const wrapped_query& query) const noexcept {
        return static_cast<std::uint64_t>(query.value) * 0x9e3779b97f4a7c15ULL;
    }
};
struct wrapped_equal {
    constexpr bool operator()(const wrapped_key& lhs, const wrapped_key& rhs) const noexcept {
        return lhs.value == rhs.value;
    }
    constexpr bool operator()(const wrapped_key& lhs, const wrapped_query& rhs) const noexcept {
        return lhs.value == rhs.value;
    }
};
inline constexpr auto wrapped_map = tessera::make_map<wrapped_key, int, 2, wrapped_hash, wrapped_equal>(
    std::array<std::pair<wrapped_key, int>, 2>{
        std::pair<wrapped_key, int>{wrapped_key{1}, 10},
        std::pair<wrapped_key, int>{wrapped_key{2}, 20}});
inline constexpr std::pair<wrapped_key, int> wrapped_c_items[] = {
    {wrapped_key{4}, 40}, {wrapped_key{5}, 50}};
inline constexpr auto wrapped_c_map =
    tessera::make_map<wrapped_key, int, 2, wrapped_hash, wrapped_equal>(wrapped_c_items);
static_assert(wrapped_map[wrapped_query{2}] == 20);
static_assert(wrapped_map.find(wrapped_query{3}) == wrapped_map.end());
static_assert(wrapped_map.find(wrapped_query{2}) == wrapped_map.begin() + 1);
static_assert(wrapped_c_map[wrapped_query{5}] == 50);
static_assert(wrapped_c_map.find(wrapped_query{4}) == wrapped_c_map.begin());
static_assert(wrapped_c_map.find(wrapped_query{6}) == wrapped_c_map.end());
static_assert(all_entries_found(wrapped_c_map, wrapped_c_items));
static_assert(lookup_accepts<decltype(wrapped_map), wrapped_query>);
static_assert(!lookup_accepts<decltype(wrapped_map), int>);
static_assert(supports_equality<decltype(wrapped_map)>);

// A case-insensitive string policy exercises custom Hash + Equal together with
// const char*, std::string and std::string_view queries.
constexpr char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
struct ci_hash {
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        std::uint64_t h = 1469598103934665603ULL;
        for (const char c : text) {
            h ^= static_cast<unsigned char>(ascii_lower(c));
            h *= 1099511628211ULL;
        }
        return h;
    }
};
struct ci_equal {
    constexpr bool operator()(std::string_view lhs, std::string_view rhs) const noexcept {
        if (lhs.size() != rhs.size()) return false;
        for (std::size_t i = 0; i < lhs.size(); ++i)
            if (ascii_lower(lhs[i]) != ascii_lower(rhs[i])) return false;
        return true;
    }
};
inline constexpr std::array<std::pair<std::string_view, int>, 3> case_items{
    std::pair<std::string_view, int>{"Alpha"sv, 1},
    std::pair<std::string_view, int>{"Beta"sv, 2},
    std::pair<std::string_view, int>{"Gamma"sv, 3}};
inline constexpr auto case_map =
    tessera::make_map<std::string_view, int, 3, ci_hash, ci_equal>(case_items);
inline constexpr std::array<std::pair<std::string_view, int>, 3> case_items_alt{
    std::pair<std::string_view, int>{"ALPHA"sv, 1},
    std::pair<std::string_view, int>{"beta"sv, 2},
    std::pair<std::string_view, int>{"Gamma"sv, 3}};
inline constexpr auto case_map_alt =
    tessera::make_map<std::string_view, int, 3, ci_hash, ci_equal>(case_items_alt);
static_assert(case_map["ALPHA"sv] == 1);
static_assert(case_map.find("beta"sv)->second == 2);
static_assert(case_map.find("Gamma")->second == 3);
static_assert(case_map.find(std::string{"GAMMA"})->second == 3);
static_assert(case_map.find("delta"sv) == case_map.end());
static_assert(case_map.find("alpha")->second == 1);
static_assert(!case_map.contains("Beta "sv));
static_assert(case_map == case_map_alt);
static_assert(case_map_alt == case_map);
static_assert(all_entries_found(case_map, case_items));
static_assert(lookup_accepts<decltype(case_map), const char*>);
static_assert(lookup_accepts<decltype(case_map), std::string>);
static_assert(lookup_accepts<decltype(case_map), std::string_view>);
static_assert(!lookup_accepts<decltype(case_map), int>);

// Explicit Hash with the defaulted Equal, via the C-array overload.
struct mix_hash {
    constexpr std::uint64_t operator()(int value) const noexcept {
        return static_cast<std::uint64_t>(value) * 0x9e3779b97f4a7c15ULL;
    }
};
inline constexpr std::pair<int, int> hash_only_items[] = {{10, 100}, {20, 200}, {30, 300}};
inline constexpr auto hash_only_map = tessera::make_map<int, int, 3, mix_hash>(hash_only_items);
static_assert(hash_only_map[20] == 200);
static_assert(hash_only_map.find(10) == hash_only_map.begin());
static_assert(hash_only_map.find(99) == hash_only_map.end());
static_assert(std::same_as<decltype(hash_only_map)::hasher, mix_hash>);
static_assert(std::same_as<decltype(hash_only_map)::key_equal, std::equal_to<>>);
static_assert(all_entries_found(hash_only_map, hash_only_items));

// Hash policies may opt out of the table finalizer, either with a bool flag or
// with a nested is_avalanching type tag.  A 32-bit avalanching hash is mixed
// by the table because the flag only applies to 64-bit key hashes.
struct avalanching_hash {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(int value) const noexcept {
        return splitmix64(static_cast<std::uint64_t>(value) + 0x1234ULL);
    }
};
inline constexpr auto avalanching_map = tessera::make_map<int, int, 3, avalanching_hash>(
    std::array<std::pair<int, int>, 3>{std::pair<int, int>{7, 70},
                                       std::pair<int, int>{8, 80},
                                       std::pair<int, int>{9, 90}});
struct tagged_hash32 {
    using is_avalanching = void;
    constexpr std::uint32_t operator()(std::uint32_t value) const noexcept {
        return value * 2654435761u;
    }
};
inline constexpr auto tagged_hash32_map = tessera::make_map<std::uint32_t, int, 3, tagged_hash32>(
    std::array<std::pair<std::uint32_t, int>, 3>{
        std::pair<std::uint32_t, int>{1u, 10},
        std::pair<std::uint32_t, int>{2u, 20},
        std::pair<std::uint32_t, int>{3u, 30}});
static_assert(avalanching_map[8] == 80);
static_assert(avalanching_map.find(10) == avalanching_map.end());
static_assert(tagged_hash32_map[2u] == 20);
static_assert(tagged_hash32_map.find(4u) == tagged_hash32_map.end());

// ---------------------------------------------------------------------------
// Empty and singleton maps
// ---------------------------------------------------------------------------

inline constexpr auto empty_map = tessera::make_map<int, int>();
inline constexpr auto empty_std_array_map = tessera::make_map(std::array<std::pair<int, int>, 0>{});
inline constexpr auto empty_string_map = tessera::make_map<std::string, int>();
inline constexpr auto empty_custom_map =
    tessera::make_map<custom_key, int, custom_hash, custom_equal>();
inline constexpr std::pair<int, int> singleton_c_items[] = {{-17, 42}};
inline constexpr auto singleton_c_map = tessera::make_map(singleton_c_items);
inline constexpr auto singleton_map = tessera::make_map(
    std::array<std::pair<int, int>, 1>{std::pair<int, int>{-17, 42}});
inline constexpr auto singleton_alt = tessera::make_map(
    std::array<std::pair<int, int>, 1>{std::pair<int, int>{-17, 43}});
static_assert(empty_map.empty() && empty_map.size() == 0);
static_assert(empty_map.begin() == empty_map.end());
static_assert(empty_map.cbegin() == empty_map.cend());
static_assert(empty_map.find(0) == empty_map.end());
static_assert(!empty_map.contains(0) && empty_map.count(0) == 0);
static_assert(empty_map == empty_map);
static_assert(empty_map == empty_std_array_map);
static_assert(empty_string_map.find("x"sv) == empty_string_map.end());
static_assert(empty_custom_map.empty());
static_assert(empty_custom_map.find(custom_key{1}) == empty_custom_map.end());
static_assert(singleton_map.size() == 1 && !singleton_map.empty());
static_assert(singleton_map.begin() + 1 == singleton_map.end());
static_assert(singleton_map[-17] == 42);
static_assert(singleton_map.contains(-17) && singleton_map.count(-17) == 1);
static_assert(singleton_map.find(17) == singleton_map.end());
static_assert(!singleton_map.contains(17) && singleton_map.count(17) == 0);
static_assert(all_entries_found(singleton_c_map, singleton_c_items));
static_assert(singleton_map == singleton_c_map);
static_assert(singleton_map == singleton_map);
static_assert(!(singleton_map == singleton_alt));

// ---------------------------------------------------------------------------
// Duplicate keys and equal 64-bit hashes are rejected during constant
// evaluation; the helpers catch construction_error and return whether the
// expected diagnostic was produced.
// ---------------------------------------------------------------------------

struct colliding_hash {
    constexpr std::uint64_t operator()(int) const noexcept { return 0; }
};
struct colliding_avalanching_hash {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(int) const noexcept { return 0; }
};
inline constexpr std::pair<int, int> colliding_items[] = {{3, 30}, {4, 40}};

consteval bool duplicate_key_rejected() {
    try {
        (void)tessera::make_map(std::array<std::pair<int, int>, 2>{
            std::pair<int, int>{1, 10}, std::pair<int, int>{1, 20}});
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("keys must be unique") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(duplicate_key_rejected());

consteval bool duplicate_c_array_key_rejected() {
    constexpr std::pair<int, int> entries[] = {{1, 10}, {1, 20}};
    try {
        (void)tessera::make_map(entries);
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("keys must be unique") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(duplicate_c_array_key_rejected());

consteval bool case_insensitive_duplicate_rejected() {
    try {
        (void)tessera::make_map<std::string_view, int, 2, ci_hash, ci_equal>(
            std::array<std::pair<std::string_view, int>, 2>{
                std::pair<std::string_view, int>{"Alpha"sv, 1},
                std::pair<std::string_view, int>{"alpha"sv, 2}});
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("keys must be unique") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(case_insensitive_duplicate_rejected());

consteval bool same_hash_rejected() {
    try {
        (void)tessera::make_map<int, int, 2, colliding_hash>(colliding_items);
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("same 64-bit hash") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(same_hash_rejected());

consteval bool avalanching_same_hash_rejected() {
    try {
        (void)tessera::make_map<int, int, 2, colliding_avalanching_hash>(
            std::array<std::pair<int, int>, 2>{
                std::pair<int, int>{5, 50}, std::pair<int, int>{6, 60}});
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("same 64-bit hash") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(avalanching_same_hash_rejected());

// ---------------------------------------------------------------------------
// Move-only and non-move-assignable keys/values
// ---------------------------------------------------------------------------

struct move_only_value {
    int value = 0;
    constexpr move_only_value() = default;
    constexpr explicit move_only_value(int v) noexcept : value(v) {}
    constexpr move_only_value(move_only_value&&) = default;
    constexpr move_only_value& operator=(move_only_value&&) = default;
    move_only_value(const move_only_value&) = delete;
    move_only_value& operator=(const move_only_value&) = delete;
    friend constexpr bool operator==(const move_only_value&, const move_only_value&) = default;
};

consteval auto make_move_only_map() {
    std::array<std::pair<int, move_only_value>, 3> items{
        std::pair<int, move_only_value>{1, move_only_value{10}},
        std::pair<int, move_only_value>{2, move_only_value{20}},
        std::pair<int, move_only_value>{3, move_only_value{30}}};
    return tessera::make_map(std::move(items));
}
inline constexpr auto move_only_map = make_move_only_map();
static_assert(move_only_map[2].value == 20);
static_assert(move_only_map.find(4) == move_only_map.end());
static_assert(move_only_map.count(1) == 1 && move_only_map.contains(3));
static_assert(std::is_same_v<decltype(move_only_map[2]), const move_only_value&>);
static_assert(std::is_move_constructible_v<std::pair<int, move_only_value>>);
static_assert(!std::is_copy_constructible_v<std::pair<int, move_only_value>>);
using move_only_map_type = std::remove_const_t<decltype(move_only_map)>;
static_assert(std::is_move_constructible_v<move_only_map_type>);
static_assert(!std::is_copy_constructible_v<move_only_map_type>);
static_assert(supports_equality<move_only_map_type>);

struct pinned_value {
    const int value;
    constexpr explicit pinned_value(int v) noexcept : value(v) {}
    constexpr pinned_value(const pinned_value&) = delete;
    constexpr pinned_value(pinned_value&&) = default;
    constexpr pinned_value& operator=(const pinned_value&) = delete;
    constexpr pinned_value& operator=(pinned_value&&) = delete;
    friend constexpr bool operator==(const pinned_value&, const pinned_value&) = default;
};

consteval auto make_pinned_map() {
    std::array<std::pair<int, pinned_value>, 3> items{
        std::pair<int, pinned_value>{1, pinned_value{10}},
        std::pair<int, pinned_value>{2, pinned_value{20}},
        std::pair<int, pinned_value>{3, pinned_value{30}}};
    return tessera::make_map(std::move(items));
}
inline constexpr auto pinned_map = make_pinned_map();
static_assert(pinned_map[2].value == 20);
static_assert(pinned_map.find(4) == pinned_map.end());
static_assert(pinned_map.count(3) == 1 && pinned_map.contains(1));
static_assert(!std::is_default_constructible_v<pinned_value>);
static_assert(std::is_move_constructible_v<std::pair<int, pinned_value>>);
static_assert(!std::is_move_assignable_v<std::pair<int, pinned_value>>);
static_assert(!std::is_copy_constructible_v<std::pair<int, pinned_value>>);
using pinned_map_type = std::remove_const_t<decltype(pinned_map)>;
static_assert(std::is_move_constructible_v<pinned_map_type>);
static_assert(!std::is_copy_constructible_v<pinned_map_type>);
static_assert(!std::is_move_assignable_v<pinned_map_type>);
static_assert(supports_equality<pinned_map_type>);

// Non-assignable key AND value under explicit policies; both Key and int
// queries are supported by the custom hash/equality.
struct rigid_value {
    const int value;
    constexpr explicit rigid_value(int v) noexcept : value(v) {}
    constexpr rigid_value(const rigid_value&) = delete;
    constexpr rigid_value(rigid_value&&) = default;
    constexpr rigid_value& operator=(const rigid_value&) = delete;
    constexpr rigid_value& operator=(rigid_value&&) = delete;
    friend constexpr bool operator==(const rigid_value&, const rigid_value&) = default;
};
struct rigid_hash {
    constexpr std::uint64_t operator()(const rigid_value& key) const noexcept {
        return static_cast<std::uint64_t>(key.value);
    }
    constexpr std::uint64_t operator()(int key) const noexcept {
        return static_cast<std::uint64_t>(key);
    }
};
struct rigid_equal {
    constexpr bool operator()(const rigid_value& lhs, const rigid_value& rhs) const noexcept {
        return lhs.value == rhs.value;
    }
    constexpr bool operator()(const rigid_value& lhs, int rhs) const noexcept {
        return lhs.value == rhs;
    }
};
inline constexpr std::array<int, 8> rigid_keys{19, -7, 0, 41, 6, 101, -31, 8};
inline constexpr std::array<int, 8> rigid_values{190, -70, 0, 410, 60, 1010, -310, 80};

template <std::size_t... I>
consteval auto make_rigid_map(bool reversed, bool changed, std::index_sequence<I...>) {
    const auto source = [reversed](std::size_t i) {
        return reversed ? rigid_keys.size() - 1 - i : i;
    };
    return tessera::make_map<rigid_value, rigid_value, sizeof...(I), rigid_hash, rigid_equal>(
        std::array<std::pair<rigid_value, rigid_value>, sizeof...(I)>{
            std::pair<rigid_value, rigid_value>{
                rigid_value{rigid_keys[source(I)]},
                rigid_value{rigid_values[source(I)] + (changed && source(I) == 4 ? 1 : 0)}}...});
}
inline constexpr auto rigid_map = make_rigid_map(false, false, std::make_index_sequence<8>{});
inline constexpr auto reversed_rigid_map = make_rigid_map(true, false, std::make_index_sequence<8>{});
inline constexpr auto changed_rigid_map = make_rigid_map(false, true, std::make_index_sequence<8>{});

template <class Map>
constexpr bool rigid_map_semantics(const Map& table) {
    if (table.size() != rigid_keys.size() || table.empty()) return false;
    if (table.cbegin() != table.begin() || table.cend() != table.end()) return false;
    std::array<bool, rigid_keys.size()> seen{};
    for (auto it = table.begin(); it != table.end(); ++it) {
        std::size_t source = 0;
        while (source < rigid_keys.size() && rigid_keys[source] != it->first.value) ++source;
        if (source == rigid_keys.size() || seen[source]) return false;
        seen[source] = true;
        if (it->second.value != rigid_values[source]) return false;
        if (table.find(rigid_value{rigid_keys[source]}) != it) return false;
        if (&table[rigid_value{rigid_keys[source]}] != &it->second) return false;
    }
    for (std::size_t i = 0; i < rigid_keys.size(); ++i) {
        if (!seen[i] || !table.contains(rigid_keys[i]) || table.count(rigid_keys[i]) != 1) return false;
        if (table[rigid_keys[i]].value != rigid_values[i]) return false;
        if (table.find(rigid_value{rigid_keys[i]}) != table.find(rigid_keys[i])) return false;
    }
    for (const int missing : {-100, -1, 1, 7, 42, 102}) {
        if (table.find(missing) != table.end() || table.contains(missing) || table.count(missing) != 0)
            return false;
        if (table.find(rigid_value{missing}) != table.end()) return false;
    }
    return true;
}
static_assert(rigid_map_semantics(rigid_map));
static_assert(rigid_map_semantics(reversed_rigid_map));
static_assert(rigid_map == reversed_rigid_map);
static_assert(reversed_rigid_map == rigid_map);
static_assert(!(rigid_map == changed_rigid_map));
static_assert(!(changed_rigid_map == rigid_map));
static_assert(std::is_same_v<decltype(rigid_map[19]), const rigid_value&>);
static_assert(std::is_same_v<decltype(rigid_map[rigid_value{19}]), const rigid_value&>);
using rigid_map_type = std::remove_const_t<decltype(rigid_map)>;
static_assert(std::is_move_constructible_v<rigid_map_type>);
static_assert(!std::is_copy_constructible_v<rigid_map_type>);
static_assert(!std::is_move_assignable_v<rigid_map_type>);
static_assert(supports_equality<decltype(rigid_map)>);
static_assert(lookup_accepts<decltype(rigid_map), int>);
static_assert(lookup_accepts<decltype(rigid_map), rigid_value>);

// ---------------------------------------------------------------------------
// Strings: transparent lookup, owning keys, special bytes, boundary lengths
// ---------------------------------------------------------------------------

inline constexpr std::array<std::pair<std::string_view, int>, 10> http_items{
    std::pair<std::string_view, int>{"OK"sv, 200},
    std::pair<std::string_view, int>{"CREATED"sv, 201},
    std::pair<std::string_view, int>{"NO CONTENT"sv, 204},
    std::pair<std::string_view, int>{"NOT FOUND"sv, 404},
    std::pair<std::string_view, int>{"METHOD NOT ALLOWED"sv, 405},
    std::pair<std::string_view, int>{"CONFLICT"sv, 409},
    std::pair<std::string_view, int>{"IM A TEAPOT"sv, 418},
    std::pair<std::string_view, int>{"UNPROCESSABLE CONTENT"sv, 422},
    std::pair<std::string_view, int>{"TOO MANY REQUESTS"sv, 429},
    std::pair<std::string_view, int>{"INTERNAL ERROR"sv, 500}};
inline constexpr auto http_map = tessera::make_map(http_items);
static_assert(http_map.size() == 10 && !http_map.empty());
static_assert(http_map["OK"sv] == 200);
static_assert(http_map["IM A TEAPOT"sv] == 418);
static_assert(http_map["UNPROCESSABLE CONTENT"] == 422);
static_assert(http_map.find("OK")->second == 200);
static_assert(http_map.find(std::string{"OK"})->second == 200);
static_assert(http_map.find(std::string_view{"NOT FOUND"})->second == 404);
static_assert(http_map.find("missing"sv) == http_map.end());
static_assert(!http_map.contains("MISSING"sv));
static_assert(http_map.count("CREATED"sv) == 1 && http_map.count("CREATED") == 1);
static_assert(http_map.begin() != http_map.end());
static_assert(http_map.end() - http_map.begin() == static_cast<std::ptrdiff_t>(http_map.size()));
static_assert(all_entries_found(http_map, http_items));
static_assert(lookup_accepts<decltype(http_map), const char*>);
static_assert(lookup_accepts<decltype(http_map), std::string>);
static_assert(lookup_accepts<decltype(http_map), std::string_view>);
static_assert(!lookup_accepts<decltype(http_map), int>);

// Owning std::string keys, still queryable with string literals, views and
// std::string.  Constant-expression checks build a function-local table: a
// constexpr std::string may hold a self-referential SSO pointer, which GCC
// cannot read back through a namespace-scope constexpr variable inside a
// static_assert.  The namespace-scope map below is only read at run time.
consteval auto make_owned_string_map() {
    std::array<std::pair<std::string, int>, 3> items{
        std::pair<std::string, int>{std::string{"one"}, 1},
        std::pair<std::string, int>{std::string{"two"}, 2},
        std::pair<std::string, int>{std::string{"three"}, 3}};
    return tessera::make_map(std::move(items));
}
consteval bool owned_string_keys_work_at_compile_time() {
    const auto table = make_owned_string_map();
    if (table.size() != 3 || table.empty()) return false;
    if (table["two"] != 2) return false;
    if (table[std::string_view{"three"}] != 3) return false;
    if (table.find(std::string{"one"})->second != 1) return false;
    if (table.find("four") != table.end()) return false;
    if (!table.contains("one") || table.count("two") != 1) return false;
    if (table.cbegin() != table.begin() || table.cend() != table.end()) return false;
    std::array<bool, 3> seen{};
    for (const auto& entry : table) {
        const auto found = table.find(entry.first);
        if (found == table.end() || found->second != entry.second) return false;
        if (&table[entry.first] != &found->second) return false;
        const auto rank = static_cast<std::size_t>(found - table.begin());
        if (rank >= seen.size() || seen[rank]) return false;
        seen[rank] = true;
    }
    for (const bool present : seen) if (!present) return false;
    return true;
}
static_assert(owned_string_keys_work_at_compile_time());
inline constexpr auto owned_string_map = make_owned_string_map();
using owned_string_map_type = decltype(make_owned_string_map());
static_assert(lookup_accepts<owned_string_map_type, const char*>);
static_assert(lookup_accepts<owned_string_map_type, std::string>);
static_assert(lookup_accepts<owned_string_map_type, std::string_view>);
static_assert(!lookup_accepts<owned_string_map_type, int>);

// Empty key, embedded NULs, high-bit bytes and prefix/suffix collisions.
inline constexpr std::array<std::pair<std::string_view, int>, 8> special_items{
    std::pair<std::string_view, int>{std::string_view{}, 0},
    std::pair<std::string_view, int>{std::string_view{"a", 1}, 1},
    std::pair<std::string_view, int>{std::string_view{"a\0b", 3}, 2},
    std::pair<std::string_view, int>{std::string_view{"a\0c", 3}, 3},
    std::pair<std::string_view, int>{std::string_view{"ab", 2}, 4},
    std::pair<std::string_view, int>{std::string_view{"\x80", 1}, 5},
    std::pair<std::string_view, int>{std::string_view{"\xFF\x00\x80", 3}, 6},
    std::pair<std::string_view, int>{std::string_view{"a\0b\0", 4}, 7}};
inline constexpr auto special_map = tessera::make_map(special_items);
static_assert(special_map[""sv] == 0);
static_assert(special_map["a"sv] == 1);
static_assert(special_map["ab"sv] == 4);
static_assert(special_map["a\0b"sv] == 2);
static_assert(special_map["a\0c"sv] == 3);
static_assert(special_map["a\0b\0"sv] == 7);
static_assert(special_map[std::string_view{"\x80", 1}] == 5);
static_assert(special_map[std::string_view{"\xFF\x00\x80", 3}] == 6);
static_assert(special_map.find(std::string_view{"a\0b", 2}) == special_map.end());
static_assert(special_map.find(std::string_view{"a\0d", 3}) == special_map.end());
static_assert(special_map.find("b"sv) == special_map.end());
static_assert(special_map.find("ab\0"sv) == special_map.end());
static_assert(special_map.find(std::string_view{"\x80\xff", 2}) == special_map.end());
static_assert(all_entries_found(special_map, special_items));

consteval auto make_owning_special_map() {
    std::array<std::pair<std::string, int>, 3> items{
        std::pair<std::string, int>{std::string{"", 0}, 0},
        std::pair<std::string, int>{std::string{"a\0b", 3}, 1},
        std::pair<std::string, int>{std::string{"\xFF", 1}, 2}};
    return tessera::make_map(std::move(items));
}
consteval bool owning_special_keys_work_at_compile_time() {
    const auto table = make_owning_special_map();
    if (table.size() != 3) return false;
    if (table[""sv] != 0) return false;
    if (table[std::string_view{"a\0b", 3}] != 1) return false;
    if (table[std::string{"\xFF", 1}] != 2) return false;
    if (table.find(std::string_view{"a\0c", 3}) != table.end()) return false;
    if (table.find("a\0b"sv) != table.find(std::string{"a\0b", 3})) return false;
    return true;
}
static_assert(owning_special_keys_work_at_compile_time());
inline constexpr auto owning_special_map = make_owning_special_map();

// Keys whose lengths cross every block/word boundary of the default string
// hash and equality paths (0..320 bytes).
inline constexpr std::size_t boundary_lengths[] = {
    0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33, 48, 63, 64, 65, 143, 144, 145, 287, 288, 289, 320};
inline constexpr std::size_t boundary_count = sizeof(boundary_lengths) / sizeof(boundary_lengths[0]);
inline constexpr std::size_t boundary_stride = 321;
consteval auto make_boundary_storage() {
    std::array<char, boundary_stride * boundary_count> data{};
    for (std::size_t i = 0; i < boundary_count; ++i) {
        for (std::size_t j = 0; j < boundary_lengths[i]; ++j)
            data[i * boundary_stride + j] = static_cast<char>((i * 53 + j * 37 + 7) & 0xFF);
    }
    return data;
}
inline constexpr auto boundary_storage = make_boundary_storage();
consteval auto make_boundary_items() {
    std::array<std::pair<std::string_view, int>, boundary_count> items{};
    for (std::size_t i = 0; i < boundary_count; ++i)
        items[i] = std::pair<std::string_view, int>{
            std::string_view{boundary_storage.data() + i * boundary_stride, boundary_lengths[i]},
            static_cast<int>(i)};
    return items;
}
inline constexpr auto boundary_items = make_boundary_items();
inline constexpr auto boundary_map = tessera::make_map(boundary_items);
static_assert(boundary_map.size() == boundary_count);
static_assert(boundary_map[std::string_view{boundary_storage.data(), 0}] == 0);
static_assert(boundary_map[std::string_view{boundary_storage.data() + 21 * boundary_stride, 288}] == 21);
static_assert(boundary_map[std::string_view{boundary_storage.data() + 22 * boundary_stride, 289}] == 22);
static_assert(boundary_map[std::string_view{boundary_storage.data() + 23 * boundary_stride, 320}] == 23);
static_assert(all_entries_found(boundary_map, boundary_items));

// ---------------------------------------------------------------------------
// Large deterministic random compile-time tables
// ---------------------------------------------------------------------------

template <std::size_t N>
consteval auto random_items() {
    std::array<std::pair<std::uint64_t, std::uint32_t>, N> items{};
    std::uint64_t state = 0x123456789abcdef0ULL;
    for (std::size_t i = 0; i < N; ++i) {
        state += 0x9e3779b97f4a7c15ULL;
        items[i] = std::pair<std::uint64_t, std::uint32_t>{
            splitmix64(state), static_cast<std::uint32_t>(i)};
    }
    return items;
}
inline constexpr auto random_items_257 = random_items<257>();
inline constexpr auto random_items_512 = random_items<512>();
inline constexpr auto random_items_1024 = random_items<1024>();
inline constexpr auto random_map_257 = tessera::make_map(random_items_257);
inline constexpr auto random_map_512 = tessera::make_map(random_items_512);
inline constexpr auto random_map_1024 = tessera::make_map(random_items_1024);
static_assert(random_map_257.size() == 257 && random_map_512.size() == 512 &&
              random_map_1024.size() == 1024);
static_assert(all_entries_found(random_map_257, random_items_257));
static_assert(all_entries_found(random_map_512, random_items_512));
static_assert(all_entries_found(random_map_1024, random_items_1024));
static_assert(random_map_257.find(splitmix64(0xdeadbeefULL)) == random_map_257.end());
static_assert(random_map_512.find(splitmix64(0xdeadbeefULL)) == random_map_512.end());
static_assert(random_map_1024.find(splitmix64(0xdeadbeefULL)) == random_map_1024.end());
static_assert(random_map_1024.find(splitmix64(0xfeedfacecafebeefULL)) == random_map_1024.end());
static_assert(random_map_257.find(random_items_257.front().first) == random_map_257.begin());

// ---------------------------------------------------------------------------
// Equality
// ---------------------------------------------------------------------------

inline constexpr auto equal_a = tessera::make_map(std::array<std::pair<int, int>, 2>{
    std::pair<int, int>{1, 10}, std::pair<int, int>{2, 20}});
inline constexpr auto equal_b = tessera::make_map(std::array<std::pair<int, int>, 2>{
    std::pair<int, int>{2, 20}, std::pair<int, int>{1, 10}});
inline constexpr auto equal_changed_value = tessera::make_map(std::array<std::pair<int, int>, 2>{
    std::pair<int, int>{1, 11}, std::pair<int, int>{2, 20}});
inline constexpr auto equal_changed_key = tessera::make_map(std::array<std::pair<int, int>, 2>{
    std::pair<int, int>{1, 10}, std::pair<int, int>{3, 20}});
static_assert(equal_a == equal_b);
static_assert(equal_b == equal_a);
static_assert(equal_a == equal_a);
static_assert(!(equal_a == equal_changed_value));
static_assert(!(equal_a == equal_changed_key));
static_assert(!(equal_changed_value == equal_a));
static_assert(supports_equality<decltype(equal_a)>);
static_assert(supports_equality<decltype(http_map)>);
static_assert(supports_equality<decltype(case_map)>);

struct non_comparable_value {
    int value;
};
inline constexpr auto non_comparable_map = tessera::make_map(
    std::array<std::pair<int, non_comparable_value>, 1>{
        std::pair<int, non_comparable_value>{7, non_comparable_value{9}}});
static_assert(!supports_equality<decltype(non_comparable_map)>);
static_assert(non_comparable_map[7].value == 9);
static_assert(non_comparable_map.find(8) == non_comparable_map.end());

// ---------------------------------------------------------------------------
// Throwing policies, stateful transparent queries and conditional noexcept
// ---------------------------------------------------------------------------

struct throwing_hash {
    constexpr std::uint64_t operator()(int value) const noexcept(false) {
        if (!std::is_constant_evaluated()) throw std::runtime_error("hash failure");
        return static_cast<std::uint64_t>(value);
    }
};
struct throwing_equal {
    constexpr bool operator()(int lhs, int rhs) const noexcept(false) {
        if (!std::is_constant_evaluated()) throw std::runtime_error("equal failure");
        return lhs == rhs;
    }
};
inline constexpr auto throwing_hash_map =
    tessera::make_map<int, int, 4, throwing_hash, std::equal_to<>>(
        std::array<std::pair<int, int>, 4>{
            std::pair<int, int>{1, 10}, std::pair<int, int>{2, 20},
            std::pair<int, int>{3, 30}, std::pair<int, int>{4, 40}});
inline constexpr auto throwing_equal_map =
    tessera::make_map<int, int, 4, tessera::default_hash<int>, throwing_equal>(
        std::array<std::pair<int, int>, 4>{
            std::pair<int, int>{1, 10}, std::pair<int, int>{2, 20},
            std::pair<int, int>{3, 30}, std::pair<int, int>{4, 40}});
static_assert(!noexcept(throwing_hash_map.find(2)));
static_assert(!noexcept(throwing_equal_map.find(2)));

struct throwing_string_query {
    operator std::string_view() const { throw 47; }
};

struct once_query {
    mutable int conversions = 0;
    operator std::string_view() const {
        if (++conversions > 1) throw 99;
        return "POST"sv;
    }
};
inline constexpr auto post_table = tessera::make_map(
    std::array<std::pair<std::string_view, int>, 2>{
        std::pair<std::string_view, int>{"GET"sv, 1},
        std::pair<std::string_view, int>{"POST"sv, 2}});

// The hash handles this query without converting it.  Because both the hash
// and equality calls are noexcept, find() is noexcept and must not take the
// potentially throwing string_view conversion fast path.
struct noexcept_query {
    mutable int conversions = 0;
    operator std::string_view() const {
        ++conversions;
        throw 7;
    }
    friend bool operator==(std::string_view, const noexcept_query&) noexcept { return false; }
};
struct noexcept_query_hash {
    constexpr std::uint64_t operator()(std::string_view key) const noexcept {
        return tessera::default_hash<std::string_view>{}(key);
    }
    constexpr std::uint64_t operator()(const noexcept_query&) const noexcept {
        return tessera::default_hash<std::string_view>{}("POST"sv);
    }
};
inline constexpr auto relation_table =
    tessera::make_map<std::string_view, int, 2, noexcept_query_hash, std::equal_to<>>(
        std::array<std::pair<std::string_view, int>, 2>{
            std::pair<std::string_view, int>{"GET"sv, 1},
            std::pair<std::string_view, int>{"POST"sv, 2}});

// ---------------------------------------------------------------------------
// noexcept contracts
// ---------------------------------------------------------------------------

static_assert(noexcept(c_array_map.size()) && noexcept(c_array_map.empty()));
static_assert(noexcept(c_array_map.begin()) && noexcept(c_array_map.end()));
static_assert(noexcept(c_array_map.cbegin()) && noexcept(c_array_map.cend()));
static_assert(noexcept(c_array_map.find(0)) && noexcept(c_array_map.contains(0)) &&
              noexcept(c_array_map.count(0)));
static_assert(!noexcept(c_array_map[0]));
static_assert(noexcept(empty_map.find(0)) && noexcept(empty_map.contains(0)) &&
              noexcept(empty_map.count(0)));
static_assert(!noexcept(empty_map[0]));
static_assert(noexcept(http_map.find("OK"sv)) && noexcept(http_map.contains("OK"sv)) &&
              noexcept(http_map.count("OK"sv)));
static_assert(noexcept(http_map.find("OK")) && noexcept(http_map.contains("OK")));
static_assert(!noexcept(http_map.find(throwing_string_query{})));
static_assert(!noexcept(http_map.contains(throwing_string_query{})));
static_assert(!noexcept(http_map.count(throwing_string_query{})));
static_assert(!noexcept(http_map[throwing_string_query{}]));
static_assert(noexcept(std::declval<const owned_string_map_type&>().find("one"sv)));
static_assert(noexcept(custom_key_map.find(custom_key{1})));
static_assert(noexcept(wrapped_map.find(wrapped_query{1})));
static_assert(noexcept(wrapped_map.find(wrapped_key{1})));
static_assert(noexcept(hash_only_map.find(20)));
static_assert(noexcept(rigid_map.find(19)) && noexcept(rigid_map.find(rigid_value{19})));
static_assert(noexcept(move_only_map.find(2)));
static_assert(!noexcept(throwing_hash_map.find(2)) &&
              !noexcept(throwing_hash_map.contains(2)) &&
              !noexcept(throwing_hash_map.count(2)) &&
              !noexcept(throwing_hash_map[2]));
static_assert(!noexcept(throwing_equal_map.find(2)) &&
              !noexcept(throwing_equal_map.contains(2)) &&
              !noexcept(throwing_equal_map.count(2)) &&
              !noexcept(throwing_equal_map[2]));
static_assert(noexcept(relation_table.find(noexcept_query{})) &&
              noexcept(relation_table.contains(noexcept_query{})) &&
              noexcept(relation_table.count(noexcept_query{})));
static_assert(std::is_nothrow_move_constructible_v<std::remove_const_t<decltype(c_array_map)>>);
static_assert(std::is_nothrow_copy_constructible_v<std::remove_const_t<decltype(c_array_map)>>);
static_assert(std::is_nothrow_move_constructible_v<std::remove_const_t<decltype(http_map)>>);

// ---------------------------------------------------------------------------
// Runtime tests
// ---------------------------------------------------------------------------

TEST(PhastrEdges, OverloadsAndIntegerKeyBoundaries) {
    const auto check_dense = [](const auto& table) {
        for (int query = -100; query <= 100; ++query) {
            auto expected = table.end();
            for (auto it = table.begin(); it != table.end(); ++it)
                if (it->first == query) expected = it;
            EXPECT_EQ(table.find(query), expected) << query;
            EXPECT_EQ(table.contains(query), expected != table.end()) << query;
            EXPECT_EQ(table.count(query), expected != table.end() ? 1u : 0u) << query;
            if (expected != table.end()) {
                EXPECT_EQ(&table[query], &expected->second) << query;
            } else {
                EXPECT_THROW((void)table[query], tessera::out_of_range) << query;
            }
        }
    };
    check_dense(c_array_map);
    check_dense(std_array_map);
    EXPECT_EQ(c_array_map.begin()->first, -2);
    EXPECT_EQ((c_array_map.end() - 1)->first, 2);
    EXPECT_EQ(std_array_map.begin()->first, 3);
    EXPECT_EQ((std_array_map.end() - 1)->first, 2);

    constexpr auto i64_min = std::numeric_limits<std::int64_t>::min();
    constexpr auto i64_max = std::numeric_limits<std::int64_t>::max();
    for (const std::int64_t query : std::array<std::int64_t, 5>{i64_min + 1, i64_max - 1, -2, 1, 42}) {
        EXPECT_EQ(extreme_int_map.find(query), extreme_int_map.end()) << query;
        EXPECT_FALSE(extreme_int_map.contains(query)) << query;
        EXPECT_EQ(extreme_int_map.count(query), 0u) << query;
        EXPECT_THROW((void)extreme_int_map[query], tessera::out_of_range) << query;
    }
    EXPECT_EQ(extreme_int_map[i64_min], 1);
    EXPECT_EQ(extreme_int_map[i64_max], 2);
    EXPECT_EQ(extreme_int_map[std::int64_t{-1}], 3);
    EXPECT_EQ(extreme_int_map[std::int64_t{0}], 4);
    for (const std::uint64_t query :
         std::array<std::uint64_t, 2>{1, std::numeric_limits<std::uint64_t>::max() - 1}) {
        EXPECT_EQ(extreme_unsigned_map.find(query), extreme_unsigned_map.end()) << query;
        EXPECT_FALSE(extreme_unsigned_map.contains(query)) << query;
        EXPECT_EQ(extreme_unsigned_map.count(query), 0u) << query;
        EXPECT_THROW((void)extreme_unsigned_map[query], tessera::out_of_range) << query;
    }
    EXPECT_EQ(extreme_unsigned_map[std::uint64_t{0}], 7);
    EXPECT_EQ(extreme_unsigned_map[std::numeric_limits<std::uint64_t>::max()], 9);
}

TEST(PhastrEdges, EmptyAndSingletonContracts) {
    EXPECT_TRUE(empty_map.empty());
    EXPECT_EQ(empty_map.size(), 0u);
    EXPECT_EQ(empty_map.begin(), empty_map.end());
    EXPECT_EQ(empty_map.cbegin(), empty_map.cend());
    EXPECT_EQ(empty_map.find(123), empty_map.end());
    EXPECT_FALSE(empty_map.contains(123));
    EXPECT_EQ(empty_map.count(123), 0u);
    EXPECT_THROW((void)empty_map[123], tessera::out_of_range);
    try {
        (void)empty_map[123];
        FAIL() << "operator[] on an empty map must throw";
    } catch (const tessera::out_of_range& error) {
        const std::string_view message{error.what()};
        EXPECT_NE(message.find("operator[]"), std::string_view::npos);
        EXPECT_NE(message.find("not found"), std::string_view::npos);
    }
    EXPECT_TRUE(empty_map == empty_std_array_map);
    EXPECT_EQ(empty_string_map.find("x"sv), empty_string_map.end());
    EXPECT_FALSE(empty_string_map.contains("x"sv));
    EXPECT_EQ(empty_string_map.count("x"sv), 0u);
    EXPECT_THROW((void)empty_string_map["x"sv], tessera::out_of_range);
    EXPECT_TRUE(empty_custom_map.empty());
    EXPECT_EQ(empty_custom_map.find(custom_key{1}), empty_custom_map.end());
    EXPECT_THROW((void)empty_custom_map[custom_key{1}], tessera::out_of_range);

    EXPECT_EQ(singleton_map.size(), 1u);
    EXPECT_FALSE(singleton_map.empty());
    EXPECT_EQ(singleton_map.begin() + 1, singleton_map.end());
    EXPECT_EQ(singleton_map[-17], 42);
    EXPECT_TRUE(singleton_map.contains(-17));
    EXPECT_EQ(singleton_map.count(-17), 1u);
    EXPECT_EQ(singleton_map.find(17), singleton_map.end());
    EXPECT_EQ(singleton_map.count(17), 0u);
    EXPECT_THROW((void)singleton_map[17], tessera::out_of_range);
    const auto copy = singleton_map;
    EXPECT_TRUE(copy == singleton_map);
    EXPECT_TRUE(copy == singleton_c_map);
    EXPECT_FALSE(singleton_map == singleton_alt);
}

TEST(PhastrEdges, CompileTimeRejectionOfDuplicatesAndHashCollisions) {
    EXPECT_TRUE(duplicate_key_rejected());
    EXPECT_TRUE(duplicate_c_array_key_rejected());
    EXPECT_TRUE(case_insensitive_duplicate_rejected());
    EXPECT_TRUE(same_hash_rejected());
    EXPECT_TRUE(avalanching_same_hash_rejected());
}

TEST(PhastrEdges, CustomPoliciesAndTransparentQueries) {
    EXPECT_EQ(custom_key_map[custom_key{1}], 10);
    EXPECT_EQ(custom_key_map.find(custom_key{3}), custom_key_map.end());
    EXPECT_EQ(wrapped_map[wrapped_query{1}], 10);
    EXPECT_EQ(wrapped_map.find(wrapped_query{2})->second, 20);
    EXPECT_EQ(wrapped_map.find(wrapped_query{3}), wrapped_map.end());
    EXPECT_EQ(wrapped_c_map[wrapped_query{5}], 50);
    EXPECT_EQ(wrapped_c_map.find(wrapped_query{4}), wrapped_c_map.begin());
    EXPECT_EQ(wrapped_c_map.find(wrapped_query{6}), wrapped_c_map.end());
    EXPECT_EQ(hash_only_map[20], 200);
    EXPECT_EQ(hash_only_map.find(10)->second, 100);
    EXPECT_EQ(hash_only_map.find(99), hash_only_map.end());
    EXPECT_EQ(avalanching_map[9], 90);
    EXPECT_EQ(avalanching_map.find(10), avalanching_map.end());
    EXPECT_EQ(tagged_hash32_map[3u], 30);
    EXPECT_EQ(tagged_hash32_map.find(4u), tagged_hash32_map.end());
    EXPECT_EQ(case_map["ALPHA"sv], 1);
    EXPECT_EQ(case_map["alpha"], 1);
    EXPECT_EQ(case_map.find("beta"sv)->second, 2);
    EXPECT_EQ(case_map.find("Gamma")->second, 3);
    EXPECT_EQ(case_map.find(std::string{"GAMMA"})->second, 3);
    EXPECT_EQ(case_map.find("delta"sv), case_map.end());
    EXPECT_FALSE(case_map.contains("BETA "sv));
    EXPECT_EQ(case_map.count("BETA"sv), 1u);
    EXPECT_TRUE(case_map == case_map_alt);
    EXPECT_THROW((void)case_map["delta"sv], tessera::out_of_range);
    EXPECT_THROW((void)case_map["delta"], tessera::out_of_range);
}

TEST(PhastrEdges, EqualityIsOrderIndependentAndValueSensitive) {
    EXPECT_TRUE(equal_a == equal_b);
    EXPECT_TRUE(equal_b == equal_a);
    EXPECT_TRUE(equal_a == equal_a);
    EXPECT_FALSE(equal_a == equal_changed_value);
    EXPECT_FALSE(equal_a == equal_changed_key);
    EXPECT_FALSE(equal_changed_value == equal_a);
    EXPECT_EQ(non_comparable_map[7].value, 9);
    EXPECT_EQ(non_comparable_map.find(8), non_comparable_map.end());
    EXPECT_TRUE(case_map == case_map_alt);
    EXPECT_TRUE(singleton_map == singleton_c_map);
    EXPECT_FALSE(singleton_map == singleton_alt);
    EXPECT_TRUE(empty_map == empty_std_array_map);
}

TEST(PhastrEdges, MoveOnlyPinnedAndRigidValues) {
    ASSERT_NE(move_only_map.find(2), move_only_map.end());
    EXPECT_EQ(move_only_map[2].value, 20);
    EXPECT_FALSE(move_only_map.contains(4));
    std::size_t move_only_seen = 0;
    for (const auto& entry : move_only_map) {
        EXPECT_GT(entry.second.value, 0);
        ++move_only_seen;
    }
    EXPECT_EQ(move_only_seen, 3u);
    auto runtime_move_only = make_move_only_map();
    auto moved_move_only = std::move(runtime_move_only);
    EXPECT_EQ(moved_move_only[3].value, 30);
    EXPECT_EQ(moved_move_only.find(4), moved_move_only.end());

    EXPECT_EQ(pinned_map[2].value, 20);
    EXPECT_EQ(pinned_map.find(4), pinned_map.end());
    EXPECT_EQ(pinned_map.count(1), 1u);
    auto runtime_pinned = make_pinned_map();
    auto moved_pinned = std::move(runtime_pinned);
    EXPECT_EQ(moved_pinned[1].value, 10);
    EXPECT_EQ(moved_pinned[3].value, 30);
    EXPECT_THROW((void)moved_pinned[4], tessera::out_of_range);

    EXPECT_TRUE(rigid_map_semantics(rigid_map));
    EXPECT_TRUE(rigid_map_semantics(reversed_rigid_map));
    EXPECT_TRUE(rigid_map == reversed_rigid_map);
    EXPECT_TRUE(reversed_rigid_map == rigid_map);
    EXPECT_FALSE(rigid_map == changed_rigid_map);
    EXPECT_FALSE(changed_rigid_map == rigid_map);
    EXPECT_THROW((void)rigid_map[42], tessera::out_of_range);
    EXPECT_EQ(rigid_map[rigid_value{19}].value, 190);
    EXPECT_EQ(rigid_map[19].value, 190);
    auto original = make_rigid_map(false, false, std::make_index_sequence<8>{});
    auto moved = std::move(original);
    EXPECT_TRUE(rigid_map_semantics(moved));
    EXPECT_TRUE(moved == reversed_rigid_map);
    ASSERT_NE(moved.find(-31), moved.end());
    EXPECT_EQ(moved.find(-31)->second.value, -310);
    EXPECT_EQ(moved[rigid_value{-31}].value, -310);
    EXPECT_THROW((void)moved[-1], tessera::out_of_range);
}

TEST(PhastrEdges, StringBoundaryLengthsAndSpecialBytes) {
    ASSERT_EQ(boundary_map.size(), boundary_count);
    for (std::size_t i = 0; i < boundary_count; ++i) {
        SCOPED_TRACE(i);
        const std::string_view key = boundary_items[i].first;
        const auto found = boundary_map.find(key);
        ASSERT_NE(found, boundary_map.end());
        EXPECT_EQ(found->second, static_cast<int>(i));
        EXPECT_EQ(found->first, key);
        EXPECT_EQ(boundary_map[key], static_cast<int>(i));
        EXPECT_EQ(&boundary_map[key], &found->second);
        EXPECT_EQ(boundary_map.count(key), 1u);
        if (!key.empty()) {
            std::string changed_first{key};
            changed_first[0] =
                static_cast<char>(static_cast<unsigned char>(changed_first[0]) ^ 0xFFU);
            EXPECT_EQ(boundary_map.find(std::string_view{changed_first}), boundary_map.end());
            std::string changed_last{key};
            changed_last.back() =
                static_cast<char>(static_cast<unsigned char>(changed_last.back()) ^ 0xFFU);
            EXPECT_EQ(boundary_map.find(std::string_view{changed_last}), boundary_map.end());
        }
        std::string extended{key};
        extended.push_back(static_cast<char>(0x55));
        EXPECT_EQ(boundary_map.find(std::string_view{extended}), boundary_map.end());
    }
    EXPECT_EQ(boundary_map[""sv], 0);
    EXPECT_EQ(boundary_map.find("absent"sv), boundary_map.end());

    EXPECT_EQ(special_map[""sv], 0);
    EXPECT_EQ(special_map["a"sv], 1);
    EXPECT_EQ(special_map["ab"sv], 4);
    EXPECT_EQ(special_map["a\0b"sv], 2);
    EXPECT_EQ(special_map["a\0c"sv], 3);
    EXPECT_EQ(special_map["a\0b\0"sv], 7);
    EXPECT_EQ((special_map[std::string{"a\0b", 3}]), 2);
    EXPECT_EQ((special_map[std::string_view{"\x80", 1}]), 5);
    EXPECT_EQ((special_map[std::string_view{"\xFF\x00\x80", 3}]), 6);
    EXPECT_EQ((special_map.find(std::string_view{"a\0b", 2})), special_map.end());
    EXPECT_EQ((special_map.find(std::string_view{"a\0b\0", 3})), special_map.find("a\0b"sv));
    EXPECT_EQ((special_map.find(std::string_view{"a\0d", 3})), special_map.end());
    EXPECT_EQ(special_map.find("b"sv), special_map.end());
    EXPECT_EQ(special_map.find("ab\0"sv), special_map.end());
    EXPECT_EQ((special_map.find(std::string_view{"\x80\xff", 2})), special_map.end());

    EXPECT_EQ(owning_special_map[""sv], 0);
    EXPECT_EQ((owning_special_map[std::string_view{"a\0b", 3}]), 1);
    EXPECT_EQ((owning_special_map[std::string{"\xFF", 1}]), 2);
    EXPECT_EQ((owning_special_map.find(std::string_view{"a\0c", 3})), owning_special_map.end());
    EXPECT_EQ((owning_special_map.find("a\0b"sv)), (owning_special_map.find(std::string{"a\0b", 3})));

    EXPECT_TRUE(owned_string_keys_work_at_compile_time());
    EXPECT_TRUE(owning_special_keys_work_at_compile_time());
    EXPECT_EQ(owned_string_map["two"], 2);
    EXPECT_EQ(owned_string_map.find("four"), owned_string_map.end());
    EXPECT_EQ(owned_string_map.find(std::string{"one"})->second, 1);
    EXPECT_EQ(owned_string_map.count("three"), 1u);
    EXPECT_EQ(&owned_string_map["three"], &owned_string_map.find("three")->second);
    EXPECT_THROW((void)owned_string_map["four"], tessera::out_of_range);
}

TEST(PhastrEdges, EverySingleByteMutationMatchesLinearOracle) {
    const auto exercise = [](const auto& table) {
        for (const auto& entry : table) {
            std::string query{entry.first};
            for (std::size_t position = 0; position < query.size(); ++position) {
                const char original = query[position];
                for (unsigned byte = 0; byte < 256; ++byte) {
                    query[position] = static_cast<char>(byte);
                    const std::string_view view{query};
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
    exercise(special_map);
    exercise(owning_special_map);
}

TEST(PhastrEdges, LargeRandomCompileTimeTablesAreFullySearchable) {
    expect_all_hits(random_map_257, random_items_257);
    expect_all_hits(random_map_512, random_items_512);
    expect_all_hits(random_map_1024, random_items_1024);
    for (std::uint64_t i = 0; i < 1024; ++i) {
        const auto query = splitmix64(0xfeedfacecafebeefULL + i);
        EXPECT_EQ(random_map_257.find(query), random_map_257.end()) << query;
        EXPECT_EQ(random_map_512.find(query), random_map_512.end()) << query;
        EXPECT_EQ(random_map_1024.find(query), random_map_1024.end()) << query;
        EXPECT_FALSE(random_map_1024.contains(query)) << query;
        EXPECT_EQ(random_map_1024.count(query), 0u) << query;
    }
    EXPECT_EQ(random_map_257.find(splitmix64(0xdeadbeefULL)), random_map_257.end());
    EXPECT_EQ(random_map_512.find(splitmix64(0xdeadbeefULL)), random_map_512.end());
    EXPECT_EQ(random_map_1024.find(splitmix64(0xdeadbeefULL)), random_map_1024.end());
}

TEST(PhastrEdges, NoexceptAndThrowingPolicies) {
    EXPECT_THROW((void)throwing_hash_map.find(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.contains(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.count(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map[2], std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.find(99), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.find(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.contains(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.count(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map[2], std::runtime_error);

    EXPECT_THROW((void)http_map.find(throwing_string_query{}), int);
    EXPECT_THROW((void)http_map.contains(throwing_string_query{}), int);
    EXPECT_THROW((void)http_map.count(throwing_string_query{}), int);
    EXPECT_THROW((void)http_map[throwing_string_query{}], int);

    once_query find_query;
    ASSERT_NE(post_table.find(find_query), post_table.end());
    EXPECT_EQ(find_query.conversions, 1);
    once_query count_query;
    EXPECT_EQ(post_table.count(count_query), 1u);
    EXPECT_EQ(count_query.conversions, 1);

    noexcept_query quiet;
    EXPECT_EQ(relation_table.find(quiet), relation_table.end());
    EXPECT_EQ(quiet.conversions, 0);
    EXPECT_FALSE(relation_table.contains(quiet));
    EXPECT_EQ(quiet.conversions, 0);
    EXPECT_EQ(relation_table.count(quiet), 0u);
    EXPECT_EQ(quiet.conversions, 0);
    EXPECT_EQ(relation_table["POST"sv], 2);
    EXPECT_EQ(relation_table.find("GET"sv)->second, 1);
}

TEST(PhastrEdges, IterationFollowsDeclarationOrderAndReadsShareStorage) {
    std::size_t position = 0;
    for (const auto& entry : http_map) {
        const auto found = http_map.find(entry.first);
        EXPECT_EQ(found, http_map.begin() + static_cast<std::ptrdiff_t>(position));
        EXPECT_EQ(found->first, entry.first);
        EXPECT_EQ(found->second, entry.second);
        EXPECT_EQ(&http_map[entry.first], &entry.second);
        ++position;
    }
    EXPECT_EQ(position, http_map.size());
    EXPECT_EQ(http_map.end() - http_map.begin(), static_cast<std::ptrdiff_t>(http_map.size()));

    std::size_t c_array_position = 0;
    for (auto it = c_array_map.cbegin(); it != c_array_map.cend(); ++it, ++c_array_position)
        EXPECT_EQ(it->first, c_array_items[c_array_position].first);
    EXPECT_EQ(c_array_position, c_array_map.size());
    EXPECT_EQ(c_array_map.cbegin(), c_array_map.begin());
    EXPECT_EQ(c_array_map.cend(), c_array_map.end());

    std::size_t boundary_position = 0;
    for (const auto& entry : boundary_map) {
        EXPECT_EQ(entry.first, boundary_items[boundary_position].first);
        EXPECT_EQ(entry.second, boundary_items[boundary_position].second);
        ++boundary_position;
    }
    EXPECT_EQ(boundary_position, boundary_map.size());
}

} // namespace
