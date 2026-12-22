#ifndef TESSERA_TESSERA_HPP
#define TESSERA_TESSERA_HPP

// A constexpr, read-only minimal-perfect-hash map built entirely in constant
// evaluation.  A compile-time solver searches seeds and bucket displacements
// until every key owns one distinct slot.  The data member is only that
// solved layout: lookup hashes once, resolves bucket -> displacement -> slot,
// loads the entry at that slot and verifies the complete key.  There is no
// probing loop and no auxiliary rank/index array.  See README.md for details.

#include <algorithm>
#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

#if defined(_MSC_VER)
#define TESSERA_DETAIL_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define TESSERA_DETAIL_FORCE_INLINE inline __attribute__((always_inline))
#else
#define TESSERA_DETAIL_FORCE_INLINE inline
#endif

namespace tessera {

/// Thrown (or rejected during constant evaluation) when a table cannot be built,
/// for example because keys are duplicated.
class construction_error : public std::exception {
    const char* message_;

public:
    // std::exception is not guaranteed to be a literal type in C++23.  Throw
    // these at runtime; a failed constant-evaluated construction/at() is still
    // diagnosed by the compiler when that branch is reached.
    explicit construction_error(const char* message) noexcept
        : message_(message) {}

    const char* what() const noexcept override { return message_; }
};

/// Thrown by at() when the requested key is absent.
class out_of_range : public std::exception {
    const char* message_;

public:
    explicit out_of_range(const char* message) noexcept
        : message_(message) {}

    const char* what() const noexcept override { return message_; }
};

namespace detail {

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

#if defined(__SIZEOF_INT128__)
__extension__ using uint128_t = unsigned __int128;
#endif

// MUM: xor the high and low halves of a full 64x64 -> 128-bit product.
// On x86-64 this is one `mul`; unlike a single multiply it mixes every input
// bit into both ends of the result.  `mum_mix` below specialises it to the
// table's normalizer; the short-string hash feeds both arbitrary operands.
struct wide_product {
    std::uint64_t low;
    std::uint64_t high;
};

// Portable, constexpr 64x64 -> 128-bit product. The musl-style limb split
// below is also used to reproduce _umul128 during MSVC constant evaluation:
// a map built at compile time must hash identically to one built at runtime.
constexpr wide_product multiply_wide(std::uint64_t lhs, std::uint64_t rhs) noexcept {
#if defined(__SIZEOF_INT128__)
    const uint128_t product = static_cast<uint128_t>(lhs) * rhs;
    return {static_cast<std::uint64_t>(product), static_cast<std::uint64_t>(product >> 64)};
#else
    const std::uint64_t lhs_low = static_cast<std::uint32_t>(lhs);
    const std::uint64_t lhs_high = static_cast<std::uint32_t>(lhs >> 32);
    const std::uint64_t rhs_low = static_cast<std::uint32_t>(rhs);
    const std::uint64_t rhs_high = static_cast<std::uint32_t>(rhs >> 32);
    const std::uint64_t low_product = lhs_low * rhs_low;
    const std::uint64_t cross_low = lhs_low * rhs_high;
    const std::uint64_t cross_high = lhs_high * rhs_low;
    const std::uint64_t middle = (low_product >> 32) +
                                  static_cast<std::uint32_t>(cross_low) +
                                  static_cast<std::uint32_t>(cross_high);
    return {static_cast<std::uint32_t>(low_product) | (middle << 32),
            lhs_high * rhs_high + (cross_low >> 32) + (cross_high >> 32) + (middle >> 32)};
#endif
}

constexpr std::uint64_t mum_pair(std::uint64_t lhs, std::uint64_t rhs) noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    if (!std::is_constant_evaluated()) {
        unsigned __int64 high = 0;
        const unsigned __int64 low = _umul128(lhs, rhs, &high);
        return static_cast<std::uint64_t>(low) ^ static_cast<std::uint64_t>(high);
    }
#endif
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
// bucket nor the base lane is known until the complete key has been mixed.  The XXH64 path
// below is cheap per byte on long inputs, but its lanes and its tail are a
// chain of dependent 64-bit multiplies.  A 26..82 byte key only repeats that
// chain a handful of times, so latency, not throughput, dominates here.
//
// Medium keys (17..144 bytes) instead use independent sixteen-byte blocks,
// folded with XOR before one final MUM.  The first and last sixteen bytes are
// always present, so every byte participates and no block reads outside the
// key.  Interior blocks are covered by bounded checks (not a byte loop).  A
// distinct secret per block makes swapping blocks distinguishable; XOR is
// not the mixer here, MUM is.  Secrets are deterministic SplitMix outputs
// with an odd low bit and at least four set bits in each byte, so sparse
// structured keys still get good per-byte diffusion.  The construction follows
// the independent-block idea documented by ankerl::unordered_dense/wyhash;
// the constants and the code are specific to this header.  Inputs longer than
// 144 bytes keep the streaming XXH64 path below.
inline constexpr std::array<std::uint64_t, 18> medium_secrets{
    0x1d59c7b9c3a56969ULL, 0x6e8e7574571e76e7ULL, 0xab6b2e6636ab6a4bULL,
    0x2eec4b67d469baefULL, 0x3347ca5333568ec9ULL, 0x974b8dba65a93a67ULL,
    0xe21e99f5a7dbe247ULL, 0x4b47c98bee2b3ee3ULL, 0xac5eef71963ee74bULL,
    0x786bd2aeb6d4b3e1ULL, 0x9e734bda5bc33333ULL, 0xc6ce6a1bde7e9635ULL,
    0xb7ba9f7efe5df293ULL, 0xfbf3d72769ad959dULL, 0xaee279cc74c39d93ULL,
    0xdc8e78ca9e8bf959ULL, 0x6b6c2fcfdd9bfd35ULL, 0x39c72763f0dfd57dULL,
};

// This path is inlined into the out-of-line over16 dispatcher below, never into
// a short-key lookup. Putting its eight possible blocks in every hot lookup,
// despite never taking them for <=16-byte keys, slowed the N=1024 synthetic
// benchmark's string16 hit path by roughly 6% and miss by roughly 10%.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
constexpr std::uint64_t hash_bytes_medium(std::string_view text) noexcept {
    constexpr auto block = [](std::string_view bytes, std::size_t offset,
                              std::uint64_t first_secret, std::uint64_t second_secret) {
        return mum_pair(load_le64(bytes, offset) ^ first_secret,
                        load_le64(bytes, offset + 8) ^ second_secret);
    };
    constexpr auto secret = [](std::size_t index) {
        return medium_secrets[index];
    };
    const std::size_t size = text.size();
    std::uint64_t folded = block(text, 0, secret(0), secret(1));
    folded ^= block(text, size - 16, secret(2), secret(3));
    if (size > 32) {
        folded ^= block(text, 16, secret(4), secret(5));
        if (size > 48) {
            folded ^= block(text, 32, secret(6), secret(7));
            if (size > 64) {
                folded ^= block(text, 48, secret(8), secret(9));
                if (size > 80) {
                    folded ^= block(text, 64, secret(10), secret(11));
                    if (size > 96) {
                        folded ^= block(text, 80, secret(12), secret(13));
                        if (size > 112) {
                            folded ^= block(text, 96, secret(14), secret(15));
                            if (size > 128) {
                                folded ^= block(text, 112, secret(16), secret(17));
                            }
                        }
                    }
                }
            }
        }
    }
    return mum_pair(folded ^ (medium_secrets[1] ^ static_cast<std::uint64_t>(size)),
                    medium_secrets[0] ^ std::uint64_t{0x9e3779b97f4a7c15});
}

// General path for long strings.  See hash_bytes below for the short-key
// fast path used by ordinary identifiers and phrases.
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

// Keep both long-key paths out of the per-lookup instruction stream. The short
// path stays a self-contained force-inlined function; a call here costs far less
// than making every <=16-byte lookup carry the medium-path code.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
constexpr std::uint64_t hash_bytes_over16(std::string_view text) noexcept {
    if (text.size() <= 144) return hash_bytes_medium(text);
    return hash_bytes_long(text);
}

// Returns the same value for std::string and std::string_view keys, so
// heterogeneous lookup keeps working.  The table uses the returned 64 bits
// for its seeded split and Bloom bit.
//
// Strings of at most 16 bytes are the common case for keys such as route or
// status names.  They need neither the stripe loop nor an out-of-line call.
// Exactly 16 bytes have two non-overlapping words, so one two-operand MUM
// covers every byte and the table's seeded multiply follows.  Other short
// strings use overlapping first/last words with two MUM steps and a length
// salt.  A shared, symmetric finalizer would lose any bit pattern that both
// overlapping words contain; xoring the same constant into both also
// cancels.  The two-operand MUM shape follows ankerl::unordered_dense's
// short-key path.  Medium strings use independent blocks and very long ones
// the streaming XXH64 path.  Public
// hash values are therefore an implementation detail and may change; equal
// keys within one program always agree.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
constexpr std::uint64_t hash_bytes(std::string_view text) noexcept {
    const std::size_t size = text.size();
    if (size > 16) return hash_bytes_over16(text);
    constexpr std::uint64_t seed = 0xa0761d6478bd642fULL;
    constexpr std::uint64_t secret = 0xe7037ed1a0b428dbULL;
    if (size == 16) {
        // Exactly two independent 64-bit words cover the key.  One 128-bit
        // MUM mixes all sixteen bytes; the per-table odd seed multiplier
        // supplies the following full-width mixing step.
        return mum_pair(load_le64(text, 0) ^ secret,
                        load_le64(text, 8) ^ seed);
    }
    std::uint64_t first = 0;
    std::uint64_t last = 0;
    if (size >= 8) {
        first = load_le64(text, 0);
        last = load_le64(text, size - 8);
    } else if (size >= 4) {
        first = load_le32(text, 0);
        last = load_le32(text, size - 4);
    } else if (size != 0) {
        const auto byte = [&text](std::size_t i) -> std::uint64_t {
            return static_cast<unsigned char>(text[i]);
        };
        first = byte(0) | (byte(size / 2) << 8) | (byte(size - 1) << 16);
    }
    return mum_pair(secret ^ static_cast<std::uint64_t>(size),
                    mum_pair(first ^ secret, last ^ seed));
}



// Default hashing is an implementation detail rather than a public hasher
// protocol.  Strings use the small-string-aware 64-bit hash above; integral
// values are left as identity and mixed once by the table.  Other keys fall
// back to std::hash, which must be constexpr if the table is to be built
// during constant evaluation.
template <class T>
struct default_hash {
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
    requires std::integral<T>
struct default_hash<T> {
    // The table's seeded 64-bit multiplier mixes the raw integral value and
    // feeds both the bucket and base lanes; another full-width finalizer in
    // table_hash would be a second multiply on every integer lookup.
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(T value) const noexcept {
        static_assert(sizeof(T) <= sizeof(std::uint64_t));
        return static_cast<std::uint64_t>(value);
    }
};

template <class E>
    requires std::is_enum_v<E>
struct default_hash<E> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(E value) const noexcept {
        return default_hash<std::underlying_type_t<E>>{}(static_cast<std::underlying_type_t<E>>(value));
    }
};

// Marked as already avalanching: the table skips its normalizer for these.
template <>
struct default_hash<std::string_view> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        return hash_bytes(text);
    }
};

// Accepts a view so a std::string-keyed table can be looked up with a
// string_view, a string literal or a const char*.
template <>
struct default_hash<std::string> {
    static constexpr bool is_avalanching = true;
    constexpr std::uint64_t operator()(std::string_view text) const noexcept {
        return hash_bytes(text);
    }
};

// A lookup query may use a different key-like type when both policies accept
// it.  Non-throwing conversions keep the conditional noexcept on find honest.
template <class Hash, class Equal, class Key, class Query>
concept queryable = requires(const Query& query, const Key& key) {
    { std::invoke(Hash{}, query) } -> std::convertible_to<std::uint64_t>;
    { std::invoke(Equal{}, key, query) } -> std::convertible_to<bool>;
} && std::is_nothrow_convertible_v<std::invoke_result_t<Hash, const Query&>, std::uint64_t>
  && std::is_nothrow_convertible_v<std::invoke_result_t<Equal, const Key&, const Query&>, bool>;

// The parameter type makes {"key", value} work without letting a std::pair
// object slip through to the explicit-brace factory.
template <class Key, class Value>
struct braced_entry {
    Key key;
    Value value;
};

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


// The default equality path for two string_views.  std::equal_to<> compares
// through string_view::compare, whose three-way result needs extra range
// normalization even when the only question is equality.  For short views the
// first and last words cover every byte, so a hit needs no memcmp call.  This
// is exactly the byte coverage used by hash_bytes: no sampled equality is
// allowed (an embedded NUL or a differing middle byte must still be found).
template <class Equal, class Key, class Query>
TESSERA_DETAIL_FORCE_INLINE constexpr bool equal_to_query(const Key& key, const Query& query)
    noexcept(std::is_nothrow_invocable_v<Equal, const Key&, const Query&>) {
    constexpr bool string_keys =
        std::same_as<Key, std::string_view> || std::same_as<Key, std::string>;
    constexpr bool string_queries = std::convertible_to<const Query&, std::string_view>;
    if constexpr (std::same_as<Equal, std::equal_to<>> && string_keys && string_queries) {
        const std::string_view lhs = key;
        const std::string_view rhs = query;
        const std::size_t size = lhs.size();
        if (size != rhs.size()) return false;
        if (size > 16) {
            // std::memcmp is not a constexpr library function on all C++23
            // standard libraries (notably libstdc++ used by Clang 18).
            // Keep the fast C call at runtime, but never evaluate it while
            // building or querying a constexpr map.
            if (std::is_constant_evaluated()) {
                for (std::size_t i = 0; i < size; ++i)
                    if (lhs[i] != rhs[i]) return false;
                return true;
            }
            return std::memcmp(lhs.data(), rhs.data(), size) == 0;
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
        return std::invoke(Equal{}, key, query);
    }
}

} // namespace detail


namespace detail {

// --------------------------------------------------------------------------
// A compile-time perfect-hash solver.
//
// The map that follows is only the compiled result of this search.  A
// single odd-multiplier split of the user's 64-bit hash selects (bucket, base);
// every bucket receives one cyclic displacement such that all of its keys
// land in distinct slots of an N-slot table.  Buckets are placed largest
// first.  Singleton buckets ask a successor disjoint-set structure for the
// next free slot instead of linearly trying every displacement; this removes
// the quadratic tail from the compile-time search while keeping exactly the
// same first-fit displacement.  Seeded attempts are retried until a layout
// exists.  Nothing in this search remains at run time.
// --------------------------------------------------------------------------

template <class Hash>
inline constexpr bool hash_is_avalanching_v = []() constexpr {
    // ankerl::unordered_dense uses a nested type tag (is_avalanching = void).
    if constexpr (requires { typename Hash::is_avalanching; }) {
        return true;
    } else if constexpr (requires { static_cast<bool>(Hash::is_avalanching); }) {
        return static_cast<bool>(Hash::is_avalanching);
    } else {
        return false;
    }
}();

// XOR of the low and high halves of a 64x64 -> 128-bit product.  A single
// multiply-and-fold spreads integer identities over the full 64-bit range.
constexpr std::uint64_t mum_mix(std::uint64_t value,
                                std::uint64_t constant = 0x9e3779b97f4a7c15ULL) noexcept {
    return mum_pair(value, constant);
}

// A custom hasher whose result is already a full-width avalanche can opt out
// of the normalizer.  Decide from the Key overload so the builder and every
// heterogeneous query take the same branch.
template <class Hash, class Key, class Query>
constexpr std::uint64_t table_hash(const Query& query)
    noexcept(std::is_nothrow_invocable_v<Hash, const Query&>) {
    const std::uint64_t raw = static_cast<std::uint64_t>(std::invoke(Hash{}, query));
    using raw_type = std::invoke_result_t<Hash, const Query&>;
    using key_raw_type = std::invoke_result_t<Hash, const Key&>;
    constexpr bool skip_normalizer =
        hash_is_avalanching_v<Hash> && sizeof(key_raw_type) >= 8;
    static_assert(!skip_normalizer || sizeof(raw_type) >= 8,
                  "an is_avalanching hasher must return at least 64 bits for every accepted query");
    if constexpr (skip_normalizer) {
        return raw;
    } else {
        return mum_mix(raw);
    }
}

inline constexpr std::size_t perfect_bucket_count(std::size_t n) noexcept {
    // One bucket per entry keeps the average bucket tiny (the largest is
    // usually 5-6 at N=16384), so base-collision-free seeds and displacement
    // search are cheap.
    return n;
}

// Each bucket stores one packed word:
//   bits [0, displacement_bits)        cyclic displacement
//   bits [displacement_bits, ...]       a small Bloom mask of its keys' fingerprints
// The mask is zero for an empty bucket and is the OR of one hash-derived bit
// per bucket member otherwise.  A lookup tests its own bit before touching
// the entries array: even multi-key buckets reject most absent keys without
// the random, cache-missing entry load.  A false positive is harmless; the
// complete key comparison still decides.  Words are uint32_t through N=65536
// (16-bit mask) and uint64_t above that (32-bit mask).
template <std::size_t N>
struct bucket_word_layout {
    static constexpr std::size_t displacement_bits =
        N <= 1 ? 0 : static_cast<std::size_t>(std::bit_width(N - 1));
    static constexpr std::size_t bloom_bits = displacement_bits <= 16 ? 4 : 5;
    static constexpr std::size_t mask_bits = std::size_t{1} << bloom_bits;
    static constexpr std::size_t word_bits =
        displacement_bits + mask_bits <= 32 ? 32 : 64;
    using type = std::conditional_t<word_bits == 32, std::uint32_t, std::uint64_t>;

    static constexpr std::uint64_t displacement_mask =
        (std::uint64_t{1} << displacement_bits) - 1;
    static constexpr std::uint64_t mask_field_mask =
        (std::uint64_t{1} << mask_bits) - 1;

    static constexpr std::uint64_t bloom_bit(std::uint64_t hash) noexcept {
        return std::uint64_t{1} <<
               ((hash >> (64 - bloom_bits)) & (mask_bits - 1));
    }
};

// One odd 64-bit seed multiplier does all of the table-specific mixing.  Its
// high 32-bit half selects the bucket and its low 32-bit half supplies the
// base lane.  Both reduce to [0, N) by a power-of-two shift when possible, or
// by fast range (floor(x * N / 2^32)) otherwise.  Changing the odd multiplier
// changes both partitions; the compile-time seed search relies on that.
struct split_hash {
    std::uint32_t bucket;
    std::uint32_t base;
};

template <std::size_t N>
constexpr std::uint32_t reduce_to_range(std::uint32_t value) noexcept {
    if constexpr (N <= 1) {
        return 0;
    } else if constexpr ((N & (N - 1)) == 0) {
        return value >> (32 - std::countr_zero(static_cast<std::uint32_t>(N)));
    } else {
        return static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(value) * N) >> 32);
    }
}

template <std::size_t N>
constexpr split_hash split_table_hash(std::uint64_t hash, std::uint64_t seed) noexcept {
    const std::uint64_t mixed = hash * seed;
    return {reduce_to_range<N>(static_cast<std::uint32_t>(mixed >> 32)),
            reduce_to_range<N>(static_cast<std::uint32_t>(mixed))};
}

inline constexpr std::uint32_t max_seed_attempts = 256;

constexpr std::uint64_t seed_for_attempt(std::uint32_t attempt) noexcept {
    return mix64(0x243f6a8885a308d3ULL +
                 static_cast<std::uint64_t>(attempt) * 0x9e3779b97f4a7c15ULL) | 1ULL;
}

// Successor with path compression, over the free sites [0, N].  site N is the
// "none left" sentinel.  Used only by the compile-time layout solver.
template <std::size_t N>
constexpr std::uint32_t next_free_slot(std::array<std::uint32_t, N + 1>& parent,
                                       std::uint32_t site) noexcept {
    std::uint32_t root = site;
    while (parent[root] != root) root = parent[root];
    while (parent[site] != site) {
        const std::uint32_t next = parent[site];
        parent[site] = root;
        site = next;
    }
    return root;
}

template <std::size_t N>
struct layout_state {
    using word_type = typename bucket_word_layout<N>::type;
    static constexpr std::size_t bucket_count = perfect_bucket_count(N);
    std::array<word_type, bucket_count> bucket_words{};
    std::array<std::uint32_t, N> ranked_sources{};
    std::uint64_t seed = 0;
};

// A repeated 64-bit hash cannot be repaired by any seed.  Distinguish true
// duplicate keys (the public uniqueness error) from two distinct keys that
// happen to share a hash (the caller needs a stronger Hash).
template <class Key, class Equal, std::size_t N, class KeyAt>
constexpr void reject_duplicate_hashes(const std::array<std::uint64_t, N>& hashes,
                                       KeyAt key_at) {
    std::array<std::uint32_t, N> indices{};
    for (std::size_t i = 0; i < N; ++i) indices[i] = static_cast<std::uint32_t>(i);
    std::sort(indices.begin(), indices.end(), [&hashes](std::uint32_t a, std::uint32_t b) {
        return hashes[a] < hashes[b] || (hashes[a] == hashes[b] && a < b);
    });
    for (std::size_t p = 0; p < N;) {
        std::size_t q = p + 1;
        while (q < N && hashes[indices[q]] == hashes[indices[p]]) ++q;
        if (q - p > 1) {
            for (std::size_t a = p; a < q; ++a) {
                for (std::size_t b = a + 1; b < q; ++b) {
                    if (std::invoke(Equal{}, key_at(indices[a]), key_at(indices[b]))) {
                        throw construction_error{"tessera: keys must be unique (duplicate key)"};
                    }
                }
            }
            throw construction_error{
                "tessera: two keys share the same 64-bit hash; use a stronger Hash"};
        }
        p = q;
    }
}

template <class Key, std::size_t N, class Hash, class Equal, class KeyAt>
constexpr layout_state<N> build_layout(KeyAt key_at) {
    using layout_type = layout_state<N>;
    layout_type layout{};
    if constexpr (N == 0) {
        return layout;
    } else {
        static_assert(N < (std::numeric_limits<std::uint32_t>::max)());
        static_assert(std::is_empty_v<Hash> && std::default_initializable<Hash>);
        static_assert(std::is_empty_v<Equal> && std::default_initializable<Equal>);
        static_assert(perfect_bucket_count(N) == N);

        std::array<std::uint64_t, N> hashes{};
        for (std::size_t i = 0; i < N; ++i) {
            hashes[i] = table_hash<Hash, Key>(key_at(i));
        }

        std::array<std::uint32_t, N> bucket_of_key{};
        std::array<std::uint32_t, N> base_of_key{};
        std::array<std::uint32_t, N> counts{};
        std::array<std::uint32_t, N + 1> bucket_starts{};
        std::array<std::uint32_t, N> bucket_members{};
        std::array<std::uint32_t, N + 1> size_histogram{};
        std::array<std::uint32_t, N + 1> size_offsets{};
        std::array<std::uint32_t, N + 1> size_cursor{};
        std::array<std::uint32_t, N> bucket_order{};
        std::array<std::uint32_t, N> owner{};  // slot -> source index + 1, zero = empty
        std::array<std::uint32_t, N + 1> parent{};
        std::array<std::uint32_t, N> trial_slots{};

        for (std::uint32_t attempt = 0; attempt < max_seed_attempts; ++attempt) {
            if (attempt == 1) reject_duplicate_hashes<Key, Equal>(hashes, key_at);

            const std::uint64_t seed = seed_for_attempt(attempt);
            counts.fill(0);
            for (std::size_t i = 0; i < N; ++i) {
                const split_hash split = split_table_hash<N>(hashes[i], seed);
                bucket_of_key[i] = split.bucket;
                base_of_key[i] = split.base;
                ++counts[split.bucket];
            }

            // Counting-sort the keys by bucket so each bucket is contiguous.
            bucket_starts[0] = 0;
            for (std::size_t b = 0; b < N; ++b) {
                bucket_starts[b + 1] = bucket_starts[b] + counts[b];
            }
            std::copy(bucket_starts.begin(), bucket_starts.end() - 1, size_cursor.begin());
            for (std::size_t i = 0; i < N; ++i) {
                bucket_members[size_cursor[bucket_of_key[i]]++] = static_cast<std::uint32_t>(i);
            }

            // No displacement can separate two keys whose base lanes coincide.
            // Reject such a seed before doing any placement work.
            bool bases_distinct = true;
            for (std::size_t b = 0; b < N && bases_distinct; ++b) {
                for (std::uint32_t p = bucket_starts[b];
                     p < bucket_starts[b + 1] && bases_distinct; ++p) {
                    for (std::uint32_t q = p + 1; q < bucket_starts[b + 1]; ++q) {
                        if (base_of_key[bucket_members[p]] == base_of_key[bucket_members[q]]) {
                            bases_distinct = false;
                            break;
                        }
                    }
                }
            }
            if (!bases_distinct) continue;

            // Largest buckets first: the classic CHD ordering.  Counting sort
            // avoids an O(N log N) comparison sort in every seed attempt.
            size_histogram.fill(0);
            for (std::size_t b = 0; b < N; ++b) ++size_histogram[counts[b]];
            std::uint32_t nonempty = 0;
            for (std::uint32_t size = static_cast<std::uint32_t>(N); size != 0; --size) {
                size_offsets[size] = nonempty;
                nonempty += size_histogram[size];
            }
            std::copy(size_offsets.begin(), size_offsets.end(), size_cursor.begin());
            for (std::size_t b = 0; b < N; ++b) {
                const std::uint32_t size = counts[b];
                if (size != 0) {
                    bucket_order[size_cursor[size]++] = static_cast<std::uint32_t>(b);
                }
            }

            owner.fill(0);
            for (std::size_t i = 0; i <= N; ++i) parent[i] = static_cast<std::uint32_t>(i);

            bool placed_all = true;
            for (std::uint32_t oi = 0; oi < nonempty; ++oi) {
                const std::uint32_t bucket = bucket_order[oi];
                const std::uint32_t bucket_size = counts[bucket];

                if (bucket_size == 1) {
                    // Any free slot is a valid displacement for a singleton.
                    // Its first-fit cyclic displacement is found through the
                    // successor structure in almost constant time, instead of
                    // scanning a long full tail of the table for each bucket.
                    const std::uint32_t source = bucket_members[bucket_starts[bucket]];
                    const std::uint32_t base = base_of_key[source];
                    std::uint32_t slot = next_free_slot<N>(parent, base);
                    if (slot == N) slot = next_free_slot<N>(parent, 0);
                    if (slot == N) {
                        placed_all = false;
                        break;
                    }
                    const std::uint32_t displacement =
                        slot >= base ? slot - base : slot + static_cast<std::uint32_t>(N) - base;
                    layout.bucket_words[bucket] =
                        static_cast<typename layout_type::word_type>(displacement);
                    owner[slot] = source + 1;
                    parent[slot] = next_free_slot<N>(parent, slot + 1);
                    continue;
                }

                bool placed = false;
                for (std::uint32_t displacement = 0; displacement < N; ++displacement) {
                    bool fits = true;
                    for (std::uint32_t j = 0; j < bucket_size; ++j) {
                        const std::uint32_t source =
                            bucket_members[bucket_starts[bucket] + j];
                        std::uint64_t slot64 =
                            static_cast<std::uint64_t>(base_of_key[source]) + displacement;
                        if (slot64 >= N) slot64 -= N;
                        const std::uint32_t slot = static_cast<std::uint32_t>(slot64);
                        if (owner[slot] != 0) {
                            fits = false;
                            break;
                        }
                        for (std::uint32_t t = 0; t < j; ++t) {
                            if (trial_slots[t] == slot) {
                                fits = false;
                                break;
                            }
                        }
                        if (!fits) break;
                        trial_slots[j] = slot;
                    }
                    if (!fits) continue;

                    for (std::uint32_t j = 0; j < bucket_size; ++j) {
                        const std::uint32_t slot = trial_slots[j];
                        owner[slot] = bucket_members[bucket_starts[bucket] + j] + 1;
                        parent[slot] = next_free_slot<N>(parent, slot + 1);
                    }
                    layout.bucket_words[bucket] =
                        static_cast<typename layout_type::word_type>(displacement);
                    placed = true;
                    break;
                }
                if (!placed) {
                    placed_all = false;
                    break;
                }
            }

            if (placed_all) {
                using word_layout = bucket_word_layout<N>;
                for (std::size_t bucket = 0; bucket < N; ++bucket) {
                    if (counts[bucket] == 0) {
                        layout.bucket_words[bucket] = 0;
                        continue;
                    }
                    const std::uint64_t displacement = layout.bucket_words[bucket];
                    std::uint64_t mask = 0;
                    for (std::uint32_t j = bucket_starts[bucket];
                         j < bucket_starts[bucket + 1]; ++j) {
                        mask |= word_layout::bloom_bit(hashes[bucket_members[j]]);
                    }
                    layout.bucket_words[bucket] =
                        static_cast<typename layout_type::word_type>(
                            displacement | (mask << word_layout::displacement_bits));
                }
                for (std::size_t slot = 0; slot < N; ++slot) {
                    layout.ranked_sources[slot] = owner[slot] - 1;
                }
                layout.seed = seed;
                return layout;
            }
        }
        throw construction_error{
            "tessera: could not build a perfect hash; use a stronger Hash or raise the constexpr limits"};
    }
}

} // namespace detail


/// An immutable, compile-time-built minimal-perfect-hash map with STL-like lookup.
///
/// N is the exact number of entries.  Keys are unique, Hash and Equal are
/// stateless policies, and lookup never allocates or modifies the map.  The
/// default Hash is constexpr-friendly for integers, enums, std::string and
/// std::string_view; provide a custom Hash for other constexpr keys.  A map
/// with structural Key and Value types may be a template<auto Map> argument.
template <class Key, class Value, std::size_t N, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
class map {
    static_assert(N < (std::numeric_limits<std::uint32_t>::max)());

    static constexpr std::size_t bucket_count_ = detail::perfect_bucket_count(N);

    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    static constexpr bool is_heterogeneous_query_v = !std::same_as<std::remove_cvref_t<Query>, Key>;

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = std::pair<Key, Value>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = Equal;
    using const_iterator = typename std::array<value_type, N>::const_iterator;
    using iterator = const_iterator;
    using const_reference = const value_type&;
    using bucket_word_type = typename detail::bucket_word_layout<N>::type;

    // Opaque, map-specific table hash.  It deliberately has no public
    // constructor from an integer, so a raw hash cannot be mistaken for a
    // token.  Reuse one token for repeated lookups of equal queries.
    class hashed_key {
        std::uint64_t hash_;
        constexpr explicit hashed_key(std::uint64_t hash) noexcept : hash_(hash) {}
        friend class map;

    public:
        constexpr hashed_key(const hashed_key&) noexcept = default;
        constexpr hashed_key& operator=(const hashed_key&) noexcept = default;
        friend constexpr bool operator==(const hashed_key&, const hashed_key&) noexcept = default;
    };

    // Public to keep the type structural for template<auto Map> parameters.
    // entries_ is stored in perfect-hash slot order: entries_[slot] is the
    // unique key whose lookup slot is slot.  bucket_words_ is one packed
    // (displacement, Bloom mask) record per bucket, and seed_ is the odd
    // compile-time-searched multiplier.  Use make_map() rather than
    // modifying these implementation fields.
    std::array<value_type, N> entries_;
    std::array<bucket_word_type, bucket_count_> bucket_words_;
    std::uint64_t seed_ = 0;

    constexpr map(std::array<value_type, N> entries,
                  std::array<bucket_word_type, bucket_count_> bucket_words,
                  std::uint64_t seed) noexcept(std::is_nothrow_move_constructible_v<value_type>)
        : entries_(std::move(entries)),
          bucket_words_(std::move(bucket_words)),
          seed_(seed) {}

    static constexpr size_type size() noexcept { return N; }
    static constexpr bool empty() noexcept { return N == 0; }
    static constexpr size_type bucket_count() noexcept { return bucket_count_; }
    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    constexpr const_iterator begin() noexcept { return entries_.cbegin(); }
    constexpr const_iterator end() noexcept { return entries_.cend(); }
    constexpr const_iterator cbegin() const noexcept { return entries_.cbegin(); }
    constexpr const_iterator cend() const noexcept { return entries_.cend(); }
    // Equality compares the key/value mapping, not slot order or internal
    // probing state.  It is available when Value itself is equality-comparable.
    friend constexpr bool operator==(const map& lhs, const map& rhs)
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

    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator find(const key_type& key) const
        noexcept(std::is_nothrow_invocable_v<Hash, const key_type&> &&
                 std::is_nothrow_invocable_v<Equal, const key_type&, const key_type&>) {
        return find_impl(key);
    }

    // Precompute the table hash of any query accepted by the regular find.
    // The token is layout-independent for this map type; a different N or
    // Hash requires another token from that map's hash_for().
    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    static constexpr hashed_key hash_for(const Query& query)
        noexcept(std::is_nothrow_invocable_v<Hash, const Query&>) {
        return hashed_key{detail::table_hash<Hash, Key>(query)};
    }

    template <class Query>
        requires(is_heterogeneous_query_v<Query>)
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator find(const Query& query) const
        noexcept(std::is_nothrow_invocable_v<Hash, const Query&> &&
                 std::is_nothrow_invocable_v<Equal, const key_type&, const Query&>) {
        return find_impl(query);
    }

    // The two-argument lookup reuses hash_for() and still verifies the full key.
    // Precondition: token was produced by hash_for() on an equal query from a
    // map with the same Key, Hash and N.  A mismatched token may miss an entry;
    // it can never return an entry whose stored key is unequal to query.
    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator
    find(const Query& query, const hashed_key& token) const
        noexcept(std::is_nothrow_invocable_v<Hash, const Query&> &&
                 std::is_nothrow_invocable_v<Equal, const key_type&, const Query&>) {
        return find_hashed(query, token.hash_);
    }

    TESSERA_DETAIL_FORCE_INLINE constexpr bool contains(const key_type& key) const
        noexcept(noexcept(find(key))) {
        return find(key) != end();
    }

    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr bool
    contains(const Query& query, const hashed_key& token) const
        noexcept(noexcept(find(query, token))) {
        return find(query, token) != end();
    }

    template <class Query>
        requires(is_heterogeneous_query_v<Query>)
    TESSERA_DETAIL_FORCE_INLINE constexpr bool contains(const Query& query) const
        noexcept(noexcept(find(query))) {
        return find(query) != end();
    }

    TESSERA_DETAIL_FORCE_INLINE constexpr size_type count(const key_type& key) const
        noexcept(noexcept(find(key))) {
        return contains(key) ? size_type{1} : size_type{0};
    }

    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr size_type
    count(const Query& query, const hashed_key& token) const
        noexcept(noexcept(find(query, token))) {
        return contains(query, token) ? size_type{1} : size_type{0};
    }

    template <class Query>
        requires(is_heterogeneous_query_v<Query>)
    TESSERA_DETAIL_FORCE_INLINE constexpr size_type count(const Query& query) const
        noexcept(noexcept(find(query))) {
        return contains(query) ? size_type{1} : size_type{0};
    }

    constexpr const Value& at(const key_type& key) const { return at_impl(key); }

    template <class Query>
        requires detail::queryable<Hash, Equal, Key, Query>
    constexpr const Value& at(const Query& query, const hashed_key& token) const {
        return at_hashed(query, token.hash_);
    }

    template <class Query>
        requires(is_heterogeneous_query_v<Query>)
    constexpr const Value& at(const Query& query) const { return at_impl(query); }

    // Precondition: key is present.  Unlike std::map::operator[], this read-only
    // map cannot insert; a missing key is undefined behaviour.  Use at() or find()
    // when absence is possible.
    constexpr const Value& operator[](const key_type& key) const noexcept(noexcept(find(key))) {
        return find(key)->second;
    }

private:
    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator
    find_impl(const Query& query) const
        noexcept(std::is_nothrow_invocable_v<Hash, const Query&> &&
                 std::is_nothrow_invocable_v<Equal, const key_type&, const Query&>) {
        if constexpr (N == 0) {
            return end();
        } else {
            const std::uint64_t hash = detail::table_hash<Hash, Key>(query);
            return find_hashed(query, hash);
        }
    }

    template <class Query>
    TESSERA_DETAIL_FORCE_INLINE constexpr const_iterator
    find_hashed(const Query& query, std::uint64_t hash) const
        noexcept(std::is_nothrow_invocable_v<Hash, const Query&> &&
                 std::is_nothrow_invocable_v<Equal, const key_type&, const Query&>) {
        if constexpr (N == 0) {
            return end();
        } else {
            // This is the complete lookup: one table hash, one seeded
            // multiply and two range reductions, one packed bucket-word load,
            // one Bloom-bit filter, one cyclic add and one complete-key
            // verification.  There is no probe loop and no second index.
            using word_layout = detail::bucket_word_layout<N>;
            const detail::split_hash split = detail::split_table_hash<N>(hash, seed_);
            const std::uint64_t word = bucket_words_[split.bucket];
            const std::uint64_t bloom =
                (word >> word_layout::displacement_bits) & word_layout::mask_field_mask;
            if ((bloom & word_layout::bloom_bit(hash)) == 0) {
                return end();
            }
            std::uint64_t slot =
                static_cast<std::uint64_t>(split.base) +
                (word & word_layout::displacement_mask);
            if (slot >= N) slot -= N;
            const std::size_t index = static_cast<std::size_t>(slot);
            if (!detail::equal_to_query<Equal>(entries_[index].first, query)) {
                return end();
            }
            return entries_.begin() + static_cast<difference_type>(index);
        }
    }

    template <class Query>
    constexpr const Value& at_impl(const Query& query) const {
        const const_iterator it = find_impl(query);
        if (it == end()) {
            throw out_of_range{"tessera::map::at: key not found"};
        }
        return it->second;
    }

    template <class Query>
    constexpr const Value& at_hashed(const Query& query, std::uint64_t hash) const {
        const const_iterator it = find_hashed(query, hash);
        if (it == end()) {
            throw out_of_range{"tessera::map::at: key not found"};
        }
        return it->second;
    }

    static_assert(std::is_empty_v<Hash> && std::default_initializable<Hash>);
    static_assert(std::is_empty_v<Equal> && std::default_initializable<Equal>);
    static_assert(detail::queryable<Hash, Equal, Key, Key>);
};

namespace detail {

template <class Key, class Value, std::size_t N, class Hash, class Equal>
constexpr auto build_map(std::array<std::pair<Key, Value>, N> entries) {
    // By value: an lvalue array factory copies once; a moved array, including
    // the explicit-brace overloads, keeps move-only keys and values possible.
    auto layout = build_layout<Key, N, Hash, Equal>(
        [&entries](std::size_t i) -> const Key& { return entries[i].first; });
    auto ordered = reorder_items(entries, layout.ranked_sources, std::make_index_sequence<N>{});
    return map<Key, Value, N, Hash, Equal>{
        std::move(ordered), std::move(layout.bucket_words), layout.seed};
}

} // namespace detail

// A C array is copied: its elements are const.  A std::array is passed by value,
// so an lvalue copies and an rvalue (or std::move) transfers its storage.
template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>, std::size_t N>
constexpr auto make_map(const std::pair<Key, Value> (&items)[N])
    -> map<Key, Value, N, Hash, Equal> {
    return detail::build_map<Key, Value, N, Hash, Equal>(
        detail::copy_items<Key, Value, N>(items, std::make_index_sequence<N>{}));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>, std::size_t N>
constexpr auto make_map(std::array<std::pair<Key, Value>, N> items)
    -> map<Key, Value, N, Hash, Equal> {
    return detail::build_map<Key, Value, N, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map() -> map<Key, Value, 0, Hash, Equal> {
    return {std::array<std::pair<Key, Value>, 0>{},
            std::array<typename map<Key, Value, 0, Hash, Equal>::bucket_word_type, 0>{}, 0};
}


/// Explicitly typed braced entries: 1..32 entries, with the count chosen by overload resolution.
///   auto http = tessera::make_map<std::string_view, int>({"OK", 200}, {"CREATED", 201});
/// The braced parameter type is deliberately distinct from std::pair. Pass a std::array or
/// C array for larger tables, or when the entries are already std::pair objects.

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0)
    -> map<Key, Value, 1, Hash, Equal> {
    std::array<std::pair<Key, Value>, 1> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1)
    -> map<Key, Value, 2, Hash, Equal> {
    std::array<std::pair<Key, Value>, 2> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2)
    -> map<Key, Value, 3, Hash, Equal> {
    std::array<std::pair<Key, Value>, 3> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3)
    -> map<Key, Value, 4, Hash, Equal> {
    std::array<std::pair<Key, Value>, 4> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4)
    -> map<Key, Value, 5, Hash, Equal> {
    std::array<std::pair<Key, Value>, 5> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5)
    -> map<Key, Value, 6, Hash, Equal> {
    std::array<std::pair<Key, Value>, 6> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6)
    -> map<Key, Value, 7, Hash, Equal> {
    std::array<std::pair<Key, Value>, 7> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7)
    -> map<Key, Value, 8, Hash, Equal> {
    std::array<std::pair<Key, Value>, 8> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8)
    -> map<Key, Value, 9, Hash, Equal> {
    std::array<std::pair<Key, Value>, 9> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9)
    -> map<Key, Value, 10, Hash, Equal> {
    std::array<std::pair<Key, Value>, 10> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10)
    -> map<Key, Value, 11, Hash, Equal> {
    std::array<std::pair<Key, Value>, 11> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11)
    -> map<Key, Value, 12, Hash, Equal> {
    std::array<std::pair<Key, Value>, 12> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12)
    -> map<Key, Value, 13, Hash, Equal> {
    std::array<std::pair<Key, Value>, 13> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13)
    -> map<Key, Value, 14, Hash, Equal> {
    std::array<std::pair<Key, Value>, 14> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14)
    -> map<Key, Value, 15, Hash, Equal> {
    std::array<std::pair<Key, Value>, 15> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15)
    -> map<Key, Value, 16, Hash, Equal> {
    std::array<std::pair<Key, Value>, 16> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16)
    -> map<Key, Value, 17, Hash, Equal> {
    std::array<std::pair<Key, Value>, 17> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17)
    -> map<Key, Value, 18, Hash, Equal> {
    std::array<std::pair<Key, Value>, 18> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18)
    -> map<Key, Value, 19, Hash, Equal> {
    std::array<std::pair<Key, Value>, 19> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19)
    -> map<Key, Value, 20, Hash, Equal> {
    std::array<std::pair<Key, Value>, 20> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20)
    -> map<Key, Value, 21, Hash, Equal> {
    std::array<std::pair<Key, Value>, 21> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21)
    -> map<Key, Value, 22, Hash, Equal> {
    std::array<std::pair<Key, Value>, 22> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22)
    -> map<Key, Value, 23, Hash, Equal> {
    std::array<std::pair<Key, Value>, 23> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23)
    -> map<Key, Value, 24, Hash, Equal> {
    std::array<std::pair<Key, Value>, 24> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24)
    -> map<Key, Value, 25, Hash, Equal> {
    std::array<std::pair<Key, Value>, 25> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25)
    -> map<Key, Value, 26, Hash, Equal> {
    std::array<std::pair<Key, Value>, 26> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26)
    -> map<Key, Value, 27, Hash, Equal> {
    std::array<std::pair<Key, Value>, 27> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26, detail::braced_entry<Key, Value> a27)
    -> map<Key, Value, 28, Hash, Equal> {
    std::array<std::pair<Key, Value>, 28> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}, std::pair<Key, Value>{std::move(a27.key), std::move(a27.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26, detail::braced_entry<Key, Value> a27, detail::braced_entry<Key, Value> a28)
    -> map<Key, Value, 29, Hash, Equal> {
    std::array<std::pair<Key, Value>, 29> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}, std::pair<Key, Value>{std::move(a27.key), std::move(a27.value)}, std::pair<Key, Value>{std::move(a28.key), std::move(a28.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26, detail::braced_entry<Key, Value> a27, detail::braced_entry<Key, Value> a28, detail::braced_entry<Key, Value> a29)
    -> map<Key, Value, 30, Hash, Equal> {
    std::array<std::pair<Key, Value>, 30> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}, std::pair<Key, Value>{std::move(a27.key), std::move(a27.value)}, std::pair<Key, Value>{std::move(a28.key), std::move(a28.value)}, std::pair<Key, Value>{std::move(a29.key), std::move(a29.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26, detail::braced_entry<Key, Value> a27, detail::braced_entry<Key, Value> a28, detail::braced_entry<Key, Value> a29, detail::braced_entry<Key, Value> a30)
    -> map<Key, Value, 31, Hash, Equal> {
    std::array<std::pair<Key, Value>, 31> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}, std::pair<Key, Value>{std::move(a27.key), std::move(a27.value)}, std::pair<Key, Value>{std::move(a28.key), std::move(a28.value)}, std::pair<Key, Value>{std::move(a29.key), std::move(a29.value)}, std::pair<Key, Value>{std::move(a30.key), std::move(a30.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

template <class Key, class Value, class Hash = detail::default_hash<Key>,
          class Equal = std::equal_to<>>
constexpr auto make_map(detail::braced_entry<Key, Value> a0, detail::braced_entry<Key, Value> a1, detail::braced_entry<Key, Value> a2, detail::braced_entry<Key, Value> a3, detail::braced_entry<Key, Value> a4, detail::braced_entry<Key, Value> a5, detail::braced_entry<Key, Value> a6, detail::braced_entry<Key, Value> a7, detail::braced_entry<Key, Value> a8, detail::braced_entry<Key, Value> a9, detail::braced_entry<Key, Value> a10, detail::braced_entry<Key, Value> a11, detail::braced_entry<Key, Value> a12, detail::braced_entry<Key, Value> a13, detail::braced_entry<Key, Value> a14, detail::braced_entry<Key, Value> a15, detail::braced_entry<Key, Value> a16, detail::braced_entry<Key, Value> a17, detail::braced_entry<Key, Value> a18, detail::braced_entry<Key, Value> a19, detail::braced_entry<Key, Value> a20, detail::braced_entry<Key, Value> a21, detail::braced_entry<Key, Value> a22, detail::braced_entry<Key, Value> a23, detail::braced_entry<Key, Value> a24, detail::braced_entry<Key, Value> a25, detail::braced_entry<Key, Value> a26, detail::braced_entry<Key, Value> a27, detail::braced_entry<Key, Value> a28, detail::braced_entry<Key, Value> a29, detail::braced_entry<Key, Value> a30, detail::braced_entry<Key, Value> a31)
    -> map<Key, Value, 32, Hash, Equal> {
    std::array<std::pair<Key, Value>, 32> items{std::pair<Key, Value>{std::move(a0.key), std::move(a0.value)}, std::pair<Key, Value>{std::move(a1.key), std::move(a1.value)}, std::pair<Key, Value>{std::move(a2.key), std::move(a2.value)}, std::pair<Key, Value>{std::move(a3.key), std::move(a3.value)}, std::pair<Key, Value>{std::move(a4.key), std::move(a4.value)}, std::pair<Key, Value>{std::move(a5.key), std::move(a5.value)}, std::pair<Key, Value>{std::move(a6.key), std::move(a6.value)}, std::pair<Key, Value>{std::move(a7.key), std::move(a7.value)}, std::pair<Key, Value>{std::move(a8.key), std::move(a8.value)}, std::pair<Key, Value>{std::move(a9.key), std::move(a9.value)}, std::pair<Key, Value>{std::move(a10.key), std::move(a10.value)}, std::pair<Key, Value>{std::move(a11.key), std::move(a11.value)}, std::pair<Key, Value>{std::move(a12.key), std::move(a12.value)}, std::pair<Key, Value>{std::move(a13.key), std::move(a13.value)}, std::pair<Key, Value>{std::move(a14.key), std::move(a14.value)}, std::pair<Key, Value>{std::move(a15.key), std::move(a15.value)}, std::pair<Key, Value>{std::move(a16.key), std::move(a16.value)}, std::pair<Key, Value>{std::move(a17.key), std::move(a17.value)}, std::pair<Key, Value>{std::move(a18.key), std::move(a18.value)}, std::pair<Key, Value>{std::move(a19.key), std::move(a19.value)}, std::pair<Key, Value>{std::move(a20.key), std::move(a20.value)}, std::pair<Key, Value>{std::move(a21.key), std::move(a21.value)}, std::pair<Key, Value>{std::move(a22.key), std::move(a22.value)}, std::pair<Key, Value>{std::move(a23.key), std::move(a23.value)}, std::pair<Key, Value>{std::move(a24.key), std::move(a24.value)}, std::pair<Key, Value>{std::move(a25.key), std::move(a25.value)}, std::pair<Key, Value>{std::move(a26.key), std::move(a26.value)}, std::pair<Key, Value>{std::move(a27.key), std::move(a27.value)}, std::pair<Key, Value>{std::move(a28.key), std::move(a28.value)}, std::pair<Key, Value>{std::move(a29.key), std::move(a29.value)}, std::pair<Key, Value>{std::move(a30.key), std::move(a30.value)}, std::pair<Key, Value>{std::move(a31.key), std::move(a31.value)}};
    return make_map<Key, Value, Hash, Equal>(std::move(items));
}

} // namespace tessera

#endif // TESSERA_TESSERA_HPP
