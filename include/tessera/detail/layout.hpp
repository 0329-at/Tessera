#ifndef TESSERA_DETAIL_LAYOUT_HPP
#define TESSERA_DETAIL_LAYOUT_HPP

// PHastR: a compile-time minimal perfect hash function with rotated layouts.
//
// The shape follows Vigna's PHastR (arXiv:2610.17833v4): keys are hashed into an
// odd number of buckets, every bucket has an 8-bit seed, and a seed selects
// one of four layouts plus a rotation.  All rotations of a layout are tested
// in parallel by a bit mask, so the solver never walks a seed range one seed at
// a time.  A bucket that cannot be placed gets seed zero; its keys are bumped
// to the next level.  The slots of the following levels are remapped to the
// holes left by the first level.
//
// The implementation is self-contained: slices are powers of two up to 1024
// slots, there are four layouts, seeds are 8 bits wide, and construction is the
// single-threaded in-memory variant of the paper (which is what constexpr can
// do).

#include <tessera/detail/hash.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <meta>
#include <span>
#include <type_traits>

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

inline constexpr std::int64_t phastr_weights[7]{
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

// round(k / 4.25) | 1  (max 1 before forcing odd).
constexpr std::uint32_t phastr_default_buckets(std::size_t k) noexcept {
    const std::uint64_t rounded = (static_cast<std::uint64_t>(k) * 8 + 17) / 34;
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

// Narrow index type for slot/source tables: indices in [0, N) fit in 1, 2 or
// 4 bytes, keeping small and medium maps' metadata compact in cache.
template <std::size_t N>
using phastr_index_type = std::conditional_t<(N <= 256), std::uint8_t,
                           std::conditional_t<(N <= 65536), std::uint16_t, std::uint32_t>>;

// Build-time owning form: fixed-capacity workspace filled by the solver.  Only
// the used prefix of each array is promoted to static storage on freeze.
template <std::size_t N>
struct phastr_layout_buffer {
    static constexpr std::size_t first_bucket_count = phastr_default_buckets(N);
    // N > 4096 must have room for a regular following level of just over the
    // 4096-key last-level threshold plus that level's own last level; the
    // floors cover that range.  These are build-time workspace bounds only:
    // freeze keeps just the live prefixes, so they do not affect the runtime
    // object or bits per key.
    static constexpr std::size_t extra_seed_capacity =
        N <= 4096 ? (N / 16 > 64 ? N / 16 : std::size_t{64})
                  : (N / 32 + 512 > 1280 ? N / 32 + 512 : std::size_t{1280});
    // The last level can need more remapped slots than the first-level bump
    // rate suggests; N / 4 was too tight for dense 255-key tables, while N / 2
    // leaves room without materially changing the object size.
    static constexpr std::size_t remap_capacity =
        N <= 4096 ? (N / 2 > 64 ? N / 2 : std::size_t{64})
                  : (N / 16 + 512 > 5120 ? N / 16 + 512 : std::size_t{5120});
    // Builder-only counters live as locals in phastr_build instead of being
    // stored in every map object.
    using remap_id = phastr_index_type<N>;
    std::uint8_t first_seeds[first_bucket_count];
    std::uint8_t extra_seeds[extra_seed_capacity];
    phastr_level_params levels[phastr_max_levels];
    remap_id remap[remap_capacity];
    std::uint8_t level_count = 0;
};

// Runtime view stored in every map.  first_seeds already has exact capacity
// (one byte per first-level bucket), so it stays inline for the hot path; the
// following-level seeds, level parameters and remap point into exact-size
// static arrays materialized by phastr_freeze_layout via
// std::define_static_array.  This removes fixed reserves (levels[8], minimum
// capacities) and keeps only live metadata in cache/rodata.
template <std::size_t N>
struct phastr_layout_state {
    using buffer_type = phastr_layout_buffer<N>;
    using remap_id = typename buffer_type::remap_id;
    // Keep the small count next to the inline seeds so the pointer fields
    // start at the next 8-byte boundary instead of after tail padding.
    std::uint8_t first_seeds[buffer_type::first_bucket_count];
    std::uint8_t level_count = 0;
    const std::uint8_t* extra_seeds = nullptr;
    const phastr_level_params* levels = nullptr;
    const remap_id* remap = nullptr;
};

template <std::size_t N>
consteval phastr_layout_state<N> phastr_freeze_layout(const phastr_layout_buffer<N>& buffer,
                                                       std::uint32_t extra_seed_used,
                                                       std::uint32_t remap_size) {
    using buffer_type = phastr_layout_buffer<N>;
    phastr_layout_state<N> state;
    for (std::size_t i = 0; i < buffer_type::first_bucket_count; ++i)
        state.first_seeds[i] = buffer.first_seeds[i];
    state.level_count = buffer.level_count;
    if (extra_seed_used != 0) {
        state.extra_seeds =
            std::define_static_array(std::span<const std::uint8_t>(
                buffer.extra_seeds, static_cast<std::size_t>(extra_seed_used))).data();
    }
    if (buffer.level_count != 0) {
        state.levels =
            std::define_static_array(std::span<const phastr_level_params>(
                buffer.levels, static_cast<std::size_t>(buffer.level_count))).data();
    }
    if (remap_size != 0) {
        state.remap =
            std::define_static_array(std::span<const typename phastr_layout_state<N>::remap_id>(
                buffer.remap, static_cast<std::size_t>(remap_size))).data();
    }
    return state;
}

// Build-time helper: returns the slot index for h (or N).  It expects the
// layout's remap in its construction form (level slot -> first-level hole);
// phastr_build rewrites remap to declaration indices after mapping the slots,
// and runtime lookups use phastr_lookup_source below.
template <std::size_t N>
constexpr std::uint32_t phastr_slot_for_hash(const phastr_layout_buffer<N>& layout,
                                             std::uint64_t h) noexcept {
    // The first-level geometry depends only on N.  Recomputing it here keeps
    // every field a compile-time constant instead of loading four values from
    // the layout on each query.
    constexpr phastr_geometry g = phastr_make_geometry(N, N, false);
    const wide_product first_product = multiply_wide(h, g.buckets);
    const std::uint8_t first_seed =
        layout.first_seeds[static_cast<std::uint32_t>(first_product.high)];
    if (first_seed != 0) return phastr_position(h, first_product.low, first_seed, g);
    const std::uint32_t level_count = layout.level_count;
    // With no bumped keys, seed zero is already a final miss; avoid the
    // second-hash mixing that would only feed an empty level loop.
    if (level_count == 0) return static_cast<std::uint32_t>(N);
    const std::uint64_t second = phastr_second_hash(h);
    for (std::uint32_t i = 0; i < level_count; ++i) {
        const phastr_level_params& p = layout.levels[i];
        const std::uint64_t sig = phastr_level_signature(h, second, p.salt);
        const wide_product product = multiply_wide(sig, p.geometry.buckets);
        const std::uint8_t seed =
            layout.extra_seeds[p.first_seed + static_cast<std::uint32_t>(product.high)];
        if (seed != 0) {
            return static_cast<std::uint32_t>(
                layout.remap[p.offset + phastr_position(sig, product.low, seed, p.geometry)]);
        }
    }
    return static_cast<std::uint32_t>(N);
}

// Runtime lookup helper: returns the declaration index reached by a query
// hash, or N on a miss.  First-level hits translate the slot through the
// caller's sources table; bumped keys read the remap, which the solver rewrites
// at compile time to hold declaration indices directly, so a bumped lookup
// needs one fewer dependent load than a slot-indexed remap.
template <std::size_t N, class SourceId>
constexpr std::uint32_t phastr_lookup_source(const phastr_layout_state<N>& layout,
                                             const SourceId* sources,
                                             std::uint64_t h) noexcept {
    constexpr phastr_geometry g = phastr_make_geometry(N, N, false);
    const wide_product first_product = multiply_wide(h, g.buckets);
    const std::uint8_t first_seed =
        layout.first_seeds[static_cast<std::uint32_t>(first_product.high)];
    if (first_seed != 0) {
        return static_cast<std::uint32_t>(
            sources[phastr_position(h, first_product.low, first_seed, g)]);
    }
    const std::uint32_t level_count = layout.level_count;
    if (level_count == 0) return static_cast<std::uint32_t>(N);
    const std::uint64_t second = phastr_second_hash(h);
    for (std::uint32_t i = 0; i < level_count; ++i) {
        const phastr_level_params& p = layout.levels[i];
        const std::uint64_t sig = phastr_level_signature(h, second, p.salt);
        const wide_product product = multiply_wide(sig, p.geometry.buckets);
        const std::uint8_t seed =
            layout.extra_seeds[p.first_seed + static_cast<std::uint32_t>(product.high)];
        if (seed != 0) {
            return static_cast<std::uint32_t>(
                layout.remap[p.offset + phastr_position(sig, product.low, seed, p.geometry)]);
        }
    }
    return static_cast<std::uint32_t>(N);
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_LAYOUT_HPP
