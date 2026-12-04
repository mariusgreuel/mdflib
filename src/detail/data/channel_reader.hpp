//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Everything needed to read the values of one channel: record access,
// decoding, conversion and (for VLSD channels) signal data.

#include "detail/conv/converter.hpp"
#include "detail/data/channel_decoder.hpp"
#include "detail/data/group_reader.hpp"
#include "detail/diagnostics.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace mdf::detail {

struct FileImpl;

/// Number of records per chunk so that a chunk stays around 4 MiB.
[[nodiscard]] std::size_t RecordsPerChunk(std::size_t record_size) noexcept;

class ChannelReader
{
public:
    ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                  const model::Channel& ch, const std::stop_token& stop);

    [[nodiscard]] const model::Channel& Model() const noexcept { return *m_channel; }
    [[nodiscard]] const GroupReader& Group() const noexcept { return m_group; }
    [[nodiscard]] const ChannelDecoder& Decoder() const noexcept { return m_decoder; }
    [[nodiscard]] const Converter& Conversion() const noexcept { return m_converter; }

    /// Value bytes of record `index`: field bytes, or the VLSD value.
    [[nodiscard]] std::span<const std::byte> Bytes(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const;
    /// Decoded string value (Text channels).
    [[nodiscard]] std::string Text(const std::byte* record, std::uint64_t index, ViewBuffer& scratch) const;

private:
    const model::Channel* m_channel;
    Diagnostics m_diagnostics;
    GroupReader m_group;
    ChannelDecoder m_decoder;
    Converter m_converter;
    std::optional<SignalData> m_signalData;
};

} // namespace mdf::detail
