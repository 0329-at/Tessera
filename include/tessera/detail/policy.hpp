#ifndef TESSERA_DETAIL_POLICY_HPP
#define TESSERA_DETAIL_POLICY_HPP

// Hash and equality policies, the query-safety concept, and the two lookup
// helpers that sit between the policies and the table.

#include <tessera/detail/config.hpp>
#include <tessera/detail/hash.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>

namespace tessera {

// Default hash protocol.  Strings use the small-string-aware 64-bit hash above,
// which is already well mixed; integral and enum values are identity and are
// normalized by the table; other keys fall back to std::hash.  A custom Hash
// template argument must be default constructible and constexpr-invocable with
// a Key.  It may define
//   static constexpr bool is_avalanching = true;
// when its result is already well mixed (at least 64 bits); the table then
// uses it as the signature directly.  Without the flag the table runs the
// result through SplitMix64's finalizer.  Specialize tessera::default_hash to
// customize hashing for one key type.
template <class T>
struct default_hash {
    static constexpr bool is_avalanching = false;
    constexpr std::uint64_t operator()(const T& value) const
        noexcept(noexcept(std::hash<T>{}(value)))
        requires requires(const T& key) {
            { std::hash<T>{}(key) } -> std::convertible_to<std::size_t>;
        }
    {
        return static_cast<std::uint64_t>(std::hash<T>{}(value));
    }
};

template <class T>
    requires (std::integral<T> && sizeof(T) <= sizeof(std::uint64_t))
struct default_hash<T> {
    // Integer hashing returns the raw value; the table's finalizer supplies
    // the full-width mixing step.
    static constexpr bool is_avalanching = false;
    constexpr std::uint64_t operator()(T value) const noexcept {
        return static_cast<std::uint64_t>(value);
    }
};

template <class E>
    requires (std::is_enum_v<E> && sizeof(E) <= sizeof(std::uint64_t))
struct default_hash<E> {
    static constexpr bool is_avalanching = false;
    constexpr std::uint64_t operator()(E value) const noexcept {
        return default_hash<std::underlying_type_t<E>>{}(static_cast<std::underlying_type_t<E>>(value));
    }
};

// Wider numeric keys have no usable default hash.
template <class T>
    requires ((std::integral<T> || std::is_enum_v<T>) && sizeof(T) > sizeof(std::uint64_t))
struct default_hash<T> {};

// Marked as already avalanching: hash_bytes is well mixed and becomes the
// table signature directly.
template <>
struct default_hash<std::string_view> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        return detail::hash_bytes(text);
    }
};

// Accepts a view so a std::string-keyed table can be looked up with a
// string_view, a string literal or a const char*.
template <>
struct default_hash<std::string> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        return detail::hash_bytes(text);
    }
};

// A lookup accepts the Key itself.  Transparent queries are restricted:
// arithmetic and enum keys accept no other type (an implicit widening or
// narrowing conversion would hash one value and compare another), while
// non-arithmetic keys may accept any Query that Hash and KeyEqual can handle.
// With the default policy, a std::string_view key accepts any query convertible
// to std::string_view; a std::string key accepts string literals, const char*,
// std::string_view, and std::string.
// Nothrow is a property of a particular Query (used for conditional noexcept),
// not a requirement for accepting it.
template <class Key, class Query, class Hash = default_hash<Key>,
          class KeyEqual = std::equal_to<>>
concept safe_query =
    requires(const Query& query, const Key& key) {
        { std::invoke(Hash{}, query) } -> std::convertible_to<std::uint64_t>;
        { std::invoke(KeyEqual{}, key, query) } -> std::convertible_to<bool>;
    } &&
    (std::same_as<Key, std::remove_cvref_t<Query>> ||
     !(std::is_arithmetic_v<Key> || std::is_enum_v<Key>));

namespace detail {

// True when a lookup through this Query can promise not to throw.
template <class Key, class Query, class Hash, class KeyEqual>
concept nothrow_lookup =
    safe_query<Key, Query, Hash, KeyEqual> &&
    std::is_nothrow_invocable_v<Hash, const Query&> &&
    std::is_nothrow_invocable_v<KeyEqual, const Key&, const Query&>;

// Fast equality path used only with the default std::equal_to<>.  It compares
// through string_view::compare, whose three-way result needs extra range
// normalization even when the only question is equality.  For short views the
// first and last words cover every byte, so a hit needs no memcmp call.  This
// is exactly the byte coverage used by hash_bytes: no sampled equality is
// allowed (an embedded NUL or a differing middle byte must still be found).
// A user-supplied KeyEqual is always called as-is.
template <class Key, class KeyEqual, class Query>
TESSERA_DETAIL_FORCE_INLINE constexpr bool keys_equal(const Key& key, const Query& query)
    noexcept(std::is_nothrow_invocable_v<KeyEqual, const Key&, const Query&>) {
    constexpr bool fast_string =
        std::same_as<KeyEqual, std::equal_to<>> &&
        (std::same_as<Key, std::string_view> || std::same_as<Key, std::string>) &&
        std::convertible_to<const Query&, std::string_view> &&
        // A throwing conversion must go through KeyEqual unchanged rather
        // than break the noexcept promise of this fast path.
        std::is_nothrow_convertible_v<const Query&, std::string_view>;
    if constexpr (fast_string) {
        const std::string_view lhs = key;
        const std::string_view rhs = query;
        const std::size_t size = lhs.size();
        if (size != rhs.size()) return false;
        if (size > 16) {
            // Inline 64-bit block comparison covers the first and last 16
            // bytes without a call; for keys up to 32 bytes that is all of
            // them.  For 33..60 bytes the interior is only 1..28 bytes and the
            // memcmp call costs more than a few inline loads, so it stays
            // inline as well.  Longer keys use the vectorized memcmp for the
            // interior at run time, and the inline loop during constant
            // evaluation.
            if (load_le64(lhs, 0) != load_le64(rhs, 0) ||
                load_le64(lhs, 8) != load_le64(rhs, 8))
                return false;
            if (load_le64(lhs, size - 16) != load_le64(rhs, size - 16) ||
                load_le64(lhs, size - 8) != load_le64(rhs, size - 8))
                return false;
            if (size <= 32) return true;
            if (!std::is_constant_evaluated() && size > 60)
                return std::memcmp(lhs.data() + 16, rhs.data() + 16, size - 32) == 0;
            std::size_t offset = 16;
            for (; offset + 8 <= size - 16; offset += 8)
                if (load_le64(lhs, offset) != load_le64(rhs, offset)) return false;
            return load_le64(lhs, size - 24) == load_le64(rhs, size - 24);
        }
        if (size >= 8) {
            if (load_le64(lhs, 0) != load_le64(rhs, 0)) return false;
            return size == 8 || load_le64(lhs, size - 8) == load_le64(rhs, size - 8);
        }
        if (size >= 4) {
            return load_le32(lhs, 0) == load_le32(rhs, 0) &&
                   load_le32(lhs, size - 4) == load_le32(rhs, size - 4);
        }
        if (size == 0) return true;
        return lhs[0] == rhs[0] && lhs[size / 2] == rhs[size / 2] &&
               lhs[size - 1] == rhs[size - 1];
    } else {
        return std::invoke(KeyEqual{}, key, query);
    }
}

// A custom hasher opts out of the table finalizer by exposing either
//   static constexpr bool is_avalanching = true;
// or a nested is_avalanching type tag.  Absence means one SplitMix64
// finalizer step.
template <class Hash>
inline constexpr bool hash_is_avalanching_v = []() constexpr {
    if constexpr (requires { typename Hash::is_avalanching; }) {
        return true;
    } else if constexpr (requires { static_cast<bool>(Hash::is_avalanching); }) {
        return static_cast<bool>(Hash::is_avalanching);
    } else {
        return false;
    }
}();

// Hash a Key or a compatible query through the table's Hash policy.  Hashes
// marked avalanching (with a 64-bit result for the Key) become the signature
// directly; every other result gets one SplitMix64 finalizer step.
template <class Hash, class Key, class Query>
constexpr std::uint64_t table_hash(const Query& query)
    noexcept(std::is_nothrow_invocable_v<Hash, const Query&>) {
    const std::uint64_t raw = static_cast<std::uint64_t>(std::invoke(Hash{}, query));
    using raw_type = std::invoke_result_t<Hash, const Query&>;
    using key_raw_type = std::invoke_result_t<Hash, const Key&>;
    constexpr bool already_mixed =
        hash_is_avalanching_v<Hash> && sizeof(key_raw_type) >= 8;
    static_assert(!already_mixed || sizeof(raw_type) >= 8,
                  "an is_avalanching hasher must return at least 64 bits for every accepted query");
    if constexpr (already_mixed) {
        return raw;
    } else {
        return mix64(raw);
    }
}

} // namespace detail

} // namespace tessera

#endif // TESSERA_DETAIL_POLICY_HPP
