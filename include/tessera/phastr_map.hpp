#ifndef TESSERA_PHASTR_MAP_HPP
#define TESSERA_PHASTR_MAP_HPP

#include <tessera/detail/policy.hpp>
#include <tessera/detail/solver.hpp>
#include <tessera/exceptions.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace tessera {

namespace detail {
// Copy a C array of entries without requiring a default constructor.
template <class Key, class Value, std::size_t N, std::size_t... I>
constexpr std::array<std::pair<Key, Value>, N>
copy_items(const std::pair<Key, Value>* items, std::index_sequence<I...>) {
    return std::array<std::pair<Key, Value>, N>{items[I]...};
}
} // namespace detail

/// A compile-time, read-only PHastR minimal-perfect-hash map.
///
/// Build instances with make_map. Every non-empty table uses the same
/// construction: keys hash into buckets, a bucket that can be placed gets an
/// 8-bit seed for one of four rotated layouts, and buckets that do not fit
/// bump their keys to a following level whose slots are remapped into the
/// holes left by the first level. Lookup hashes the query once; a first-level
/// key reads one seed, while a bumped key checks the following levels for a
/// nonzero seed and then follows the remap. Hits are confirmed by a full key
/// comparison. There is no open-addressing probe loop and no empty slot.
template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>>
class phastr_map {
    using id = detail::phastr_index_type<N>;
    struct lookup_state {
        detail::phastr_layout_state<N> layout;
        // Declaration index of each first-level slot; build() writes every
        // entry, so the array is not zero-initialized.
        std::array<id, N> sources;
    };

    std::array<std::pair<Key, Value>, N> entries_;
    lookup_state lookup_;

    static constexpr bool string_key =
        std::same_as<Key, std::string_view> || std::same_as<Key, std::string>;
    static constexpr bool default_policy =
        std::same_as<Hash, default_hash<Key>> && std::same_as<Equal, std::equal_to<>>;

    consteval void build() {
        if constexpr (N == 0) {
            lookup_.layout = detail::phastr_layout_state<N>{};
            return;
        } else {
            const value_type* const entries = entries_.data();
            const auto solved = detail::phastr_build<Key, Hash, Equal, N>(
                [entries](std::size_t i) -> const Key& { return entries[i].first; });
            lookup_.layout = solved.layout;
            id* const sources = lookup_.sources.data();
            const std::uint32_t* const solved_sources = solved.slot_sources.data();
            for (std::size_t i = 0; i < N; ++i)
                sources[i] = static_cast<id>(solved_sources[i]);
        }
    }

    // Return the declaration index of the slot reached by query, or N when
    // no slot is assigned. The caller still has to verify the complete key.
    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr std::size_t source_for(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (N == 0) {
            return N;
        } else {
            const std::uint64_t hash = detail::table_hash<Hash, Key>(query);
            return detail::phastr_lookup_source(lookup_.layout, lookup_.sources.data(), hash);
        }
    }

    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr std::size_t find_index(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (N == 0) {
            return N;
        } else if constexpr (string_key && default_policy) {
            // Normalize a transparent query once: conversion may be stateful,
            // and the hash and equality steps must see the same view.
            const std::string_view text = query;
            const std::size_t source = source_for(text);
            if (source == N) return N;
            return detail::keys_equal<Key, Equal>(entries_[source].first, text) ? source : N;
        } else {
            const std::size_t source = source_for(query);
            if (source == N) return N;
            return detail::keys_equal<Key, Equal>(entries_[source].first, query) ? source : N;
        }
    }

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = std::pair<Key, Value>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using const_reference = const value_type&;
    using const_iterator = typename std::array<value_type, N>::const_iterator;
    using iterator = const_iterator;
    using hasher = Hash;
    using key_equal = Equal;

    consteval explicit phastr_map(std::array<value_type, N> entries)
        : entries_(std::move(entries)) {
        build();
    }

    constexpr size_type size() const noexcept { return N; }
    constexpr bool empty() const noexcept { return N == 0; }
    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    constexpr const_iterator cbegin() const noexcept { return begin(); }
    constexpr const_iterator cend() const noexcept { return end(); }

    template <class Query>
        requires safe_query<Key, Query, Hash, Equal>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator find(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (N == 0) return end();
        else return begin() + static_cast<difference_type>(find_index(query));
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, Equal>
    constexpr bool contains(const Query& query) const noexcept(noexcept(find(query))) {
        return find(query) != end();
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, Equal>
    constexpr size_type count(const Query& query) const noexcept(noexcept(find(query))) {
        return contains(query) ? 1 : 0;
    }

    template <class Query>
        requires safe_query<Key, Query, Hash, Equal>
    constexpr const Value& operator[](const Query& query) const {
        const auto found = find(query);
        if (found == end()) throw out_of_range{"tessera::phastr_map::operator[]: key not found"};
        return found->second;
    }

    friend constexpr bool operator==(const phastr_map& a, const phastr_map& b)
        requires requires(const Value& x, const Value& y) {
            { x == y } -> std::convertible_to<bool>;
        }
    {
        for (const auto& [key, value] : a) {
            const auto found = b.find(key);
            if (found == b.end() || !(found->second == value)) return false;
        }
        return true;
    }

    static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
    static_assert(std::default_initializable<Hash>, "Hash must be default constructible");
    static_assert(std::default_initializable<Equal>, "Equal must be default constructible");
    static_assert(safe_query<Key, Key, Hash, Equal>, "Key must be usable with Hash and Equal");
};

template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>>
consteval auto make_map(std::array<std::pair<Key, Value>, N> entries) {
    return phastr_map<Key, Value, N, Hash, Equal>{std::move(entries)};
}

template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>>
consteval auto make_map(const std::pair<Key, Value> (&entries)[N]) {
    return make_map<Key, Value, N, Hash, Equal>(
        detail::copy_items<Key, Value, N>(entries, std::make_index_sequence<N>{}));
}

template <class Key, class Value, class Hash = default_hash<Key>, class Equal = std::equal_to<>>
consteval auto make_map() {
    return make_map<Key, Value, 0, Hash, Equal>(std::array<std::pair<Key, Value>, 0>{});
}

} // namespace tessera
#endif
