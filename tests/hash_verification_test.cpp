// Hash-algorithm verification and bounded exhaustive checks.
//
// These tests verify the hash/equality primitives independently of the table:
//   * pinned boundary vectors (constexpr and runtime must agree),
//   * differential comparison against a straightforward short/medium model and
//     against the standard XXH64 reference for lengths over 288 bytes,
//   * complete small-domain collision checks and every-bit dependence,
//   * exhaustive keys_equal equivalence against std::string_view::operator==,
//   * compile-time invariants on the secret table.

#include <tessera/tessera.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using u64 = std::uint64_t;
using u8 = unsigned char;

constexpr u64 splitmix64(u64 x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

consteval std::array<char, 320> make_pattern() {
    std::array<char, 320> data{};
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<char>((i * 37 + 11) & 0xFF);
    return data;
}
inline constexpr auto pattern = make_pattern();

// ---------------------------------------------------------------------------
// Pinned boundary vectors: compile-time and run-time hashing must agree.
// ---------------------------------------------------------------------------

static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 0}) ==
              0x1ff5c2923a788d2cULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 1}) ==
              0xff50368a47ccf117ULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 3}) ==
              0x71797984b52b8128ULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 16}) ==
              0xe6f2879180693fb0ULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 17}) ==
              0x05573aa588dcc6fdULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 32}) ==
              0xb3549ccbeaf9bdbcULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 33}) ==
              0xe94ef3eefe7a196eULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 64}) ==
              0xeccba1703e79e8c5ULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 144}) ==
              0x054b3e8e20bec77bULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 145}) ==
              0xad080b8a1aed5c9bULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 288}) ==
              0x26cd0bca3e28f93fULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 289}) ==
              0x40a6f04b1eeb36a4ULL);
static_assert(tessera::detail::hash_bytes(std::string_view{pattern.data(), 320}) ==
              0x568c4eef0d8f9234ULL);
static_assert(tessera::detail::hash_bytes("OK") == 0x9936a4091a3cbf66ULL);

constexpr std::size_t pinned_lengths[] = {0, 1, 3, 16, 17, 32, 33, 64, 144, 145, 288, 289, 320};
constexpr u64 pinned_values[] = {
    0x1ff5c2923a788d2cULL, 0xff50368a47ccf117ULL, 0x71797984b52b8128ULL,
    0xe6f2879180693fb0ULL, 0x05573aa588dcc6fdULL, 0xb3549ccbeaf9bdbcULL,
    0xe94ef3eefe7a196eULL, 0xeccba1703e79e8c5ULL, 0x054b3e8e20bec77bULL,
    0xad080b8a1aed5c9bULL, 0x26cd0bca3e28f93fULL, 0x40a6f04b1eeb36a4ULL,
    0x568c4eef0d8f9234ULL,
};

TEST(HashVerification, PinnedBoundaryVectorsHoldAtRuntime) {
    for (std::size_t i = 0; i < std::size(pinned_lengths); ++i) {
        const std::string owned(pattern.data(), pinned_lengths[i]);
        EXPECT_EQ(tessera::detail::hash_bytes(std::string_view{owned}), pinned_values[i])
            << "length " << pinned_lengths[i];
        EXPECT_EQ(tessera::detail::hash_bytes(owned), pinned_values[i])
            << "length " << pinned_lengths[i];
    }
    EXPECT_EQ(tessera::detail::hash_bytes(std::string{"OK"}), 0x9936a4091a3cbf66ULL);
    EXPECT_EQ(tessera::detail::hash_bytes(std::string_view{"OK"}), 0x9936a4091a3cbf66ULL);
}

// ---------------------------------------------------------------------------
// Independent reference models.
// ---------------------------------------------------------------------------

__extension__ using ref_uint128 = unsigned __int128;

u64 ref_mum(u64 lhs, u64 rhs) {
    const ref_uint128 product = static_cast<ref_uint128>(lhs) * rhs;
    return static_cast<u64>(product) ^ static_cast<u64>(product >> 64);
}

u64 ref_load_le64(std::string_view text, std::size_t offset) {
    u64 value = 0;
    for (std::size_t i = 0; i < 8; ++i)
        value |= static_cast<u64>(static_cast<u8>(text[offset + i])) << (8 * i);
    return value;
}

u64 ref_load_le32(std::string_view text, std::size_t offset) {
    u64 value = 0;
    for (std::size_t i = 0; i < 4; ++i)
        value |= static_cast<u64>(static_cast<u8>(text[offset + i])) << (8 * i);
    return value;
}

// Straightforward model of the documented 0..288-byte construction.
u64 ref_short_medium_hash(std::string_view text) {
    constexpr u64 seed = 0xa0761d6478bd642fULL;
    constexpr u64 secret = 0xe7037ed1a0b428dbULL;
    const std::size_t size = text.size();
    const auto byte = [&text](std::size_t i) {
        return static_cast<u64>(static_cast<u8>(text[i]));
    };
    if (size <= 16) {
        if (size == 16)
            return ref_mum(ref_load_le64(text, 0) ^ secret,
                           ref_load_le64(text, 8) ^ seed ^ (static_cast<u64>(size) << 56));
        u64 first = 0;
        u64 last = 0;
        if (size >= 8) {
            first = ref_load_le64(text, 0);
            last = ref_load_le64(text, size - 8);
        } else if (size >= 4) {
            first = ref_load_le32(text, 0);
            last = ref_load_le32(text, size - 4);
        } else if (size != 0) {
            first = byte(0) | (byte(size / 2) << 8) | (byte(size - 1) << 16);
        }
        return ref_mum(first ^ secret, last ^ seed ^ (static_cast<u64>(size) << 56));
    }
    const auto& secrets = tessera::detail::medium_secrets;
    const auto block = [&](std::size_t offset, std::size_t secret_index) {
        return ref_mum(ref_load_le64(text, offset) ^ secrets[secret_index],
                       ref_load_le64(text, offset + 8) ^ secrets[secret_index + 1]);
    };
    u64 folded = block(0, 0) ^ block(size - 16, 2);
    for (std::size_t offset = 16; offset + 16 < size; offset += 16)
        folded ^= block(offset, 2 + offset / 8);
    return ref_mum(folded ^ (secrets[1] ^ static_cast<u64>(size)),
                   secrets[0] ^ 0x9e3779b97f4a7c15ULL);
}

// Standard XXH64, seed 0.
u64 ref_rotl(u64 x, int r) { return (x << r) | (x >> (64 - r)); }

u64 ref_xround(u64 acc, u64 input) {
    constexpr u64 p1 = 0x9E3779B185EBCA87ULL;
    constexpr u64 p2 = 0xC2B2AE3D27D4EB4FULL;
    acc += input * p2;
    acc = ref_rotl(acc, 31);
    return acc * p1;
}

u64 ref_xxh64(std::string_view text) {
    constexpr u64 p1 = 0x9E3779B185EBCA87ULL;
    constexpr u64 p2 = 0xC2B2AE3D27D4EB4FULL;
    constexpr u64 p3 = 0x165667B19E3779F9ULL;
    constexpr u64 p4 = 0x85EBCA77C2B2AE63ULL;
    constexpr u64 p5 = 0x27D4EB2F165667C5ULL;
    const std::size_t size = text.size();
    std::size_t offset = 0;
    u64 h;
    if (size >= 32) {
        u64 v1 = p1 + p2;
        u64 v2 = p2;
        u64 v3 = 0;
        u64 v4 = 0 - p1;
        while (offset + 32 <= size) {
            v1 = ref_xround(v1, ref_load_le64(text, offset));
            v2 = ref_xround(v2, ref_load_le64(text, offset + 8));
            v3 = ref_xround(v3, ref_load_le64(text, offset + 16));
            v4 = ref_xround(v4, ref_load_le64(text, offset + 24));
            offset += 32;
        }
        h = ref_rotl(v1, 1) + ref_rotl(v2, 7) + ref_rotl(v3, 12) + ref_rotl(v4, 18);
        const auto merge = [&h](u64 value) {
            h ^= ref_xround(0, value);
            h = h * p1 + p4;
        };
        merge(v1);
        merge(v2);
        merge(v3);
        merge(v4);
    } else {
        h = p5;
    }
    h += static_cast<u64>(size);
    while (offset + 8 <= size) {
        h ^= ref_xround(0, ref_load_le64(text, offset));
        h = ref_rotl(h, 27) * p1 + p4;
        offset += 8;
    }
    if (offset + 4 <= size) {
        h ^= ref_load_le32(text, offset) * p1;
        h = ref_rotl(h, 23) * p2 + p3;
        offset += 4;
    }
    while (offset < size) {
        h ^= static_cast<u64>(static_cast<u8>(text[offset])) * p5;
        h = ref_rotl(h, 11) * p1;
        ++offset;
    }
    h ^= h >> 33;
    h *= p2;
    h ^= h >> 29;
    h *= p3;
    h ^= h >> 32;
    return h;
}

TEST(HashVerification, MatchesIndependentShortAndMediumModel) {
    u64 state = 0x0ddc0ffee1234567ULL;
    std::string data;
    for (std::size_t length = 0; length <= 288; ++length) {
        data.assign(length, '\0');
        for (std::size_t i = 0; i < length; ++i) {
            state = splitmix64(state + i);
            data[i] = static_cast<char>(state & 0xFF);
        }
        ASSERT_EQ(tessera::detail::hash_bytes(data), ref_short_medium_hash(data))
            << "length " << length;
    }
    for (std::size_t length : {0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64,
                               65, 127, 143, 144, 145, 255, 256, 287, 288}) {
        const std::string zeros(length, '\0');
        const std::string ones(length, '\xFF');
        EXPECT_EQ(tessera::detail::hash_bytes(zeros), ref_short_medium_hash(zeros)) << length;
        EXPECT_EQ(tessera::detail::hash_bytes(ones), ref_short_medium_hash(ones)) << length;
    }
}

TEST(HashVerification, MatchesStandardXxh64Beyond288Bytes) {
    u64 state = 0x9e3779b97f4a7c15ULL;
    std::string data;
    for (std::size_t length = 289; length <= 600; ++length) {
        data.assign(length, '\0');
        for (std::size_t i = 0; i < length; ++i) {
            state = splitmix64(state + i * 131);
            data[i] = static_cast<char>(state & 0xFF);
        }
        ASSERT_EQ(tessera::detail::hash_bytes(data), ref_xxh64(data)) << "length " << length;
    }
    for (std::size_t length : {289, 300, 320, 511, 512, 513, 1024}) {
        const std::string zeros(length, '\0');
        const std::string ones(length, '\xFF');
        EXPECT_EQ(tessera::detail::hash_bytes(zeros), ref_xxh64(zeros)) << length;
        EXPECT_EQ(tessera::detail::hash_bytes(ones), ref_xxh64(ones)) << length;
    }
}

// ---------------------------------------------------------------------------
// Exhaustive checks on finite domains.
// ---------------------------------------------------------------------------

TEST(HashVerification, ExhaustiveSmallDomainHashesAreDistinct) {
    std::vector<u64> hashes;
    hashes.reserve(1 + 256 + 65536 + 1344);
    hashes.push_back(tessera::detail::hash_bytes(std::string_view{}));
    char buffer[5];
    for (int a = 0; a < 256; ++a) {
        buffer[0] = static_cast<char>(a);
        hashes.push_back(tessera::detail::hash_bytes(std::string_view{buffer, 1}));
    }
    for (int a = 0; a < 256; ++a) {
        for (int b = 0; b < 256; ++b) {
            buffer[0] = static_cast<char>(a);
            buffer[1] = static_cast<char>(b);
            hashes.push_back(tessera::detail::hash_bytes(std::string_view{buffer, 2}));
        }
    }
    // All strings of length 3..5 over a four-byte alphabet with boundary bytes.
    constexpr char alphabet[4] = {0x00, 0x01, static_cast<char>(0x80), static_cast<char>(0xFF)};
    for (int length = 3; length <= 5; ++length) {
        const int total = 1 << (2 * length);
        for (int code = 0; code < total; ++code) {
            int value = code;
            for (int i = 0; i < length; ++i) {
                buffer[i] = alphabet[value & 3];
                value >>= 2;
            }
            hashes.push_back(tessera::detail::hash_bytes(std::string_view{buffer, static_cast<std::size_t>(length)}));
        }
    }
    ASSERT_EQ(hashes.size(), 1u + 256u + 65536u + 1344u);
    std::sort(hashes.begin(), hashes.end());
    std::size_t collisions = 0;
    for (std::size_t i = 1; i < hashes.size(); ++i)
        if (hashes[i] == hashes[i - 1]) ++collisions;
    EXPECT_EQ(collisions, 0u);
}

TEST(HashVerification, LengthSeparatesAllZeroAndHighBitKeys) {
    for (int fill : {0x00, 0xFF}) {
        std::vector<u64> hashes;
        for (std::size_t length = 0; length <= 320; ++length) {
            const std::string key(length, static_cast<char>(fill));
            hashes.push_back(tessera::detail::hash_bytes(key));
        }
        std::vector<u64> sorted = hashes;
        std::sort(sorted.begin(), sorted.end());
        EXPECT_EQ(std::adjacent_find(sorted.begin(), sorted.end()), sorted.end())
            << "fill " << fill;
    }
}

TEST(HashVerification, EveryInputBitChangesTheHash) {
    constexpr std::size_t boundaries[] = {48, 63, 64, 65, 95, 96, 97, 127, 128, 129,
                                          143, 144, 145, 255, 256, 287, 288, 289, 319, 320};
    std::vector<std::size_t> lengths;
    for (std::size_t length = 0; length <= 40; ++length) lengths.push_back(length);
    for (std::size_t length : boundaries) lengths.push_back(length);
    for (std::size_t length : lengths) {
        std::string base(length, '\0');
        for (std::size_t i = 0; i < length; ++i)
            base[i] = static_cast<char>(splitmix64(0x48415348ULL + i * 131 + length) & 0xFF);
        const u64 original = tessera::detail::hash_bytes(base);
        for (std::size_t position = 0; position < length; ++position) {
            for (int bit = 0; bit < 8; ++bit) {
                std::string changed{base};
                changed[position] = static_cast<char>(
                    static_cast<u8>(changed[position]) ^ static_cast<u8>(1u << bit));
                if (tessera::detail::hash_bytes(changed) == original) {
                    ADD_FAILURE() << "hash unchanged for length " << length << " byte " << position
                                  << " bit " << bit;
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// keys_equal: exhaustive equivalence with std::string_view equality.
// ---------------------------------------------------------------------------

constexpr bool keys_equal(const auto& key, const auto& query) {
    return tessera::detail::keys_equal<std::remove_cvref_t<decltype(key)>, std::equal_to<>>(
        key, query);
}

TEST(HashVerification, KeysEqualMatchesStringViewEqualityOnCompleteSmallAlphabetDomain) {
    constexpr char alphabet[4] = {0x00, 0x01, static_cast<char>(0x80), static_cast<char>(0xFF)};
    std::vector<std::string> owned;
    owned.emplace_back();
    char buffer[5];
    for (int length = 1; length <= 4; ++length) {
        const int total = 1 << (2 * length);
        for (int code = 0; code < total; ++code) {
            int value = code;
            for (int i = 0; i < length; ++i) {
                buffer[i] = alphabet[value & 3];
                value >>= 2;
            }
            owned.emplace_back(buffer, static_cast<std::size_t>(length));
        }
    }
    ASSERT_EQ(owned.size(), 341u);
    std::vector<std::string_view> views;
    views.reserve(owned.size());
    for (const auto& s : owned) views.emplace_back(s);

    std::size_t mismatches = 0;
    for (std::size_t i = 0; i < owned.size(); ++i) {
        for (std::size_t j = 0; j < owned.size(); ++j) {
            const bool expected = views[i] == views[j];
            if (keys_equal(views[i], views[j]) != expected) ++mismatches;
            if (keys_equal(owned[i], views[j]) != expected) ++mismatches;
            if (keys_equal(views[i], owned[j]) != expected) ++mismatches;
        }
    }
    EXPECT_EQ(mismatches, 0u);
}

TEST(HashVerification, KeysEqualCoversEveryByteForSmallInteriorLengths) {
    // Lengths 33..60 use the inline overlapping-load path at run time; 61..64
    // crosses to the memcmp path.  Every position must still be compared.
    for (std::size_t length = 33; length <= 64; ++length) {
        std::string base(length, '\0');
        for (std::size_t i = 0; i < length; ++i)
            base[i] = static_cast<char>(splitmix64(0x9a7e1ULL + i * 131 + length) & 0xFF);
        const std::string_view base_view{base};
        ASSERT_TRUE(keys_equal(base_view, base));
        ASSERT_TRUE(keys_equal(base, base_view));
        for (std::size_t position = 0; position < length; ++position) {
            std::string changed{base};
            changed[position] =
                static_cast<char>(static_cast<unsigned char>(changed[position]) ^ 0x40U);
            const std::string_view changed_view{changed};
            EXPECT_FALSE(keys_equal(base_view, changed_view)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(base, changed)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(changed, base_view)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(base_view, changed)) << length << ':' << position;
        }
    }
}

TEST(HashVerification, KeysEqualBoundaryLengthsDifferAtFirstMiddleAndLastByte) {
    for (std::size_t length : {15, 16, 17, 31, 32, 33, 63, 64, 65, 95, 96, 97, 127, 128, 129,
                               143, 144, 145, 255, 256, 287, 288, 289, 320}) {
        std::string base(length, '\0');
        for (std::size_t i = 0; i < length; ++i)
            base[i] = static_cast<char>(splitmix64(0x51a7e1ULL + i * 131 + length) & 0xFF);
        const std::string_view base_view{base};
        ASSERT_TRUE(keys_equal(base_view, base));
        ASSERT_TRUE(keys_equal(base, base_view));
        for (std::size_t position : {std::size_t{0}, length / 2, length - 1}) {
            std::string changed{base};
            changed[position] = static_cast<char>(static_cast<u8>(changed[position]) ^ 0xA5U);
            const std::string_view changed_view{changed};
            EXPECT_FALSE(keys_equal(base_view, changed_view)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(base, changed)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(changed, base_view)) << length << ':' << position;
            EXPECT_FALSE(keys_equal(base_view, changed)) << length << ':' << position;
        }
        std::string longer{base};
        longer.push_back('x');
        EXPECT_FALSE(keys_equal(base_view, std::string_view{longer})) << length;
        EXPECT_FALSE(keys_equal(base, std::string_view{longer})) << length;
    }
}

// ---------------------------------------------------------------------------
// Compile-time invariants on the secret table.
// ---------------------------------------------------------------------------

consteval bool secrets_invariants() {
    constexpr auto& secrets = tessera::detail::medium_secrets;
    if (secrets.size() != 36) return false;
    for (std::size_t i = 0; i < secrets.size(); ++i) {
        if ((secrets[i] & 1ULL) == 0) return false;
        for (std::size_t byte = 0; byte < 8; ++byte) {
            const unsigned value = static_cast<unsigned>((secrets[i] >> (8 * byte)) & 0xFFULL);
            if (std::popcount(value) < 4) return false;
        }
        for (std::size_t j = 0; j < i; ++j)
            if (secrets[i] == secrets[j]) return false;
    }
    return true;
}
static_assert(secrets_invariants());

}  // namespace
