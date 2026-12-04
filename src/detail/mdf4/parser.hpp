//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include "detail/id_block.hpp"
#include "detail/model/model.hpp"

#include <stop_token>

namespace mdf::detail {
class Diagnostics;
class FileSource;
} // namespace mdf::detail

namespace mdf::detail::mdf4 {

/// Parses the metadata of an MDF 4 file into the version-neutral model.
///
/// Error policy:
///  - Broken mandatory structure (HD block, DG/CG/CN/FH chains: bad link,
///    wrong block type, cycle, truncated block) throws mdf::Error.
///  - Problems in optional sub-blocks (TX/MD/CC/SI) are logged as warnings and
///    the link is treated as NIL.
///  - Unknown block types, extra links and longer data sections (future
///    versions) are tolerated and logged.
///  - Features not yet supported (compositions, attachments, events, channel
///    hierarchy, sample reduction) are logged once and skipped.
[[nodiscard]] model::File Parse(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics,
                                std::stop_token stop);

} // namespace mdf::detail::mdf4
