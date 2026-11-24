#include "detail/id_block.hpp"

#include "detail/util/byte_reader.hpp"

#include <mdf/error.hpp>

#include <algorithm>

namespace mdf::detail {

namespace {

std::string trim_fixed(std::string_view s)
{
    const auto end = s.find_last_not_of(std::string_view("\0 ", 2));
    if (end == std::string_view::npos) {
        return {};
    }
    const auto nul = s.find('\0');
    return std::string(s.substr(0, std::min(end + 1, nul)));
}

} // namespace

IdBlock parse_id_block(std::span<const std::byte> data)
{
    if (data.size() < id_block_size) {
        throw Error(errc::not_an_mdf_file, "file is too small for an MDF identification block", 0);
    }

    ByteReader r(data.first(id_block_size));
    IdBlock id;
    id.file_id = std::string(r.chars(8));
    if (id.file_id != "MDF     " && id.file_id != "UnFinMF ") {
        throw Error(errc::not_an_mdf_file, "missing MDF file identifier", 0);
    }
    id.version_string = trim_fixed(r.chars(8));
    id.program_id = trim_fixed(r.chars(8));
    id.byte_order = r.u16();
    id.float_format = r.u16();
    id.version = r.u16();
    id.code_page = r.u16();
    r.skip(28);
    id.unfinalized_flags = r.u16();
    id.custom_unfinalized_flags = r.u16();
    return id;
}

} // namespace mdf::detail
