#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <ranges>
#include <utility>

namespace {

using u32 = std::uint32_t;

// An "avalanching" hasher that deliberately violates the mixing contract by
// returning the key itself.  Every key falls in the first bucket, so the whole
// table is bumped out of the first level into the regular following level.
struct bucket_zero_hash {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(u32 value) const noexcept { return value; }
};

inline constexpr std::size_t multi_level_n = 4097;

inline constexpr auto multi_level_entries = [] {
    std::array<u32, multi_level_n> keys{};
    std::ranges::iota(keys, u32{0});
    std::array<std::pair<u32, u32>, multi_level_n> entries{};
    std::ranges::transform(keys, entries.begin(), [](u32 key) {
        return std::pair{key, static_cast<u32>(key * 7)};
    });
    return entries;
}();

struct MultiLevelStats {
    std::size_t level_count = 0;
    std::size_t first_level_bumped = 0;
    std::array<std::size_t, 8> level_hits{};
    std::array<u32, 8> sample_keys{};
    std::size_t extra_seed_bytes = 0;
    std::size_t remap_entries = 0;
    std::size_t metadata_bytes = 0;
};

consteval MultiLevelStats compute_multi_level_stats() {
    const auto sol = tessera::detail::phastr_build<u32, bucket_zero_hash, std::equal_to<>, multi_level_n>(
        [](std::size_t i) -> const u32& { return multi_level_entries[i].first; });
    const auto& layout = sol.layout;
    MultiLevelStats stats{};
    stats.level_count = layout.level_count;
    for (u32& key : stats.sample_keys) key = (std::numeric_limits<u32>::max)();
    const auto first_geometry =
        tessera::detail::phastr_make_geometry(multi_level_n, multi_level_n, false);
    for (std::size_t i = 0; i < multi_level_n; ++i) {
        const u32 key = multi_level_entries[i].first;
        const auto hash =
            tessera::detail::table_hash<bucket_zero_hash, u32>(key);
        if (layout.first_seeds[tessera::detail::phastr_bucket(hash, first_geometry.buckets)] == 0) {
            ++stats.first_level_bumped;
            const auto second = tessera::detail::phastr_second_hash(hash);
            for (std::size_t level = 0; level < layout.level_count; ++level) {
                const auto& p = layout.levels[level];
                const auto sig = tessera::detail::phastr_level_signature(hash, second, p.salt);
                const auto product = tessera::detail::multiply_wide(sig, p.geometry.buckets);
                const auto seed = layout.extra_seeds[p.first_seed + static_cast<u32>(product.high)];
                if (seed != 0) {
                    ++stats.level_hits[level];
                    if (stats.sample_keys[level] == (std::numeric_limits<u32>::max)())
                        stats.sample_keys[level] = key;
                    break;
                }
            }
        }
    }
    for (std::size_t level = 0; level < layout.level_count; ++level) {
        stats.extra_seed_bytes += layout.levels[level].geometry.buckets;
    }
    if (layout.level_count != 0) {
        const auto& last = layout.levels[layout.level_count - 1];
        stats.remap_entries = last.offset + last.geometry.slots();
    }
    using state_type = tessera::detail::phastr_layout_state<multi_level_n>;
    stats.metadata_bytes =
        sizeof(state_type) + stats.extra_seed_bytes +
        layout.level_count * sizeof(tessera::detail::phastr_level_params) +
        stats.remap_entries * sizeof(typename state_type::remap_id);
    return stats;
}

inline constexpr MultiLevelStats multi_level_stats = compute_multi_level_stats();
inline constexpr auto multi_level_map =
    tessera::make_map<u32, u32, multi_level_n, bucket_zero_hash>(multi_level_entries);

// NOTE: bucket_zero_hash deliberately violates the hashing contract, so the
// first level bumps every key in order to force the regular following level
// and the last level in a small table.  The 100% first-level bump below is a
// path-coverage fixture, not a typical bump rate: a properly mixed hash bumps
// only a fraction of keys, and that fraction shrinks as N grows.  In this
// fixture the regular following level places 3602 keys and bumps the remaining
// 495 into the last level; both remap sections are exercised.
static_assert(multi_level_stats.level_count == 2);
static_assert(multi_level_stats.first_level_bumped == multi_level_n);
static_assert(multi_level_stats.level_hits[0] > 0);
static_assert(multi_level_stats.level_hits[1] > 0);
static_assert(multi_level_stats.level_hits[0] + multi_level_stats.level_hits[1] == multi_level_n);
static_assert(multi_level_stats.sample_keys[0] != (std::numeric_limits<u32>::max)());
static_assert(multi_level_stats.sample_keys[1] != (std::numeric_limits<u32>::max)());
static_assert(multi_level_map.contains(multi_level_stats.sample_keys[0]));
static_assert(multi_level_map.contains(multi_level_stats.sample_keys[1]));
static_assert(!multi_level_map.contains(static_cast<u32>(multi_level_n)));

// Deterministic fixture metrics for N=4097 with paper-aligned defaults
// (GCC 16.2).  The solver computes them during constant evaluation; they are
// pinned here so that unintended solver changes are caught:
//   level_count = 2
//   first-level bump: 4097 / 4097 = 100.00% (forced by the test hash)
//   level[0] (regular following level) hits: 3602 (87.92%)
//   level[1] (last level) hits:              495 (12.08%)
//   extra_seeds = 1130 B, remap = 4731 x u16 = 9462 B
//   metadata = sizeof(layout_state) + extra + levels + remap = 11648 B
//   bits/key = 11648 * 8 / 4097 = 22.744
// Pin the computed metadata so unintended solver changes are caught.
static_assert(multi_level_stats.extra_seed_bytes == 1130);
static_assert(multi_level_stats.remap_entries == 4731);
static_assert(multi_level_stats.metadata_bytes == 11648);

TEST(PhastrMultiLevel, ResolvesEveryKeyAndMissAcrossBothFollowingLevels) {
    EXPECT_EQ(multi_level_map.size(), multi_level_n);
    EXPECT_TRUE(std::ranges::equal(multi_level_map, multi_level_entries));
    for (const auto& [key, value] : multi_level_entries) {
        const auto found = multi_level_map.find(key);
        ASSERT_NE(found, multi_level_map.end()) << key;
        EXPECT_EQ(found->second, value);
        EXPECT_EQ(&multi_level_map[key], &found->second);
    }
    EXPECT_TRUE(std::ranges::all_of(std::views::iota(static_cast<u32>(multi_level_n),
                                                     static_cast<u32>(multi_level_n * 2)),
                                    [](u32 key) {
                                        return !multi_level_map.contains(key);
                                    }));
    EXPECT_EQ(multi_level_map.find((std::numeric_limits<u32>::max)()), multi_level_map.end());
    EXPECT_THROW((void)multi_level_map[static_cast<u32>(multi_level_n)], tessera::out_of_range);
}

TEST(PhastrMultiLevel, HitsRegularAndLastFollowingLevelsWithRecordedMetrics) {
    constexpr auto& stats = multi_level_stats;
    EXPECT_EQ(stats.level_count, 2u);
    EXPECT_EQ(stats.first_level_bumped, multi_level_n);
    EXPECT_EQ(stats.level_hits[0] + stats.level_hits[1], multi_level_n);
    EXPECT_GT(stats.level_hits[0], 0u);
    EXPECT_GT(stats.level_hits[1], 0u);
    EXPECT_EQ(stats.extra_seed_bytes, 1130u);
    EXPECT_EQ(stats.remap_entries, 4731u);
    EXPECT_EQ(stats.metadata_bytes, 11648u);
    for (std::size_t level = 0; level < stats.level_count; ++level) {
        ASSERT_NE(stats.sample_keys[level], (std::numeric_limits<u32>::max)());
        const auto found = multi_level_map.find(stats.sample_keys[level]);
        ASSERT_NE(found, multi_level_map.end());
        EXPECT_EQ(found->second, stats.sample_keys[level] * 7);
    }
}

TEST(PhastrReference, RoundedLog2TableMatchesReferenceFormula) {
    for (u32 d = 0; d < 4096; ++d) {
        const auto expected = static_cast<u32>(
            std::lround(std::log2(static_cast<double>(d == 0 ? 1 : d)) * double(1u << 24)));
        EXPECT_EQ(tessera::detail::phastr_log2_fixed(d), d <= 1 ? 0u : expected) << d;
    }
}

TEST(PhastrReference, GeometryMatchesPaperAndBuilderParameterRules) {
    const auto g4096 = tessera::detail::phastr_make_geometry(4096, 4096, false);
    EXPECT_EQ(g4096.buckets, 965u);
    EXPECT_EQ(g4096.num_slices, 4096u + 1 - 1024);
    EXPECT_EQ(g4096.l_mask, 1023u);
    EXPECT_EQ(g4096.scale, 2u);
    EXPECT_EQ(g4096.log2_stride, 4u);
    EXPECT_EQ(g4096.ring_len, 64u);

    const auto g32768 = tessera::detail::phastr_make_geometry(32768, 32768, false);
    EXPECT_EQ(g32768.buckets, 7711u);
    EXPECT_EQ(g32768.num_slices, 32768u + 1 - 1024);
    EXPECT_EQ(g32768.l_mask, 1023u);
    EXPECT_EQ(g32768.scale, 2u);
    EXPECT_EQ(g32768.log2_stride, 4u);
    EXPECT_EQ(g32768.ring_len, 64u);
}

} // namespace
