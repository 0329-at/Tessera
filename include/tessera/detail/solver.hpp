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
    phastr_layout_state<N> layout{};
    std::array<std::uint32_t, N> slot_sources{};
    std::size_t attempts = 0;
};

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

template <class Key, class Hash, class KeyEqual, std::size_t N, class KeyAt>
constexpr phastr_solution<N> phastr_build(
    KeyAt key_at, std::size_t attempt_budget = phastr_last_level_attempts) {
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

        // Workspace shared by the level orchestration.
        std::array<u64, N> sig{};
        std::array<u32, N> holes{};
        std::array<u32, N> cur_keys{};
        std::array<u32, N> next_keys{};
        phastr_level_builder<N> level_builder{};

        // ---- First level -------------------------------------------------
        // With allow_bump = true an unplaceable bucket is skipped and the call
        // always succeeds; its keys are collected as the bumped set below.
        (void)level_builder.build(static_cast<u32>(N), first_hash.data(), first_geometry, true,
                                  layout.first_seeds.data());

        u32 hole_count = 0;
        for (u32 p = 0; p < static_cast<u32>(N); ++p)
            if (((level_builder.used_slots()[p >> 6] >> (p & 63)) & 1) == 0)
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
                if ((level_builder.used_slots()[p >> 6] >> (p & 63)) & 1) {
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
                (void)level_builder.build(k, sig.data(), g, true, seeds_ptr);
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
                for (u32 attempt = 0; solution.attempts < attempt_budget; ++attempt) {
                    ++solution.attempts;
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
                    if (level_builder.build(k, sig.data(), g, false, seeds_ptr)) {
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
