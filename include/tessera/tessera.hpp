#ifndef TESSERA_TESSERA_HPP
#define TESSERA_TESSERA_HPP

// Tessera: a constexpr, read-only minimal-perfect-hash map built entirely in
// constant evaluation.
//
// For a fixed key set, make_map runs the PHastR construction (rotated layouts,
// Vigna, arXiv:2610.17833): keys hash to an odd number of buckets, each bucket
// has an 8-bit seed choosing one of four layouts and a rotation, and keys of
// buckets that could not be placed are bumped to smaller following levels.
// A lookup hashes the key once, reads one seed, computes a slot, and verifies
// the complete key.  There is no probe loop and no empty slot.
//
// This header is the single entry point; the pieces live in tessera/detail/.

#include <tessera/detail/builder.hpp>
#include <tessera/detail/config.hpp>
#include <tessera/detail/hash.hpp>
#include <tessera/detail/policy.hpp>
#include <tessera/detail/solver.hpp>
#include <tessera/exceptions.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <type_traits>
#include <utility>

namespace tessera {

namespace detail {
struct map_builder;
}

/// A compile-time-built minimal-perfect-hash map.
///
/// Build instances with tessera::make_map from a std::array (or C array) of
/// entries.  N is the exact number of entries, all Keys are unique, and the
/// stored layout is private.  The structure and values are immutable; lookup
/// never allocates.  Hash defaults to default_hash<Key>; KeyEqual defaults to
/// std::equal_to<> and may be replaced by a transparent comparator.  Both policy
/// types must be default constructible.  A std::string_view key does not own its
/// text: the referenced characters must outlive the map.
///
/// The layout is the PHastR bucketed placement: the first level has 8-bit
/// seeds and four layouts per bucket; buckets that cannot be placed get seed
/// zero and their keys are bumped to a smaller following level.  The first
/// level uses exactly N slots, and the slots of the following levels are
/// remapped to the holes it leaves.  The number of levels, their geometry and
/// the touched metadata are all solved at compile time.
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
class constexpr_map {
    using layout_type = detail::phastr_layout_state<N>;

    std::array<std::pair<Key, Value>, N> entries_;
    layout_type layout_{};

    constexpr constexpr_map(std::array<std::pair<Key, Value>, N> entries,
                            layout_type layout)
        noexcept(std::is_nothrow_move_constructible_v<std::pair<Key, Value>>)
        : entries_(std::move(entries)), layout_(std::move(layout)) {}

    friend struct detail::map_builder;

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = std::pair<Key, Value>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEqual;
    using const_reference = const value_type&;
    using const_iterator = typename std::array<value_type, N>::const_iterator;
    using iterator = const_iterator;

    /// Bytes of the metadata kept in the object (entries excluded).  The
    /// following-level seed and remap arrays reserve some slack for a given N;
    /// that reserved space is included.
    static constexpr size_type metadata_bytes = sizeof(layout_type);

    static constexpr double metadata_bits_per_key() noexcept {
        return N == 0 ? 0.0
                      : static_cast<double>(metadata_bytes * 8) / static_cast<double>(N);
    }

    /// A fingerprint of the solved layout and the key order in slot space.
    constexpr std::uint64_t digest() const noexcept {
        std::uint64_t state = 1469598103934665603ULL;
        const auto mix = [&state](std::uint64_t value) noexcept {
            state ^= value;
            state *= 1099511628211ULL;
        };
        const auto mix_geometry = [&mix](const detail::phastr_geometry& geometry) noexcept {
            mix(geometry.buckets);
            mix(geometry.num_slices);
            mix(geometry.l_mask);
            mix(geometry.scale);
        };
        mix_geometry(layout_.first_geometry);
        mix(layout_.level_count);
        for (const auto seed : layout_.first_seeds) mix(seed);
        for (std::uint32_t i = 0; i < layout_.extra_seed_used; ++i)
            mix(layout_.extra_seeds[i]);
        for (std::uint32_t i = 0; i < layout_.level_count; ++i) {
            const detail::phastr_level_params& p = layout_.levels[i];
            mix_geometry(p.geometry);
            mix(p.offset);
            mix(p.first_seed);
            mix(p.salt);
        }
        for (std::uint32_t i = 0; i < layout_.remap_size; ++i) mix(layout_.remap[i]);
        for (const auto& entry : entries_) mix(detail::table_hash<Hash, Key>(entry.first));
        return state;
    }

    /// Replays every lookup in constant evaluation and checks that the slots
    /// form a permutation.  Use static_assert(table.verify()).
    consteval bool verify() const {
        if constexpr (N == 0) {
            return true;
        } else {
            std::array<bool, N> seen{};
            for (const auto& entry : entries_) {
                const size_type index = find_index(entry.first);
                if (index == N || seen[index]) return false;
                seen[index] = true;
            }
            return true;
        }
    }

    constexpr size_type size() const noexcept { return N; }
    constexpr bool empty() const noexcept { return N == 0; }
    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    constexpr const_iterator cbegin() const noexcept { return entries_.cbegin(); }
    constexpr const_iterator cend() const noexcept { return entries_.cend(); }

    friend constexpr bool operator==(const constexpr_map& lhs, const constexpr_map& rhs)
        requires requires(const Value& a, const Value& b) {
            { static_cast<bool>(a == b) };
        }
    {
        for (const auto& entry : lhs.entries_) {
            const auto match = rhs.find(entry.first);
            if (match == rhs.end() || !static_cast<bool>(match->second == entry.second))
                return false;
        }
        return true;
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, KeyEqual>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator find(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, KeyEqual>) {
        return entries_.begin() + static_cast<difference_type>(find_index(query));
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, KeyEqual>
    TESSERA_DETAIL_FORCE_INLINE constexpr bool contains(const Query& query) const
        noexcept(noexcept(find(query))) {
        return find(query) != end();
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, KeyEqual>
    TESSERA_DETAIL_FORCE_INLINE constexpr size_type count(const Query& query) const
        noexcept(noexcept(find(query))) {
        return contains(query) ? size_type{1} : size_type{0};
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, KeyEqual>
    constexpr const Value& at(const Query& query) const {
        const size_type index = find_index(query);
        if (index == N)
            throw out_of_range{"tessera::constexpr_map::at: key not found"};
        return entries_[index].second;
    }

private:
    template <class Query>
        requires safe_query<Key, Query, Hash, KeyEqual>
    TESSERA_DETAIL_FORCE_INLINE constexpr size_type
    find_index(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, KeyEqual>) {
        if constexpr (N == 0) {
            return N;
        } else {
            const std::uint64_t first = detail::table_hash<Hash, Key>(query);
            const size_type index = detail::phastr_slot_for_hash(layout_, first);
            if (index >= N) return N;
            if (!detail::keys_equal<Key, KeyEqual>(entries_[index].first, query)) return N;
            return index;
        }
    }

    static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
    static_assert(std::default_initializable<Hash>,
                  "Hash must be default constructible");
    static_assert(std::default_initializable<KeyEqual>,
                  "KeyEqual must be default constructible");
    static_assert(safe_query<Key, Key, Hash, KeyEqual>,
                  "Key must be usable with Hash and KeyEqual");
};

namespace detail {

struct map_builder {
    template <class Key, class Value, std::size_t N, class Hash, class KeyEqual>
    static constexpr auto build(std::array<std::pair<Key, Value>, N> entries) {
        phastr_solution<N> solution = phastr_build<Key, Hash, KeyEqual, N>(
            [&entries](std::size_t i) -> const Key& { return entries[i].first; });
        if constexpr (std::is_move_assignable_v<std::pair<Key, Value>>) {
            permute_items(entries, solution.slot_sources);
            return constexpr_map<Key, Value, N, Hash, KeyEqual>{
                std::move(entries), std::move(solution.layout)};
        } else {
            auto permuted = reorder_items(entries, solution.slot_sources,
                                          std::make_index_sequence<N>{});
            return constexpr_map<Key, Value, N, Hash, KeyEqual>{
                std::move(permuted), std::move(solution.layout)};
        }
    }
};

} // namespace detail

/// Build a constexpr_map during constant evaluation.
///
///   constexpr auto items = std::to_array<std::pair<std::string_view, double>>({
///       {"Fe", 55.845}, {"Au", 196.97}, {"Cu", 63.546}});
///   constexpr auto mass = tessera::make_map(items);
///   constexpr auto table = tessera::make_map<std::string_view, double, 3,
///                                            MyHash, MyEqual>(items);
///
/// A braced list cannot deduce N, so build the std::array first (for example
/// with std::to_array).  Everything is solved at compile time: make_map is
/// consteval and has no runtime counterpart.  Use a C array overload for a C
/// array of std::pair entries; make_map<Key, Value>() builds the empty map.
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> constexpr_map<Key, Value, N, Hash, KeyEqual> {
    return detail::map_builder::build<Key, Value, N, Hash, KeyEqual>(std::move(items));
}

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map(const std::pair<Key, Value> (&items)[N])
    -> constexpr_map<Key, Value, N, Hash, KeyEqual> {
    return detail::map_builder::build<Key, Value, N, Hash, KeyEqual>(
        detail::copy_items<Key, Value, N>(items, std::make_index_sequence<N>{}));
}

template <class Key, class Value,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>>
consteval auto make_map() -> constexpr_map<Key, Value, 0, Hash, KeyEqual> {
    return detail::map_builder::build<Key, Value, 0, Hash, KeyEqual>(
        std::array<std::pair<Key, Value>, 0>{});
}

} // namespace tessera

#endif // TESSERA_TESSERA_HPP
