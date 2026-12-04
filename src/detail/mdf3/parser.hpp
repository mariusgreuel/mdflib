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

namespace mdf::detail::mdf3 {

/// Parses the metadata of an MDF 3 file into the version-neutral model.
///
/// Mapping (decision D21):
///  - Block fields use the default byte order of the ID block. Texts are
///    converted to UTF-8 from the ID block's code page (Windows-1252 if 0).
///  - Data types become the MDF 4 types with explicit byte order; string
///    channels are Latin-1. Date/time conversions turn 7/6-byte arrays into
///    CANopen date/time channels.
///  - Conversions are stored in the MDF 4 layout where one exists (text
///    tables get a NIL default, the default range of a text range table moves
///    to the end); polynomial, exponential and logarithmic keep P1..P7.
///  - A time channel with 0 bits becomes a virtual master whose raw value is
///    sample index * sampling rate.
///  - CE blocks become source information; CD, TR, SR and PR blocks are
///    reported once and skipped.
///
/// Error policy as for MDF 4 (decision D12): broken HD/DG/CG/CN structure
/// throws, broken TX/CC/CE blocks are logged and treated as NIL.
[[nodiscard]] model::File Parse(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics,
                                std::stop_token stop);

} // namespace mdf::detail::mdf3
