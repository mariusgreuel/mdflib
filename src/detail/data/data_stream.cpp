#include "detail/data/data_stream.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/narrow.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <unordered_set>

namespace mdf::detail {

namespace {

[[noreturn]] void ThrowUnsupportedBlock(std::string_view type, std::uint64_t offset)
{
    if (type == "DZ" || type == "HL") {
        throw Error(errc::UnsupportedFeature, std::format("compressed data blocks (##{}) are not supported yet", type),
                    offset);
    }
    if (type == "LD" || type == "DV" || type == "DI") {
        throw Error(errc::UnsupportedFeature,
                    std::format("column-oriented data blocks (##{}) are not supported yet", type), offset);
    }
    throw Error(errc::InvalidLink, std::format("data link points to a ##{} block", type), offset);
}

} // namespace

DataStream DataStream::Open(const FileSource& source, std::uint64_t link, std::string_view block_type,
                            const Diagnostics& diagnostics, const std::stop_token& stop)
{
    DataStream stream;
    stream.m_source = &source;
    if (link == 0) {
        return stream;
    }

    const auto add = [&](const mdf4::Block& block) {
        if (block.DataSize() != 0) {
            stream.m_fragments.push_back({block.DataOffset(), block.DataSize(), stream.m_size});
            stream.m_size += block.DataSize();
        }
    };

    const auto first = mdf4::Block::ReadHeader(source, link);
    if (first.Type() == block_type) {
        add(first);
        return stream;
    }
    if (first.Type() != "DL") {
        ThrowUnsupportedBlock(first.Type(), link);
    }

    // DLBLOCK chain: link 0 = next DL, links 1..dl_count = data blocks.
    std::unordered_set<std::uint64_t> visited;
    for (std::uint64_t dl_link = link; dl_link != 0;) {
        ThrowIfCancelled(stop);
        if (!visited.insert(dl_link).second) {
            throw Error(errc::FormatError, "cycle in data list", dl_link);
        }
        const auto dl = mdf4::Block::Read(source, dl_link);
        if (dl.Type() != "DL") {
            throw Error(errc::InvalidLink, std::format("data list link points to a ##{} block", dl.Type()), dl_link);
        }
        auto r = dl.DataReader();
        r.Skip(4); // dl_flags, reserved
        const std::uint32_t count = r.U32();
        if (dl.LinkCount() == 0 || count > dl.LinkCount() - 1U) {
            throw Error(errc::FormatError,
                        std::format("##DL block lists {} blocks but has {} links", count, dl.LinkCount()), dl_link);
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint64_t data_link = dl.Link(1U + i);
            if (data_link == 0) {
                diagnostics.Warning({"DL", dl_link}, "NIL data block link {} ignored", i);
                continue;
            }
            const auto block = mdf4::Block::ReadHeader(source, data_link);
            if (block.Type() != block_type) {
                ThrowUnsupportedBlock(block.Type(), data_link);
            }
            add(block);
        }
        dl_link = dl.Link(0);
    }
    return stream;
}

std::size_t DataStream::FindFragment(std::uint64_t offset) const noexcept
{
    // Last fragment whose logical offset is <= offset.
    const auto it = std::upper_bound(m_fragments.begin(), m_fragments.end(), offset,
                                     [](std::uint64_t value, const Fragment& f) { return value < f.logicalOffset; });
    return static_cast<std::size_t>(it - m_fragments.begin()) - 1U;
}

void DataStream::CheckRange(std::uint64_t offset, std::uint64_t size) const
{
    if (offset > m_size || size > m_size - offset) {
        throw Error(errc::TruncatedFile, std::format("read of {} bytes at data offset {} beyond end of data ({} bytes)",
                                                     size, offset, m_size));
    }
}

void DataStream::Read(std::uint64_t offset, std::span<std::byte> dst) const
{
    CheckRange(offset, dst.size());
    std::size_t done = 0;
    std::size_t index = dst.empty() ? 0 : FindFragment(offset);
    while (done < dst.size()) {
        const Fragment& f = m_fragments[index];
        const std::uint64_t within = offset + done - f.logicalOffset;
        const auto n = NarrowCast<std::size_t>(std::min<std::uint64_t>(f.size - within, dst.size() - done));
        m_source->Read(f.fileOffset + within, dst.subspan(done, n));
        done += n;
        ++index;
    }
}

std::span<const std::byte> DataStream::View(std::uint64_t offset, std::size_t size,
                                            std::vector<std::byte>& scratch) const
{
    CheckRange(offset, size);
    if (size == 0) {
        return {};
    }
    const Fragment& f = m_fragments[FindFragment(offset)];
    const std::uint64_t within = offset - f.logicalOffset;
    if (within + size <= f.size) {
        return m_source->View(f.fileOffset + within, size, scratch);
    }
    scratch.resize(size);
    Read(offset, scratch);
    return scratch;
}

} // namespace mdf::detail
