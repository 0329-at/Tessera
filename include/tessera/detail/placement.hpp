#ifndef TESSERA_DETAIL_PLACEMENT_HPP
#define TESSERA_DETAIL_PLACEMENT_HPP

#include <tessera/detail/layout.hpp>
#include <tessera/exceptions.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace tessera::detail {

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

struct phastr_candidate {
    std::uint64_t cost;
    std::uint16_t code;
};

// Single-level placement with workspace reused across levels and retry attempts.
template <std::size_t N>
class phastr_level_builder {
    using u8 = std::uint8_t;
    using u32 = std::uint32_t;
    using u64 = std::uint64_t;

    std::array<u32, N> counts{};
    std::array<u32, N + 1> starts{};
    std::array<u32, N> cursor{};
    std::array<u32, N> members{};
    std::array<u32, N> order{};
    std::array<u64, (N + 63) / 64 + 1> used_plain{};
    std::array<u64, (N + 63) / 64 + 128> used_rows{};
    std::array<u32, 4096> log2_table{};
    std::array<u32, 256> ring_first{};
    std::array<u8, 256> ring_x{};
    std::array<u64, phastr_layouts> free_masks{};
    std::array<phastr_candidate, 256> candidates{};

public:
    // The outer solver reads occupancy before the next build resets it.
    constexpr const auto& used_slots() const noexcept { return used_plain; }

    constexpr bool build(u32 k, const u64* sigs, const phastr_geometry& g,
                         bool allow_bump, u8* seeds_out) {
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
    }
};

} // namespace tessera::detail

#endif // TESSERA_DETAIL_PLACEMENT_HPP
