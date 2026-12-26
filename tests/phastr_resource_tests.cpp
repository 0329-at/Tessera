#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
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

constexpr auto long_string_map = tessera::make_map(string_entries);
static_assert(long_string_map[string_entries[127].first] == 382);

template <class Map>
void expect_exact_string_lookup(const Map& table) {
    ASSERT_EQ(table.size(), string_entries.size());
    for (const auto& [key, value] : string_entries) {
        const auto found = table.find(key);
        ASSERT_NE(found, table.end());
        EXPECT_EQ(found->first, key);
        EXPECT_EQ(found->second, value);
        EXPECT_EQ(table[key], value);
        EXPECT_EQ(table.count(key), 1u);

        // Prefix mutations preserve the length; complete equality still has to
        // reject them after the slot lookup finds a candidate.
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

TEST(PhastrResource, LongStringTableKeepsExactEqualityAcrossAllEntries) {
    expect_exact_string_lookup(long_string_map);
}

constexpr auto dense_entries = [] {
    std::array<std::pair<int, int>, 512> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {static_cast<int>(i) - 256, static_cast<int>(i * 5)};
    return entries;
}();
constexpr auto dense_map = tessera::make_map(dense_entries);

TEST(PhastrResource, Dense512KeysUsePhastrAndKeepDeclarationOrder) {
    EXPECT_EQ(dense_map.size(), 512u);
    EXPECT_EQ(dense_map.begin()->first, -256);
    EXPECT_EQ((dense_map.end() - 1)->first, 255);
    for (const auto& [key, value] : dense_entries) {
        ASSERT_NE(dense_map.find(key), dense_map.end());
        EXPECT_EQ(dense_map[key], value);
    }
    EXPECT_EQ(dense_map.find(-257), dense_map.end());
    EXPECT_EQ(dense_map.find(256), dense_map.end());
}

template <std::size_t N>
consteval auto make_sequential_entries() {
    std::array<std::pair<int, int>, N> entries{};
    for (std::size_t i = 0; i < N; ++i)
        entries[i] = {static_cast<int>(i), static_cast<int>(i * 3)};
    return entries;
}
inline constexpr auto boundary_256_entries = make_sequential_entries<256>();
inline constexpr auto boundary_256_map = tessera::make_map(boundary_256_entries);

// A deliberately non-mixing "avalanching" hasher (against the policy contract)
// sends every key into the first-level bucket, so every key is bumped and the
// regular following level is selected.  At 8192 keys the following level is
// larger than the build-time seed/remap bounds, so construction_error must
// reject it rather than overflowing the workspace.  (4097 keys is covered by
// the multi-level success tests instead.)
struct clustered_hash {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(std::uint32_t value) const noexcept { return value; }
};

consteval bool clustered_capacity_rejected() {
    std::array<std::pair<std::uint32_t, std::uint32_t>, 8192> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = {static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(i)};
    try {
        (void)tessera::make_map<std::uint32_t, std::uint32_t, 8192, clustered_hash>(entries);
    } catch (const tessera::construction_error& error) {
        return std::string_view{error.what()}.find("metadata capacity exceeded") !=
               std::string_view::npos;
    }
    return false;
}
static_assert(clustered_capacity_rejected());

TEST(PhastrResource, ClusteredAvalanchingHashHitsMetadataCapacityCheck) {
    EXPECT_TRUE(clustered_capacity_rejected());
}

TEST(PhastrResource, SourceStorageFitsAtThe256KeyBoundary) {
    for (const auto& [key, value] : boundary_256_entries) {
        ASSERT_NE(boundary_256_map.find(key), boundary_256_map.end());
        EXPECT_EQ(boundary_256_map[key], value);
    }
    EXPECT_EQ(boundary_256_map.find(-1), boundary_256_map.end());
    EXPECT_EQ(boundary_256_map.find(256), boundary_256_map.end());
    EXPECT_EQ(boundary_256_map.find(1'000'000), boundary_256_map.end());
}

} // namespace
