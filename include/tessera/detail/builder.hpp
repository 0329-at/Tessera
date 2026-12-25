#ifndef TESSERA_DETAIL_BUILDER_HPP
#define TESSERA_DETAIL_BUILDER_HPP

// Entry-array plumbing for make_map: copying a C array of entries and applying
// the solver's slot permutation.

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace tessera::detail {

// Copy a C array of entries into a std::array.  A pack expansion is the only
// way to build that array without requiring a default constructor.
template <class Key, class Value, std::size_t N, std::size_t... I>
constexpr std::array<std::pair<Key, Value>, N>
copy_items(const std::pair<Key, Value>* items, std::index_sequence<I...>) {
    return std::array<std::pair<Key, Value>, N>{items[I]...};
}

template <class Key, class Value, std::size_t N, std::size_t... I>
constexpr std::array<std::pair<Key, Value>, N>
reorder_items(std::array<std::pair<Key, Value>, N>& items,
              const std::array<std::uint32_t, N>& order,
              std::index_sequence<I...>) {
    return std::array<std::pair<Key, Value>, N>{std::move(items[order[I]])...};
}

// Rearrange items in place so that slot i holds the entry currently at
// order[i].  One cycle at a time needs neither a second N-element array nor an
// N-way pack expansion, both of which are expensive to instantiate and to
// evaluate for large tables.  Entries that are not move-assignable are rebuilt
// by reorder_items instead; map_builder dispatches between the two paths.
template <class Key, class Value, std::size_t N>
constexpr void permute_items(std::array<std::pair<Key, Value>, N>& items,
                             const std::array<std::uint32_t, N>& order) {
    static_assert(std::is_move_assignable_v<std::pair<Key, Value>>);
    std::array<bool, N> done{};
    for (std::size_t start = 0; start < N; ++start) {
        if (done[start]) continue;
        const std::size_t next = order[start];
        if (next == start) {
            done[start] = true;
            continue;
        }
        std::pair<Key, Value> carried = std::move(items[start]);
        std::size_t position = start;
        while (true) {
            done[position] = true;
            const std::size_t source = order[position];
            if (source == start) {
                items[position] = std::move(carried);
                break;
            }
            items[position] = std::move(items[source]);
            position = source;
        }
    }
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_BUILDER_HPP
