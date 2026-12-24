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

// XOR of the low and high halves of a 64x64 -> 128-bit product.  A single
// multiply-and-fold spreads integer identities over the full 64-bit range.
constexpr std::uint64_t mum_mix(std::uint64_t value,
                                std::uint64_t constant = 0x9e3779b97f4a7c15ULL) noexcept {
    return mum_pair(value, constant);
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
// bucket nor the slot components are known until the complete key has been mixed.  The XXH64 path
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
TESSERA_DETAIL_FORCE_INLINE constexpr std::uint64_t hash_bytes_medium(std::string_view text) noexcept {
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
TESSERA_DETAIL_NOINLINE constexpr std::uint64_t hash_bytes_over16(std::string_view text) noexcept {
    if (text.size() <= 144) return hash_bytes_medium(text);
    return hash_bytes_long(text);
}

// Returns the same value for std::string and std::string_view keys, so
// heterogeneous lookup keeps working.  The table uses the returned 64 bits
// for its seeded split into the bucket lane and the two slot components.
//
// Strings of at most 16 bytes are the common case for keys such as route or
// status names.  They need neither the stripe loop nor an out-of-line call,
// and one two-operand MUM covers every byte: the table's seeded multiply
// supplies the following full-width mixing step.  Exactly 16 bytes have two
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
    // One MUM, not two: the length rides in the top byte of the second
    // operand, which is otherwise a constant, so it still separates keys of
    // different lengths without costing a multiply.  Measured on the ticker
    // dataset, this is worth about 2 ns of an 8 ns miss lookup.
    return mum_pair(first ^ secret,
                    last ^ seed ^ (static_cast<std::uint64_t>(size) << 56));
}

} // namespace tessera::detail

#endif // TESSERA_DETAIL_HASH_HPP
