//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Compression for DZ blocks (ASAM MDF 4.3 section 6.37): Deflate (zlib
// format), ZStandard frames and LZ4 frames, each optionally combined with a
// byte transposition.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace mdf::detail {

/// dz_zip_type values.
enum class ZipType : std::uint8_t
{
    Deflate = 0,
    TransposedDeflate = 1,
    Zstd = 2,
    TransposedZstd = 3,
    Lz4 = 4,
    TransposedLz4 = 5,
};

/// True for the zip types implemented here (0..5).
[[nodiscard]] constexpr bool IsKnownZipType(std::uint8_t value) noexcept
{
    return value <= 5U;
}

[[nodiscard]] constexpr bool IsTransposed(ZipType type) noexcept
{
    return (static_cast<std::uint8_t>(type) & 1U) != 0;
}

/// Transposes `in` viewed as a matrix of `columns` bytes per row (rows =
/// in.size() / columns); the incomplete last row is copied unchanged to the
/// end. out.size() must equal in.size(). columns <= 1 copies the data.
void Transpose(std::span<const std::byte> in, std::span<std::byte> out, std::size_t columns) noexcept;

/// Reverts Transpose() for the same `columns`.
void Untranspose(std::span<const std::byte> in, std::span<std::byte> out, std::size_t columns) noexcept;

/// Decompresses one dz_data section. Throws mdf::Error(errc::DecompressionError)
/// if the data is corrupt or does not decompress to exactly `original_size` bytes.
[[nodiscard]] std::vector<std::byte> Decompress(ZipType type, std::span<const std::byte> data,
                                                std::uint64_t original_size, std::uint32_t parameter);

/// Compresses data for a DZ block. `parameter` is the transposition column
/// count (record length) for transposed types. `level` is algorithm-specific;
/// -1 selects the library default.
[[nodiscard]] std::vector<std::byte> Compress(ZipType type, std::span<const std::byte> data, std::uint32_t parameter,
                                              int level = -1);

} // namespace mdf::detail
