#ifndef TESSERA_DETAIL_HASH_HPP
#define TESSERA_DETAIL_HASH_HPP

// Hashing primitives: the 64-bit mixers, the portable 128-bit product, the
// XXH64 construction used for long keys and the small-string-aware dispatch
// that ordinary identifiers and phrases take.

#include <tessera/detail/config.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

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

#endif // TESSERA_DETAIL_HASH_HPP
