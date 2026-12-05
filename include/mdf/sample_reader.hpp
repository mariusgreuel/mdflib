//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/channel.hpp>
#include <mdf/data_group.hpp>
#include <mdf/export.hpp>
#include <mdf/fwd.hpp>
#include <mdf/types.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stop_token>

namespace mdf {

namespace detail {
struct SampleReaderImpl;
}

/// Streams the values of several numeric channels of one channel group (or of
/// its logical group: groups linked by remote masters, e.g. column-oriented
/// storage) in chunks, decoding each record once. Array element handles are
/// accepted. Memory use is bounded by the chunk size,
/// so files larger than RAM can be processed.
///
/// \code
///   mdf::SampleReader reader(group, {speed, rpm}, {}, 100000);
///   while (reader.Next(stop)) {
///       auto t = reader.Physical(0);   // span of ChunkSampleCount() values
///       ...
///   }
/// \endcode
class MDF_API SampleReader
{
public:
    /// Throws mdf::Error(errc::InvalidArgument) if a channel does not belong
    /// to `group` or its logical group or is not numeric, and the errors listed for Channel::ReadRaw.
    SampleReader(const ChannelGroup& group, std::span<const Channel> channels, SampleRange range = {},
                 std::size_t chunk_size = 65536);
    SampleReader(const ChannelGroup& group, std::initializer_list<Channel> channels, SampleRange range = {},
                 std::size_t chunk_size = 65536);

    SampleReader(SampleReader&& other) noexcept;
    SampleReader& operator=(SampleReader&& other) noexcept;
    SampleReader(const SampleReader&) = delete;
    SampleReader& operator=(const SampleReader&) = delete;
    ~SampleReader();

    /// Continues with `range` (clipped to the available samples) instead of the
    /// rest of the current range; the next call to Next() decodes its first
    /// chunk. The data blocks stay resolved, so this is the cheap way to read
    /// scattered samples, e.g. every n-th one for a preview. Call Next() before
    /// using the chunk accessors: until then they still describe the chunk
    /// decoded before the seek.
    void Seek(SampleRange range);

    /// Decodes the next chunk. Returns false when the range is exhausted.
    /// Throws mdf::OperationCancelled if cancellation was requested.
    [[nodiscard]] bool Next(std::stop_token stop = {});

    /// Index of the first sample of the current chunk.
    [[nodiscard]] std::uint64_t ChunkFirstSample() const noexcept;
    /// Number of samples in the current chunk.
    [[nodiscard]] std::size_t ChunkSampleCount() const noexcept;
    [[nodiscard]] std::size_t ChannelCount() const noexcept;

    /// Values of channel `index` (position in the constructor's list) for the
    /// current chunk; valid until the next call to Next().
    [[nodiscard]] std::span<const double> Raw(std::size_t index) const;
    [[nodiscard]] std::span<const double> Physical(std::size_t index) const;
    /// 1 = invalid, 0 = valid.
    [[nodiscard]] std::span<const std::uint8_t> Invalid(std::size_t index) const;

private:
    detail::SampleReaderImpl* m_impl;
};

} // namespace mdf
