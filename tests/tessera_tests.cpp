#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

struct collision_key {
    int value;
    friend constexpr bool operator==(const collision_key&, const collision_key&) = default;
};

namespace std {
template <>
struct hash<collision_key> {
    constexpr std::size_t operator()(const collision_key&) const noexcept { return 0; }
};
}

// Makes equality observable while using the same identity hash and
// "already avalanching" marker as a small integral key.  Every lookup of an
// absent key must compare the stored key exactly once, which is what the
// counts below pin down.
struct counted_key {
    int value;
};
inline std::size_t counted_key_equality_calls = 0;
constexpr bool operator==(const counted_key& a, const counted_key& b) noexcept {
    if (!std::is_constant_evaluated()) ++counted_key_equality_calls;
    return a.value == b.value;
}
namespace tessera {
template <>
struct default_hash<counted_key> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(const counted_key& key) const noexcept {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.value));
    }
};
}

namespace {
using namespace std::literals;

static_assert(std::derived_from<tessera::out_of_range, std::out_of_range>);
static_assert(std::derived_from<tessera::construction_error, std::logic_error>);

// Query safety: only the exact Key for arithmetic/enum keys, plus the string
// family for string keys.  Custom Hash/KeyEqual policies may accept other
// queries for non-arithmetic keys.
static_assert(tessera::safe_query<int, int>);
static_assert(!tessera::safe_query<int, long long>);
static_assert(!tessera::safe_query<int, double>);
static_assert(!tessera::safe_query<unsigned, int>);
static_assert(tessera::safe_query<std::string, const char*>);
static_assert(tessera::safe_query<std::string, std::string_view>);
static_assert(tessera::safe_query<std::string_view, std::string>);
static_assert(!tessera::safe_query<std::string_view, int>);

inline constexpr auto http_items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NO CONTENT", 204}, {"NOT FOUND", 404},
    {"METHOD NOT ALLOWED", 405}, {"CONFLICT", 409}, {"IM A TEAPOT", 418},
    {"UNPROCESSABLE CONTENT", 422}, {"TOO MANY REQUESTS", 429}, {"INTERNAL ERROR", 500},
});
inline constexpr auto http = tessera::make_map(http_items);
static_assert(http.size() == 10 && !http.empty());
static_assert(http.contains("OK"sv) && http.contains("OK") && http.contains("OK"sv.data()));
static_assert(http.find("OK"sv)->second == 200);
static_assert(http.find("missing"sv) == http.end());
static_assert(http.count("CREATED"sv) == 1 && http.count("missing"sv) == 0);
static_assert(http.at("IM A TEAPOT"sv) == 418);
static_assert(http.at("UNPROCESSABLE CONTENT") == 422);
static_assert(http.begin() != http.end() && http.end() - http.begin() == http.size());
static_assert(std::same_as<decltype(http)::key_type, std::string_view>);
static_assert(std::same_as<decltype(http)::mapped_type, int>);
static_assert(std::same_as<decltype(http)::value_type, std::pair<std::string_view, int>>);
static_assert(std::same_as<decltype(http)::iterator, decltype(http)::const_iterator>);
static_assert(std::same_as<decltype(http)::hasher, tessera::default_hash<std::string_view>>);
static_assert(std::same_as<decltype(http)::key_equal, std::equal_to<>>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(*http.begin())>>);
static_assert(noexcept(http.find("OK"sv)) && noexcept(http.contains("OK"sv)));

template <class Map, class Query>
concept accepts_lookup = requires(const Map& map, const Query& query) { map.find(query); };
template <class Map>
concept supports_subscript = requires(const Map& map) { map[0]; };
template <class Query>
concept accepts_direct_pair_entries = requires(std::pair<Query, int> item) { tessera::make_map(item); };
static_assert(accepts_lookup<decltype(http), const char*>);
static_assert(accepts_lookup<decltype(http), std::string>);
static_assert(accepts_lookup<decltype(http), std::string_view>);
static_assert(!accepts_lookup<decltype(http), int>);
static_assert(!supports_subscript<decltype(http)>);
static_assert(!accepts_direct_pair_entries<int>);

inline constexpr std::array<std::pair<std::string, int>, 3> own_items{{
    {"one", 1}, {"two", 2}, {"three", 3}}};
inline constexpr auto own = tessera::make_map(own_items);
consteval bool owning_keys_work_at_compile_time() {
    const auto local = tessera::make_map(std::array<std::pair<std::string, int>, 3>{{
        {"one", 1}, {"two", 2}, {"three", 3}}});
    return local.at("two") == 2 && local.contains("three") &&
           local.find(std::string_view{"four"}) == local.end();
}
static_assert(owning_keys_work_at_compile_time());

inline constexpr std::array<std::pair<int, int>, 3> arr_items{{{7, 70}, {8, 80}, {9, 90}}};
inline constexpr auto arr_map = tessera::make_map(arr_items);
static_assert(arr_map.at(8) == 80 && arr_map.find(1) == arr_map.end());
static_assert(!accepts_lookup<decltype(arr_map), long long>);
static_assert(!accepts_lookup<decltype(arr_map), double>);
static_assert(!accepts_lookup<decltype(arr_map), short>);
inline constexpr auto reordered_arr_map = tessera::make_map(
    std::to_array<std::pair<int, int>>({{9, 90}, {7, 70}, {8, 80}}));
static_assert(arr_map == reordered_arr_map);
inline constexpr auto changed_value_map = tessera::make_map(
    std::to_array<std::pair<int, int>>({{7, 70}, {8, 80}, {9, 91}}));
static_assert(!(arr_map == changed_value_map));
inline constexpr std::pair<int, int> c_items[] = {{4, 40}, {5, 50}};
inline constexpr auto c_map = tessera::make_map(c_items);
static_assert(c_map.at(5) == 50 && c_map.size() == 2);
inline constexpr auto empty = tessera::make_map<int, int>();
static_assert(empty.empty() && empty.size() == 0 && empty.begin() == empty.end());
static_assert(empty.find(0) == empty.end() && !empty.contains(42) && empty.count(1) == 0);
inline constexpr auto empty_strings = tessera::make_map<std::string, int>();
static_assert(empty_strings.find("x") == empty_strings.end());
inline constexpr auto singleton = tessera::make_map(std::to_array<std::pair<int, int>>({{7, 70}}));
static_assert(singleton.size() == 1 && singleton.at(7) == 70 && singleton.find(8) == singleton.end());

consteval bool missing_at_throws_at_compile_time() {
    try {
        (void)http.at("TEAPOT"sv);
    } catch (const std::out_of_range& e) {
        return std::string_view{e.what()}.find("constexpr_map::at") != std::string_view::npos;
    }
    return false;
}
static_assert(missing_at_throws_at_compile_time());

consteval bool duplicate_key_rejected() {
    try {
        (void)tessera::make_map(std::to_array<std::pair<int, int>>({{1, 10}, {1, 20}}));
    } catch (const tessera::construction_error& e) {
        return std::string_view{e.what()}.find("keys must be unique") != std::string_view::npos;
    }
    return false;
}
static_assert(duplicate_key_rejected());

consteval bool same_hash_rejected() {
    try {
        (void)tessera::make_map(std::array{
            std::pair{collision_key{1}, 10}, std::pair{collision_key{2}, 20}});
    } catch (const tessera::construction_error& e) {
        return std::string_view{e.what()}.find("same 64-bit hash") != std::string_view::npos;
    }
    return false;
}
static_assert(same_hash_rejected());

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
template <std::size_t M>
consteval auto random_items() {
    std::array<std::pair<std::uint64_t, std::uint32_t>, M> items{};
    std::uint64_t state = 0x123456789abcdef0ULL;
    for (std::size_t i = 0; i < M; ++i) {
        state += 0x9e3779b97f4a7c15ULL;
        items[i] = {splitmix64(state), static_cast<std::uint32_t>(i)};
    }
    return items;
}
inline constexpr auto random_257 = tessera::make_map(random_items<257>());
static_assert(random_257.size() == 257);
static_assert(random_257.at(random_items<257>()[256].first) == 256);

consteval auto counted_items() {
    std::array<std::pair<counted_key, int>, 256> items{};
    for (std::size_t i = 0; i < items.size(); ++i)
        items[i] = {counted_key{static_cast<int>(i)}, static_cast<int>(i)};
    return items;
}
inline constexpr auto counted_table = tessera::make_map(counted_items());

// Every length 0..95, including embedded zero and high-bit bytes.
consteval auto make_long_string_storage() {
    std::array<char, 96 * 96> bytes{};
    for (std::size_t i = 0; i < 96; ++i)
        for (std::size_t j = 0; j < i; ++j)
            bytes[i * 96 + j] = static_cast<char>(splitmix64(i * 257 + j * 17) & 0xffU);
    return bytes;
}
inline constexpr auto long_string_storage = make_long_string_storage();
consteval auto make_long_string_keys() {
    std::array<std::string_view, 96> keys{};
    for (std::size_t i = 0; i < keys.size(); ++i) keys[i] = {long_string_storage.data() + i * 96, i};
    return keys;
}
inline constexpr auto long_string_keys = make_long_string_keys();
consteval auto make_long_string_items() {
    std::array<std::pair<std::string_view, int>, 96> items{};
    for (std::size_t i = 0; i < items.size(); ++i) items[i] = {long_string_keys[i], static_cast<int>(i)};
    return items;
}
inline constexpr auto long_string_map = tessera::make_map(make_long_string_items());
static_assert(long_string_map.size() == 96);
constexpr bool all_long_strings_findable() {
    for (std::size_t i = 0; i < long_string_keys.size(); ++i) {
        const auto it = long_string_map.find(long_string_keys[i]);
        if (it == long_string_map.end() || it->second != static_cast<int>(i)) return false;
    }
    return true;
}
static_assert(all_long_strings_findable());

// Direct hash/equality checks pin down the built-in string fast paths.
template <class Key, class Query>
constexpr bool keys_equal(const Key& key, const Query& query) {
    return tessera::detail::keys_equal<Key, std::equal_to<>>(key, query);
}
static_assert(keys_equal("abcdefgh"sv, "abcdefgh"sv));
static_assert(!keys_equal("abcdefgh"sv, "abcddfgh"sv));
static_assert(!keys_equal("abcdefghijklmnop"sv, "abcdefghijklmonp"sv));
static_assert(keys_equal(std::string{"abcdefghijklmnop"}, "abcdefghijklmnop"sv));
static_assert(!keys_equal("abcdefghijklmnop"sv, std::string{"abcdefghijklmonp"}));
static_assert(tessera::default_hash<std::string_view>{}(long_string_keys[95]) ==
              tessera::detail::hash_bytes(long_string_keys[95]));

constexpr bool separates_short_hash_collisions() noexcept {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 4> pairs{{
        {"aaaaaaaa", "`aaa`aaa"}, {"username", "tseroame"}, {"abcdefgh", "`bcddfgh"}, {"12345678", "02344678"}}};
    for (const auto& [lhs, rhs] : pairs)
        if (tessera::detail::hash_bytes(lhs) == tessera::detail::hash_bytes(rhs)) return false;
    for (std::size_t length = 8; length <= 16; ++length) {
        std::array<char, 16> original{};
        original.fill('a');
        std::array<char, 16> changed = original;
        for (std::size_t i = 0; i < length; ++i) changed[i] ^= 1;
        if (tessera::detail::hash_bytes({original.data(), length}) ==
            tessera::detail::hash_bytes({changed.data(), length})) return false;
    }
    return true;
}
static_assert(separates_short_hash_collisions());

// The policy parameters are actually used: custom_key has no std::hash, and
// the string policies make lookup case-insensitive.
constexpr char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
struct custom_key {
    int value;
};
struct custom_hash {
    constexpr std::uint64_t operator()(const custom_key& key) const noexcept {
        return static_cast<std::uint64_t>(key.value) * 0x123456789abcdefULL;
    }
};
struct custom_equal {
    constexpr bool operator()(const custom_key& a, const custom_key& b) const noexcept {
        return a.value == b.value;
    }
};
inline constexpr auto custom_table = tessera::make_map<custom_key, int, 2, custom_hash, custom_equal>(
    std::array{std::pair{custom_key{1}, 10}, std::pair{custom_key{2}, 20}});
static_assert(custom_table.at(custom_key{2}) == 20);
static_assert(custom_table.find(custom_key{3}) == custom_table.end());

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
inline constexpr std::array<std::pair<std::string_view, int>, 3> case_items{{
    {"Alpha", 1}, {"Beta", 2}, {"Gamma", 3}}};
inline constexpr auto case_map = tessera::make_map<std::string_view, int, 3, ci_hash, ci_equal>(case_items);
static_assert(case_map.at("ALPHA"sv) == 1);
static_assert(case_map.find("beta"sv)->second == 2);
static_assert(case_map.find(std::string{"GAMMA"})->second == 3);
static_assert(case_map.find("delta"sv) == case_map.end());
static_assert(tessera::safe_query<std::string_view, const char*, ci_hash, ci_equal>);

// Runtime-only move-only mapped values: use a constexpr-capable type (a
// std::unique_ptr is not a constant-evaluation value).
struct move_only_value {
    int value = 0;
    constexpr move_only_value() = default;
    constexpr explicit move_only_value(int v) : value(v) {}
    constexpr move_only_value(move_only_value&&) = default;
    constexpr move_only_value& operator=(move_only_value&&) = default;
    constexpr move_only_value(const move_only_value&) = delete;
    constexpr move_only_value& operator=(const move_only_value&) = delete;
    constexpr bool operator==(const move_only_value& other) const noexcept {
        return value == other.value;
    }
};
consteval auto make_move_only_map() {
    std::array<std::pair<int, move_only_value>, 3> items{};
    items[0] = {1, move_only_value{10}};
    items[1] = {2, move_only_value{20}};
    items[2] = {3, move_only_value{30}};
    return tessera::make_map(std::move(items));
}
inline constexpr auto moved_map = make_move_only_map();
static_assert(moved_map.at(2).value == 20);
static_assert(moved_map.find(4) == moved_map.end());

} // namespace

TEST(ConstexprMap, RuntimeLookupAndErrors) {
    std::size_t position = 0;
    for (const auto& entry : http) {
        EXPECT_EQ(http.find(entry.first), http.begin() + static_cast<std::ptrdiff_t>(position));
        ++position;
    }
    EXPECT_EQ(position, http.size());

    EXPECT_EQ(http.find(std::string{"OK"})->second, 200);
    EXPECT_EQ(http.at(std::string{"CREATED"}), 201);
    EXPECT_EQ(http.count(std::string{"OK"}), 1u);
    EXPECT_EQ(http.at(std::string_view{"NOT FOUND"}), 404);
    EXPECT_EQ(own.at(std::string{"two"}), 2);
    EXPECT_EQ(own.find(std::string_view{"four"}), own.end());
    try {
        (void)http.at("TEAPOT"sv);
        FAIL() << "at() should reject a missing key";
    } catch (const std::out_of_range& e) {
        EXPECT_NE(std::string_view{e.what()}.find("constexpr_map::at"), std::string_view::npos);
    }
    EXPECT_EQ(case_map.at("alpha"sv), 1);
    EXPECT_EQ(case_map.find("DELTA"sv), case_map.end());
}

TEST(ConstexprMap, RandomLayoutAndLookup) {
    const auto table = tessera::make_map(random_items<4096>());
    const auto items = random_items<4096>();
    EXPECT_EQ(table.size(), 4096u);
    std::array<bool, 4096> seen{};
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto it = table.find(items[i].first);
        ASSERT_NE(it, table.end());
        EXPECT_EQ(it->second, items[i].second);
        const auto rank = static_cast<std::size_t>(it - table.begin());
        ASSERT_LT(rank, table.size());
        EXPECT_FALSE(seen[rank]);
        seen[rank] = true;
    }
    for (bool present : seen) EXPECT_TRUE(present);
    const auto extra = random_items<4097>();
    for (std::size_t i = 0; i < 1024; ++i) {
        const auto missing = splitmix64(0xfeedfacecafebeefULL + i);
        EXPECT_EQ(table.find(missing), table.end());
    }
    EXPECT_EQ(table.find(extra.back().first), table.end());
}

TEST(ConstexprMap, AbsentKeysAreRejectedByTheKeyComparison) {
    counted_key_equality_calls = 0;
    for (int i = 0; i < 256; ++i) {
        const auto it = counted_table.find(counted_key{i});
        ASSERT_NE(it, counted_table.end());
        EXPECT_EQ(it->second, i);
    }
    EXPECT_EQ(counted_key_equality_calls, 256u);

    // CHD stores only the displacement pair, so there is no per-bucket filter:
    // every absent query reads one entry and is rejected by the key comparison.
    counted_key_equality_calls = 0;
    for (int query = 4096; query < 4608; ++query) {
        EXPECT_EQ(counted_table.find(counted_key{query}), counted_table.end());
    }
    EXPECT_EQ(counted_key_equality_calls, 512u);
}

TEST(ConstexprMap, LongStringsAndCopies) {
    for (std::size_t i = 0; i < long_string_keys.size(); ++i) {
        const std::string_view owned = long_string_keys[i];
        const auto it = long_string_map.find(owned);
        ASSERT_NE(it, long_string_map.end());
        EXPECT_EQ(it->second, static_cast<int>(i));
        if (i != 0) {
            std::string changed{owned};
            changed[i / 2] = static_cast<char>(static_cast<unsigned char>(changed[i / 2]) ^ 0xffU);
            EXPECT_EQ(long_string_map.find(std::string_view{changed}), long_string_map.end());
        }
    }

    const auto items = random_items<257>();
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto it = random_257.find(items[i].first);
        ASSERT_NE(it, random_257.end());
        EXPECT_EQ(it->second, i);
    }
    auto copy = random_257;
    EXPECT_EQ(copy.size(), random_257.size());
    EXPECT_EQ(copy, random_257);
    EXPECT_EQ(copy.at(items[123].first), 123u);
    EXPECT_EQ(random_257.find(splitmix64(0xdeadbeefULL)), random_257.end());
}

TEST(ConstexprMap, MoveOnlyValues) {
    ASSERT_NE(moved_map.find(2), moved_map.end());
    EXPECT_EQ(moved_map.at(2).value, 20);
    EXPECT_FALSE(moved_map.contains(4));
    std::size_t seen = 0;
    for (const auto& entry : moved_map) {
        EXPECT_GT(entry.second.value, 0);
        ++seen;
    }
    EXPECT_EQ(seen, 3u);
}

TEST(ConstexprMap, FastStringEqualityCoversEveryByte) {
    for (std::size_t length = 0; length <= 95; ++length) {
        std::array<char, 96> storage{};
        for (std::size_t i = 0; i < length; ++i)
            storage[i] = static_cast<char>(splitmix64(0x51a7eULL + i * 131 + length) & 0xffU);
        const std::string base{storage.data(), length};
        EXPECT_TRUE(keys_equal(base, base));
        for (std::size_t position = 0; position < length; ++position) {
            auto changed_storage = storage;
            changed_storage[position] =
                static_cast<char>(static_cast<unsigned char>(changed_storage[position]) ^ 0x80U);
            const std::string changed{changed_storage.data(), length};
            EXPECT_FALSE(keys_equal(std::string_view{base}, std::string_view{changed}))
                << length << ':' << position;
            EXPECT_FALSE(keys_equal(base, changed)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(std::string_view{base}, changed)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(base, std::string_view{changed})) << length << ':' << position;
        }
    }
    EXPECT_EQ(own.find("abcdefgh"sv), own.end());
}

TEST(ConstexprMap, StringHashCoversEveryByteThroughEveryBlock) {
    for (std::size_t length = 0; length <= 320; ++length) {
        std::string base(length, '\0');
        for (std::size_t i = 0; i < length; ++i)
            base[i] = static_cast<char>(splitmix64(0x48415348ULL + i * 131 + length) & 0xffU);
        const std::uint64_t original = tessera::detail::hash_bytes(base);
        EXPECT_EQ(tessera::detail::hash_bytes(std::string_view{base}), original);
        for (std::size_t position = 0; position < length; ++position) {
            std::string changed{base};
            changed[position] =
                static_cast<char>(static_cast<unsigned char>(changed[position]) ^ 0x80U);
            EXPECT_NE(tessera::detail::hash_bytes(changed), original) << length << ':' << position;
        }
    }
    constexpr std::string_view sample = "0123456789abcdef-0123456789abcdef-0123456789abcdef";
    static_assert(tessera::detail::hash_bytes(sample) == tessera::detail::hash_bytes(sample));
    static_assert(tessera::detail::hash_bytes(sample) !=
                  tessera::detail::hash_bytes("0123456789abcdef-0123456789abcdef-0123456789abcdeG"));
}

// ---------------------------------------------------------------------------
// Bucket counts: Buckets is the number of displacement pairs the table stores,
// so N / Buckets is the average number of keys per bucket.  Fewer buckets means
// less metadata and a harder compile-time search; the lookup path is the same.
// ---------------------------------------------------------------------------
namespace {

// Half as many buckets as slots.
inline constexpr auto half_buckets = tessera::make_map<
    std::uint64_t, std::uint32_t, 512, tessera::default_hash<std::uint64_t>,
    std::equal_to<>, 256>(random_items<512>());
static_assert(decltype(half_buckets)::bucket_count == 256);
static_assert(half_buckets.size() == 512);
static_assert(half_buckets.at(random_items<512>()[7].first) == 7);
static_assert(half_buckets.find(random_items<512>()[511].first) != half_buckets.end());
static_assert(!half_buckets.contains(0xdeadbeefULL));

// A quarter of the buckets: four keys per bucket on average.
inline constexpr auto quarter_buckets = tessera::make_map<
    std::uint64_t, std::uint32_t, 256, tessera::default_hash<std::uint64_t>,
    std::equal_to<>, 64>(random_items<256>());
static_assert(decltype(quarter_buckets)::bucket_count == 64);
static_assert(quarter_buckets.at(random_items<256>()[255].first) == 255);

// One bucket for the whole table: one displacement pair has to place every key.
inline constexpr auto single_bucket = tessera::make_map<
    int, int, 4, tessera::default_hash<int>, std::equal_to<>, 1>(
    std::array{std::pair{1, 10}, std::pair{2, 20}, std::pair{3, 30}, std::pair{4, 40}});
static_assert(decltype(single_bucket)::bucket_count == 1);
static_assert(single_bucket.at(3) == 30 && !single_bucket.contains(5));

// More buckets than slots is legal, if pointless.
inline constexpr auto wide_buckets = tessera::make_map<
    int, int, 4, tessera::default_hash<int>, std::equal_to<>, 16>(
    std::array{std::pair{1, 10}, std::pair{2, 20}, std::pair{3, 30}, std::pair{4, 40}});
static_assert(decltype(wide_buckets)::bucket_count == 16);
static_assert(wide_buckets.at(4) == 40 && !wide_buckets.contains(0));

// A string table with fewer buckets than slots.
inline constexpr auto http_few_buckets = tessera::make_map<
    std::string_view, int, 10, tessera::default_hash<std::string_view>,
    std::equal_to<>, 4>(http_items);
static_assert(decltype(http_few_buckets)::bucket_count == 4);
static_assert(http_few_buckets.at("IM A TEAPOT"sv) == 418);
static_assert(http_few_buckets.at("UNPROCESSABLE CONTENT") == 422);
static_assert(http_few_buckets.find("TEAPOT"sv) == http_few_buckets.end());

// Full-bucket twins of the tables above, used to check that they agree on the
// mapping.  Maps with different bucket counts are different types, so equality
// across them is not offered; the mapping is compared through lookups instead.
inline constexpr auto full_buckets_half = tessera::make_map(random_items<512>());
inline constexpr auto full_buckets_quarter = tessera::make_map(random_items<256>());
static_assert(full_buckets_half.at(random_items<512>()[7].first) ==
              half_buckets.at(random_items<512>()[7].first));

// ---------------------------------------------------------------------------
// Compile-time introspection and self-checks.
// ---------------------------------------------------------------------------

// The solved layout re-checks itself: every key is found, each at its own slot.
static_assert(http.verify());
static_assert(random_257.verify());
static_assert(half_buckets.verify());
static_assert(quarter_buckets.verify());
static_assert(single_bucket.verify());
static_assert(wide_buckets.verify());
static_assert(empty.verify());

// Metadata size is known at compile time.
// One to eight bytes per bucket word, plus the eight-byte seed.
static_assert(decltype(http)::metadata_bytes >= decltype(http)::bucket_count + 8);
static_assert(decltype(http)::metadata_bytes <= decltype(http)::bucket_count * 8 + 8);
static_assert(decltype(empty)::metadata_bytes == 8);
static_assert(decltype(http)::metadata_bits_per_key() > 0.0);
static_assert(decltype(empty)::metadata_bits_per_key() == 0.0);

// A table and its copy share a layout, and so a digest; different key sets do
// not.
inline constexpr auto http_copy = http;
static_assert(http_copy.digest() == http.digest());
static_assert(http.digest() != random_257.digest());

} // namespace

TEST(ConstexprMap, BucketCountsFindEveryKeyOnce) {
    const auto table = tessera::make_map<std::uint64_t, std::uint32_t, 1024,
                                         tessera::default_hash<std::uint64_t>,
                                         std::equal_to<>, 256>(random_items<1024>());
    const auto items = random_items<1024>();
    EXPECT_EQ(table.size(), 1024u);
    EXPECT_EQ(decltype(table)::bucket_count, 256u);

    std::array<bool, 1024> seen{};
    for (const auto& entry : items) {
        const auto it = table.find(entry.first);
        ASSERT_NE(it, table.end());
        EXPECT_EQ(it->second, entry.second);
        const auto rank = static_cast<std::size_t>(it - table.begin());
        ASSERT_LT(rank, table.size());
        EXPECT_FALSE(seen[rank]);
        seen[rank] = true;
    }
    for (bool present : seen) EXPECT_TRUE(present);

    for (std::size_t i = 0; i < 512; ++i)
        EXPECT_EQ(table.find(splitmix64(0xfeedfacecafebeefULL + i)), table.end());
}

TEST(ConstexprMap, BucketCountsShareTheMapping) {
    for (const auto& entry : random_items<512>())
        EXPECT_EQ(half_buckets.at(entry.first), full_buckets_half.at(entry.first));
    for (const auto& entry : random_items<256>())
        EXPECT_EQ(quarter_buckets.at(entry.first), full_buckets_quarter.at(entry.first));
    EXPECT_EQ(single_bucket.at(2), 20);
    EXPECT_EQ(wide_buckets.at(2), 20);
    EXPECT_EQ(http_few_buckets.at("CONFLICT"sv), 409);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
