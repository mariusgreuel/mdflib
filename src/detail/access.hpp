//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/channel.hpp>
#include <mdf/data_group.hpp>
#include <mdf/file.hpp>

#include <utility>

namespace mdf::detail {

/// Constructs public handle classes (whose constructors are private) and
/// exposes their internals to the implementation.
struct Access
{
    template <typename T, typename... Args>
    [[nodiscard]] static T Make(Args&&... args) noexcept
    {
        return T(std::forward<Args>(args)...);
    }

    struct ChannelParts
    {
        const FileImpl* file;
        const model::DataGroup* dg;
        const model::ChannelGroup* cg;
        const model::Channel* ch;
        std::uint64_t element = mdf::Channel::no_element;
    };

    [[nodiscard]] static ChannelParts Parts(const mdf::Channel& c) noexcept
    {
        return {c.m_file, c.m_dg, c.m_cg, c.m_ch, c.m_element};
    }
    [[nodiscard]] static const FileImpl* Impl(const mdf::File& f) noexcept { return f.m_impl; }

    [[nodiscard]] static ChannelParts Parts(const mdf::ChannelGroup& g) noexcept
    {
        return {g.m_file, g.m_dg, g.m_cg, nullptr, mdf::Channel::no_element};
    }
};

} // namespace mdf::detail
