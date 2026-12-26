#ifndef TESSERA_DETAIL_PLACEMENT_HPP
#define TESSERA_DETAIL_PLACEMENT_HPP

#include <tessera/detail/layout.hpp>
#include <tessera/exceptions.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace tessera::detail {

// Rounded base-2 logarithm with phastr_log2_fraction fractional bits, matching
// the reference table's round(log2(d) * 2^24).  The 128-bit intermediate keeps
// the repeated-squaring truncation far below half a unit in the last place.
constexpr std::uint32_t phastr_log2_fixed(std::uint32_t d) noexcept {
    if (d <= 1) return 0;
    const std::uint32_t whole = static_cast<std::uint32_t>(std::bit_width(d) - 1);
    uint128_t x = static_cast<uint128_t>(d) << (63 - whole);
    std::uint64_t value =
        static_cast<std::uint64_t>(whole) << (phastr_log2_fraction + 1);
    for (std::uint32_t bit = 1; bit <= phastr_log2_fraction + 1; ++bit) {
        x = (x * x) >> 63;
        if (x >= (uint128_t{1} << 64)) {
            x >>= 1;
            value |= std::uint64_t{1} << (phastr_log2_fraction + 1 - bit);
        }
    }
    return static_cast<std::uint32_t>((value + 1) >> 1);
}

constexpr void phastr_extend_log2_table(std::uint32_t* table, std::uint32_t& filled,
                                        std::uint32_t limit) noexcept {
    for (std::uint32_t d = filled + 1; d <= limit; ++d) table[d] = phastr_log2_fixed(d);
    if (limit > filled) filled = limit;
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

// Single-level placement with workspace reused across levels and retry attempts.
template <std::size_t N>
class phastr_level_builder {
    using u8 = std::uint8_t;
    using u32 = std::uint32_t;
    using u64 = std::uint64_t;

    // The workspace members are initialized by build() before being read:
    // counts/starts/cursor/members/order are fully written for the buckets and
    // keys in use, used_plain/used_rows are cleared explicitly, the log2 table
    // is filled lazily and cached, and the per-bucket arrays are written before
    // their entries are read.  Avoiding value-initialization keeps the solver
    // from zeroing several O(N) arrays during constant evaluation.  These are
    // raw fixed-size arrays instead of std::array so element access does not
    // pay a wrapper call inside GCC's constexpr interpreter.
    static constexpr std::size_t used_plain_words_max = (N + 63) / 64 + 1;
    static constexpr std::size_t used_row_words_max = (N + 63) / 64 + 128;
    u32 counts[N];
    u32 starts[N + 1];
    u32 cursor[N];
    u32 members[N];
    u32 order[N];
    u64 used_plain[used_plain_words_max];
    u64 used_rows[used_row_words_max];
    u32 log2_table[4096];
    u64 lo_cache[N];
    std::int64_t priorities[N];
    u32 next_bucket[N == 0 ? 1 : N];
    u32 queue_head[64];
    u32 queue_tail[64];
    std::int64_t head_key[64];
    u32 large_active[256];
    u32 ring_first[256];
    u8 ring_x[256];
    u64 free_masks[phastr_layouts];
    // Packed (cost << 8) | code entries; code < 256 (4 layouts * 64 rotations).
    u64 candidates[256];
    u32 log2_filled = 0;

public:
    // The outer solver reads occupancy before the next build resets it.
    constexpr const u64* used_slots() const noexcept { return used_plain; }

    // Return the sigs[] indices of keys whose bucket received seed zero, in
    // bucket order.  The caller maps them back to its key table if needed.
    constexpr u32 collect_bumped(const phastr_geometry& g, const u8* seeds,
                                 u32* out) const noexcept {
        u32 count = 0;
        for (u32 b = 0; b < g.buckets; ++b) {
            if (seeds[b] != 0) continue;
            for (u32 pos = starts[b]; pos < starts[b + 1]; ++pos)
                out[count++] = members[pos];
        }
        return count;
    }

    constexpr bool build(u32 k, const u64* sigs, const phastr_geometry& g,
                         bool allow_bump, u8* seeds_out) {
        const u32 buckets = g.buckets;
        const u32 num_slices = g.num_slices;
        const u32 l_mask = g.l_mask;
        const u32 scale = g.scale;
        const u32 log2_stride = g.log2_stride;
        const u32 ring_len = g.ring_len;
        const u32 slots = num_slices + l_mask;
        for (u32 b = 0; b < buckets; ++b) {
            seeds_out[b] = 0;
            counts[b] = 0;
        }
        // order[] temporarily holds each key's bucket id and lo_cache[] the
        // low half of h * buckets, so the ring pass does not multiply again.
        for (u32 j = 0; j < k; ++j) {
            const wide_product product = multiply_wide(sigs[j], buckets);
            const u32 b = static_cast<u32>(product.high);
            order[j] = b;
            lo_cache[j] = product.low;
            ++counts[b];
        }
        u32 prefix = 0;
        for (u32 b = 0; b < buckets; ++b) {
            starts[b] = prefix;
            cursor[b] = prefix;
            prefix += counts[b];
        }
        starts[buckets] = prefix;
        for (u32 j = 0; j < k; ++j) {
            const u32 b = order[j];
            members[cursor[b]++] = j;
        }

        // The reference sweep processes buckets through a sliding window of
        // 256 bucket indices starting at the first unplaced bucket.  Buckets
        // enter in index order; the highest-priority bucket in the window is
        // processed until the oldest bucket is done, then the window advances.
        // Small buckets are kept in FIFO queues per size and large buckets in
        // a tiny active list, so selecting the maximum only scans nonempty
        // sizes instead of sorting all buckets globally.
        constexpr u32 none = ~u32{0};
        constexpr u32 window_size = 256;
        constexpr std::int64_t processed = (std::numeric_limits<std::int64_t>::min)();
        for (u32 s = 0; s < 64; ++s) {
            queue_head[s] = none;
            queue_tail[s] = none;
        }
        for (u32 b = 0; b < buckets; ++b)
            if (counts[b] != 0) priorities[b] = phastr_priority(counts[b], b);

        u32 nonempty = 0;
        u32 large_count = 0;
        u32 active = 0;
        u32 oldest = 0;
        u32 next = 0;
        u64 nonempty_sizes = 0;
        for (;;) {
            if (active == 0) {
                while (next < buckets && counts[next] == 0) ++next;
                if (next == buckets) break;
                oldest = next;
            }
            const u32 end = static_cast<u64>(oldest) + window_size < buckets
                                ? oldest + window_size
                                : buckets;
            for (u32 b = next; b < end; ++b) {
                const u32 bucket_size = counts[b];
                if (bucket_size == 0) continue;
                ++active;
                if (bucket_size >= 64) {
                    large_active[large_count++] = b;
                } else {
                    next_bucket[b] = none;
                    if (queue_head[bucket_size] == none) {
                        queue_head[bucket_size] = b;
                        queue_tail[bucket_size] = b;
                        head_key[bucket_size] = priorities[b];
                        nonempty_sizes |= u64{1} << bucket_size;
                    } else {
                        next_bucket[queue_tail[bucket_size]] = b;
                        queue_tail[bucket_size] = b;
                    }
                }
            }
            next = end;
            for (;;) {
                std::int64_t best_key = (std::numeric_limits<std::int64_t>::min)();
                u32 best_b = 0;
                u32 best_size = none;
                u32 best_large = none;
                u64 sizes = nonempty_sizes;
                while (sizes != 0) {
                    const u32 s = static_cast<u32>(std::countr_zero(sizes));
                    sizes &= sizes - 1;
                    if (head_key[s] > best_key) {
                        best_key = head_key[s];
                        best_b = queue_head[s];
                        best_size = s;
                        best_large = none;
                    }
                }
                if (large_count != 0) {
                    for (u32 i = 0; i < large_count; ++i) {
                        const u32 candidate = large_active[i];
                        if (priorities[candidate] > best_key) {
                            best_key = priorities[candidate];
                            best_b = candidate;
                            best_size = none;
                            best_large = i;
                        }
                    }
                }
                if (best_size != none) {
                    const u32 new_head = next_bucket[best_b];
                    queue_head[best_size] = new_head;
                    if (new_head == none) {
                        nonempty_sizes &= ~(u64{1} << best_size);
                        queue_tail[best_size] = none;
                    } else {
                        head_key[best_size] = priorities[new_head];
                    }
                } else {
                    large_active[best_large] = large_active[large_count - 1];
                    --large_count;
                }
                priorities[best_b] = processed;
                order[nonempty++] = best_b;
                --active;
                if (best_b == oldest) break;
            }
            u32 new_oldest = oldest + 1;
            while (new_oldest < next &&
                   (counts[new_oldest] == 0 || priorities[new_oldest] == processed))
                ++new_oldest;
            if (new_oldest < next) oldest = new_oldest;
        }

        const u32 stride_count = 1u << log2_stride;
        const u32 stride_mask = stride_count - 1;
        const u32 row_bits = (slots + stride_count - 1) / stride_count;
        const u32 row_words = (row_bits + 63) / 64 + 1;
        if (static_cast<std::uint64_t>(stride_count) * row_words > used_row_words_max)
            throw construction_error{"tessera: PHastR internal workspace too small"};
        std::fill(used_rows, used_rows + stride_count * row_words, u64{0});
        const u32 used_plain_words = (slots + 63) / 64;
        std::fill(used_plain, used_plain + used_plain_words, u64{0});

        const u32 max_slice_distance = (num_slices + buckets - 1) / buckets + 1;
        const u32 max_distance = 95 + max_slice_distance + l_mask;
        if (max_distance >= 4096)
            throw construction_error{"tessera: PHastR slice distance exceeds the log table"};
        if (max_distance > log2_filled)
            phastr_extend_log2_table(log2_table, log2_filled, max_distance);

        // Fixed-point slices per bucket, as in the reference Geometry: the
        // origin of a bucket is a cheap lower bound on its first slice, and
        // it differs from the exact floor by at most one slot.
        const uint128_t slices_per_bucket =
            (static_cast<uint128_t>(num_slices) << 64) / buckets;
        const u64 slices_per_bucket_hi = static_cast<u64>(slices_per_bucket >> 64);
        const u64 slices_per_bucket_lo = static_cast<u64>(slices_per_bucket);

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

            u64 blocked[phastr_layouts] = {};
            const u32 first_slice = static_cast<u32>(
                static_cast<u64>(b) * slices_per_bucket_hi +
                multiply_wide(b, slices_per_bucket_lo).high);

            for (u32 i = 0; i < size; ++i) {
                const u32 member = members[begin + i];
                const u64 h = sigs[member];
                const u64 lo = lo_cache[member];
                const u32 slice = static_cast<u32>(multiply_wide(h, num_slices).high);
                const u32 base = i * phastr_layouts;
                for (u32 r = 0; r < phastr_layouts; ++r) {
                    const u64 offset =
                        ((lo >> (r * phastr_layout_bits)) +
                         (static_cast<u64>(r) << scale)) &
                        l_mask;
                    const u32 first = slice + static_cast<u32>(offset & stride_mask);
                    const u32 x = static_cast<u32>(offset >> log2_stride);
                    ring_first[base + r] = first;
                    ring_x[base + r] = static_cast<u8>(x);

                    const u32 row = first & stride_mask;
                    const u32 q0 = first >> log2_stride;
                    const u64* row_base =
                        used_rows + static_cast<std::size_t>(row) * row_words;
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

            // When there are many free rotations, only the first free
            // rotation of each wrap-delimited interval can be optimal,
            // because cost grows with the rotation inside an interval.
            if (total > 32) {
                for (u32 r = 0; r < phastr_layouts; ++r) {
                    u64 wraps = 1;
                    u32 idx = r;
                    for (u32 i = 0; i < size; ++i, idx += phastr_layouts) {
                        const u32 x = ring_x[idx];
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
            }

            u32 candidate_count = 0;
            u64 best_key = ~u64{0};
            u32 best_at = 0;
            for (u32 r = 0; r < phastr_layouts; ++r) {
                u64 bits = free_masks[r];
                while (bits != 0) {
                    const u32 j = static_cast<u32>(std::countr_zero(bits));
                    bits &= bits - 1;
                    u64 cost = 0;
                    u32 idx = r;
                    for (u32 i = 0; i < size; ++i, idx += phastr_layouts) {
                        const u32 distance =
                            ring_first[idx] - first_slice + phastr_origin_offset;
                        const u32 position =
                            (static_cast<u32>(ring_x[idx]) + j) & (ring_len - 1);
                        cost += log2_table[distance + (position << log2_stride)];
                    }
                    // At most 64 keys contribute at most 12<<24 each, so the
                    // accumulated fixed-point log2 cost fits above the low byte.
                    const u64 key = (cost << 8) | (r * 64 + j);
                    candidates[candidate_count] = key;
                    if (key < best_key) {
                        best_key = key;
                        best_at = candidate_count;
                    }
                    ++candidate_count;
                }
            }

            bool placed = false;
            u32 slots[64];
            // Pick the least (cost, code) candidate that is feasible.  The
            // generation pass tracks the minimum, and a failed candidate is
            // marked with the unused UINT64_MAX sentinel before rescanning for
            // the next minimum.  Candidates are therefore visited in exactly
            // the sorted order, without sorting the whole list.
            while (!placed) {
                if (best_key == ~u64{0}) break;
                candidates[best_at] = ~u64{0};
                const u32 code = static_cast<u32>(best_key & 0xFFu);
                const u32 r = code >> 6;
                const u32 j = code & 63u;
                bool distinct = true;
                u32 idx = r;
                for (u32 i = 0; i < size; ++i, idx += phastr_layouts) {
                    const u32 position =
                        (static_cast<u32>(ring_x[idx]) + j) & (ring_len - 1);
                    const u32 slot =
                        ring_first[idx] + (position << log2_stride);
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
                if (!distinct) {
                    best_key = ~u64{0};
                    for (u32 ci = 0; ci < candidate_count; ++ci) {
                        if (candidates[ci] < best_key) {
                            best_key = candidates[ci];
                            best_at = ci;
                        }
                    }
                    continue;
                }

                const u32 seed_value =
                    (r == 0 && j == 0) ? ring_len * phastr_layouts : j * phastr_layouts + r;
                seeds_out[b] = static_cast<u8>(seed_value);
                for (u32 i = 0; i < size; ++i) {
                    const u32 slot = slots[i];
                    used_plain[slot >> 6] |= u64{1} << (slot & 63);
                    const u32 row = slot & stride_mask;
                    const u32 q = slot >> log2_stride;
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
