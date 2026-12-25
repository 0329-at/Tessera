#ifndef TESSERA_DETAIL_SOLVER_HPP
#define TESSERA_DETAIL_SOLVER_HPP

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
#include <tessera/detail/policy.hpp>
#include <tessera/exceptions.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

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
struct phastr_solution {
    phastr_layout_state<N> layout{};
    std::array<std::uint32_t, N> slot_sources{};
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

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

constexpr std::uint32_t phastr_log2_fixed(std::uint32_t d) noexcept {
    if (d <= 1) return 0;
    std::uint32_t whole = static_cast<std::uint32_t>(std::bit_width(d) - 1);
    std::uint64_t x = static_cast<std::uint64_t>(d) << (31 - whole);
    std::uint32_t value = whole << phastr_log2_fraction;
    for (std::uint32_t bit = 1; bit <= phastr_log2_fraction; ++bit) {
        x = (x * x) >> 31;
        if (x >= (std::uint64_t{1} << 32)) {
            x >>= 1;
            value |= std::uint32_t{1} << (phastr_log2_fraction - bit);
        }
    }
    return value;
}

constexpr void phastr_fill_log2_table(std::array<std::uint32_t, 4096>& table,
                                       std::uint32_t limit) noexcept {
    for (std::uint32_t d = 1; d <= limit; ++d) table[d] = phastr_log2_fixed(d);
}

constexpr std::int64_t phastr_weight(std::uint32_t size) noexcept {
    if (size <= 7) return phastr_weights[size == 0 ? 0 : size - 1];
    const std::int64_t w = phastr_weights[6] + (phastr_weights[6] - phastr_weights[5]) *
                                                   static_cast<std::int64_t>(size - 7);
    return w < -(std::int64_t{1} << 40) ? -(std::int64_t{1} << 40)
           : w > (std::int64_t{1} << 40) ? (std::int64_t{1} << 40)
                                         : w;
}

// A bucket priority key, copied from the PHastR reference: size weight first,
// then earlier bucket indices.  The low ten bits make the ordering total.
constexpr std::int64_t phastr_priority(std::uint32_t size, std::uint32_t bucket) noexcept {
    return (phastr_weight(size) - 1024LL * static_cast<std::int64_t>(bucket)) * 1024LL +
           (1023 - static_cast<std::int64_t>(bucket & 1023));
}

template <class Key, class KeyEqual, std::size_t N, class KeyAt>
constexpr void phastr_require_distinct_hashes(const std::array<std::uint64_t, N>& hashes,
                                               KeyAt key_at) {
    // Linear probing over indices into hashes.  A small open-addressed table is
    // simpler than a sort and runs in expected O(N) steps in constexpr.
    constexpr std::size_t table_capacity = []() constexpr {
        std::size_t c = 2;
        while (c < 2 * N) c <<= 1;
        return c;
    }();
    std::array<std::uint32_t, table_capacity> slots{};
    for (std::size_t i = 0; i < N; ++i) {
        const std::uint64_t h = hashes[i];
        std::size_t p = static_cast<std::size_t>(mix64(h)) & (table_capacity - 1);
        for (;;) {
            const std::uint32_t at = slots[p];
            if (at == 0) {
                slots[p] = static_cast<std::uint32_t>(i + 1);
                break;
            }
            const std::size_t j = at - 1;
            if (hashes[j] == h) {
                if (keys_equal<Key, KeyEqual>(key_at(j), key_at(i)))
                    throw construction_error{"tessera: keys must be unique (duplicate key)"};
                throw construction_error{"tessera: two keys share the same 64-bit hash"};
            }
            p = (p + 1) & (table_capacity - 1);
        }
    }
}

struct phastr_candidate {
    std::uint64_t cost;
    std::uint16_t code;
};

template <class Key, class Hash, class KeyEqual, std::size_t N, class KeyAt>
constexpr phastr_solution<N> phastr_build(KeyAt key_at) {
    phastr_solution<N> solution{};
    phastr_layout_state<N>& layout = solution.layout;
    if constexpr (N == 0) {
        return solution;
    } else {
        static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
        using u8 = std::uint8_t;
        using u32 = std::uint32_t;
        using u64 = std::uint64_t;

        std::array<u64, N> first_hash{};
        for (std::size_t i = 0; i < N; ++i)
            first_hash[i] = table_hash<Hash, Key>(key_at(i));

        phastr_require_distinct_hashes<Key, KeyEqual, N>(first_hash, key_at);

        const phastr_geometry first_geometry = phastr_make_geometry(N, N, false);
        layout.first_geometry = first_geometry;

        // Workspace reused by all levels.
        std::array<u64, N> sig{};
        std::array<u32, N> counts{};
        std::array<u32, N + 1> starts{};
        std::array<u32, N> cursor{};
        std::array<u32, N> members{};
        std::array<u32, N> order{};
        std::array<u32, N> holes{};
        std::array<u32, N> cur_keys{};
        std::array<u32, N> next_keys{};
        std::array<u64, (N + 63) / 64 + 1> used_plain{};
        std::array<u64, (N + 63) / 64 + 128> used_rows{};
        std::array<u32, 4096> log2_table{};
        std::array<u32, 256> ring_first{};
        std::array<u8, 256> ring_x{};
        std::array<u64, phastr_layouts> free_masks{};
        std::array<phastr_candidate, 256> candidates{};

        auto build_level = [&](u32 k, const u64* sigs, const phastr_geometry& g,
                               bool allow_bump, u8* seeds_out) -> bool {
            const u32 buckets = g.buckets;
            for (u32 b = 0; b < buckets; ++b) seeds_out[b] = 0;
            for (u32 b = 0; b < buckets; ++b) counts[b] = 0;
            for (u32 j = 0; j < k; ++j) ++counts[phastr_bucket(sigs[j], buckets)];
            starts[0] = 0;
            for (u32 b = 0; b < buckets; ++b) starts[b + 1] = starts[b] + counts[b];
            for (u32 b = 0; b < buckets; ++b) cursor[b] = starts[b];
            for (u32 j = 0; j < k; ++j) {
                const u32 b = phastr_bucket(sigs[j], buckets);
                members[cursor[b]++] = j;
            }

            u32 nonempty = 0;
            for (u32 b = 0; b < buckets; ++b)
                if (counts[b] != 0) order[nonempty++] = b;

            // A global priority order was about as good for the bump rate as
            // the reference's 256-bucket window in our measurements, and it
            // is far cheaper under constant evaluation: one O(B log B) sort
            // replaces millions of window rescans.
            std::sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(nonempty),
                      [&](u32 a, u32 b) {
                          return phastr_priority(counts[a], a) >
                                 phastr_priority(counts[b], b);
                      });

            const u32 stride_count = 1u << g.log2_stride;
            const u32 row_bits = (g.slots() + stride_count - 1) / stride_count;
            const u32 row_words = (row_bits + 63) / 64 + 1;
            if (static_cast<std::uint64_t>(stride_count) * row_words > used_rows.size())
                throw construction_error{"tessera: PHastR internal workspace too small"};
            std::fill(used_rows.begin(), used_rows.end(), u64{0});
            std::fill(used_plain.begin(), used_plain.end(), u64{0});

            const u32 per_bucket = (g.num_slices + buckets - 1) / buckets;
            const u32 max_distance = 95 + per_bucket + (g.l_mask + 1) + 3;
            if (max_distance >= log2_table.size())
                throw construction_error{"tessera: PHastR slice distance exceeds the log table"};
            phastr_fill_log2_table(log2_table, max_distance);

            const u32 ring_len = g.ring_len;
            const u64 ring_mask = ring_len == 64 ? ~u64{0} : ((u64{1} << ring_len) - 1);

            for (u32 oi = 0; oi < nonempty; ++oi) {
                const u32 b = order[oi];
                const u32 begin = starts[b];
                const u32 size = counts[b];

                // Every layout can address at most one slot per ring position;
                // a bucket larger than a whole ring cannot be placed.
                if (size > 64) {
                    if (!allow_bump) return false;
                    continue;
                }

                std::array<u64, phastr_layouts> blocked{};
                const u32 first_slice = static_cast<u32>(
                    (static_cast<u64>(b) * g.num_slices) / buckets);

                for (u32 i = 0; i < size; ++i) {
                    const u64 h = sigs[members[begin + i]];
                    const wide_product product = multiply_wide(h, buckets);
                    const u64 lo = product.low;
                    const u32 slice = static_cast<u32>(multiply_wide(h, g.num_slices).high);
                    for (u32 r = 0; r < phastr_layouts; ++r) {
                        const u64 offset =
                            ((lo >> (r * phastr_layout_bits)) +
                             (static_cast<u64>(r) << g.scale)) &
                            g.l_mask;
                        const u32 first = slice + static_cast<u32>(offset & (stride_count - 1));
                        const u32 x = static_cast<u32>(offset >> g.log2_stride);
                        ring_first[i * phastr_layouts + r] = first;
                        ring_x[i * phastr_layouts + r] = static_cast<u8>(x);

                        const u32 row = first & (stride_count - 1);
                        const u32 q0 = first >> g.log2_stride;
                        const u64* row_base =
                            used_rows.data() + static_cast<std::size_t>(row) * row_words;
                        const u32 w = q0 >> 6;
                        const u32 sh = q0 & 63;
                        u64 ring = row_base[w] >> sh;
                        if (sh != 0) ring |= row_base[w + 1] << (64 - sh);
                        ring &= ring_mask;
                        const u64 rotated =
                            x == 0 ? ring : ((ring >> x) | (ring << (ring_len - x)));
                        blocked[r] |= rotated & ring_mask;
                    }
                }

                u32 total = 0;
                for (u32 r = 0; r < phastr_layouts; ++r) {
                    free_masks[r] = ~blocked[r] & ring_mask;
                    if (ring_len == 64 && r == 0) free_masks[r] &= ~u64{1};
                    total += static_cast<u32>(std::popcount(free_masks[r]));
                }
                if (total == 0) {
                    if (!allow_bump) return false;
                    continue;
                }

                // When there are many free rotations, only the first free
                // rotation of each wrap-delimited interval can be optimal
                // (and rotations in an interval have equal collisions).
                if (total > 32) {
                    for (u32 r = 0; r < phastr_layouts; ++r) {
                        u64 wraps = 1;
                        for (u32 i = 0; i < size; ++i) {
                            const u32 x = ring_x[i * phastr_layouts + r];
                            const u32 j = (ring_len - x) & (ring_len - 1);
                            wraps |= u64{1} << j;
                        }
                        u64 kept = 0;
                        bool open = false;
                        for (u32 j = 0; j < ring_len; ++j) {
                            if ((wraps >> j) & 1) open = true;
                            if (open && ((free_masks[r] >> j) & 1)) {
                                kept |= u64{1} << j;
                                open = false;
                            }
                        }
                        free_masks[r] = kept;
                    }
                    total = 0;
                    for (u32 r = 0; r < phastr_layouts; ++r)
                        total += static_cast<u32>(std::popcount(free_masks[r]));
                    if (total == 0) {
                        if (!allow_bump) return false;
                        continue;
                    }
                }

                u32 candidate_count = 0;
                for (u32 r = 0; r < phastr_layouts; ++r) {
                    u64 bits = free_masks[r];
                    while (bits != 0) {
                        const u32 j = static_cast<u32>(std::countr_zero(bits));
                        bits &= bits - 1;
                        u64 cost = 0;
                        for (u32 i = 0; i < size; ++i) {
                            const u32 distance =
                                ring_first[i * phastr_layouts + r] - first_slice +
                                phastr_origin_offset;
                            const u32 position =
                                (static_cast<u32>(ring_x[i * phastr_layouts + r]) + j) &
                                (ring_len - 1);
                            cost += log2_table[distance + (position << g.log2_stride)];
                        }
                        candidates[candidate_count++] = {
                            cost, static_cast<std::uint16_t>(r * 64 + j)};
                    }
                }

                for (u32 i = 1; i < candidate_count; ++i) {
                    const phastr_candidate key = candidates[i];
                    u32 j = i;
                    while (j > 0 &&
                           (candidates[j - 1].cost > key.cost ||
                            (candidates[j - 1].cost == key.cost &&
                             candidates[j - 1].code > key.code))) {
                        candidates[j] = candidates[j - 1];
                        --j;
                    }
                    candidates[j] = key;
                }

                bool placed = false;
                for (u32 ci = 0; ci < candidate_count && !placed; ++ci) {
                    const u32 code = candidates[ci].code;
                    const u32 r = code / 64;
                    const u32 j = code % 64;
                    std::array<u32, 64> slots{};
                    bool distinct = true;
                    for (u32 i = 0; i < size; ++i) {
                        const u32 position =
                            (static_cast<u32>(ring_x[i * phastr_layouts + r]) + j) &
                            (ring_len - 1);
                        const u32 slot =
                            ring_first[i * phastr_layouts + r] +
                            (position << g.log2_stride);
                        slots[i] = slot;
                        if ((used_plain[slot >> 6] >> (slot & 63)) & 1) {
                            distinct = false;
                            break;
                        }
                        for (u32 t = 0; t < i; ++t)
                            if (slots[t] == slot) {
                                distinct = false;
                                break;
                            }
                        if (!distinct) break;
                    }
                    if (!distinct) continue;

                    const u32 seed_value =
                        (r == 0 && j == 0) ? ring_len * phastr_layouts : j * phastr_layouts + r;
                    seeds_out[b] = static_cast<u8>(seed_value);
                    for (u32 i = 0; i < size; ++i) {
                        const u32 slot = slots[i];
                        used_plain[slot >> 6] |= u64{1} << (slot & 63);
                        const u32 row = slot & (stride_count - 1);
                        const u32 q = slot >> g.log2_stride;
                        used_rows[static_cast<std::size_t>(row) * row_words + (q >> 6)] |=
                            u64{1} << (q & 63);
                    }
                    placed = true;
                }

                if (!placed && !allow_bump) return false;
            }
            return true;
        };

        // ---- First level -------------------------------------------------
        // With allow_bump = true an unplaceable bucket is skipped and the call
        // always succeeds; its keys are collected as the bumped set below.
        (void)build_level(static_cast<u32>(N), first_hash.data(), first_geometry, true,
                          layout.first_seeds.data());

        u32 hole_count = 0;
        for (u32 p = 0; p < static_cast<u32>(N); ++p)
            if (((used_plain[p >> 6] >> (p & 63)) & 1) == 0)
                holes[hole_count++] = p;

        u32 k = 0;
        for (u32 i = 0; i < static_cast<u32>(N); ++i)
            if (layout.first_seeds[phastr_bucket(first_hash[i], first_geometry.buckets)] == 0)
                cur_keys[k++] = i;
        if (k != hole_count)
            throw construction_error{"tessera: PHastR lost track of the bumped keys"};

        u32 level_index = 1;
        u32 hole_cursor = 0;
        u32 last_hole = 0;

        auto fill_level_sigs = [&](u32 count, u64 salt) {
            for (u32 j = 0; j < count; ++j) {
                const u64 h = first_hash[cur_keys[j]];
                sig[j] = phastr_level_signature(h, phastr_second_hash(h), salt);
            }
        };

        // Record a solved level, append its seeds to the following-level store
        // and write its slot remap into the holes left by the first level.
        auto record_level = [&](const phastr_geometry& g, u64 salt) {
            phastr_level_params& params = layout.levels[layout.level_count];
            params.geometry = g;
            params.offset = layout.remap_size;
            params.first_seed = layout.extra_seed_used;
            params.salt = salt;
            layout.extra_seed_used += g.buckets;
            ++layout.level_count;
            for (u32 p = 0; p < g.slots(); ++p) {
                if ((used_plain[p >> 6] >> (p & 63)) & 1) {
                    if (hole_cursor >= hole_count)
                        throw construction_error{"tessera: PHastR remap ran out of holes"};
                    last_hole = holes[hole_cursor++];
                }
                layout.remap[layout.remap_size++] = last_hole;
            }
        };

        while (k != 0) {
            if (layout.level_count >= phastr_max_levels)
                throw construction_error{"tessera: PHastR needs more levels than the table allows"};

            if (k > phastr_last_level_threshold) {
                const u64 salt = phastr_level_salt(level_index, 0);
                fill_level_sigs(k, salt);
                const phastr_geometry g = phastr_make_geometry(k, k, false);
                if (layout.extra_seed_used + g.buckets > layout.extra_seed_capacity ||
                    layout.remap_size + g.slots() > layout.remap_capacity ||
                    layout.extra_seed_used + g.buckets < layout.extra_seed_used ||
                    layout.remap_size + g.slots() < layout.remap_size)
                    throw construction_error{
                        "tessera: PHastR metadata capacity exceeded; raise the level capacities"};

                u8* seeds_ptr = layout.extra_seeds.data() + layout.extra_seed_used;
                (void)build_level(k, sig.data(), g, true, seeds_ptr);
                record_level(g, salt);

                u32 next_count = 0;
                for (u32 j = 0; j < k; ++j)
                    if (seeds_ptr[phastr_bucket(sig[j], g.buckets)] == 0)
                        next_keys[next_count++] = cur_keys[j];
                if (next_count == k)
                    throw construction_error{
                        "tessera: PHastR made no progress; the bucket size is too large for the slice"};
                for (u32 i = 0; i < next_count; ++i) cur_keys[i] = next_keys[i];
                k = next_count;
                ++level_index;
            } else {
                bool built = false;
                phastr_geometry g{};
                u64 salt = 0;
                for (u32 attempt = 0; attempt < phastr_last_level_attempts; ++attempt) {
                    const u32 m = k + k / 4 + 16 + (attempt / 8) * (k / 8 + 8);
                    g = phastr_make_geometry(k, m, true);
                    // Check the remap capacity before building: the last level's
                    // output range m is larger than k and grows with each retry,
                    // while the occupancy bitmap is tightly sized from N.
                    if (layout.extra_seed_used + g.buckets > layout.extra_seed_capacity ||
                        layout.remap_size + g.slots() > layout.remap_capacity)
                        throw construction_error{
                            "tessera: PHastR metadata capacity exceeded; raise the level capacities"};
                    salt = phastr_level_salt(level_index, attempt);
                    fill_level_sigs(k, salt);
                    u8* seeds_ptr = layout.extra_seeds.data() + layout.extra_seed_used;
                    if (build_level(k, sig.data(), g, false, seeds_ptr)) {
                        built = true;
                        break;
                    }
                }
                if (!built)
                    throw construction_error{
                        "tessera: PHastR could not build the last level within its attempt budget"};
                record_level(g, salt);
                k = 0;
                ++level_index;
            }
        }

        if (hole_cursor != hole_count)
            throw construction_error{"tessera: PHastR left some holes unremapped"};

        std::array<u8, N> seen{};
        for (std::size_t i = 0; i < N; ++i) {
            const u32 slot = phastr_slot_for_hash(layout, first_hash[i]);
            if (slot >= N || seen[slot] != 0)
                throw construction_error{"tessera: PHastR produced a non-perfect layout"};
            seen[slot] = 1;
            solution.slot_sources[slot] = static_cast<u32>(i);
        }
        return solution;
    }
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_SOLVER_HPP
