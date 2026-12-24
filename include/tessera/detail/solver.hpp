#ifndef TESSERA_DETAIL_SOLVER_HPP
#define TESSERA_DETAIL_SOLVER_HPP

// The compile-time CHD solver (compress, hash, displace).
//
// The map that follows is only the compiled result of this search:
//
//   hash     one odd seed multiply splits every key into a bucket lane and the
//            two slot components f1 and f2
//   displace buckets are placed largest first; each bucket takes the first
//            displacement pair (multiplier, offset) that sends all of its keys
//            to distinct free slots, where a key's slot is
//            reduce(f1 * multiplier + f2 + (offset << shift))
//   compress the pair is packed into one word as narrow as its two fields
//            allow, and the element type is the smallest that holds them
//
// The offset sits inside the reduction on purpose: the 32-bit wrap-around then
// takes care of the modulus, so the lookup needs no conditional subtract.
//
// A seed that cannot be completed is abandoned whole and the next deterministic
// seed is tried.  Nothing in this search remains at run time.

#include <tessera/detail/layout.hpp>
#include <tessera/detail/policy.hpp>
#include <tessera/exceptions.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>

namespace tessera::detail {

inline constexpr std::uint32_t max_seed_attempts = 256;

// Multipliers tried per multi-key bucket.  The offset is not capped separately:
// it walks the free slots, and the work budget below bounds the whole search.
inline constexpr std::uint32_t max_multiplier_attempts = 16;

// Every candidate the search inspects counts against this budget, so an
// infeasible configuration fails quickly instead of burning the whole
// constant-evaluation allowance first.
inline constexpr std::uint64_t max_search_work_per_key = 256;

constexpr std::uint64_t seed_for_attempt(std::uint32_t attempt) noexcept {
    return mix64(0x243f6a8885a308d3ULL +
                 static_cast<std::uint64_t>(attempt) * 0x9e3779b97f4a7c15ULL) | 1ULL;
}

// A non-zero odd multiplier for one bucket.  Odd keeps the product invertible
// modulo 2^32, so the low bits of f1 keep their entropy.  The values are drawn
// pseudo-randomly rather than in arithmetic order: evenly spaced multipliers
// keep missing the last free slots.
template <std::size_t Bits>
constexpr std::uint32_t multiplier_for(std::uint64_t seed, std::uint32_t bucket,
                                       std::uint32_t attempt) noexcept {
    const std::uint64_t mixed =
        mix64(seed + (static_cast<std::uint64_t>(bucket) << 32) + attempt);
    return (static_cast<std::uint32_t>(mixed >> 32) &
            ((std::uint32_t{1} << Bits) - 1)) |
           1U;
}

// Where a bucket starts walking free slots.  A per-bucket start spreads buckets
// over the table instead of piling every search onto slot 0.
constexpr std::uint32_t offset_start_for(std::uint64_t seed, std::uint32_t bucket,
                                         std::uint32_t slots) noexcept {
    return static_cast<std::uint32_t>(
        mix64(seed ^ (static_cast<std::uint64_t>(bucket) * 0x9e3779b97f4a7c15ULL)) %
        slots);
}

// The offset that sends an unreduced base to `slot`.  The reduction maps a
// 32-bit value y to (y * Slots) >> 32, so the values landing on `slot` are a
// window of width 2^32 / Slots; the smallest multiple of 2^shift inside it is
// the answer.  `slot_step` is 2^32 / Slots, computed once per table: a
// division per candidate would be the most expensive operation in the whole
// search, and multiplying by the step lands within a fraction of a slot, which
// is all this anchor needs.  The candidate is verified afterwards anyway.
constexpr std::uint32_t offset_for(std::uint32_t base, std::size_t slot,
                                   std::uint64_t slot_step, std::size_t shift) noexcept {
    const std::uint64_t window = std::uint64_t{1} << 32;
    const std::uint64_t unit = std::uint64_t{1} << shift;
    const std::uint64_t want =
        (static_cast<std::uint64_t>(slot) * slot_step + window - base) & (window - 1);
    const std::uint64_t up = (want + unit - 1) & ~(unit - 1);
    return static_cast<std::uint32_t>(up & (window - 1));
}

template <std::size_t Slots, std::size_t Buckets>
struct layout_state {
    using word_type = typename bucket_word_layout<Slots>::type;
    std::array<word_type, Buckets> bucket_words{};
    std::array<std::uint32_t, Slots> ranked_sources{};
    std::uint64_t seed = 0;
};

// Free slots as a bitmap, so a slot can be handed out in O(1) and the next free
// slot at or after a position is a short word scan.
template <std::size_t Slots>
struct free_slot_bitmap {
    static constexpr std::size_t word_count = (Slots + 63) / 64;
    std::array<std::uint64_t, word_count> words{};

    constexpr free_slot_bitmap() noexcept {
        for (std::size_t slot = 0; slot < Slots; ++slot)
            words[slot / 64] |= std::uint64_t{1} << (slot % 64);
    }

    constexpr void occupy(std::size_t slot) noexcept {
        words[slot / 64] &= ~(std::uint64_t{1} << (slot % 64));
    }

    constexpr void release(std::size_t slot) noexcept {
        words[slot / 64] |= std::uint64_t{1} << (slot % 64);
    }

    constexpr bool is_free(std::size_t slot) const noexcept {
        return ((words[slot / 64] >> (slot % 64)) & 1U) != 0;
    }

    // Smallest free slot at or after start, wrapping past the end; Slots when
    // the table has no free slot left.
    constexpr std::size_t next_free_from(std::size_t start) const noexcept {
        if constexpr (Slots == 0) {
            return 0;
        } else {
            const std::size_t first_word = start / 64;
            const std::uint64_t first_mask = ~std::uint64_t{0} << (start % 64);
            const std::uint64_t head = words[first_word] & first_mask;
            if (head != 0)
                return first_word * 64 + static_cast<std::size_t>(std::countr_zero(head));
            for (std::size_t w = first_word + 1; w < word_count; ++w)
                if (words[w] != 0)
                    return w * 64 + static_cast<std::size_t>(std::countr_zero(words[w]));
            for (std::size_t w = 0; w <= first_word; ++w) {
                const std::uint64_t tail =
                    w == first_word ? (words[w] & ~first_mask) : words[w];
                if (tail != 0)
                    return w * 64 + static_cast<std::size_t>(std::countr_zero(tail));
            }
            return Slots;
        }
    }
};

// A repeated 64-bit hash cannot be repaired by any seed.  Distinguish true
// duplicate keys (the public uniqueness error) from two distinct keys that
// happen to share a 64-bit hash.  Two keys with equal hashes always land in the
// same bucket with the same f1 and f2, so this runs only when a seed is rejected
// for that reason: never on the path that builds a table.
template <class Key, class KeyEqual, std::size_t Slots, class KeyAt>
constexpr void reject_duplicate_hashes(const std::array<std::uint64_t, Slots>& hashes,
                                      KeyAt key_at) {
    std::array<std::uint32_t, Slots> indices{};
    std::iota(indices.begin(), indices.end(), std::uint32_t{0});
    std::sort(indices.begin(), indices.end(), [&hashes](std::uint32_t a, std::uint32_t b) {
        return hashes[a] < hashes[b] || (hashes[a] == hashes[b] && a < b);
    });
    for (std::size_t p = 0; p < Slots;) {
        std::size_t q = p + 1;
        while (q < Slots && hashes[indices[q]] == hashes[indices[p]]) ++q;
        if (q - p > 1) {
            for (std::size_t a = p; a < q; ++a) {
                for (std::size_t b = a + 1; b < q; ++b) {
                    if (keys_equal<Key, KeyEqual>(key_at(indices[a]), key_at(indices[b]))) {
                        throw construction_error{"tessera: keys must be unique (duplicate key)"};
                    }
                }
            }
            throw construction_error{"tessera: two keys share the same 64-bit hash"};
        }
        p = q;
    }
}

template <class Key, class Hash, class KeyEqual, std::size_t Slots, std::size_t Buckets,
          class KeyAt>
constexpr layout_state<Slots, Buckets> build_layout(KeyAt key_at) {
    layout_state<Slots, Buckets> layout{};
    if constexpr (Slots == 0) {
        return layout;
    } else {
        static_assert(Buckets >= 1, "a non-empty map needs at least one bucket");
        static_assert(Buckets < (std::numeric_limits<std::uint32_t>::max)());
        static_assert(Slots < (std::numeric_limits<std::uint32_t>::max)());

        using word_layout = bucket_word_layout<Slots>;
        constexpr std::uint64_t work_budget = max_search_work_per_key * Slots;
        // One division per table; see offset_for.
        constexpr std::uint64_t slot_step = (std::uint64_t{1} << 32) / Slots;

        // Hashing a key is the only per-key work that survives every attempt.
        std::array<std::uint64_t, Slots> hashes{};
        for (std::size_t i = 0; i < Slots; ++i) {
            hashes[i] = table_hash<Hash, Key>(key_at(i));
        }

        std::array<std::uint32_t, Slots> bucket_of_key{};
        std::array<std::uint64_t, Slots> mixed_of_key{};
        std::array<std::uint32_t, Buckets> counts{};
        std::array<std::uint32_t, Buckets + 1> bucket_starts{};
        std::array<std::uint32_t, Slots> bucket_members{};
        std::array<std::uint32_t, Slots + 1> size_cursor{};
        std::array<std::uint32_t, Buckets> bucket_order{};
        std::array<std::uint32_t, Slots> owner{};  // slot -> source index + 1, zero = free
        std::array<std::uint32_t, Buckets> offset{};
        std::array<std::uint32_t, Buckets> multiplier{};
        free_slot_bitmap<Slots> free_slots;

        bool diagnosed = false;
        std::uint64_t work = 0;

        for (std::uint32_t attempt = 0; attempt < max_seed_attempts; ++attempt) {
            const std::uint64_t seed = seed_for_attempt(attempt);

            // --- hash: split every key into (bucket, f1, f2) and count sizes.
            counts.fill(0);
            std::uint32_t largest = 0;
            for (std::size_t i = 0; i < Slots; ++i) {
                const std::uint64_t mixed = hashes[i] * seed;
                mixed_of_key[i] = mixed;
                const std::uint32_t bucket =
                    reduce_to_range<Buckets>(static_cast<std::uint32_t>(mixed >> 32));
                bucket_of_key[i] = bucket;
                const std::uint32_t size = ++counts[bucket];
                if (size > largest) largest = size;
            }

            // Counting-sort the keys by bucket so each bucket is contiguous.
            // bucket_starts doubles as the fill cursor and is shifted back
            // afterwards, which saves one scratch array per attempt.
            bucket_starts[0] = 0;
            for (std::size_t b = 0; b < Buckets; ++b)
                bucket_starts[b + 1] = bucket_starts[b] + counts[b];
            for (std::size_t i = 0; i < Slots; ++i)
                bucket_members[bucket_starts[bucket_of_key[i]]++] = static_cast<std::uint32_t>(i);
            for (std::size_t b = Buckets; b != 0; --b) bucket_starts[b] = bucket_starts[b - 1];
            bucket_starts[0] = 0;

            // Two keys of one bucket with the same 64-bit split share f1 and
            // f2, so no displacement pair can separate them: reject the seed
            // before any placement work.
            bool components_distinct = true;
            for (std::size_t b = 0; b < Buckets && components_distinct; ++b) {
                for (std::uint32_t p = bucket_starts[b]; p < bucket_starts[b + 1]; ++p) {
                    for (std::uint32_t q = p + 1; q < bucket_starts[b + 1]; ++q) {
                        if (mixed_of_key[bucket_members[p]] ==
                            mixed_of_key[bucket_members[q]]) {
                            components_distinct = false;
                            break;
                        }
                    }
                    if (!components_distinct) break;
                }
            }
            if (!components_distinct) {
                if (!diagnosed) {
                    diagnosed = true;
                    reject_duplicate_hashes<Key, KeyEqual, Slots>(hashes, key_at);
                }
                continue;
            }

            // Largest buckets first, ties by bucket index: the classic CHD
            // ordering.  The histogram and its offsets share one array.
            size_cursor.fill(0);
            for (std::size_t b = 0; b < Buckets; ++b) ++size_cursor[counts[b]];
            std::uint32_t nonempty = 0;
            for (std::size_t size = largest; size != 0; --size) {
                const std::uint32_t at = size_cursor[size];
                size_cursor[size] = nonempty;
                nonempty += at;
            }
            for (std::size_t b = 0; b < Buckets; ++b) {
                const std::uint32_t size = counts[b];
                if (size != 0)
                    bucket_order[size_cursor[size]++] = static_cast<std::uint32_t>(b);
            }

            // --- displace: place every bucket.
            owner.fill(0);
            free_slots = free_slot_bitmap<Slots>{};
            std::size_t occupied = 0;

            bool placed_all = true;
            for (std::uint32_t oi = 0; oi < nonempty; ++oi) {
                const std::uint32_t bucket = bucket_order[oi];
                const std::uint32_t first = bucket_starts[bucket];
                const std::uint32_t size = counts[bucket];

                // A single-key bucket needs no multiplier: 0 collapses the f1
                // term and one offset places it.
                const std::uint32_t attempts = size == 1 ? 1 : max_multiplier_attempts;
                const std::uint32_t start = offset_start_for(seed, bucket,
                                                             static_cast<std::uint32_t>(Slots));
                const std::size_t free_now = Slots - occupied;
                bool placed_bucket = false;

                for (std::uint32_t a = 0; a < attempts && !placed_bucket; ++a) {
                    const std::uint32_t d1 =
                        size == 1 ? 0
                                  : multiplier_for<word_layout::multiplier_bits>(seed, bucket, a);
                    // size_cursor is free from here on and holds the unreduced
                    // member bases, because the offset is applied before the
                    // reduction.
                    for (std::uint32_t j = 0; j < size; ++j) {
                        const std::uint64_t mixed = mixed_of_key[bucket_members[first + j]];
                        const std::uint32_t f1 = static_cast<std::uint32_t>(mixed);
                        const std::uint32_t f2 = static_cast<std::uint32_t>(mixed >> 32);
                        size_cursor[j] = static_cast<std::uint32_t>(f1 * d1 + f2);
                    }

                    // Offsets are not scanned blindly: walking the free slots
                    // and asking for the offset that puts member 0 on each of
                    // them means the first member almost always lands on a free
                    // slot, so the usable fraction is f^(k-1) instead of f^k.
                    const std::uint32_t anchor = size_cursor[0];
                    std::size_t cursor = start;
                    for (std::size_t seen = 0; seen < free_now; ++seen) {
                        if (++work > work_budget) {
                            throw construction_error{
                                "tessera: the compile-time search exceeded its work budget; "
                                "raise Buckets or the constant-evaluation limits"};
                        }
                        const std::size_t slot0 = free_slots.next_free_from(cursor);
                        if (slot0 == Slots) break;
                        cursor = slot0 + 1 == Slots ? 0 : slot0 + 1;
                        const std::uint32_t delta =
                            offset_for(anchor, slot0, slot_step, word_layout::offset_shift);

                        // Claim the slots tentatively in the free-slot bitmap,
                        // so that two members of one bucket landing together
                        // is caught as well, and roll back when the candidate
                        // does not fit.  The bitmap is N / 64 words, which is
                        // far cheaper to write during constant evaluation than
                        // the N-element owner array.
                        const std::size_t first_slot = reduce_to_range<Slots>(
                            static_cast<std::uint32_t>(size_cursor[0] + delta));
                        if (!free_slots.is_free(first_slot)) continue;
                        bool fits = true;
                        std::uint32_t written = 0;
                        for (std::uint32_t j = 1; j < size; ++j) {
                            const std::size_t slot = reduce_to_range<Slots>(
                                static_cast<std::uint32_t>(size_cursor[j] + delta));
                            if (slot == first_slot || !free_slots.is_free(slot)) {
                                fits = false;
                                break;
                            }
                            free_slots.occupy(slot);
                            ++written;
                        }
                        if (!fits) {
                            for (std::uint32_t j = 1; j <= written; ++j) {
                                free_slots.release(reduce_to_range<Slots>(
                                    static_cast<std::uint32_t>(size_cursor[j] + delta)));
                            }
                            continue;
                        }

                        // A one-slot table has no offset field at all.
                        offset[bucket] =
                            Slots <= 1 ? 0 : delta >> word_layout::offset_shift;
                        multiplier[bucket] = d1;
                        for (std::uint32_t j = 0; j < size; ++j) {
                            const std::size_t slot = reduce_to_range<Slots>(
                                static_cast<std::uint32_t>(size_cursor[j] + delta));
                            owner[slot] = bucket_members[first + j] + 1;
                            // Member 0 was checked but not claimed above.
                            free_slots.occupy(slot);
                        }
                        placed_bucket = true;
                        break;
                    }
                }

                if (!placed_bucket) {
                    placed_all = false;
                    break;
                }
                occupied += size;
            }

            if (!placed_all) continue;

            // --- compress: pack each bucket's displacement pair.
            for (std::size_t bucket = 0; bucket < Buckets; ++bucket) {
                layout.bucket_words[bucket] =
                    static_cast<typename layout_state<Slots, Buckets>::word_type>(
                        counts[bucket] == 0
                            ? 0
                            : word_layout::pack(offset[bucket], multiplier[bucket]));
            }
            for (std::size_t slot = 0; slot < Slots; ++slot)
                layout.ranked_sources[slot] = owner[slot] - 1;
            layout.seed = seed;
            return layout;
        }

        throw construction_error{
            "tessera: no perfect hash within the seed budget; raise Buckets "
            "or the constant-evaluation limits"};
    }
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_SOLVER_HPP
