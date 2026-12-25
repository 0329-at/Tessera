#ifndef TESSERA_ADAPTIVE_MAP_HPP
#define TESSERA_ADAPTIVE_MAP_HPP

#include <tessera/detail/search.hpp>
#include <tessera/detail/builder.hpp>
#include <variant>

namespace tessera {
namespace detail {
template <class Key, class Value, std::size_t N>
struct entry_key_view {
    using key_type = Key;
    static constexpr std::size_t size = N;
    static constexpr bool is_string = std::same_as<Key, std::string_view> || std::same_as<Key, std::string>;
    const std::array<std::pair<Key, Value>, N>& entries;
    constexpr decltype(auto) operator[](std::size_t i) const {
        if constexpr (is_string) return std::string_view{entries[i].first};
        else return (entries[i].first);
    }
};
}

// Ordinary arguments can choose the layout during constant evaluation while
// the resulting type and its storage capacity depend only on Key, Value and N.
template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>, build_options Options = {}>
class adaptive_map {
    using id = detail::source_id<N>;
    static constexpr bool standard_policy = std::same_as<Hash, default_hash<Key>> &&
        std::same_as<Equal, std::equal_to<>>;
    static constexpr bool searchable = standard_policy && (std::integral<Key> ||
        std::is_enum_v<Key> || std::same_as<Key, std::string_view> || std::same_as<Key, std::string>);
    static constexpr bool numeric = std::integral<Key> || std::is_enum_v<Key>;
    static constexpr std::size_t capacity = N > 1 && searchable ?
        (N <= 256 ? std::bit_ceil(N * 16) :
         (numeric && N <= 4096 ? std::bit_ceil(N * 2) : 0)) : 0;
    struct fallback_state {
        detail::phastr_layout_state<N> layout{};
        std::array<id, N> sources{};
    };
    using fast_state = std::array<id, capacity>;
    struct lookup_state {
        detail::search_description description{};
        std::variant<fast_state, fallback_state> data{};
    };
    std::array<std::pair<Key, Value>, N> entries_;
    lookup_state state_{};

    consteval void build() {
        if (sizeof(lookup_state) > Options.max_table_bytes)
            throw construction_error{"Tessera lookup metadata exceeds max_table_bytes"};
        auto& d = state_.description;
        if constexpr (N == 0) {
            if (sizeof(lookup_state) > Options.max_table_bytes)
                throw construction_error{"Tessera lookup metadata exceeds max_table_bytes"};
            return;
        }
        else if constexpr (N == 1) { d.algorithm = backend::singleton; d.slots = 1; }
        else {
            if constexpr (capacity != 0) {
                constexpr auto limited = [] {
                    auto result = Options;
                    result.max_table_bytes = std::min(result.max_table_bytes, capacity * sizeof(id));
                    return result;
                }();
                d = detail::search_keys<limited>(detail::entry_key_view<Key, Value, N>{entries_});
            } else { d.algorithm = backend::phastr; d.slots = N; }
            if (d.algorithm == backend::phastr) {
                const auto solved = detail::phastr_build<Key, Hash, Equal, N>(
                    [this](std::size_t i) -> const Key& { return entries_[i].first; },
                    Options.phastr_attempt_budget);
                d.fallback_attempts = solved.attempts;
                auto& fallback = state_.data.template emplace<1>();
                fallback.layout = solved.layout;
                for (std::size_t i = 0; i < N; ++i)
                    fallback.sources[i] = static_cast<id>(solved.slot_sources[i]);
            } else if constexpr (capacity != 0) {
                auto& slots = std::get<0>(state_.data);
                slots.fill(static_cast<id>(N));
                for (std::size_t i = 0; i < N; ++i) {
                    std::size_t slot = 0;
                    if (d.algorithm == backend::direct) {
                        if constexpr (std::integral<Key> || std::is_enum_v<Key>)
                            slot = detail::numeric_code(entries_[i].first) - d.minimum;
                    } else {
                        std::uint64_t signature = 0;
                        if constexpr (detail::entry_key_view<Key, Value, N>::is_string)
                            signature = d.algorithm == backend::selected_bytes ?
                                detail::sampled_signature(entries_[i].first, d) : detail::hash_bytes(entries_[i].first);
                        else signature = detail::numeric_code(entries_[i].first);
                        slot = detail::search_slot(signature, d.seed, d.slots);
                    }
                    slots[slot] = static_cast<id>(i);
                }
            }
        }
        if (sizeof(lookup_state) > Options.max_table_bytes)
            throw construction_error{"Tessera lookup metadata exceeds max_table_bytes"};
    }

    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr std::size_t candidate(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (N == 0) return N;
        else if constexpr (N == 1) return 0;
        else {
            const auto& d = state_.description;
            if constexpr (capacity != 0) {
                if constexpr (std::integral<Key> || std::is_enum_v<Key>) {
                    if (d.algorithm == backend::direct) {
                        const auto slot = detail::numeric_code(query) - d.minimum;
                        if (slot >= d.slots) return N;
                        return d.identity_direct ? slot : std::get<0>(state_.data)[slot];
                    }
                }
                if (d.algorithm != backend::phastr) {
                    std::uint64_t signature = 0;
                    if constexpr (detail::entry_key_view<Key, Value, N>::is_string)
                        signature = d.algorithm == backend::selected_bytes ?
                            detail::sampled_signature(std::string_view{query}, d) : detail::hash_bytes(query);
                    else signature = detail::numeric_code(query);
                    return std::get<0>(state_.data)[detail::search_slot(signature, d.seed, d.slots)];
                }
            }
            const auto& fallback = std::get<1>(state_.data);
            const auto slot = detail::phastr_slot_for_hash(fallback.layout, detail::table_hash<Hash, Key>(query));
            return slot < N ? fallback.sources[slot] : N;
        }
    }
    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr std::size_t find_index(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (standard_policy && detail::entry_key_view<Key, Value, N>::is_string) {
            // Normalize transparent queries once. A user conversion may be
            // stateful or throw, and must not be repeated by the fast paths.
            const std::string_view text = query;
            if constexpr (capacity != 0)
                if (detail::reject_string(text, state_.description)) return N;
            const auto source = candidate(text);
            if (source == N) return N;
            return detail::keys_equal<Key, Equal>(entries_[source].first, text) ? source : N;
        } else {
            const auto source = candidate(query);
            if (source == N) return N;
            if constexpr (capacity != 0 && (std::integral<Key> || std::is_enum_v<Key>))
                if (state_.description.algorithm == backend::direct) return source;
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

    consteval explicit adaptive_map(std::array<value_type, N> entries)
        : entries_(std::move(entries)) { build(); }
    constexpr size_type size() const noexcept { return N; }
    constexpr bool empty() const noexcept { return N == 0; }
    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    constexpr const_iterator cbegin() const noexcept { return begin(); }
    constexpr const_iterator cend() const noexcept { return end(); }
    constexpr build_report report() const noexcept {
        const auto& d = state_.description;
        return {d.algorithm, N, d.slots, sizeof(lookup_state), d.attempts, d.position_count,
                d.feature_work, d.fallback_attempts};
    }
    template <class Query> requires safe_query<Key, Query, Hash, Equal>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator find(const Query& query) const
        noexcept(detail::nothrow_lookup<Key, Query, Hash, Equal>) {
        if constexpr (N == 0) return end();
        else return begin() + static_cast<std::ptrdiff_t>(find_index(query));
    }
    template <class Query> requires safe_query<Key, Query, Hash, Equal>
    constexpr bool contains(const Query& query) const noexcept(noexcept(find(query))) { return find(query) != end(); }
    template <class Query> requires safe_query<Key, Query, Hash, Equal>
    constexpr size_type count(const Query& query) const noexcept(noexcept(find(query))) { return contains(query) ? 1 : 0; }
    template <class Query> requires safe_query<Key, Query, Hash, Equal>
    constexpr const Value& at(const Query& query) const {
        const auto found = find(query);
        if (found == end()) throw out_of_range{"tessera::adaptive_map::at key not found"};
        return found->second;
    }
    // Precondition: the query is a member of this map.
    template <class Query> requires safe_query<Key, Query, Hash, Equal>
    constexpr const Value& value_assume_present(const Query& query) const noexcept(noexcept(find(query))) {
        return entries_[candidate(query)].second;
    }
    consteval bool verify() const {
        for (std::size_t i = 0; i < N; ++i)
            if (find_index(entries_[i].first) != i) return false;
        return true;
    }
    friend constexpr bool operator==(const adaptive_map& a, const adaptive_map& b)
        requires requires(const Value& x, const Value& y) { { x == y } -> std::convertible_to<bool>; } {
        for (const auto& [key, value] : a) {
            const auto found = b.find(key);
            if (found == b.end() || !(found->second == value)) return false;
        }
        return true;
    }
};

template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>, build_options Options = {}>
consteval auto make_map(std::array<std::pair<Key, Value>, N> entries) {
    return adaptive_map<Key, Value, N, Hash, Equal, Options>{std::move(entries)};
}
template <class Key, class Value, std::size_t N, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>, build_options Options = {}>
consteval auto make_map(const std::pair<Key, Value> (&entries)[N]) {
    return make_map<Key, Value, N, Hash, Equal, Options>(
        detail::copy_items<Key, Value, N>(entries, std::make_index_sequence<N>{}));
}
template <class Key, class Value, class Hash = default_hash<Key>,
          class Equal = std::equal_to<>, build_options Options = {}>
consteval auto make_map() {
    return make_map<Key, Value, 0, Hash, Equal, Options>(std::array<std::pair<Key, Value>, 0>{});
}

} // namespace tessera
#endif
