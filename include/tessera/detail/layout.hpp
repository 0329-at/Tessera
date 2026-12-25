#ifndef TESSERA_DETAIL_LAYOUT_HPP
#define TESSERA_DETAIL_LAYOUT_HPP

// PHastR: a compile-time minimal perfect hash function with rotated layouts.
//
// The shape follows Vigna's PHastR (arXiv:2610.17833): keys are hashed into an
// odd number of buckets, every bucket has an 8-bit seed, and a seed selects
// one of four layouts plus a rotation.  All rotations of a layout are tested
// in parallel by a bit mask, so the solver never walks a seed range one seed at
// a time.  A bucket that cannot be placed gets seed zero; its keys are bumped
// to the next level.  The slots of the following levels are remapped to the
// holes left by the first level.
//
// The implementation is self-contained: slices are powers of two up to 1024,
// there are four layouts, seeds are 8 bits wide, and construction is the
// single-threaded in-memory variant of the paper (which is what constexpr can
// do).

#include <tessera/detail/hash.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace tessera::detail {

inline constexpr std::uint32_t phastr_layouts = 4;
inline constexpr std::uint32_t phastr_log2_layouts = 2;
inline constexpr std::uint32_t phastr_layout_bits = 16;
inline constexpr std::uint32_t phastr_seed_bits = 8;
inline constexpr std::uint32_t phastr_max_log2_slice = 10;
inline constexpr std::uint32_t phastr_last_level_threshold = 4096;
inline constexpr std::uint32_t phastr_last_level_attempts = 1000;
inline constexpr std::size_t phastr_max_levels = 8;
inline constexpr std::uint32_t phastr_origin_offset = 95;
inline constexpr std::uint32_t phastr_log2_fraction = 24;

inline constexpr std::uint64_t phastr_level_sig_constant = 0xE7037ED1A0B428DBULL;
inline constexpr std::uint64_t phastr_second_constant = 0x5851F42D4C957F2DULL;
inline constexpr std::uint64_t phastr_salt_constant = 0x9E3779B97F4A7C15ULL;

// Priority weights used by the reference implementation for 8-bit seeds,
// slices of 1024 and an expected bucket size of 4.25 (sizes 1..7).

inline constexpr std::array<std::int64_t, 7> phastr_weights{
    -52000, 53315, 105861, 138629, 156944, 175176, 186591};

// The geometry of one level: enough for both construction and a query.
// The slot count m is not stored: l = l_mask + 1 and num_slices = m + 1 - l,
// so slots() recovers it.  The log2 slice count only feeds construction.
struct phastr_geometry {
    std::uint32_t buckets = 1;
    std::uint32_t num_slices = 1;
    std::uint32_t l_mask = 0;
    std::uint8_t scale = 0;
    std::uint8_t log2_stride = 0;
    std::uint8_t ring_len = 1;

    constexpr std::uint32_t slots() const noexcept { return num_slices + l_mask; }
};

struct phastr_level_params {
    phastr_geometry geometry{};
    std::uint32_t offset = 0;      // start of this level's slots in the remap
    std::uint32_t first_seed = 0;  // start of its seeds in the following-level seed store
    std::uint64_t salt = 0;
};

// round(k / 4.25) | 1  (max 1 before forcing odd).  Small tables (fewer than
// 512 keys) use more buckets (average bucket ~3.2 keys) so far fewer keys land
// on the seed-zero bump path; larger tables keep the reference geometry.
constexpr std::uint32_t phastr_default_buckets(std::size_t k) noexcept {
    const std::uint64_t rounded =
        k < 512 ? (static_cast<std::uint64_t>(k) * 5 + 8) / 16
                : (static_cast<std::uint64_t>(k) * 8 + 17) / 34;
    const std::uint64_t at_least_one = rounded == 0 ? 1 : rounded;
    return static_cast<std::uint32_t>(at_least_one | 1ULL);
}

// round(k / 3.0) | 1, used by the last (non-bumping) level.
constexpr std::uint32_t phastr_last_buckets(std::size_t k) noexcept {
    const std::uint64_t rounded = (static_cast<std::uint64_t>(k) * 2 + 3) / 6;
    const std::uint64_t at_least_one = rounded == 0 ? 1 : rounded;
    return static_cast<std::uint32_t>(at_least_one | 1ULL);
}

constexpr phastr_geometry phastr_make_geometry(std::size_t k, std::size_t m,
                                               bool last_level) noexcept {
    const std::size_t target = m / 2 + 1;
    std::uint32_t l = 1;
    std::uint8_t log2_slice = 0;
    while (l < target && log2_slice < phastr_max_log2_slice) {
        l <<= 1;
        ++log2_slice;
    }
    phastr_geometry g{};
    g.buckets = last_level ? phastr_last_buckets(k) : phastr_default_buckets(k);
    g.num_slices = static_cast<std::uint32_t>(m) + 1 - l;
    g.l_mask = l - 1;
    g.scale = log2_slice > phastr_seed_bits
                  ? static_cast<std::uint8_t>(log2_slice - phastr_seed_bits)
                  : std::uint8_t{0};
    const std::uint32_t stride_bits =
        std::min<std::uint32_t>(phastr_log2_layouts + g.scale, log2_slice);
    g.log2_stride = static_cast<std::uint8_t>(stride_bits);
    g.ring_len = static_cast<std::uint8_t>(l >> stride_bits);
    return g;
}

constexpr std::uint64_t phastr_second_hash(std::uint64_t first) noexcept {
    return mix64(first ^ phastr_second_constant);
}

constexpr std::uint64_t phastr_level_signature(std::uint64_t first, std::uint64_t second,
                                               std::uint64_t salt) noexcept {
    return mum_pair(first ^ salt, second ^ phastr_level_sig_constant);
}

constexpr std::uint64_t phastr_level_salt(std::uint32_t level, std::uint32_t attempt) noexcept {
    return mum_pair(static_cast<std::uint64_t>(level) +
                        (static_cast<std::uint64_t>(attempt) << 32),
                    phastr_salt_constant);
}

constexpr std::uint32_t phastr_bucket(std::uint64_t h, std::uint32_t buckets) noexcept {
    return static_cast<std::uint32_t>(multiply_wide(h, buckets).high);
}

constexpr std::uint32_t phastr_position(std::uint64_t h, std::uint64_t lo,
                                       std::uint8_t seed,
                                       const phastr_geometry& g) noexcept {
    const std::uint64_t offset =
        (lo >> ((seed & 3u) * phastr_layout_bits)) +
        (static_cast<std::uint64_t>(seed) << g.scale);
    return static_cast<std::uint32_t>(multiply_wide(h, g.num_slices).high +
                                      (offset & g.l_mask));
}

template <std::size_t N>
struct phastr_layout_state {
    static constexpr std::size_t first_bucket_count = phastr_default_buckets(N);
    static constexpr std::size_t extra_seed_capacity =
        N <= 4096 ? (N / 16 > 64 ? N / 16 : std::size_t{64}) : (N / 768 + 512);
    static constexpr std::size_t remap_capacity =
        N <= 4096 ? (N / 4 > 64 ? N / 4 : std::size_t{64}) : (N / 96 + 768);
    phastr_geometry first_geometry{};
    std::array<std::uint8_t, first_bucket_count> first_seeds{};
    std::array<std::uint8_t, extra_seed_capacity> extra_seeds{};
    std::array<phastr_level_params, phastr_max_levels> levels{};
    std::uint8_t level_count = 0;
    std::uint32_t extra_seed_used = 0;
    std::array<std::uint32_t, remap_capacity> remap{};
    std::uint32_t remap_size = 0;
};

template <std::size_t N>
constexpr std::uint32_t phastr_slot_for_hash(const phastr_layout_state<N>& layout,
                                             std::uint64_t h) noexcept {
    const phastr_geometry& g = layout.first_geometry;
    const wide_product first_product = multiply_wide(h, g.buckets);
    const std::uint8_t first_seed =
        layout.first_seeds[static_cast<std::uint32_t>(first_product.high)];
    if (first_seed != 0) return phastr_position(h, first_product.low, first_seed, g);
    const std::uint64_t second = phastr_second_hash(h);
    for (std::uint32_t i = 0; i < layout.level_count; ++i) {
        const phastr_level_params& p = layout.levels[i];
        const std::uint64_t sig = phastr_level_signature(h, second, p.salt);
        const wide_product product = multiply_wide(sig, p.geometry.buckets);
        const std::uint8_t seed =
            layout.extra_seeds[p.first_seed + static_cast<std::uint32_t>(product.high)];
        if (seed != 0) {
            return layout.remap[p.offset +
                                phastr_position(sig, product.low, seed, p.geometry)];
        }
    }
    return static_cast<std::uint32_t>(N);
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_LAYOUT_HPP
