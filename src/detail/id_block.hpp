//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// The 64-byte identification block at file offset 0, common to MDF 3 and 4.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace mdf::detail {

inline constexpr std::size_t id_block_size = 64;

struct IdBlock
{
    std::string fileId;            ///< "MDF     " or "UnFinMF "
    std::string versionString;     ///< e.g. "4.30", trailing spaces/NULs removed
    std::string programId;         ///< trailing spaces/NULs removed
    std::uint16_t byteOrder = 0;   ///< MDF 3 only (0 = little endian); reserved in MDF 4
    std::uint16_t floatFormat = 0; ///< MDF 3 only
    std::uint16_t version = 0;     ///< e.g. 330, 410
    std::uint16_t codePage = 0;    ///< MDF 3.30 only
    std::uint16_t unfinalizedFlags = 0;
    std::uint16_t customUnfinalizedFlags = 0;

    [[nodiscard]] bool IsFinalized() const noexcept { return fileId == "MDF     "; }
};

/// Parses the identification block. Throws mdf::Error(errc::NotAnMdfFile)
/// if the data is too short or the file identifier does not match.
[[nodiscard]] IdBlock ParseIdBlock(std::span<const std::byte> data);

} // namespace mdf::detail
