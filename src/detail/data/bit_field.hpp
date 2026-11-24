#pragma once

// Extraction and insertion of channel values at arbitrary bit positions in a
// record, as defined in ASAM MDF 4.3 section 6.26.5.2 ("Reading the Signal
// Value"):
//   1. take the signal bytes starting at byte_offset; their number is
//      ceil((bit_offset + bit_count) / 8)
//   2. for big-endian (Motorola) values, reverse their order
//   3. shift the resulting little-endian number right by bit_offset
//   4. mask to bit_count bits
// MDF 3 uses the same scheme once its start bit is split into byte_offset
// and bit_offset (see BitLayout::from_bit_position).

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace mdf::detail {

struct BitLayout
{
    std::uint32_t byte_offset = 0; ///< first signal byte, relative to the record data
    std::uint8_t bit_offset = 0;   ///< 0..7
    std::uint8_t bit_count = 0;    ///< 1..64
    std::endian byte_order = std::endian::little;

    /// Builds a layout from an absolute bit position (MDF 3 start offset).
    [[nodiscard]] static constexpr BitLayout from_bit_position(std::uint64_t bit_position, std::uint8_t bit_count,
                                                               std::endian order) noexcept
    {
        return {static_cast<std::uint32_t>(bit_position / 8U), static_cast<std::uint8_t>(bit_position % 8U),
                bit_count, order};
    }

    /// Number of bytes touched by the value (1..9).
    [[nodiscard]] constexpr std::uint32_t byte_count() const noexcept
    {
        return (static_cast<std::uint32_t>(bit_offset) + bit_count + 7U) / 8U;
    }

    /// One past the last byte touched, relative to the record data.
    [[nodiscard]] constexpr std::uint64_t end_byte() const noexcept
    {
        return static_cast<std::uint64_t>(byte_offset) + byte_count();
    }

    [[nodiscard]] constexpr bool valid() const noexcept { return bit_offset < 8U && bit_count >= 1U && bit_count <= 64U; }
};

namespace bit_field_detail {

[[nodiscard]] constexpr std::uint64_t low_mask(unsigned bits) noexcept
{
    return bits >= 64U ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1U;
}

} // namespace bit_field_detail

/// Reads an unsigned value. Precondition: layout.valid() and the record holds
/// at least layout.end_byte() bytes.
[[nodiscard]] inline std::uint64_t read_bits(const std::byte* record, const BitLayout& layout) noexcept
{
    assert(layout.valid());
    const std::byte* p = record + layout.byte_offset;
    const unsigned n = layout.byte_count();

    std::uint64_t lo = 0;
    std::uint64_t hi = 0; // 9th byte, only when bit_offset + bit_count > 64
    if (layout.byte_order == std::endian::little) {
        const unsigned m = n < 8U ? n : 8U;
        for (unsigned i = 0; i < m; ++i) {
            lo |= static_cast<std::uint64_t>(p[i]) << (8U * i);
        }
        if (n == 9U) {
            hi = static_cast<std::uint64_t>(p[8]);
        }
    } else {
        // Memory byte i becomes logical (little-endian) byte n - 1 - i.
        for (unsigned i = 0; i < n; ++i) {
            const unsigned j = n - 1U - i;
            if (j < 8U) {
                lo |= static_cast<std::uint64_t>(p[i]) << (8U * j);
            } else {
                hi = static_cast<std::uint64_t>(p[i]);
            }
        }
    }

    std::uint64_t value = lo >> layout.bit_offset;
    if (n == 9U) { // implies bit_offset >= 1
        value |= hi << (64U - layout.bit_offset);
    }
    return value & bit_field_detail::low_mask(layout.bit_count);
}

/// Sign-extends the low `bit_count` bits of `value`.
[[nodiscard]] constexpr std::int64_t sign_extend(std::uint64_t value, unsigned bit_count) noexcept
{
    if (bit_count >= 64U) {
        return static_cast<std::int64_t>(value);
    }
    const unsigned shift = 64U - bit_count;
    return static_cast<std::int64_t>(value << shift) >> shift; // arithmetic shift (well-defined in C++20)
}

/// Reads a two's complement signed value.
[[nodiscard]] inline std::int64_t read_signed_bits(const std::byte* record, const BitLayout& layout) noexcept
{
    return sign_extend(read_bits(record, layout), layout.bit_count);
}

/// Writes the low bit_count bits of `value`; all other bits of the record are
/// preserved. Same preconditions as read_bits.
inline void write_bits(std::byte* record, const BitLayout& layout, std::uint64_t value) noexcept
{
    assert(layout.valid());
    std::byte* p = record + layout.byte_offset;
    const unsigned n = layout.byte_count();
    const unsigned off = layout.bit_offset;

    const std::uint64_t mask = bit_field_detail::low_mask(layout.bit_count);
    value &= mask;
    const std::uint64_t lo_value = value << off;
    const std::uint64_t lo_mask = mask << off;
    const std::uint64_t hi_value = off != 0U ? value >> (64U - off) : 0U;
    const std::uint64_t hi_mask = off != 0U ? mask >> (64U - off) : 0U;

    for (unsigned j = 0; j < n; ++j) { // j = logical little-endian byte index
        const auto v = static_cast<std::uint8_t>(j < 8U ? lo_value >> (8U * j) : hi_value);
        const auto m = static_cast<std::uint8_t>(j < 8U ? lo_mask >> (8U * j) : hi_mask);
        const unsigned i = layout.byte_order == std::endian::little ? j : n - 1U - j;
        p[i] = (p[i] & std::byte{static_cast<std::uint8_t>(~m)}) | std::byte{static_cast<std::uint8_t>(v & m)};
    }
}

} // namespace mdf::detail
