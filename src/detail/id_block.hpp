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
    std::string file_id;        ///< "MDF     " or "UnFinMF "
    std::string version_string; ///< e.g. "4.30", trailing spaces/NULs removed
    std::string program_id;     ///< trailing spaces/NULs removed
    std::uint16_t byte_order = 0;   ///< MDF 3 only (0 = little endian); reserved in MDF 4
    std::uint16_t float_format = 0; ///< MDF 3 only
    std::uint16_t version = 0;      ///< e.g. 330, 410
    std::uint16_t code_page = 0;    ///< MDF 3.30 only
    std::uint16_t unfinalized_flags = 0;
    std::uint16_t custom_unfinalized_flags = 0;

    [[nodiscard]] bool is_finalized() const noexcept { return file_id == "MDF     "; }
};

/// Parses the identification block. Throws mdf::Error(errc::not_an_mdf_file)
/// if the data is too short or the file identifier does not match.
[[nodiscard]] IdBlock parse_id_block(std::span<const std::byte> data);

} // namespace mdf::detail
