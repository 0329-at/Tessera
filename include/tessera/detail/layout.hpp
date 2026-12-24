#ifndef TESSERA_DETAIL_LAYOUT_HPP
#define TESSERA_DETAIL_LAYOUT_HPP

// The compiled layout: how one bucket word is packed, and how a seeded hash
// splits into the bucket lane and the two slot components.

#include <tessera/detail/hash.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace tessera::detail {

// One odd 64-bit seed multiplier does all of the table-specific mixing.  Its
// high half selects the bucket and supplies the additive component f2; its low
// half is the multiplicative component f1.  Changing the odd multiplier changes
// all three; the compile-time seed search relies on that.
struct split_hash {
    std::uint32_t bucket;
    std::uint32_t f1;
    std::uint32_t f2;
};

template <std::size_t Range>
constexpr std::uint32_t reduce_to_range(std::uint32_t value) noexcept {
    if constexpr (Range <= 1) {
        return 0;
    } else if constexpr ((Range & (Range - 1)) == 0) {
        return value >> (32 - std::countr_zero(static_cast<std::uint32_t>(Range)));
    } else {
        return static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(value) * Range) >> 32);
    }
}

// Split an already seeded table hash into the bucket lane and the two slot
// components of CHD's displacement pair.
template <std::size_t Slots, std::size_t Buckets>
constexpr split_hash split_table_hash(std::uint64_t mixed) noexcept {
    const std::uint32_t high = static_cast<std::uint32_t>(mixed >> 32);
    return {reduce_to_range<Buckets>(high), static_cast<std::uint32_t>(mixed), high};
}

// One packed word per bucket: the two parameters of that bucket's displacement
// pair.
//
//   bits [0, offset_bits)             slot offset, applied after the reduction
//   bits [offset_bits, field_bits)    multiplier for the f1 component
//
// A key's slot is  reduce(f1 * multiplier + f2) + offset  (mod Slots).  The
// offset lives in slot space, which is what lets a single-key bucket use
// multiplier 0 and name its slot directly.
//
// There is no per-bucket filter: CHD stores the displacement pair and nothing
// else, so an absent key is rejected by the complete key comparison.  The word
// is as narrow as the two fields allow, and the element type is the smallest
// that holds them.
template <std::size_t Slots>
struct bucket_word_layout {
    static constexpr std::size_t offset_bits =
        Slots <= 1 ? 0 : static_cast<std::size_t>(std::bit_width(Slots - 1));
    static constexpr std::size_t multiplier_bits = 8;
    static constexpr std::size_t field_bits = offset_bits + multiplier_bits;

    static constexpr std::size_t word_bits =
        field_bits <= 8 ? 8 : field_bits <= 16 ? 16 : field_bits <= 32 ? 32 : 64;

    using type = std::conditional_t<
        word_bits == 8, std::uint8_t,
        std::conditional_t<word_bits == 16, std::uint16_t,
                           std::conditional_t<word_bits == 32, std::uint32_t,
                                              std::uint64_t>>>;

    static constexpr std::uint64_t offset_mask =
        (std::uint64_t{1} << offset_bits) - 1;
    static constexpr std::uint64_t multiplier_mask =
        (std::uint64_t{1} << multiplier_bits) - 1;

    // The offset is applied before the reduction, scaled by this shift.  One
    // offset step then moves at most one slot, because 2^offset_shift is at
    // most 2^32 / Slots, and the 32-bit wrap-around takes care of the modulus,
    // so the lookup needs no conditional subtract.
    static constexpr std::size_t offset_shift =
        offset_bits == 0 ? 0 : 32 - offset_bits;

    static constexpr std::uint64_t pack(std::uint64_t offset,
                                        std::uint64_t multiplier) noexcept {
        return offset | (multiplier << offset_bits);
    }
};

} // namespace tessera::detail

#endif // TESSERA_DETAIL_LAYOUT_HPP
