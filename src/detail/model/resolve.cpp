//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/model/resolve.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace mdf::detail::model {

namespace {

using GroupKey = std::pair<Index, Index>;

class Resolver
{
public:
    Resolver(File& file, const Diagnostics& diagnostics) : m_file(file), m_diag(diagnostics)
    {
        for (Index d = 0; d < file.dataGroups.size(); ++d) {
            auto& dg = file.dataGroups[d];
            for (Index g = 0; g < dg.channelGroups.size(); ++g) {
                auto& cg = dg.channelGroups[g];
                m_groups.emplace(cg.fileOffset, GroupKey{d, g});
                for (Index c = 0; c < cg.channels.size(); ++c) {
                    if (cg.channels[c].fileOffset != 0) {
                        m_channels.emplace(cg.channels[c].fileOffset, ChannelRef{d, g, c});
                    }
                }
            }
        }
    }

    void Run()
    {
        ResolveRemoteMasters();
        for (Index d = 0; d < m_file.dataGroups.size(); ++d) {
            auto& dg = m_file.dataGroups[d];
            for (Index g = 0; g < dg.channelGroups.size(); ++g) {
                for (auto& ch : dg.channelGroups[g].channels) {
                    if (ch.sizeLink != 0) {
                        ch.size = Channel(ch.sizeLink, "size channel", {"CN", ch.fileOffset});
                        if (ch.size.IsValid() && LogicalGroupOf(m_file, d, g) !=
                                                     LogicalGroupOf(m_file, ch.size.dg, ch.size.cg)) {
                            m_diag.Warning({"CN", ch.fileOffset},
                                           "size channel of '{}' is not in the same logical channel group", ch.name);
                        }
                    }
                }
            }
        }
        for (auto& array : m_file.arrays) {
            const LogContext ctx{"CA", 0};
            for (const auto link : array.axisLinks) {
                array.axes.push_back(Channel(link, "axis", ctx));
            }
            for (const auto link : array.inputLinks) {
                array.inputQuantities.push_back(Channel(link, "input quantity", ctx));
            }
            array.outputQuantity = Channel(array.outputLink, "output quantity", ctx);
            array.comparisonQuantity = Channel(array.comparisonLink, "comparison quantity", ctx);
            for (const auto link : array.elementLinks) {
                array.elements.push_back(Channel(link, "dependency", {"CD", 0}));
            }
        }
    }

private:
    ChannelRef Channel(std::uint64_t link, std::string_view what, const LogContext& ctx) const
    {
        if (link == 0) {
            return {};
        }
        if (const auto it = m_channels.find(link); it != m_channels.end()) {
            return it->second;
        }
        m_diag.Warning(ctx, "{} link 0x{:X} does not point to a channel of this file; ignored", what, link);
        return {};
    }

    ChannelGroup& Group(GroupKey key) const { return m_file.dataGroups[key.first].channelGroups[key.second]; }

    void ResolveRemoteMasters()
    {
        // Follow the links to the group without a remote master.
        std::map<GroupKey, std::vector<GroupKey>> logical; // main -> members
        for (const auto& [offset, key] : m_groups) {
            auto& cg = Group(key);
            if (cg.remoteMasterLink == 0) {
                continue;
            }
            GroupKey main = key;
            std::unordered_set<std::uint64_t> visited{offset};
            while (Group(main).remoteMasterLink != 0) {
                const std::uint64_t link = Group(main).remoteMasterLink;
                const auto it = m_groups.find(link);
                if (it == m_groups.end()) {
                    throw Error(errc::InvalidLink,
                                "remote master link does not point to a channel group of this file",
                                Group(main).fileOffset);
                }
                if (!visited.insert(link).second) {
                    throw Error(errc::InvalidLink, "cycle in remote master links", cg.fileOffset);
                }
                main = it->second;
            }
            cg.mainDg = main.first;
            cg.mainCg = main.second;
            logical[main].push_back(key);
        }

        for (auto& [main, members] : logical) {
            auto& main_cg = Group(main);
            std::uint64_t limit = main_cg.cycleCount;
            bool differ = false;
            for (const auto key : members) {
                const auto count = Group(key).cycleCount;
                differ = differ || count != main_cg.cycleCount;
                limit = std::min(limit, count);
            }
            if (differ) {
                m_diag.Warning({"CG", main_cg.fileOffset},
                               "channel groups of one logical group have different cycle counts; reading {} samples",
                               limit);
            }
            main_cg.sampleLimit = limit;
            for (const auto key : members) {
                Group(key).sampleLimit = limit;
            }
        }
    }

    File& m_file;
    const Diagnostics& m_diag;
    std::unordered_map<std::uint64_t, GroupKey> m_groups;
    std::unordered_map<std::uint64_t, ChannelRef> m_channels;
};

} // namespace

void ResolveReferences(File& file, const Diagnostics& diagnostics)
{
    Resolver(file, diagnostics).Run();
}

} // namespace mdf::detail::model
