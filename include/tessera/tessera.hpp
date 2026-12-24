#ifndef TESSERA_TESSERA_HPP
#define TESSERA_TESSERA_HPP

// Tessera: a constexpr, read-only minimal-perfect-hash map built entirely in
// constant evaluation.  For a fixed key set, make_map runs the CHD construction
// (hash, displace, compress) and stores only its result: one displacement pair
// per bucket.  A lookup hashes the key once, multiplies by the table's seed,
// reads one bucket word and turns that pair into a slot, then verifies the
// complete key.  There is no probe loop, no empty slot and no rank array.
//
// This header is the single entry point; the pieces live in tessera/detail/.

#include <tessera/detail/builder.hpp>
#include <tessera/detail/config.hpp>
#include <tessera/detail/hash.hpp>
#include <tessera/detail/layout.hpp>
#include <tessera/detail/policy.hpp>
#include <tessera/detail/solver.hpp>
#include <tessera/exceptions.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

namespace tessera {

namespace detail {
struct map_builder;

// Default bucket count: the power of two nearest to N / 3, so a bucket holds
// about three keys.  The power of two matters on the lookup path: selecting a
// bucket is then a shift, where any other count costs a fast-range multiply.
// Fewer buckets means less metadata; more buckets means an easier compile-time
// search.  Ties round down, towards more buckets.
constexpr std::size_t default_bucket_count(std::size_t slots) noexcept {
    if (slots == 0) return 0;
    const std::size_t target = slots / 3;
    if (target == 0) return 1;
    std::size_t low = 1;
    while (low * 2 <= target) low *= 2;
    const std::size_t high = low * 2;
    return (high - target < target - low) ? high : low;
}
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
/// Buckets is the number of displacement pairs the table stores, and with it the
/// metadata size.  It defaults to the power of two nearest N / 3, so a bucket
/// holds about three keys.  A power of two turns bucket selection into a shift;
/// any other count costs a fast-range multiply on the lookup path.  Fewer
/// buckets shrinks the metadata and makes the compile-time search harder.
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
class constexpr_map {
    static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
    static_assert(Buckets < (std::numeric_limits<std::uint32_t>::max)());
    static_assert(N == 0 || Buckets >= 1,
                  "a non-empty map needs at least one bucket");
    static_assert(std::default_initializable<Hash>,
                  "Hash must be default constructible");
    static_assert(std::default_initializable<KeyEqual>,
                  "KeyEqual must be default constructible");
    using bucket_word_type = typename detail::bucket_word_layout<N>::type;

    std::array<std::pair<Key, Value>, N> entries_;
    std::array<bucket_word_type, Buckets> bucket_words_;
    std::uint64_t seed_ = 0;

    constexpr constexpr_map(std::array<std::pair<Key, Value>, N> entries,
                           std::array<bucket_word_type, Buckets> bucket_words,
                           std::uint64_t seed)
        noexcept(std::is_nothrow_move_constructible_v<std::pair<Key, Value>>)
        : entries_(std::move(entries)),
          bucket_words_(std::move(bucket_words)),
          seed_(seed) {}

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

    /// Number of buckets, i.e. of bucket words the table stores.
    static constexpr size_type bucket_count = Buckets;

    /// Bytes of metadata: the bucket words plus the seed.  The entries
    /// themselves are N * sizeof(value_type).
    static constexpr size_type metadata_bytes =
        Buckets * sizeof(bucket_word_type) + sizeof(std::uint64_t);

    /// Metadata in bits per key, 0 for an empty map.
    static constexpr double metadata_bits_per_key() noexcept {
        return N == 0 ? 0.0
                      : static_cast<double>(metadata_bytes * 8) /
                            static_cast<double>(N);
    }

    /// A fingerprint of the solved layout: the seed, the bucket words and the
    /// keys in slot order.  Equal key sets built by the same implementation
    /// agree; a different layout does not.  Constant-evaluable, so it can pin
    /// a layout down in a static_assert.
    constexpr std::uint64_t digest() const noexcept {
        std::uint64_t state = 1469598103934665603ULL;
        const auto mix = [&state](std::uint64_t value) noexcept {
            state ^= value;
            state *= 1099511628211ULL;
        };
        mix(seed_);
        for (const auto word : bucket_words_) mix(static_cast<std::uint64_t>(word));
        for (const auto& entry : entries_) mix(detail::table_hash<Hash, Key>(entry.first));
        return state;
    }

    /// Re-checks the solved layout: every stored key is found, and each at its
    /// own slot.  consteval, so it can only ever run at compile time; use it
    /// as static_assert(table.verify()) on tables that matter.
    consteval bool verify() const {
        std::array<bool, N> seen{};
        for (const auto& entry : entries_) {
            const size_type index = find_index(entry.first);
            if (index == N || seen[index]) return false;
            seen[index] = true;
        }
        return true;
    }

    constexpr size_type size() const noexcept { return N; }
    constexpr bool empty() const noexcept { return N == 0; }

    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    constexpr const_iterator cbegin() const noexcept { return entries_.cbegin(); }
    constexpr const_iterator cend() const noexcept { return entries_.cend(); }

    // Equality compares the key/value mapping, not slot order.  It is available
    // when Value itself is equality-comparable.
    friend constexpr bool operator==(const constexpr_map& lhs, const constexpr_map& rhs)
        requires requires(const Value& a, const Value& b) {
            { static_cast<bool>(a == b) };
        } {
        for (const auto& entry : lhs.entries_) {
            const auto match = rhs.find(entry.first);
            if (match == rhs.end() || !static_cast<bool>(match->second == entry.second)) {
                return false;
            }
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
        if (index == N) {
            throw out_of_range{"tessera::constexpr_map::at: key not found"};
        }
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
            const std::uint64_t hash = detail::table_hash<Hash, Key>(query);
            const std::uint64_t mixed = hash * seed_;
            using word_layout = detail::bucket_word_layout<N>;
            const detail::split_hash split = detail::split_table_hash<N, Buckets>(mixed);
            const std::uint64_t word = bucket_words_[split.bucket];
            const std::uint64_t offset = word & word_layout::offset_mask;
            const std::uint64_t multiplier =
                (word >> word_layout::offset_bits) & word_layout::multiplier_mask;
            // The offset rides inside the reduction: the 32-bit wrap-around
            // does the modulus, so there is no conditional subtract.
            const std::size_t slot = detail::reduce_to_range<N>(
                static_cast<std::uint32_t>(split.f1 * static_cast<std::uint32_t>(multiplier) +
                                           split.f2 +
                                           static_cast<std::uint32_t>(offset << word_layout::offset_shift)));
            const size_type index = static_cast<size_type>(slot);
            if (!detail::keys_equal<Key, KeyEqual>(entries_[index].first, query)) {
                return N;
            }
            return index;
        }
    }

    static_assert(safe_query<Key, Key, Hash, KeyEqual>,
                  "Key must be usable with Hash and KeyEqual");
};

namespace detail {

struct map_builder {
    template <class Key, class Value, std::size_t N, class Hash, class KeyEqual,
              std::size_t Buckets>
    static constexpr auto build(std::array<std::pair<Key, Value>, N> entries) {
        auto layout = build_layout<Key, Hash, KeyEqual, N, Buckets>(
            [&entries](std::size_t i) -> const Key& { return entries[i].first; });
        permute_items(entries, layout.ranked_sources);
        return constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets>{
            std::move(entries), std::move(layout.bucket_words), layout.seed};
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
///   constexpr auto compact = tessera::make_map<std::string_view, double, 3,
///                                              MyHash, MyEqual, 1>(items);
///
/// A braced list cannot deduce N, so build the std::array first (for example
/// with std::to_array).  Everything is solved at compile time: make_map is
/// consteval and has no runtime counterpart.  Use a C array overload for a C
/// array of std::pair entries; make_map<Key, Value>() builds the empty map.
template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
consteval auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets> {
    return detail::map_builder::build<Key, Value, N, Hash, KeyEqual, Buckets>(
        std::move(items));
}

template <class Key, class Value, std::size_t N,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = detail::default_bucket_count(N)>
consteval auto make_map(const std::pair<Key, Value> (&items)[N])
    -> constexpr_map<Key, Value, N, Hash, KeyEqual, Buckets> {
    return detail::map_builder::build<Key, Value, N, Hash, KeyEqual, Buckets>(
        detail::copy_items<Key, Value, N>(items, std::make_index_sequence<N>{}));
}

template <class Key, class Value,
          class Hash = default_hash<Key>, class KeyEqual = std::equal_to<>,
          std::size_t Buckets = 0>
consteval auto make_map() -> constexpr_map<Key, Value, 0, Hash, KeyEqual, Buckets> {
    return detail::map_builder::build<Key, Value, 0, Hash, KeyEqual, Buckets>(
        std::array<std::pair<Key, Value>, 0>{});
}

} // namespace tessera

#endif // TESSERA_TESSERA_HPP
