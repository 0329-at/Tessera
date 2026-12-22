#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
using namespace std::literals;

// The primary spelling: explicit Key/Value and braced entries, no array/pair noise.
inline constexpr auto http = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201}, {"NO CONTENT", 204}, {"NOT FOUND", 404},
    {"METHOD NOT ALLOWED", 405}, {"CONFLICT", 409}, {"IM A TEAPOT", 418},
    {"UNPROCESSABLE CONTENT", 422}, {"TOO MANY REQUESTS", 429}, {"INTERNAL ERROR", 500});
static_assert(http.size() == 10 && !http.empty());
static_assert(http.contains("OK"sv) && http.contains("OK") && http.contains("OK"sv.data()));
static_assert(http.find("OK"sv)->second == 200);
static_assert(http.find("missing"sv) == http.end());
static_assert(http.count("CREATED"sv) == 1 && http.count("missing"sv) == 0);
static_assert(http.at("IM A TEAPOT"sv) == 418);
static_assert(http["UNPROCESSABLE CONTENT"] == 422);
static_assert(http.find("GET"sv) == http.end());
static_assert(http.begin() != http.end() && http.end() - http.begin() == http.size());
static_assert(std::same_as<decltype(http)::key_type, std::string_view>);
static_assert(std::same_as<decltype(http)::mapped_type, int>);
static_assert(std::same_as<decltype(http)::value_type, std::pair<std::string_view, int>>);
static_assert(std::same_as<decltype(http)::iterator, decltype(http)::const_iterator>);
static_assert(noexcept(http.find("OK"sv)) && noexcept(http.contains("OK"sv)));

// Opaque prehashed lookups: reuse a token for repeated queries, with the same
// verification against the stored key on every candidate.  Raw integers cannot
// be silently used as tokens.
using http_hashed_key = decltype(http)::hashed_key;
static_assert(!std::constructible_from<http_hashed_key, std::uint64_t>);
static_assert(!std::convertible_to<std::uint64_t, http_hashed_key>);
static_assert(!std::default_initializable<http_hashed_key>);
static_assert(sizeof(http_hashed_key) == sizeof(std::uint64_t));
inline constexpr auto ok_hash = http.hash_for("OK"sv);
static_assert(ok_hash == http.hash_for("OK"));
static_assert(ok_hash == http.hash_for(std::string{"OK"}));
static_assert(http.find("OK"sv, ok_hash) == http.find("OK"sv));
static_assert(http.contains("CREATED"sv, http.hash_for("CREATED"sv)));
static_assert(http.count("NO CONTENT"sv, http.hash_for("NO CONTENT"sv)) == 1);
static_assert(http.at("NOT FOUND"sv, http.hash_for("NOT FOUND"sv)) == 404);
static_assert(http.find("missing"sv, http.hash_for("missing"sv)) == http.end());
static_assert(!http.contains("missing"sv, http.hash_for("missing"sv)));

// Class-type NTTP: the structural integer-key table carries no owning pointers.
inline constexpr auto number_table = tessera::make_map<int, int>({3, 30}, {1, 10}, {2, 20});
template <auto Table> constexpr int value_of(int key) { return Table.at(key); }
static_assert(value_of<number_table>(1) == 10 && value_of<number_table>(3) == 30);
static_assert(number_table.find(9) == number_table.end());

// Owning std::string keys work in constant evaluation; std::array and C arrays also work.
inline constexpr auto own = tessera::make_map<std::string, int>({"one", 1}, {"two", 2}, {"three", 3});
consteval bool owning_keys_work_at_compile_time() {
    auto local = tessera::make_map<std::string, int>({"one", 1}, {"two", 2}, {"three", 3});
    return local.at("two") == 2 && local.contains("three") && local.find(std::string_view{"four"}) == local.end();
}

static_assert(owning_keys_work_at_compile_time());
inline constexpr std::array<std::pair<int, int>, 3> arr_items{{{7, 70}, {8, 80}, {9, 90}}};
inline constexpr auto arr_map = tessera::make_map(arr_items);
static_assert(arr_map.at(8) == 80 && arr_map.find(1) == arr_map.end());
inline constexpr auto reordered_arr_map = tessera::make_map<int, int>({9, 90}, {7, 70}, {8, 80});
// The solved layout depends on the key set, not on input order: seed search,
// placement, and the final slot array are all canonical.
static_assert(arr_map.entries_ == reordered_arr_map.entries_);
static_assert(arr_map.seed_ == reordered_arr_map.seed_);
static_assert(arr_map.bucket_words_ == reordered_arr_map.bucket_words_);
static_assert(arr_map == reordered_arr_map); // map equality, not layout equality
inline constexpr auto changed_value_map = tessera::make_map<int, int>({7, 70}, {8, 80}, {9, 91});
static_assert(!(arr_map == changed_value_map));
inline constexpr std::pair<int, int> c_items[] = {{4, 40}, {5, 50}};
inline constexpr auto c_map = tessera::make_map(c_items);
static_assert(c_map.at(5) == 50 && c_map.size() == 2);
inline constexpr auto empty = tessera::make_map<int, int>();
static_assert(empty.empty() && empty.size() == 0 && empty.begin() == empty.end());
static_assert(empty.find(0) == empty.end() && !empty.contains(42) && empty.count(1) == 0);
inline constexpr auto empty_strings = tessera::make_map<std::string, int>();
static_assert(empty_strings.find("x") == empty_strings.end());
inline constexpr auto singleton = tessera::make_map<int, int>({7, 70});
static_assert(singleton.size() == 1 && singleton.at(7) == 70 && singleton.find(8) == singleton.end());

// Deliberately distinct parameter type: direct std::pair arguments stay rejected.
template <class Key>
concept accepts_direct_pair_entries = requires(std::pair<Key, int> a, std::pair<Key, int> b) { tessera::make_map(a, b); };
static_assert(!accepts_direct_pair_entries<int>);

template <std::size_t M>
consteval auto sequence_items() {
    std::array<std::pair<int, int>, M> items{};
    for (std::size_t i = 0; i < M; ++i) items[i] = {static_cast<int>(i), static_cast<int>(i * 10)};
    return items;
}

// A deliberately pathologically bad hasher cannot be repaired by seed search:
// all keys share one 64-bit hash, so the builder must reject it with a useful
// diagnostic instead of burning its whole compile-time budget.
struct constant_hash {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(int) const noexcept { return 42; }
};

// Transparent policies whose equality is ASCII case-insensitive.  The hasher
// does not advertise is_avalanching, so this exercises the MUM normalizer.
constexpr unsigned char fold_ascii(unsigned char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}
struct folded_hash {
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        std::uint64_t h = 0xcbf29ce484222325ULL;
        for (const char c : text) h = (h ^ fold_ascii(static_cast<unsigned char>(c))) * 0x100000001b3ULL;
        return h;
    }
};
struct folded_equal {
    constexpr bool operator()(std::string_view lhs, std::string_view rhs) const noexcept {
        if (lhs.size() != rhs.size()) return false;
        for (std::size_t i = 0; i < lhs.size(); ++i)
            if (fold_ascii(static_cast<unsigned char>(lhs[i])) != fold_ascii(static_cast<unsigned char>(rhs[i]))) return false;
        return true;
    }
};
inline constexpr auto folded_headers = tessera::make_map<std::string_view, int, folded_hash, folded_equal>(
    {"Content-Type", 1}, {"accept", 2}, {"X-Request-ID-Long", 3});
static_assert(folded_headers.at("content-type") == 1);
static_assert(folded_headers.at(std::string{"ACCEPT"}) == 2);
static_assert(folded_headers.at("x-request-id-long"sv) == 3);
static_assert(folded_headers.contains("CONTENT-TYPE"sv) && !folded_headers.contains("content"sv));
static_assert(folded_headers.find("missing-header") == folded_headers.end());
inline constexpr auto folded_reordered = tessera::make_map<std::string_view, int, folded_hash, folded_equal>(
    {"x-request-id-long", 3}, {"ACCEPT", 2}, {"content-type", 1});
static_assert(folded_headers == folded_reordered);

// ankerl::unordered_dense uses a type tag (is_avalanching = void) on some
// third-party hashers.  Accept it as the same opt-out as a bool constant.
struct void_tagged_hash {
    using is_avalanching = void;
    constexpr std::uint64_t operator()(std::uint64_t value) const noexcept {
        return value * 0x9e3779b97f4a7c15ULL;
    }
};
static_assert(tessera::detail::hash_is_avalanching_v<void_tagged_hash>);
static_assert(!tessera::detail::hash_is_avalanching_v<folded_hash>);
static_assert(tessera::detail::hash_is_avalanching_v<tessera::detail::default_hash<int>>);
static_assert(tessera::detail::hash_is_avalanching_v<
              tessera::detail::default_hash<std::uint64_t>>);
inline constexpr auto tagged_table = tessera::make_map<std::uint64_t, int, void_tagged_hash>(
    {1, 10}, {2, 20}, {3, 30});
static_assert(tagged_table.at(3) == 30 && tagged_table.find(4) == tagged_table.end());
static_assert(tagged_table.at(2, tagged_table.hash_for(2)) == 20);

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
    for (std::size_t i = 0; i < M; ++i) { state += 0x9e3779b97f4a7c15ULL; items[i] = {splitmix64(state), static_cast<std::uint32_t>(i)}; }
    return items;
}
inline constexpr auto random_257 = tessera::make_map(random_items<257>());
static_assert(random_257.size() == 257 && random_257.bucket_count() == 257);
static_assert(random_257.bucket_words_.size() == 257);
static_assert(random_257.at(random_items<257>()[256].first) == 256);
static_assert(sizeof(tessera::detail::bucket_word_layout<1>::type) == 4);
static_assert(sizeof(tessera::detail::bucket_word_layout<4096>::type) == 4);
static_assert(sizeof(tessera::detail::bucket_word_layout<65536>::type) == 4);
static_assert(sizeof(tessera::detail::bucket_word_layout<65537>::type) == 8);
static_assert(sizeof(tessera::detail::bucket_word_layout<(std::size_t{1} << 28) + 1>::type) == 8);
static_assert(tessera::detail::bucket_word_layout<4096>::mask_bits == 16);

// Every key must resolve to its own slot and that slot must contain exactly
// that key/value entry.  Together with seen[] this proves the final layout is
// a minimal perfect hash: a bijection from keys to [0, N), with no holes,
// probing chain, rank directory, or side occupancy table.
template <class Map>
constexpr bool perfect_slots_cover_table(const Map& table) {
    std::array<bool, Map::size()> seen{};
    if constexpr (Map::size() != 0) {
        for (const auto& entry : table.entries_) {
            using word_layout = tessera::detail::bucket_word_layout<Map::size()>;
            const std::uint64_t hash = tessera::detail::table_hash<
                typename Map::hasher, typename Map::key_type>(entry.first);
            const auto split = tessera::detail::split_table_hash<Map::size()>(hash, table.seed_);
            if (split.bucket >= table.bucket_words_.size()) return false;
            const std::uint64_t word = table.bucket_words_[split.bucket];
            const std::uint64_t bloom =
                (word >> word_layout::displacement_bits) & word_layout::mask_field_mask;
            if ((bloom & word_layout::bloom_bit(hash)) == 0) return false;
            const std::uint64_t displacement = word & word_layout::displacement_mask;
            if (displacement >= table.size()) return false;
            std::size_t slot = static_cast<std::size_t>(split.base) +
                               static_cast<std::size_t>(displacement);
            if (slot >= Map::size()) slot -= Map::size();
            if (seen[slot] || table.entries_[slot] != entry) return false;
            seen[slot] = true;
        }
    }
    for (bool occupied : seen) if (!occupied) return false;
    return true;
}
static_assert(perfect_slots_cover_table(random_257));
static_assert(perfect_slots_cover_table(tessera::make_map<int, int>()));
// Every length 0..95, including embedded zero and high-bit bytes.  A single
// constexpr backing array gives string_views stable storage in C++23; owning
// std::string keys are also tested at runtime, where allocation is allowed.
consteval auto make_long_string_storage() {
    std::array<char, 96 * 96> bytes{};
    for (std::size_t i = 0; i < 96; ++i)
        for (std::size_t j = 0; j < i; ++j) bytes[i * 96 + j] = static_cast<char>(splitmix64(i * 257 + j * 17) & 0xffU);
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
static_assert(tessera::detail::default_hash<std::string_view>{}(long_string_keys[95]) == tessera::detail::hash_bytes(long_string_keys[95]));

// Regression for the former symmetric short-string path: toggling the same
// bit in every byte must change the hash for all lengths on that path.
constexpr bool separates_short_hash_collisions() noexcept {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 4> pairs{{
        {"aaaaaaaa", "`aaa`aaa"}, {"username", "tseroame"}, {"abcdefgh", "`bcddfgh"}, {"12345678", "02344678"}}};
    for (const auto& [lhs, rhs] : pairs) if (tessera::detail::hash_bytes(lhs) == tessera::detail::hash_bytes(rhs)) return false;
    for (std::size_t length = 8; length <= 16; ++length) {
        std::array<char, 16> original{}; original.fill('a');
        std::array<char, 16> changed = original;
        for (std::size_t i = 0; i < length; ++i) changed[i] ^= 1;
        if (tessera::detail::hash_bytes({original.data(), length}) == tessera::detail::hash_bytes({changed.data(), length})) return false;
    }
    return true;
}
static_assert(separates_short_hash_collisions());

// Fast equality is exact: first/last word overlap covers short strings;
// longer paths and every short-string mismatch are exercised below.
static_assert(tessera::detail::equal_to_query<std::equal_to<>>("abcdefgh"sv, "abcdefgh"sv));
static_assert(!tessera::detail::equal_to_query<std::equal_to<>>("abcdefgh"sv, "abcddfgh"sv));
static_assert(!tessera::detail::equal_to_query<std::equal_to<>>("abcdefghijklmnop"sv, "abcdefghijklmonp"sv));
static_assert(tessera::detail::equal_to_query<std::equal_to<>>(std::string{"abcdefghijklmnop"}, "abcdefghijklmnop"sv));
static_assert(!tessera::detail::equal_to_query<std::equal_to<>>("abcdefghijklmnop"sv, std::string{"abcdefghijklmonp"}));
static_assert(tessera::detail::equal_to_query<std::equal_to<>>("abcdefghijklmnop", "abcdefghijklmnop"sv));
static_assert(!tessera::detail::equal_to_query<std::equal_to<>>("abcdefghijklmnop"sv, "abcdefghijklmonp"));


// Explicitly typed braces support 1 through 32 entries via overload resolution.
inline constexpr auto arity_1 = tessera::make_map<int, int>({0, 0});
static_assert(arity_1.size() == 1 && arity_1.at(0) == 0);
inline constexpr auto arity_2 = tessera::make_map<int, int>({0, 0}, {1, 10});
static_assert(arity_2.size() == 2 && arity_2.at(1) == 10);
inline constexpr auto arity_3 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20});
static_assert(arity_3.size() == 3 && arity_3.at(2) == 20);
inline constexpr auto arity_4 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30});
static_assert(arity_4.size() == 4 && arity_4.at(3) == 30);
inline constexpr auto arity_5 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40});
static_assert(arity_5.size() == 5 && arity_5.at(4) == 40);
inline constexpr auto arity_6 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50});
static_assert(arity_6.size() == 6 && arity_6.at(5) == 50);
inline constexpr auto arity_7 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60});
static_assert(arity_7.size() == 7 && arity_7.at(6) == 60);
inline constexpr auto arity_8 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70});
static_assert(arity_8.size() == 8 && arity_8.at(7) == 70);
inline constexpr auto arity_9 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80});
static_assert(arity_9.size() == 9 && arity_9.at(8) == 80);
inline constexpr auto arity_10 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90});
static_assert(arity_10.size() == 10 && arity_10.at(9) == 90);
inline constexpr auto arity_11 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100});
static_assert(arity_11.size() == 11 && arity_11.at(10) == 100);
inline constexpr auto arity_12 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110});
static_assert(arity_12.size() == 12 && arity_12.at(11) == 110);
inline constexpr auto arity_13 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120});
static_assert(arity_13.size() == 13 && arity_13.at(12) == 120);
inline constexpr auto arity_14 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130});
static_assert(arity_14.size() == 14 && arity_14.at(13) == 130);
inline constexpr auto arity_15 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140});
static_assert(arity_15.size() == 15 && arity_15.at(14) == 140);
inline constexpr auto arity_16 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150});
static_assert(arity_16.size() == 16 && arity_16.at(15) == 150);
inline constexpr auto arity_17 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160});
static_assert(arity_17.size() == 17 && arity_17.at(16) == 160);
inline constexpr auto arity_18 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170});
static_assert(arity_18.size() == 18 && arity_18.at(17) == 170);
inline constexpr auto arity_19 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180});
static_assert(arity_19.size() == 19 && arity_19.at(18) == 180);
inline constexpr auto arity_20 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190});
static_assert(arity_20.size() == 20 && arity_20.at(19) == 190);
inline constexpr auto arity_21 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200});
static_assert(arity_21.size() == 21 && arity_21.at(20) == 200);
inline constexpr auto arity_22 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210});
static_assert(arity_22.size() == 22 && arity_22.at(21) == 210);
inline constexpr auto arity_23 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220});
static_assert(arity_23.size() == 23 && arity_23.at(22) == 220);
inline constexpr auto arity_24 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230});
static_assert(arity_24.size() == 24 && arity_24.at(23) == 230);
inline constexpr auto arity_25 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240});
static_assert(arity_25.size() == 25 && arity_25.at(24) == 240);
inline constexpr auto arity_26 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250});
static_assert(arity_26.size() == 26 && arity_26.at(25) == 250);
inline constexpr auto arity_27 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260});
static_assert(arity_27.size() == 27 && arity_27.at(26) == 260);
inline constexpr auto arity_28 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260}, {27, 270});
static_assert(arity_28.size() == 28 && arity_28.at(27) == 270);
inline constexpr auto arity_29 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260}, {27, 270}, {28, 280});
static_assert(arity_29.size() == 29 && arity_29.at(28) == 280);
inline constexpr auto arity_30 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260}, {27, 270}, {28, 280}, {29, 290});
static_assert(arity_30.size() == 30 && arity_30.at(29) == 290);
inline constexpr auto arity_31 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260}, {27, 270}, {28, 280}, {29, 290}, {30, 300});
static_assert(arity_31.size() == 31 && arity_31.at(30) == 300);
inline constexpr auto arity_32 = tessera::make_map<int, int>({0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}, {5, 50}, {6, 60}, {7, 70}, {8, 80}, {9, 90}, {10, 100}, {11, 110}, {12, 120}, {13, 130}, {14, 140}, {15, 150}, {16, 160}, {17, 170}, {18, 180}, {19, 190}, {20, 200}, {21, 210}, {22, 220}, {23, 230}, {24, 240}, {25, 250}, {26, 260}, {27, 270}, {28, 280}, {29, 290}, {30, 300}, {31, 310});
static_assert(arity_32.size() == 32 && arity_32.at(31) == 310);

// Runtime-only maps may own move-only mapped values.  The explicit-brace
// factories pass entries by value and move them through construction.
struct move_only_value {
    std::unique_ptr<int> value;
    move_only_value() = default;
    explicit move_only_value(int v) : value(std::make_unique<int>(v)) {}
    move_only_value(move_only_value&&) = default;
    move_only_value& operator=(move_only_value&&) = default;
    move_only_value(const move_only_value&) = delete;
    move_only_value& operator=(const move_only_value&) = delete;
    bool operator==(const move_only_value& other) const noexcept {
        return value && other.value ? *value == *other.value : value == other.value;
    }
};

} // namespace

TEST(TesseraMap, CompileTimePerfectLayout) {
    const auto items = random_items<4096>();
    const auto table = tessera::make_map(items);
    EXPECT_EQ(table.size(), 4096u);
    EXPECT_EQ(table.bucket_count(), 4096u);
    EXPECT_TRUE(perfect_slots_cover_table(table));
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto it = table.find(items[i].first);
        ASSERT_NE(it, table.end());
        EXPECT_EQ(it->second, items[i].second);
        using word_layout = tessera::detail::bucket_word_layout<4096>;
        const std::uint64_t hash = tessera::detail::table_hash<
            typename decltype(table)::hasher, std::uint64_t>(items[i].first);
        const auto split = tessera::detail::split_table_hash<4096>(hash, table.seed_);
        const std::uint64_t word = table.bucket_words_[split.bucket];
        std::size_t slot = static_cast<std::size_t>(split.base) +
                           static_cast<std::size_t>(word & word_layout::displacement_mask);
        if (slot >= table.size()) slot -= table.size();
        EXPECT_EQ(it - table.begin(), static_cast<std::ptrdiff_t>(slot));
    }
    const auto extra = random_items<4097>();
    EXPECT_EQ(table.find(extra.back().first), table.end());
}

TEST(TesseraMap, UnusableHashAndDuplicateKeyDiagnostics) {
    EXPECT_THROW(((void)tessera::make_map<int, int, constant_hash>(sequence_items<33>())),
                 tessera::construction_error);
    try {
        (void)tessera::make_map<int, int, constant_hash>(sequence_items<33>());
        FAIL() << "distinct keys sharing one 64-bit hash must be rejected";
    } catch (const tessera::construction_error& e) {
        EXPECT_NE(std::string_view{e.what()}.find("same 64-bit hash"), std::string_view::npos);
    }

    const auto duplicate_items = [] {
        std::array<std::pair<int, int>, 3> items{};
        items[0] = {1, 1}; items[1] = {2, 2}; items[2] = {1, 3};
        return items;
    }();
    try {
        // Duplicate keys also collide in the hash; uniqueness is the more
        // useful diagnostic and must win over the bad-hash message.
        (void)tessera::make_map<int, int, constant_hash>(duplicate_items);
        FAIL() << "duplicate key accepted";
    } catch (const tessera::construction_error& e) {
        EXPECT_NE(std::string_view{e.what()}.find("keys must be unique"), std::string_view::npos);
    }
}

TEST(TesseraMap, RuntimeLookupAndErrors) {
    std::size_t position = 0;
    for (const auto& entry : http) {
        EXPECT_EQ(http.find(entry.first), http.begin() + static_cast<std::ptrdiff_t>(position));
        ++position;
    }
    EXPECT_EQ(position, http.size());

    // Heterogeneous owning queries, at(), count(), and unchecked operator[].
    EXPECT_NE(http.find(std::string{"OK"}), http.end());
    EXPECT_EQ(http.find(std::string{"OK"})->second, 200);
    EXPECT_EQ(http.at(std::string{"CREATED"}), 201);
    EXPECT_EQ(http.count(std::string{"OK"}), 1u);
    EXPECT_EQ(http[std::string_view{"NOT FOUND"}], 404);
    const auto not_found_hash = http.hash_for("NOT FOUND"sv);
    EXPECT_EQ(http.find("NOT FOUND"sv, not_found_hash), http.find("NOT FOUND"sv));
    EXPECT_TRUE(http.contains("NOT FOUND"sv, not_found_hash));
    EXPECT_EQ(http.count("NOT FOUND"sv, not_found_hash), 1u);
    EXPECT_EQ(http.at("NOT FOUND"sv, not_found_hash), 404);
    const auto missing_hash = http.hash_for("missing"sv);
    EXPECT_EQ(http.find("missing"sv, missing_hash), http.end());
    EXPECT_FALSE(http.contains("missing"sv, missing_hash));
    EXPECT_EQ(http.count("missing"sv, missing_hash), 0u);
    try { (void)http.at("missing"sv, missing_hash); FAIL() << "prehashed at() should reject a missing key"; }
    catch (const tessera::out_of_range&) {}
    EXPECT_EQ(own.at(std::string{"two"}), 2);
    EXPECT_EQ(own.find(std::string_view{"four"}), own.end());
    try { (void)http.at("TEAPOT"sv); FAIL() << "at() should reject a missing key"; }
    catch (const tessera::out_of_range& e) {
        EXPECT_NE(std::string_view{e.what()}.find("map::at"), std::string_view::npos);
    }

    try {
        const std::array pairs{std::pair{1, 2}, std::pair{3, 3}, std::pair{1, 4}};
        (void)tessera::make_map(pairs);
        FAIL() << "duplicate key accepted";
    } catch (const tessera::construction_error& e) {
        EXPECT_NE(std::string_view{e.what()}.find("keys must be unique"), std::string_view::npos);
    }
    try {
        (void)tessera::make_map<std::string_view, int, folded_hash, folded_equal>(
            {"Content-Type", 1}, {"content-type", 2});
        FAIL() << "case-insensitive duplicate accepted";
    } catch (const tessera::construction_error& e) {
        EXPECT_NE(std::string_view{e.what()}.find("keys must be unique"), std::string_view::npos);
    }
}


TEST(TesseraMap, LongStringsAndRandomizedRanks) {
    std::array<std::pair<std::string, int>, 96> owning_items{};
    for (std::size_t i = 0; i < long_string_keys.size(); ++i) owning_items[i] = {std::string{long_string_keys[i]}, static_cast<int>(i)};
    const auto owning_map = tessera::make_map(std::move(owning_items));
    EXPECT_EQ(owning_map.size(), long_string_keys.size());
    for (std::size_t i = 0; i < long_string_keys.size(); ++i) EXPECT_EQ(owning_map.at(std::string{long_string_keys[i]}), static_cast<int>(i));

    for (std::size_t i = 0; i < long_string_keys.size(); ++i) {
        const std::string_view owned = long_string_keys[i];
        const std::string_view key = owned;
        const auto it = long_string_map.find(key);
        ASSERT_NE(it, long_string_map.end());
        EXPECT_EQ(it->second, static_cast<int>(i));
        if (i != 0) {
            std::string changed{owned};
            changed[i / 2] = static_cast<char>(static_cast<unsigned char>(changed[i / 2]) ^ 0xffU);
            EXPECT_EQ(long_string_map.find(std::string_view{changed}), long_string_map.end());
        }
    }

    constexpr std::size_t count = 257;
    const auto items = random_items<count>();
    std::array<bool, count> seen{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto it = random_257.find(items[i].first);
        ASSERT_NE(it, random_257.end());
        EXPECT_EQ(it->second, i);
        EXPECT_EQ(it->first, items[i].first);
        const auto rank = static_cast<std::size_t>(it - random_257.begin());
        ASSERT_LT(rank, count);
        EXPECT_FALSE(seen[rank]);
        seen[rank] = true;
        EXPECT_EQ(random_257.entries_[rank], items[i]);
    }
    for (bool present : seen) EXPECT_TRUE(present);
    for (std::size_t i = 0; i < 1024; ++i) {
        const std::uint64_t missing = splitmix64(0xfeedfacecafebeefULL + i);
        EXPECT_EQ(random_257.find(missing), random_257.end());
        EXPECT_FALSE(random_257.contains(missing));
    }

    constexpr auto small = tessera::make_map(random_items<1>());
    EXPECT_EQ(small.size(), 1u);
    EXPECT_EQ(small.at(random_items<1>()[0].first), 0u);
    EXPECT_EQ(small.find(0), small.end());
    constexpr auto seventeen = tessera::make_map(random_items<17>());
    EXPECT_EQ(seventeen.size(), 17u);
    EXPECT_EQ(seventeen.bucket_count(), 17u);
    EXPECT_EQ(seventeen.bucket_words_.size(), 17u);
    for (const auto& item : random_items<17>()) EXPECT_EQ(seventeen.at(item.first), item.second);

    auto copy = random_257;
    EXPECT_EQ(copy.entries_, random_257.entries_);
    EXPECT_EQ(copy.bucket_words_, random_257.bucket_words_);
    EXPECT_EQ(copy.seed_, random_257.seed_);
    EXPECT_EQ(copy, random_257);
    EXPECT_EQ(copy.at(random_items<257>()[123].first), 123u);
}

TEST(TesseraMap, MoveOnlyValues) {
    const auto moved = tessera::make_map<int, move_only_value>(
        {1, move_only_value{10}}, {2, move_only_value{20}}, {3, move_only_value{30}});
    ASSERT_NE(moved.find(2), moved.end());
    EXPECT_EQ(*moved.at(2).value, 20);
    EXPECT_NE(*moved.begin()->second.value, 0);
    EXPECT_FALSE(moved.contains(4));
    std::array<std::pair<int, move_only_value>, 2> moved_items{};
    moved_items[0] = {7, move_only_value{70}};
    moved_items[1] = {8, move_only_value{80}};
    const auto moved_array = tessera::make_map(std::move(moved_items));
    EXPECT_EQ(moved_array.size(), 2u);
    EXPECT_EQ(*moved_array.at(8).value, 80);

}

TEST(TesseraMap, FastStringEqualityCoversEveryByte) {
    for (std::size_t length = 0; length <= 95; ++length) {
        std::array<char, 96> storage{};
        for (std::size_t i = 0; i < length; ++i) storage[i] = static_cast<char>(splitmix64(0x51a7eULL + i * 131 + length) & 0xffU);
        const std::string base{storage.data(), length};
        EXPECT_TRUE(tessera::detail::equal_to_query<std::equal_to<>>(base, base));
        for (std::size_t position = 0; position < length; ++position) {
            auto changed_storage = storage;
            changed_storage[position] = static_cast<char>(static_cast<unsigned char>(changed_storage[position]) ^ 0x80U);
            const std::string changed{changed_storage.data(), length};
            EXPECT_FALSE(tessera::detail::equal_to_query<std::equal_to<>>(std::string_view{base}, std::string_view{changed})) << length << ':' << position;
            EXPECT_FALSE(tessera::detail::equal_to_query<std::equal_to<>>(base, changed)) << length << ':' << position;
            EXPECT_FALSE(tessera::detail::equal_to_query<std::equal_to<>>(std::string_view{base}, changed)) << length << ':' << position;
            EXPECT_FALSE(tessera::detail::equal_to_query<std::equal_to<>>(base, std::string_view{changed})) << length << ':' << position;
        }
    }
    const auto owned_map = tessera::make_map<std::string, int>({"abcdefgh", 1}, {"abcdefgi", 2});
    EXPECT_EQ(owned_map.find("abcdefgh"sv)->second, 1);
    EXPECT_EQ(owned_map.find(std::string{"abcdefgi"})->second, 2);
    EXPECT_EQ(owned_map.find(std::string{"abcdefgj"}), owned_map.end());
}

TEST(TesseraMap, StringHashCoversEveryByteThroughEveryBlock) {
    // Exercise the short, medium (17..144), and streaming (>144) paths.
    // For each length every byte must affect the hash, including the interior
    // blocks that are easy to omit while introducing a bounded block cascade.
    for (std::size_t length = 0; length <= 320; ++length) {
        std::string base(length, '\0');
        for (std::size_t i = 0; i < length; ++i) {
            base[i] = static_cast<char>(splitmix64(0x48415348ULL + i * 131 + length) & 0xffU);
        }
        const std::uint64_t original = tessera::detail::hash_bytes(base);
        EXPECT_EQ(tessera::detail::hash_bytes(std::string_view{base}), original);
        std::string same_bytes(length, '\0');
        for (std::size_t i = 0; i < length; ++i) same_bytes[i] = base[i];
        EXPECT_EQ(tessera::detail::hash_bytes(same_bytes), original);
        for (std::size_t position = 0; position < length; ++position) {
            std::string changed{base};
            changed[position] = static_cast<char>(static_cast<unsigned char>(changed[position]) ^ 0x80U);
            EXPECT_NE(tessera::detail::hash_bytes(changed), original) << length << ':' << position;
        }
    }
    constexpr std::string_view sample = "0123456789abcdef-0123456789abcdef-0123456789abcdef";
    static_assert(tessera::detail::hash_bytes(sample) == tessera::detail::hash_bytes(sample));
    static_assert(tessera::detail::hash_bytes(sample) !=
                  tessera::detail::hash_bytes("0123456789abcdef-0123456789abcdef-0123456789abcdeG"));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
