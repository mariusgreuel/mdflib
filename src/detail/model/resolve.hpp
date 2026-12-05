//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Second parser pass (both versions): turns block links stored in the model
// into indices once all data groups are known (decision D24).

#include "detail/model/model.hpp"

namespace mdf::detail {
class Diagnostics;
} // namespace mdf::detail

namespace mdf::detail::model {

/// Resolves remote masters (logical groups and their sample limit), size
/// channels, array axes/quantities and MDF 3 dependency elements.
/// Throws errc::InvalidLink for a remote master link that does not point to a
/// channel group of the file, or for a cycle of remote master links. Other
/// unresolvable links are logged and left unresolved.
void ResolveReferences(File& file, const Diagnostics& diagnostics);

/// The logical group of a channel group: its main group, or itself.
[[nodiscard]] inline std::pair<Index, Index> LogicalGroupOf(const File& file, Index dg, Index cg) noexcept
{
    const auto& g = file.dataGroups[dg].channelGroups[cg];
    return g.mainCg == no_index ? std::pair{dg, cg} : std::pair{g.mainDg, g.mainCg};
}

} // namespace mdf::detail::model
