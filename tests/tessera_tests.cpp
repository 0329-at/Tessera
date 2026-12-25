#include <tessera/legacy.hpp>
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

// Makes equality observable while using the same identity hash and table
// finalizer as a small integral key.  Every lookup of an absent key must
// compare the stored key exactly once, which is what the counts below pin down.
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
    static constexpr bool is_avalanching = false;
    constexpr std::uint64_t operator()(const counted_key& key) const noexcept {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.value));
    }
};
}

struct std_hashed_key {
    int value;
    friend constexpr bool operator==(const std_hashed_key&, const std_hashed_key&) = default;
};
namespace std {
template <>
struct hash<std_hashed_key> {
    constexpr std::size_t operator()(const std_hashed_key& key) const noexcept {
        return static_cast<std::size_t>(key.value) * 131u;
    }
};
}  // namespace std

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
inline constexpr auto http = tessera::make_phastr_map(http_items);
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
concept accepts_direct_pair_entries = requires(std::pair<Query, int> item) { tessera::make_phastr_map(item); };
static_assert(accepts_lookup<decltype(http), const char*>);
static_assert(accepts_lookup<decltype(http), std::string>);
static_assert(accepts_lookup<decltype(http), std::string_view>);
static_assert(!accepts_lookup<decltype(http), int>);
static_assert(!supports_subscript<decltype(http)>);
static_assert(!accepts_direct_pair_entries<int>);

inline constexpr std::array<std::pair<std::string, int>, 3> own_items{{
    {"one", 1}, {"two", 2}, {"three", 3}}};
inline constexpr auto own = tessera::make_phastr_map(own_items);
consteval bool owning_keys_work_at_compile_time() {
    const auto local = tessera::make_phastr_map(std::array<std::pair<std::string, int>, 3>{{
        {"one", 1}, {"two", 2}, {"three", 3}}});
    return local.at("two") == 2 && local.contains("three") &&
           local.find(std::string_view{"four"}) == local.end();
}
static_assert(owning_keys_work_at_compile_time());

inline constexpr std::array<std::pair<int, int>, 3> arr_items{{{7, 70}, {8, 80}, {9, 90}}};
inline constexpr auto arr_map = tessera::make_phastr_map(arr_items);
static_assert(arr_map.at(8) == 80 && arr_map.find(1) == arr_map.end());
static_assert(!accepts_lookup<decltype(arr_map), long long>);
static_assert(!accepts_lookup<decltype(arr_map), double>);
static_assert(!accepts_lookup<decltype(arr_map), short>);
inline constexpr auto reordered_arr_map = tessera::make_phastr_map(
    std::to_array<std::pair<int, int>>({{9, 90}, {7, 70}, {8, 80}}));
static_assert(arr_map == reordered_arr_map);
inline constexpr auto changed_value_map = tessera::make_phastr_map(
    std::to_array<std::pair<int, int>>({{7, 70}, {8, 80}, {9, 91}}));
static_assert(!(arr_map == changed_value_map));
inline constexpr std::pair<int, int> c_items[] = {{4, 40}, {5, 50}};
inline constexpr auto c_map = tessera::make_phastr_map(c_items);
static_assert(c_map.at(5) == 50 && c_map.size() == 2);
inline constexpr auto empty = tessera::make_phastr_map<int, int>();
static_assert(empty.empty() && empty.size() == 0 && empty.begin() == empty.end());
static_assert(empty.find(0) == empty.end() && !empty.contains(42) && empty.count(1) == 0);
inline constexpr auto empty_strings = tessera::make_phastr_map<std::string, int>();
static_assert(empty_strings.find("x") == empty_strings.end());
inline constexpr auto singleton = tessera::make_phastr_map(std::to_array<std::pair<int, int>>({{7, 70}}));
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
        (void)tessera::make_phastr_map(std::to_array<std::pair<int, int>>({{1, 10}, {1, 20}}));
    } catch (const tessera::construction_error& e) {
        return std::string_view{e.what()}.find("keys must be unique") != std::string_view::npos;
    }
    return false;
}
static_assert(duplicate_key_rejected());

consteval bool same_hash_rejected() {
    try {
        (void)tessera::make_phastr_map(std::array{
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
inline constexpr auto random_257 = tessera::make_phastr_map(random_items<257>());
static_assert(random_257.size() == 257);
static_assert(random_257.at(random_items<257>()[256].first) == 256);

consteval auto counted_items() {
    std::array<std::pair<counted_key, int>, 256> items{};
    for (std::size_t i = 0; i < items.size(); ++i)
        items[i] = {counted_key{static_cast<int>(i)}, static_cast<int>(i)};
    return items;
}
inline constexpr auto counted_table = tessera::make_phastr_map(counted_items());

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
inline constexpr auto long_string_map = tessera::make_phastr_map(make_long_string_items());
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
inline constexpr auto custom_table = tessera::make_phastr_map<custom_key, int, 2, custom_hash, custom_equal>(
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
inline constexpr auto case_map = tessera::make_phastr_map<std::string_view, int, 3, ci_hash, ci_equal>(case_items);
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
    return tessera::make_phastr_map(std::move(items));
}
inline constexpr auto moved_map = make_move_only_map();
static_assert(moved_map.at(2).value == 20);
static_assert(moved_map.find(4) == moved_map.end());

// A mapped type that is move-constructible but not assignable exercises the
// pack-expansion fallback in permute_items.
struct pinned_value {
    const int value;
    constexpr explicit pinned_value(int v) : value(v) {}
    constexpr pinned_value(const pinned_value&) = delete;
    constexpr pinned_value(pinned_value&&) = default;
    constexpr pinned_value& operator=(const pinned_value&) = delete;
    constexpr pinned_value& operator=(pinned_value&&) = delete;
    constexpr bool operator==(const pinned_value& other) const noexcept {
        return value == other.value;
    }
};
consteval auto make_pinned_map() {
    std::array<std::pair<int, pinned_value>, 3> items{
        std::pair<int, pinned_value>{1, pinned_value{10}},
        std::pair<int, pinned_value>{2, pinned_value{20}},
        std::pair<int, pinned_value>{3, pinned_value{30}}};
    return tessera::make_phastr_map(std::move(items));
}
inline constexpr auto pinned_map = make_pinned_map();
static_assert(pinned_map.at(2).value == 20);
static_assert(pinned_map.find(4) == pinned_map.end());

// ---------------------------------------------------------------------------
// API contracts, policy fallbacks, boundary sizes and exhaustive invariants.
// ---------------------------------------------------------------------------

enum class color : std::uint8_t { red = 1, green = 2, blue = 3 };
static_assert(tessera::safe_query<color, color>);
static_assert(!tessera::safe_query<color, std::uint8_t>);
static_assert(!tessera::safe_query<color, int>);
static_assert(tessera::safe_query<bool, bool>);

template <class Map>
concept supports_map_equality = requires(const Map& lhs, const Map& rhs) { lhs == rhs; };
template <class Map>
concept find_is_nothrow = requires(const Map& map, const typename Map::key_type& key) {
    { map.find(key) } noexcept;
};
struct non_comparable_value {
    int value;
};
static_assert(supports_map_equality<decltype(arr_map)>);
static_assert(!supports_map_equality<tessera::constexpr_map<int, non_comparable_value, 1>>);
static_assert(find_is_nothrow<decltype(arr_map)>);

inline constexpr auto empty_array = tessera::make_phastr_map(std::array<std::pair<int, int>, 0>{});
static_assert(empty_array.empty() && empty_array.size() == 0);
static_assert(empty_array.begin() == empty_array.end());
static_assert(empty_array.find(0) == empty_array.end() && !empty_array.contains(0));
static_assert(empty_array.verify());
static_assert(empty == empty);
static_assert(decltype(empty)::metadata_bits_per_key() == 0.0);
inline constexpr auto singleton_alt = tessera::make_phastr_map(std::to_array<std::pair<int, int>>({{7, 71}}));
static_assert(singleton == singleton && !(singleton == singleton_alt));

inline constexpr auto color_items = std::to_array<std::pair<color, int>>({
    {color::red, 0xFF0000}, {color::green, 0x00FF00}, {color::blue, 0x0000FF}});
inline constexpr auto color_map = tessera::make_phastr_map(color_items);
static_assert(color_map.size() == 3 && color_map.at(color::green) == 0x00FF00);
static_assert(color_map.find(color::blue)->second == 0x0000FF);
static_assert(!accepts_lookup<decltype(color_map), std::uint8_t>);
static_assert(!accepts_lookup<decltype(color_map), int>);

inline constexpr auto std_hashed_map = tessera::make_phastr_map(std::to_array<std::pair<std_hashed_key, int>>({
    {std_hashed_key{10}, 1}, {std_hashed_key{20}, 2}, {std_hashed_key{30}, 3}}));
static_assert(std_hashed_map.at(std_hashed_key{20}) == 2);
static_assert(std_hashed_map.find(std_hashed_key{40}) == std_hashed_map.end());

struct wrapped_key {
    int value;
};
struct wrapped_query {
    int value;
};
struct wrapped_hash {
    constexpr std::uint64_t operator()(const wrapped_key& key) const noexcept {
        return static_cast<std::uint64_t>(key.value);
    }
    constexpr std::uint64_t operator()(const wrapped_query& query) const noexcept {
        return static_cast<std::uint64_t>(query.value);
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
inline constexpr auto wrapped_map = tessera::make_phastr_map<wrapped_key, int, 2, wrapped_hash, wrapped_equal>(
    std::array<std::pair<wrapped_key, int>, 2>{
        std::pair<wrapped_key, int>{wrapped_key{1}, 10},
        std::pair<wrapped_key, int>{wrapped_key{2}, 20}});
static_assert(wrapped_map.at(wrapped_query{2}) == 20);
static_assert(wrapped_map.find(wrapped_query{3}) == wrapped_map.end());
static_assert(tessera::safe_query<wrapped_key, wrapped_query, wrapped_hash, wrapped_equal>);

struct tagged_hash32 {
    using is_avalanching = void;
    constexpr std::uint32_t operator()(std::uint32_t value) const noexcept {
        return value * 2654435761u;
    }
};
inline constexpr auto hash32_map = tessera::make_phastr_map<std::uint32_t, int, 3, tagged_hash32>(
    std::to_array<std::pair<std::uint32_t, int>>({{1, 10}, {2, 20}, {3, 30}}));
static_assert(hash32_map.at(2u) == 20);
static_assert(hash32_map.find(4u) == hash32_map.end());

inline constexpr auto throwing_hash_map = tessera::make_phastr_map<int, int, 4, throwing_hash, std::equal_to<>>(
    std::array<std::pair<int, int>, 4>{
        std::pair<int, int>{1, 10}, std::pair<int, int>{2, 20},
        std::pair<int, int>{3, 30}, std::pair<int, int>{4, 40}});
inline constexpr auto throwing_equal_map =
    tessera::make_phastr_map<int, int, 4, tessera::default_hash<int>, throwing_equal>(
        std::array<std::pair<int, int>, 4>{
            std::pair<int, int>{1, 10}, std::pair<int, int>{2, 20},
            std::pair<int, int>{3, 30}, std::pair<int, int>{4, 40}});
static_assert(!find_is_nothrow<decltype(throwing_hash_map)>);
static_assert(!find_is_nothrow<decltype(throwing_equal_map)>);

inline constexpr std::array<std::pair<std::string_view, int>, 3> case_items_alt{{
    {"ALPHA", 1}, {"beta", 2}, {"Gamma", 3}}};
inline constexpr auto case_map_alt =
    tessera::make_phastr_map<std::string_view, int, 3, ci_hash, ci_equal>(case_items_alt);
static_assert(case_map == case_map_alt);
// digest is a layout fingerprint: keys that hash and compare equal produce the
// same layout even when their stored spelling differs.
static_assert(case_map.digest() == case_map_alt.digest());

// Keys whose lengths cross every hash-path boundary (0..320 bytes).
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
        items[i] = {std::string_view{boundary_storage.data() + i * boundary_stride, boundary_lengths[i]},
                    static_cast<int>(i)};
    return items;
}
inline constexpr auto boundary_items = make_boundary_items();
inline constexpr auto boundary_map = tessera::make_phastr_map(boundary_items);
static_assert(boundary_map.size() == boundary_count);
static_assert(boundary_map.verify());
static_assert(boundary_map.at(std::string_view{boundary_storage.data(), 0}) == 0);
static_assert(boundary_map.at(std::string_view{boundary_storage.data() + 21 * boundary_stride, 288}) == 21);
static_assert(boundary_map.at(std::string_view{boundary_storage.data() + 22 * boundary_stride, 289}) == 22);
static_assert(boundary_map.at(std::string_view{boundary_storage.data() + 23 * boundary_stride, 320}) == 23);

// Empty keys, embedded NULs and high-bit bytes.
inline constexpr std::array<std::pair<std::string_view, int>, 7> special_items{{
    {std::string_view{}, 0},
    {std::string_view{"a", 1}, 1},
    {std::string_view{"a\0b", 3}, 2},
    {std::string_view{"a\0c", 3}, 3},
    {std::string_view{"ab", 2}, 4},
    {std::string_view{"\x80", 1}, 5},
    {std::string_view{"\xFF\x00\x80", 3}, 6},
}};
inline constexpr auto special_map = tessera::make_phastr_map(special_items);
static_assert(special_map.verify());
static_assert(special_map.at("") == 0);
static_assert(special_map.at(std::string_view{"a\0b", 3}) == 2);
static_assert(special_map.at(std::string_view{"\xFF\x00\x80", 3}) == 6);
static_assert(special_map.find(std::string_view{"a\0d", 3}) == special_map.end());
static_assert(special_map.find(std::string_view{"b", 1}) == special_map.end());

inline constexpr std::array<std::pair<std::string, int>, 3> owning_special_items{{
    {std::string{"", 0}, 0},
    {std::string{"a\0b", 3}, 1},
    {std::string{"\xFF", 1}, 2},
}};
inline constexpr auto owning_special_map = tessera::make_phastr_map(owning_special_items);
consteval bool owning_special_compiles_at_compile_time() {
    const auto local = tessera::make_phastr_map(owning_special_items);
    return local.verify() && local.at("") == 0 &&
           local.at(std::string_view{"a\0b", 3}) == 1 &&
           local.find(std::string_view{"a\0c", 3}) == local.end();
}
static_assert(owning_special_compiles_at_compile_time());


// N=511/512 boundary of the small-table bucket geometry.
inline constexpr auto random_511 = tessera::make_phastr_map(random_items<511>());
inline constexpr auto random_512 = tessera::make_phastr_map(random_items<512>());
static_assert(random_511.size() == 511 && random_512.size() == 512);
static_assert(random_511.verify());
static_assert(random_512.verify());
static_assert(decltype(random_511)::metadata_bytes == sizeof(tessera::detail::phastr_layout_state<511>));
static_assert(decltype(random_512)::metadata_bytes == sizeof(tessera::detail::phastr_layout_state<512>));

// Compile-time invariants of the bucket formula and level geometry.
consteval bool bucket_formula_invariants() {
    for (std::size_t k = 1; k <= 8192; ++k) {
        const std::uint32_t buckets = tessera::detail::phastr_default_buckets(k);
        if (buckets == 0 || (buckets & 1u) == 0) return false;
    }
    return true;
}
static_assert(bucket_formula_invariants());

consteval bool geometry_invariants() {
    for (std::size_t m = 1; m <= 4096; ++m) {
        for (int last = 0; last < 2; ++last) {
            const auto g = tessera::detail::phastr_make_geometry(m, m, last != 0);
            if (g.slots() != m) return false;
            const std::uint32_t l = g.l_mask + 1;
            if (l == 0 || l > 1024 || (l & (l - 1)) != 0) return false;
            if (g.num_slices != m + 1 - l) return false;
            if (g.log2_stride > 4) return false;
            const std::uint32_t stride_count = 1u << g.log2_stride;
            if (stride_count == 0 || stride_count > 16) return false;
            if (g.ring_len == 0 || g.ring_len > 64 || (g.ring_len & (g.ring_len - 1)) != 0) return false;
            if (g.ring_len != (l >> g.log2_stride)) return false;
            if (g.buckets == 0 || (g.buckets & 1u) == 0) return false;
        }
    }
    return true;
}
static_assert(geometry_invariants());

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
    const auto table = tessera::make_phastr_map(random_items<4096>());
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

    // The layout has no per-bucket filter: every absent query still reaches
    // one entry through the seed/remap path and is rejected by the key comparison.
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
    for (std::size_t length = 0; length <= 320; ++length) {
        std::array<char, 320> storage{};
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
// Compile-time introspection and self-checks.
// ---------------------------------------------------------------------------

// The solved layout re-checks itself: every key is found, each at its own slot.
static_assert(http.verify());
static_assert(random_257.verify());
static_assert(empty.verify());

// Metadata is known at compile time.  The object keeps first-level seeds,
// following-level seeds, level parameters and the remap array; the exact size
// is an implementation detail of the PHastR layout.
static_assert(decltype(http)::metadata_bytes ==
              sizeof(tessera::detail::phastr_layout_state<10>));
static_assert(decltype(http)::metadata_bits_per_key() ==
              static_cast<double>(decltype(http)::metadata_bytes * 8) / 10.0);
static_assert(decltype(http)::metadata_bits_per_key() > 0.0);
static_assert(decltype(empty)::metadata_bits_per_key() == 0.0);

// A table and its copy share a layout, and so a digest; different key sets do
// not.
inline constexpr auto http_copy = http;
static_assert(http_copy.digest() == http.digest());
static_assert(http.digest() != random_257.digest());

// The same key set always gives the same layout, independent of input order.
inline constexpr auto http_reordered = tessera::make_phastr_map(
    std::to_array<std::pair<std::string_view, int>>({{"INTERNAL ERROR", 500},
                                                      {"TOO MANY REQUESTS", 429},
                                                      {"UNPROCESSABLE CONTENT", 422},
                                                      {"IM A TEAPOT", 418},
                                                      {"CONFLICT", 409},
                                                      {"METHOD NOT ALLOWED", 405},
                                                      {"NOT FOUND", 404},
                                                      {"NO CONTENT", 204},
                                                      {"CREATED", 201},
                                                      {"OK", 200}}));
static_assert(http_reordered == http);
static_assert(http_reordered.digest() == http.digest());

TEST(ConstexprMap, MetadataAndDigestFollowTheLayout) {
    EXPECT_EQ(decltype(http)::metadata_bits_per_key(),
              static_cast<double>(decltype(http)::metadata_bytes * 8) / 10.0);
    EXPECT_GT(decltype(http)::metadata_bytes, 0u);
    EXPECT_EQ(http_copy.digest(), http.digest());
    EXPECT_NE(http.digest(), random_257.digest());
}

TEST(ConstexprMap, EmptyAndSingletonContracts) {
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    EXPECT_EQ(empty.begin(), empty.end());
    EXPECT_EQ(empty.find(123), empty.end());
    EXPECT_FALSE(empty.contains(123));
    EXPECT_EQ(empty.count(123), 0u);
    EXPECT_THROW((void)empty.at(123), tessera::out_of_range);
    try {
        (void)empty_strings.at("x");
        FAIL() << "at() on an empty map must throw";
    } catch (const tessera::out_of_range& error) {
        EXPECT_NE(std::string_view{error.what()}.find("constexpr_map::at"), std::string_view::npos);
    }
    EXPECT_EQ(empty_array.find(0), empty_array.end());
    EXPECT_EQ(empty, empty);

    EXPECT_EQ(singleton.size(), 1u);
    EXPECT_FALSE(singleton.empty());
    EXPECT_EQ(singleton.begin() + 1, singleton.end());
    EXPECT_EQ(singleton.at(7), 70);
    EXPECT_TRUE(singleton.contains(7));
    EXPECT_EQ(singleton.count(7), 1u);
    EXPECT_EQ(singleton.find(8), singleton.end());
    EXPECT_EQ(singleton.count(8), 0u);
    EXPECT_THROW((void)singleton.at(8), tessera::out_of_range);
    const auto copy = singleton;
    EXPECT_EQ(copy, singleton);
    EXPECT_EQ(copy.digest(), singleton.digest());
    EXPECT_FALSE(copy == singleton_alt);
}

TEST(ConstexprMap, StringBoundaryKeysAndSpecialBytes) {
    for (std::size_t i = 0; i < boundary_count; ++i) {
        const std::string_view key = boundary_items[i].first;
        const auto it = boundary_map.find(key);
        ASSERT_NE(it, boundary_map.end()) << "boundary index " << i;
        EXPECT_EQ(it->second, static_cast<int>(i)) << "boundary index " << i;
        EXPECT_EQ(it->first, key);
        EXPECT_EQ(boundary_map.at(key), static_cast<int>(i));
        EXPECT_EQ(boundary_map.count(key), 1u);
        if (!key.empty()) {
            std::string changed_first{key};
            changed_first[0] =
                static_cast<char>(static_cast<unsigned char>(changed_first[0]) ^ 0xFFU);
            EXPECT_EQ(boundary_map.find(std::string_view{changed_first}), boundary_map.end())
                << "mutated first byte, index " << i;
            std::string changed_last{key};
            changed_last.back() =
                static_cast<char>(static_cast<unsigned char>(changed_last.back()) ^ 0xFFU);
            EXPECT_EQ(boundary_map.find(std::string_view{changed_last}), boundary_map.end())
                << "mutated last byte, index " << i;
        }
        std::string extended{key};
        extended.push_back(static_cast<char>(0x55));
        EXPECT_EQ(boundary_map.find(std::string_view{extended}), boundary_map.end())
            << "extended key, index " << i;
    }
    EXPECT_EQ(boundary_map.at(""), 0);
    EXPECT_EQ(boundary_map.find(std::string_view{"absent", 6}), boundary_map.end());

    EXPECT_EQ(special_map.at(""), 0);
    EXPECT_EQ(special_map.at("a"), 1);
    EXPECT_EQ(special_map.at("ab"), 4);
    EXPECT_EQ(special_map.at(std::string_view{"a\0b", 3}), 2);
    EXPECT_EQ(special_map.at(std::string{"a\0b", 3}), 2);
    EXPECT_EQ(special_map.at(std::string_view{"a\0c", 3}), 3);
    EXPECT_EQ(special_map.at(std::string_view{"\x80", 1}), 5);
    EXPECT_EQ(special_map.at(std::string_view{"\xFF\x00\x80", 3}), 6);
    EXPECT_EQ(special_map.find(std::string_view{"a\0d", 3}), special_map.end());
    EXPECT_EQ(special_map.find(std::string_view{"b", 1}), special_map.end());
    EXPECT_EQ(special_map.find(std::string_view{"ab\0", 3}), special_map.end());

    EXPECT_EQ(owning_special_map.at(""), 0);
    EXPECT_EQ(owning_special_map.at(std::string_view{"a\0b", 3}), 1);
    EXPECT_EQ(owning_special_map.at(std::string{"\xFF"}), 2);
    EXPECT_EQ(owning_special_map.find(std::string_view{"a\0c", 3}), owning_special_map.end());
}

TEST(ConstexprMap, PolicyExceptionsAndNoexceptContracts) {
    EXPECT_EQ(color_map.at(color::green), 0x00FF00);
    EXPECT_EQ(color_map.find(static_cast<color>(99)), color_map.end());
    EXPECT_THROW((void)color_map.at(static_cast<color>(99)), tessera::out_of_range);
    EXPECT_EQ(color_map.count(color::red), 1u);

    EXPECT_THROW((void)throwing_hash_map.find(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.contains(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.count(2), std::runtime_error);
    EXPECT_THROW((void)throwing_hash_map.at(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.find(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.contains(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.count(2), std::runtime_error);
    EXPECT_THROW((void)throwing_equal_map.at(2), std::runtime_error);

    EXPECT_EQ(std_hashed_map.at(std_hashed_key{30}), 3);
    EXPECT_EQ(wrapped_map.at(wrapped_query{1}), 10);
    EXPECT_EQ(hash32_map.at(3u), 30);
    EXPECT_EQ(case_map_alt.at("alpha"), 1);
    EXPECT_EQ(case_map_alt.find("BETA")->second, 2);
    EXPECT_EQ(case_map, case_map_alt);
    EXPECT_EQ(case_map.digest(), case_map_alt.digest());
    EXPECT_NE(case_map.begin()->first, case_map_alt.find("alpha")->first);
}

TEST(ConstexprMap, BucketThresholdAndGeometryBoundaries) {
    const auto items511 = random_items<511>();
    const auto items512 = random_items<512>();
    for (std::size_t i = 0; i < items511.size(); ++i) {
        const auto it = random_511.find(items511[i].first);
        ASSERT_NE(it, random_511.end());
        EXPECT_EQ(it->second, items511[i].second);
    }
    for (std::size_t i = 0; i < items512.size(); ++i) {
        const auto it = random_512.find(items512[i].first);
        ASSERT_NE(it, random_512.end());
        EXPECT_EQ(it->second, items512[i].second);
    }
    EXPECT_EQ(random_511.find(splitmix64(0xdeadbeefcafebabeULL)), random_511.end());
    EXPECT_EQ(random_512.find(splitmix64(0xdeadbeefcafebabeULL)), random_512.end());
    EXPECT_EQ(decltype(random_511)::metadata_bytes, sizeof(tessera::detail::phastr_layout_state<511>));
    EXPECT_EQ(decltype(random_512)::metadata_bytes, sizeof(tessera::detail::phastr_layout_state<512>));

    std::uint64_t state = 0x123456789abcdef0ULL;
    for (std::size_t m = 1; m <= 1024; ++m) {
        for (bool last : {false, true}) {
            const auto g = tessera::detail::phastr_make_geometry(m, m, last);
            ASSERT_EQ(g.slots(), m) << "m=" << m;
            for (int sample = 0; sample < 8; ++sample) {
                state = splitmix64(state);
                const std::uint64_t h = state;
                const std::uint32_t bucket = tessera::detail::multiply_wide(h, g.buckets).high;
                ASSERT_LT(bucket, g.buckets) << "m=" << m;
                const std::uint64_t lo = state ^ 0xfedcba9876543210ULL;
                for (std::uint8_t seed : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{64},
                                          std::uint8_t{255}}) {
                    const std::uint32_t pos = tessera::detail::phastr_position(h, lo, seed, g);
                    ASSERT_LT(pos, g.slots()) << "m=" << m << " seed=" << unsigned{seed};
                }
            }
        }
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}