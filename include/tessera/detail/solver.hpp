#ifndef TESSERA_DETAIL_SOLVER_HPP
#define TESSERA_DETAIL_SOLVER_HPP

#include <tessera/detail/placement.hpp>
#include <tessera/detail/policy.hpp>
#include <tessera/exceptions.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace tessera::detail {

template <std::size_t N>
struct phastr_solution {
    phastr_layout_state<N> layout;
    // Filled by the final slot-mapping pass; not zeroed up front because the
    // solver writes all N entries before returning.
    std::array<std::uint32_t, N> slot_sources;
};

template <class Key, class KeyEqual, std::size_t N, class KeyAt>
constexpr void phastr_require_distinct_hashes(const std::uint64_t* hashes, KeyAt key_at) {
    // Linear probing over indices into hashes.  A small open-addressed table is
    // simpler than a sort and runs in expected O(N) steps in constexpr.
    constexpr std::size_t table_capacity = []() constexpr {
        std::size_t c = 2;
        while (c < 2 * N) c <<= 1;
        return c;
    }();
    std::uint32_t slots[table_capacity] = {};
    for (std::size_t i = 0; i < N; ++i) {
        const std::uint64_t h = hashes[i];
        // h is already a well-mixed PHastR signature (table_hash applies the
        // finalizer when needed), so no extra mix64 is required for probing.
        std::size_t p = static_cast<std::size_t>(h ^ (h >> 32)) & (table_capacity - 1);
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

template <class Key, class Hash, class KeyEqual, std::size_t N, class KeyAt>
consteval phastr_solution<N> phastr_build(KeyAt key_at) {
    if constexpr (N == 0) {
        return phastr_solution<N>{};
    } else {
        static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
        using u8 = std::uint8_t;
        using u32 = std::uint32_t;
        using u64 = std::uint64_t;
        constexpr std::size_t W = N;
        phastr_layout_buffer<N> layout;
        phastr_solution<N> solution;

        // Every element of these workspaces is written before it is read;
        // leaving them default-initialized avoids zeroing O(N) storage during
        // constant evaluation.  Raw arrays avoid the per-element call overhead
        // std::array::operator[] carries inside the constexpr interpreter.
        u64 first_hash[W];
        for (std::size_t i = 0; i < N; ++i)
            first_hash[i] = table_hash<Hash, Key>(key_at(i));

        phastr_require_distinct_hashes<Key, KeyEqual, N>(first_hash, key_at);

        const phastr_geometry first_geometry = phastr_make_geometry(N, N, false);

        // Workspace shared by the level orchestration.
        u64 sig[W];
        u64 second_hash[W];
        u32 holes[W];
        u32 cur_keys[W];
        u32 next_keys[W];
        u32* const slot_sources = solution.slot_sources.data();
        phastr_level_builder<N> level_builder;

        // ---- First level -------------------------------------------------
        // With allow_bump = true an unplaceable bucket is skipped and the call
        // always succeeds; its keys are collected as the bumped set below.
        (void)level_builder.build(static_cast<u32>(N), first_hash, first_geometry, true,
                                  layout.first_seeds);

        u32 hole_count = 0;
        const u64* used = level_builder.used_slots();
        for (u32 p = 0; p < static_cast<u32>(N); ++p)
            if (((used[p >> 6] >> (p & 63)) & 1) == 0) holes[hole_count++] = p;

        // The builder already knows the bucket of every key, so collecting
        // bumped keys needs no extra pass over the hash table.
        u32 k = level_builder.collect_bumped(first_geometry, layout.first_seeds, cur_keys);
        for (u32 j = 0; j < k; ++j) {
            const u32 index = cur_keys[j];
            // The second hash is level-independent; compute it once per
            // bumped key instead of once per level/retry attempt.
            second_hash[index] = phastr_second_hash(first_hash[index]);
        }

        u32 level_index = 1;
        u32 hole_cursor = 0;
        u32 last_hole = 0;
        // Construction-only counters; keeping them out of phastr_layout_state
        // shrinks every map object and leaves only lookup data behind.
        u32 extra_seed_used = 0;
        u32 remap_size = 0;

        auto fill_level_sigs = [&](u32 count, u64 salt) {
            for (u32 j = 0; j < count; ++j) {
                const u32 index = cur_keys[j];
                sig[j] = phastr_level_signature(first_hash[index], second_hash[index], salt);
            }
        };

        // Record a solved level, append its seeds to the following-level store
        // and write its slot remap into the holes left by the first level.
        using remap_id = typename phastr_layout_state<N>::remap_id;
        remap_id* const remap = layout.remap;
        auto record_level = [&](const phastr_geometry& g, u64 salt) {
            phastr_level_params& params = layout.levels[layout.level_count];
            params.geometry = g;
            params.offset = remap_size;
            params.first_seed = extra_seed_used;
            params.salt = salt;
            extra_seed_used += g.buckets;
            ++layout.level_count;
            for (u32 p = 0; p < g.slots(); ++p) {
                if ((used[p >> 6] >> (p & 63)) & 1) last_hole = holes[hole_cursor++];
                remap[remap_size++] = static_cast<remap_id>(last_hole);
            }
        };

        while (k != 0) {
            if (layout.level_count >= phastr_max_levels)
                throw construction_error{"tessera: PHastR needs more levels than the table allows"};

            if (k > phastr_last_level_threshold) {
                const u64 salt = phastr_level_salt(level_index, 0);
                const phastr_geometry g = phastr_make_geometry(k, k, false);
                if (g.buckets > layout.extra_seed_capacity - extra_seed_used ||
                    g.slots() > layout.remap_capacity - remap_size)
                    throw construction_error{"tessera: PHastR metadata capacity exceeded"};
                fill_level_sigs(k, salt);

                u8* seeds_ptr = layout.extra_seeds + extra_seed_used;
                (void)level_builder.build(k, sig, g, true, seeds_ptr);
                record_level(g, salt);

                const u32 next_count = level_builder.collect_bumped(g, seeds_ptr, next_keys);
                for (u32 i = 0; i < next_count; ++i) next_keys[i] = cur_keys[next_keys[i]];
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
                    if (g.buckets > layout.extra_seed_capacity - extra_seed_used ||
                        g.slots() > layout.remap_capacity - remap_size)
                        throw construction_error{"tessera: PHastR metadata capacity exceeded"};
                    salt = phastr_level_salt(level_index, attempt);
                    fill_level_sigs(k, salt);
                    u8* seeds_ptr = layout.extra_seeds + extra_seed_used;
                    if (level_builder.build(k, sig, g, false, seeds_ptr)) {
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

        // Map each declaration index to the first-level slot that owns it.
        for (std::size_t i = 0; i < N; ++i)
            slot_sources[phastr_slot_for_hash(layout, first_hash[i])] = static_cast<u32>(i);
        // Rewrite remap entries from first-level slot indices to declaration
        // indices during constant evaluation.  Runtime bumped lookups can then
        // index entries directly through the remap without the extra sources
        // indirection.
        for (u32 p = 0; p < remap_size; ++p)
            remap[p] = static_cast<remap_id>(slot_sources[remap[p]]);
        // Promote only the live prefixes to exact-size static arrays.
        solution.layout = phastr_freeze_layout<N>(layout, extra_seed_used, remap_size);
        return solution;
    }
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_SOLVER_HPP
