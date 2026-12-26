#ifndef TESSERA_TESSERA_HPP
#define TESSERA_TESSERA_HPP

// Tessera: a compile-time, read-only PHastR minimal perfect hash map.
//
// This single public header contains the hash primitives, query policies,
// layout metadata, level placement, constant-evaluation solver and the public
// map API. Sections are ordered so that every definition precedes its first use.

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <meta>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// Inlining policy for the lookup path.  Tessera currently supports GCC only.
//
// The short-string hash and the key comparison are force-inlined into every
// lookup.  The medium/long string paths and their dispatcher are deliberately
// kept out of the per-lookup instruction stream: short-key lookups never take
// the medium path, so inlining it there would only grow the hot code.

#define TESSERA_DETAIL_FORCE_INLINE inline __attribute__((always_inline))
#define TESSERA_DETAIL_NOINLINE __attribute__((noinline))

// ---------------------------------------------------------------------------
// Exceptions
// ---------------------------------------------------------------------------

namespace tessera {

/// Thrown when a table cannot be built, for example because keys are duplicated.
/// Derives from std::logic_error so standard handlers can catch it.
class construction_error : public std::logic_error {
public:
    constexpr explicit construction_error(const char* message) : std::logic_error(message) {}
};

/// Thrown by operator[] when the requested key is absent.  Derives from
/// std::out_of_range so standard handlers can catch it.
class out_of_range : public std::out_of_range {
public:
    constexpr explicit out_of_range(const char* message) : std::out_of_range(message) {}
};

} // namespace tessera

// ---------------------------------------------------------------------------
// Hash primitives
// ---------------------------------------------------------------------------

// Hashing primitives: the 64-bit mixers, the portable 128-bit product, the
// XXH64 construction used for long keys and the small-string-aware dispatch
// that ordinary identifiers and phrases take.



namespace tessera::detail {

// SplitMix64's finalizer.  It is a bijection on 64-bit values and has good
// avalanche properties even for consecutive inputs.
constexpr std::uint64_t mix64(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}


__extension__ using uint128_t = unsigned __int128;

// MUM: xor the high and low halves of a full 64x64 -> 128-bit product.
// On x86-64 this is one `mul`; unlike a single multiply it mixes every input
// bit into both ends of the result.  The short-string hash and the solver
// feed both operands.
struct wide_product {
    std::uint64_t low;
    std::uint64_t high;
};

// constexpr 64x64 -> 128-bit product.  GCC evaluates this with one native
// multiplication, both at run time and during constant evaluation.
constexpr wide_product multiply_wide(std::uint64_t lhs, std::uint64_t rhs) noexcept {
    const uint128_t product = static_cast<uint128_t>(lhs) * rhs;
    return {static_cast<std::uint64_t>(product), static_cast<std::uint64_t>(product >> 64)};
}

constexpr std::uint64_t mum_pair(std::uint64_t lhs, std::uint64_t rhs) noexcept {
    const wide_product product = multiply_wide(lhs, rhs);
    return product.low ^ product.high;
}

// General string hashing uses a one-shot XXH64 construction:
// little-endian words, four eight-byte stripes per round, and a final
// avalanche.  XXH64 is public-domain / BSD-2-Clause and is defined in terms
// of public constants, so this compact constexpr version is self-contained.
constexpr std::uint64_t xxh_prime1 = 0x9e3779b185ebca87ULL;
constexpr std::uint64_t xxh_prime2 = 0xc2b2ae3d27d4eb4fULL;
constexpr std::uint64_t xxh_prime3 = 0x165667b19e3779f9ULL;
constexpr std::uint64_t xxh_prime4 = 0x85ebca77c2b2ae63ULL;
constexpr std::uint64_t xxh_prime5 = 0x27d4eb2f165667c5ULL;

constexpr std::uint64_t load_le64(std::string_view text, std::size_t offset) noexcept {
    if (std::is_constant_evaluated()) {
        return static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset])) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 1])) << 8) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 2])) << 16) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 3])) << 24) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 4])) << 32) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 5])) << 40) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 6])) << 48) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 7])) << 56);
    }
    std::array<unsigned char, 8> bytes{};
    for (std::size_t i = 0; i < 8; ++i) {
        bytes[i] = static_cast<unsigned char>(text[offset + i]);
    }
    const std::uint64_t word = std::bit_cast<std::uint64_t>(bytes);
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(word);
    } else {
        return word;
    }
}

constexpr std::uint64_t load_le32(std::string_view text, std::size_t offset) noexcept {
    if (std::is_constant_evaluated()) {
        return static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset])) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 1])) << 8) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 2])) << 16) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 3])) << 24);
    }
    std::array<unsigned char, 4> bytes{};
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[i] = static_cast<unsigned char>(text[offset + i]);
    }
    const std::uint32_t word = std::bit_cast<std::uint32_t>(bytes);
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(word);
    } else {
        return word;
    }
}

constexpr std::uint64_t load_le16(std::string_view text, std::size_t offset) noexcept {
    if (std::is_constant_evaluated()) {
        return static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset])) |
               (static_cast<std::uint64_t>(static_cast<unsigned char>(text[offset + 1])) << 8);
    }
    std::array<unsigned char, 2> bytes{};
    for (std::size_t i = 0; i < 2; ++i) {
        bytes[i] = static_cast<unsigned char>(text[offset + i]);
    }
    const std::uint16_t word = std::bit_cast<std::uint16_t>(bytes);
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(word);
    } else {
        return word;
    }
}

constexpr std::uint64_t xxh_round(std::uint64_t acc, std::uint64_t input) noexcept {
    acc += input * xxh_prime2;
    acc = std::rotl(acc, 31);
    return acc * xxh_prime1;
}

constexpr std::uint64_t xxh_merge(std::uint64_t acc, std::uint64_t value) noexcept {
    acc ^= xxh_round(0, value);
    return acc * xxh_prime1 + xxh_prime4;
}

// Hashing a variable-length key is on the lookup critical path: neither the
// bucket nor the slice position is known until the complete key has been mixed.  The XXH64 path
// below is cheap per byte on long inputs, but its lanes and its tail are a
// chain of dependent 64-bit multiplies.  A 26..82 byte key only repeats that
// chain a handful of times, so latency, not throughput, dominates here.
//
// Medium keys (17..288 bytes) instead use independent sixteen-byte blocks,
// folded with XOR before one final MUM.  The first and last sixteen bytes are
// always present, so every byte participates and no block reads outside the
// key.  Interior blocks are added while they end before the last block.  A
// distinct secret per block makes swapping blocks distinguishable; XOR is
// not the mixer here, MUM is.  Secrets are deterministic SplitMix outputs
// with an odd low bit and at least four set bits in each byte, so sparse
// structured keys still get good per-byte diffusion.  The construction follows
// the independent-block idea documented by ankerl::unordered_dense/wyhash;
// the constants and the code are specific to this header.  Inputs longer than
// 288 bytes keep the streaming XXH64 path below.
inline constexpr std::array<std::uint64_t, 36> medium_secrets{
    0x1d59c7b9c3a56969ULL, 0x6e8e7574571e76e7ULL, 0xab6b2e6636ab6a4bULL,
    0x2eec4b67d469baefULL, 0x3347ca5333568ec9ULL, 0x974b8dba65a93a67ULL,
    0xe21e99f5a7dbe247ULL, 0x4b47c98bee2b3ee3ULL, 0xac5eef71963ee74bULL,
    0x786bd2aeb6d4b3e1ULL, 0x9e734bda5bc33333ULL, 0xc6ce6a1bde7e9635ULL,
    0xb7ba9f7efe5df293ULL, 0xfbf3d72769ad959dULL, 0xaee279cc74c39d93ULL,
    0xdc8e78ca9e8bf959ULL, 0x6b6c2fcfdd9bfd35ULL, 0x39c72763f0dfd57dULL,
    0xbdeb8d63741fe7d9ULL, 0xb3aeeaf7fefa8bc5ULL, 0x7f33596e33a9f177ULL,
    0xb23ad9767e724da7ULL, 0xdebf9b77b81ff577ULL, 0x9b4b3e359d872b2fULL,
    0x5a6eca2b6bb2e535ULL, 0x1f9e1d7b2e743d95ULL, 0x9cbf47ad7dff5bafULL,
    0x71dfebbc1e4fc569ULL, 0xe993718f563c8ee9ULL, 0x0fdcf6e4cd55de75ULL,
    0xed72f9e7f4eac3c3ULL, 0x3539feff33e9d70fULL, 0x8b87dfcb9eb4eb5dULL,
    0x4fdc3f79b3ce3a1fULL, 0xb6defaf087e47eedULL, 0x7ddedba975e9e863ULL};
inline constexpr const std::uint64_t* medium_secrets_data = medium_secrets.data();

// One 16-byte block of a medium key.  Kept force-inlined: written as a local
// lambda, GCC outlined it and turned every interior block into a call.
TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t medium_block(std::string_view text,
                                                                 std::size_t offset,
                                                                 std::size_t secret_index) noexcept {
    return mum_pair(load_le64(text, offset) ^ medium_secrets_data[secret_index],
                    load_le64(text, offset + 8) ^ medium_secrets_data[secret_index + 1]);
}

TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t medium_finalize(std::uint64_t folded,
                                                                   std::size_t size) noexcept {
    return mum_pair(folded ^ (medium_secrets_data[1] ^ static_cast<std::uint64_t>(size)),
                    medium_secrets_data[0] ^ std::uint64_t{0x9e3779b97f4a7c15});
}

// Two blocks cover every byte of a 17..32-byte key.  This tier is inlined into
// hash_bytes so those keys avoid the out-of-line dispatcher call.
TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t hash_bytes_17_32(std::string_view text) noexcept {
    const std::size_t size = text.size();
    return medium_finalize(medium_block(text, 0, 0) ^ medium_block(text, size - 16, 2), size);
}

// This path is inlined into the out-of-line over16 dispatcher below, never into
// a short-key lookup.  The first and last blocks are always present; interior
// blocks are added while they end before the last block.
TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t hash_bytes_medium(std::string_view text) noexcept {
    const std::size_t size = text.size();
    std::uint64_t folded = medium_block(text, 0, 0);
    folded ^= medium_block(text, size - 16, 2);
    for (std::size_t offset = 16; offset + 16 < size; offset += 16)
        folded ^= medium_block(text, offset, 2 + offset / 8);
    return medium_finalize(folded, size);
}

// General path for very long strings (over 288 bytes).  See hash_bytes below
// for the short- and medium-key fast paths.
constexpr std::uint64_t hash_bytes_long(std::string_view text) noexcept {
    const std::size_t size = text.size();
    std::size_t offset = 0;
    std::uint64_t h;
    if (size >= 32) {
        std::uint64_t v1 = xxh_prime1 + xxh_prime2;
        std::uint64_t v2 = xxh_prime2;
        std::uint64_t v3 = 0;
        std::uint64_t v4 = 0 - xxh_prime1;
        while (offset + 32 <= size) {
            v1 = xxh_round(v1, load_le64(text, offset));
            v2 = xxh_round(v2, load_le64(text, offset + 8));
            v3 = xxh_round(v3, load_le64(text, offset + 16));
            v4 = xxh_round(v4, load_le64(text, offset + 24));
            offset += 32;
        }
        h = std::rotl(v1, 1) + std::rotl(v2, 7) + std::rotl(v3, 12) +
            std::rotl(v4, 18);
        h = xxh_merge(h, v1);
        h = xxh_merge(h, v2);
        h = xxh_merge(h, v3);
        h = xxh_merge(h, v4);
    } else {
        h = xxh_prime5;
    }
    h += static_cast<std::uint64_t>(size);
    while (offset + 8 <= size) {
        h ^= xxh_round(0, load_le64(text, offset));
        h = std::rotl(h, 27) * xxh_prime1 + xxh_prime4;
        offset += 8;
    }
    if (offset + 4 <= size) {
        h ^= load_le32(text, offset) * xxh_prime1;
        h = std::rotl(h, 23) * xxh_prime2 + xxh_prime3;
        offset += 4;
    }
    while (offset < size) {
        h ^= static_cast<std::uint64_t>(
                 static_cast<unsigned char>(text[offset])) * xxh_prime5;
        h = std::rotl(h, 11) * xxh_prime1;
        ++offset;
    }
    h ^= h >> 33;
    h *= xxh_prime2;
    h ^= h >> 29;
    h *= xxh_prime3;
    h ^= h >> 32;
    return h;
}

// Keep the 33-byte-and-up paths out of the per-lookup instruction stream.  A
// call here costs far less than making every short-key lookup carry the
// medium/long code; 17..32-byte keys have their own inline two-block tier.
TESSERA_DETAIL_NOINLINE constexpr std::uint64_t hash_bytes_over16(std::string_view text) noexcept {
    if (text.size() <= 288) return hash_bytes_medium(text);
    return hash_bytes_long(text);
}

// Returns the same value for std::string and std::string_view keys, so
// heterogeneous lookup keeps working.  The 64-bit result is already
// well-mixed and is used directly as the PHastR bucket/slice signature.
//
// Strings of at most 16 bytes are the common case for keys such as route or
// status names.  They need neither the stripe loop nor an out-of-line call,
// and one two-operand MUM covers every byte, mixing all of them into the
// result.  Exactly 16 bytes have two
// non-overlapping words; other short strings use overlapping first/last
// words, with the length riding in the top byte of the second operand.
// A shared, symmetric finalizer would lose any bit pattern that both
// overlapping words contain; xoring the same constant into both also
// cancels.  The two-operand MUM shape follows ankerl::unordered_dense's
// short-key path.  Medium strings use independent blocks and very long ones
// the streaming XXH64 path.  Public
// hash values are therefore an implementation detail and may change; equal
// keys within one program always agree.
TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t hash_bytes(std::string_view text) noexcept {
    const std::size_t size = text.size();
    if (size > 16) {
        if (size <= 32) return hash_bytes_17_32(text);
        return hash_bytes_over16(text);
    }
    constexpr std::uint64_t seed = 0xa0761d6478bd642fULL;
    constexpr std::uint64_t secret = 0xe7037ed1a0b428dbULL;
    std::uint64_t first = 0;
    std::uint64_t last = 0;
    if (size >= 8) {
        // Covers 8..16 bytes.  For size == 16 the overlapping loads are the
        // two independent words of the key; the length in the top byte of
        // the second operand keeps it distinct from shorter keys.
        first = load_le64(text, 0);
        last = load_le64(text, size - 8);
    } else if (size >= 4) {
        first = load_le32(text, 0);
        last = load_le32(text, size - 4);
    } else if (size != 0) {
        if (size == 1) {
            first = static_cast<std::uint64_t>(static_cast<unsigned char>(text[0])) * 0x010101ULL;
        } else {
            // Same bits as byte(0) | byte(size / 2) << 8 | byte(size - 1) << 16:
            // one 16-bit word load plus the final byte.
            first = load_le16(text, 0) |
                    (static_cast<std::uint64_t>(static_cast<unsigned char>(text[size - 1])) << 16);
        }
    }
    // One MUM, not two: the length rides in the top byte of the second
    // operand, which is otherwise a constant, so it still separates keys of
    // different lengths without costing a multiply.  Measured on the ticker
    // dataset, this is worth about 2 ns of an 8 ns miss lookup.
    return mum_pair(first ^ secret,
                    last ^ seed ^ (static_cast<std::uint64_t>(size) << 56));
}

} // namespace tessera::detail

// ---------------------------------------------------------------------------
// Hash and equality policies
// ---------------------------------------------------------------------------

// Hash and equality policies, the query-safety concept, and the two lookup
// helpers that sit between the policies and the table.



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

// ---------------------------------------------------------------------------
// Layout and level metadata
// ---------------------------------------------------------------------------

// PHastR: a compile-time minimal perfect hash function with rotated layouts.
//
// The shape follows Vigna's PHastR (arXiv:2610.17833v4): keys are hashed into an
// odd number of buckets, every bucket has an 8-bit seed, and a seed selects
// one of four layouts plus a rotation.  All rotations of a layout are tested
// in parallel by a bit mask, so the solver never walks a seed range one seed at
// a time.  A bucket that cannot be placed gets seed zero; its keys are bumped
// to the next level.  The slots of the following levels are remapped to the
// holes left by the first level.
//
// The implementation is self-contained: slices are powers of two up to 1024
// slots, there are four layouts, seeds are 8 bits wide, and construction is the
// single-threaded in-memory variant of the paper (which is what constexpr can
// do).



namespace tessera::detail {

inline constexpr std::uint32_t phastr_layouts = 4;
inline constexpr std::uint32_t phastr_log2_layouts = 2;
inline constexpr std::uint32_t phastr_layout_bits = 16;
inline constexpr std::uint32_t phastr_seed_bits = 8;
inline constexpr std::uint32_t phastr_max_log2_slice = 10;
inline constexpr std::uint32_t phastr_last_level_threshold = 4096;
inline constexpr std::uint32_t phastr_last_level_attempts = 1000;
inline constexpr std::size_t phastr_max_levels = 8;
inline constexpr std::uint32_t phastr_origin_offset = 95;
inline constexpr std::uint32_t phastr_log2_fraction = 24;

inline constexpr std::uint64_t phastr_level_sig_constant = 0xE7037ED1A0B428DBULL;
inline constexpr std::uint64_t phastr_second_constant = 0x5851F42D4C957F2DULL;
inline constexpr std::uint64_t phastr_salt_constant = 0x9E3779B97F4A7C15ULL;

// Priority weights used by the reference implementation for 8-bit seeds,
// slices of 1024 and an expected bucket size of 4.25 (sizes 1..7).

inline constexpr std::int64_t phastr_weights[7]{
    -52000, 53315, 105861, 138629, 156944, 175176, 186591};

// The geometry of one level: enough for both construction and a query.
// The slot count m is not stored: l = l_mask + 1 and num_slices = m + 1 - l,
// so slots() recovers it.  The log2 slice count only feeds construction.
struct phastr_geometry {
    std::uint32_t buckets = 1;
    std::uint32_t num_slices = 1;
    std::uint32_t l_mask = 0;
    std::uint8_t scale = 0;
    std::uint8_t log2_stride = 0;
    std::uint8_t ring_len = 1;

    constexpr std::uint32_t slots() const noexcept { return num_slices + l_mask; }
};

struct phastr_level_params {
    phastr_geometry geometry{};
    std::uint32_t offset = 0;      // start of this level's slots in the remap
    std::uint32_t first_seed = 0;  // start of its seeds in the following-level seed store
    std::uint64_t salt = 0;
};

// round(k / 4.25) | 1  (max 1 before forcing odd).
constexpr std::uint32_t phastr_default_buckets(std::size_t k) noexcept {
    const std::uint64_t rounded = (static_cast<std::uint64_t>(k) * 8 + 17) / 34;
    const std::uint64_t at_least_one = rounded == 0 ? 1 : rounded;
    return static_cast<std::uint32_t>(at_least_one | 1ULL);
}

// round(k / 3.0) | 1, used by the last (non-bumping) level.
constexpr std::uint32_t phastr_last_buckets(std::size_t k) noexcept {
    const std::uint64_t rounded = (static_cast<std::uint64_t>(k) * 2 + 3) / 6;
    const std::uint64_t at_least_one = rounded == 0 ? 1 : rounded;
    return static_cast<std::uint32_t>(at_least_one | 1ULL);
}

constexpr phastr_geometry phastr_make_geometry(std::size_t k, std::size_t m,
                                               bool last_level) noexcept {
    const std::size_t target = m / 2 + 1;
    std::uint32_t l = 1;
    std::uint8_t log2_slice = 0;
    while (l < target && log2_slice < phastr_max_log2_slice) {
        l <<= 1;
        ++log2_slice;
    }
    phastr_geometry g{};
    g.buckets = last_level ? phastr_last_buckets(k) : phastr_default_buckets(k);
    g.num_slices = static_cast<std::uint32_t>(m) + 1 - l;
    g.l_mask = l - 1;
    g.scale = log2_slice > phastr_seed_bits
                  ? static_cast<std::uint8_t>(log2_slice - phastr_seed_bits)
                  : std::uint8_t{0};
    const std::uint32_t stride_bits =
        std::min<std::uint32_t>(phastr_log2_layouts + g.scale, log2_slice);
    g.log2_stride = static_cast<std::uint8_t>(stride_bits);
    g.ring_len = static_cast<std::uint8_t>(l >> stride_bits);
    return g;
}

constexpr std::uint64_t phastr_second_hash(std::uint64_t first) noexcept {
    return mix64(first ^ phastr_second_constant);
}

constexpr std::uint64_t phastr_level_signature(std::uint64_t first, std::uint64_t second,
                                               std::uint64_t salt) noexcept {
    return mum_pair(first ^ salt, second ^ phastr_level_sig_constant);
}

constexpr std::uint64_t phastr_level_salt(std::uint32_t level, std::uint32_t attempt) noexcept {
    return mum_pair(static_cast<std::uint64_t>(level) +
                        (static_cast<std::uint64_t>(attempt) << 32),
                    phastr_salt_constant);
}

constexpr std::uint32_t phastr_bucket(std::uint64_t h, std::uint32_t buckets) noexcept {
    return static_cast<std::uint32_t>(multiply_wide(h, buckets).high);
}

constexpr std::uint32_t phastr_position(std::uint64_t h, std::uint64_t lo,
                                       std::uint8_t seed,
                                       const phastr_geometry& g) noexcept {
    const std::uint64_t offset =
        (lo >> ((seed & 3u) * phastr_layout_bits)) +
        (static_cast<std::uint64_t>(seed) << g.scale);
    return static_cast<std::uint32_t>(multiply_wide(h, g.num_slices).high +
                                      (offset & g.l_mask));
}

// Narrow index type for slot/source tables: indices in [0, N) fit in 1, 2 or
// 4 bytes, keeping small and medium maps' metadata compact in cache.
template <std::size_t N>
using phastr_index_type = std::conditional_t<(N <= 256), std::uint8_t,
                           std::conditional_t<(N <= 65536), std::uint16_t, std::uint32_t>>;

// Build-time owning form: fixed-capacity workspace filled by the solver.  Only
// the used prefix of each array is promoted to static storage on freeze.
template <std::size_t N>
struct phastr_layout_buffer {
    static constexpr std::size_t first_bucket_count = phastr_default_buckets(N);
    // N > 4096 must have room for a regular following level of just over the
    // 4096-key last-level threshold plus that level's own last level; the
    // floors cover that range.  These are build-time workspace bounds only:
    // freeze keeps just the live prefixes, so they do not affect the runtime
    // object or bits per key.
    static constexpr std::size_t extra_seed_capacity =
        N <= 4096 ? (N / 16 > 64 ? N / 16 : std::size_t{64})
                  : (N / 32 + 512 > 1280 ? N / 32 + 512 : std::size_t{1280});
    // The last level can need more remapped slots than the first-level bump
    // rate suggests; N / 4 was too tight for dense 255-key tables, while N / 2
    // leaves room without materially changing the object size.
    static constexpr std::size_t remap_capacity =
        N <= 4096 ? (N / 2 > 64 ? N / 2 : std::size_t{64})
                  : (N / 16 + 512 > 5120 ? N / 16 + 512 : std::size_t{5120});
    // Builder-only counters live as locals in phastr_build instead of being
    // stored in every map object.
    using remap_id = phastr_index_type<N>;
    std::uint8_t first_seeds[first_bucket_count];
    std::uint8_t extra_seeds[extra_seed_capacity];
    phastr_level_params levels[phastr_max_levels];
    remap_id remap[remap_capacity];
    std::uint8_t level_count = 0;
};

// Runtime view stored in every map.  first_seeds already has exact capacity
// (one byte per first-level bucket), so it stays inline for the hot path; the
// following-level seeds, level parameters and remap point into exact-size
// static arrays materialized by phastr_freeze_layout via
// std::define_static_array.  This removes fixed reserves (levels[8], minimum
// capacities) and keeps only live metadata in cache/rodata.
template <std::size_t N>
struct phastr_layout_state {
    using buffer_type = phastr_layout_buffer<N>;
    using remap_id = typename buffer_type::remap_id;
    // Keep the small count next to the inline seeds so the pointer fields
    // start at the next 8-byte boundary instead of after tail padding.
    std::uint8_t first_seeds[buffer_type::first_bucket_count];
    std::uint8_t level_count = 0;
    const std::uint8_t* extra_seeds = nullptr;
    const phastr_level_params* levels = nullptr;
    const remap_id* remap = nullptr;
};

template <std::size_t N>
consteval phastr_layout_state<N> phastr_freeze_layout(const phastr_layout_buffer<N>& buffer,
                                                       std::uint32_t extra_seed_used,
                                                       std::uint32_t remap_size) {
    using buffer_type = phastr_layout_buffer<N>;
    phastr_layout_state<N> state;
    for (std::size_t i = 0; i < buffer_type::first_bucket_count; ++i)
        state.first_seeds[i] = buffer.first_seeds[i];
    state.level_count = buffer.level_count;
    if (extra_seed_used != 0) {
        state.extra_seeds =
            std::define_static_array(std::span<const std::uint8_t>(
                buffer.extra_seeds, static_cast<std::size_t>(extra_seed_used))).data();
    }
    if (buffer.level_count != 0) {
        state.levels =
            std::define_static_array(std::span<const phastr_level_params>(
                buffer.levels, static_cast<std::size_t>(buffer.level_count))).data();
    }
    if (remap_size != 0) {
        state.remap =
            std::define_static_array(std::span<const typename phastr_layout_state<N>::remap_id>(
                buffer.remap, static_cast<std::size_t>(remap_size))).data();
    }
    return state;
}

// Build-time helper: returns the slot index for h (or N).  It expects the
// layout's remap in its construction form (level slot -> first-level hole);
// phastr_build rewrites remap to declaration indices after mapping the slots,
// and runtime lookups use phastr_lookup_source below.
template <std::size_t N>
constexpr std::uint32_t phastr_slot_for_hash(const phastr_layout_buffer<N>& layout,
                                             std::uint64_t h) noexcept {
    // The first-level geometry depends only on N.  Recomputing it here keeps
    // every field a compile-time constant instead of loading four values from
    // the layout on each query.
    constexpr phastr_geometry g = phastr_make_geometry(N, N, false);
    const wide_product first_product = multiply_wide(h, g.buckets);
    const std::uint8_t first_seed =
        layout.first_seeds[static_cast<std::uint32_t>(first_product.high)];
    if (first_seed != 0) return phastr_position(h, first_product.low, first_seed, g);
    const std::uint32_t level_count = layout.level_count;
    // With no bumped keys, seed zero is already a final miss; avoid the
    // second-hash mixing that would only feed an empty level loop.
    if (level_count == 0) return static_cast<std::uint32_t>(N);
    const std::uint64_t second = phastr_second_hash(h);
    for (std::uint32_t i = 0; i < level_count; ++i) {
        const phastr_level_params& p = layout.levels[i];
        const std::uint64_t sig = phastr_level_signature(h, second, p.salt);
        const wide_product product = multiply_wide(sig, p.geometry.buckets);
        const std::uint8_t seed =
            layout.extra_seeds[p.first_seed + static_cast<std::uint32_t>(product.high)];
        if (seed != 0) {
            return static_cast<std::uint32_t>(
                layout.remap[p.offset + phastr_position(sig, product.low, seed, p.geometry)]);
        }
    }
    return static_cast<std::uint32_t>(N);
}

// Runtime lookup helper: returns the declaration index reached by a query
// hash, or N on a miss.  First-level hits translate the slot through the
// caller's sources table; bumped keys read the remap, which the solver rewrites
// at compile time to hold declaration indices directly, so a bumped lookup
// needs one fewer dependent load than a slot-indexed remap.
template <std::size_t N, class SourceId>
constexpr std::uint32_t phastr_lookup_source(const phastr_layout_state<N>& layout,
                                             const SourceId* sources,
                                             std::uint64_t h) noexcept {
    constexpr phastr_geometry g = phastr_make_geometry(N, N, false);
    const wide_product first_product = multiply_wide(h, g.buckets);
    const std::uint8_t first_seed =
        layout.first_seeds[static_cast<std::uint32_t>(first_product.high)];
    if (first_seed != 0) {
        return static_cast<std::uint32_t>(
            sources[phastr_position(h, first_product.low, first_seed, g)]);
    }
    const std::uint32_t level_count = layout.level_count;
    if (level_count == 0) return static_cast<std::uint32_t>(N);
    const std::uint64_t second = phastr_second_hash(h);
    for (std::uint32_t i = 0; i < level_count; ++i) {
        const phastr_level_params& p = layout.levels[i];
        const std::uint64_t sig = phastr_level_signature(h, second, p.salt);
        const wide_product product = multiply_wide(sig, p.geometry.buckets);
        const std::uint8_t seed =
            layout.extra_seeds[p.first_seed + static_cast<std::uint32_t>(product.high)];
        if (seed != 0) {
            return static_cast<std::uint32_t>(
                layout.remap[p.offset + phastr_position(sig, product.low, seed, p.geometry)]);
        }
    }
    return static_cast<std::uint32_t>(N);
}

} // namespace tessera::detail

// ---------------------------------------------------------------------------
// Level placement
// ---------------------------------------------------------------------------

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

// ---------------------------------------------------------------------------
// Constant-evaluation solver
// ---------------------------------------------------------------------------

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

// ---------------------------------------------------------------------------
// Public map API
// ---------------------------------------------------------------------------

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

#endif // TESSERA_TESSERA_HPP
