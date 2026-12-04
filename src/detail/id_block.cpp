//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/id_block.hpp"

#include <mdf/error.hpp>

#include "detail/util/byte_reader.hpp"

#include <algorithm>

namespace mdf::detail {

namespace {

std::string TrimFixed(std::string_view s)
{
    const auto end = s.find_last_not_of(std::string_view("\0 ", 2));
    if (end == std::string_view::npos) {
        return {};
    }
    const auto nul = s.find('\0');
    return std::string(s.substr(0, std::min(end + 1, nul)));
}

} // namespace

IdBlock ParseIdBlock(std::span<const std::byte> data)
{
    if (data.size() < id_block_size) {
        throw Error(errc::NotAnMdfFile, "file is too small for an MDF identification block", 0);
    }

    ByteReader r(data.first(id_block_size));
    IdBlock id;
    id.fileId = std::string(r.Chars(8));
    if (id.fileId != "MDF     " && id.fileId != "UnFinMF ") {
        throw Error(errc::NotAnMdfFile, "missing MDF file identifier", 0);
    }
    id.versionString = TrimFixed(r.Chars(8));
    id.programId = TrimFixed(r.Chars(8));
    id.byteOrder = r.U16();
    id.floatFormat = r.U16();
    id.version = r.U16();
    id.codePage = r.U16();
    r.Skip(28);
    id.unfinalizedFlags = r.U16();
    id.customUnfinalizedFlags = r.U16();

    // MDF 3 files with big-endian default byte order store the ID block's
    // integers in big-endian order too.
    const auto plausible = [](std::uint16_t v) { return v >= 200 && v < 1000; };
    if (id.byteOrder != 0 && !plausible(id.version) && plausible(ByteSwap(id.version))) {
        for (auto* field : {&id.byteOrder, &id.floatFormat, &id.version, &id.codePage, &id.unfinalizedFlags,
                            &id.customUnfinalizedFlags}) {
            *field = ByteSwap(*field);
        }
    }
    return id;
}

} // namespace mdf::detail
