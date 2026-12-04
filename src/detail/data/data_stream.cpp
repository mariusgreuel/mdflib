//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/data/data_stream.hpp"

#include <mdf/error.hpp>

#include "detail/codec/codec.hpp"
#include "detail/data/block_cache.hpp"
#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/endian.hpp"
#include "detail/util/narrow.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <unordered_set>

namespace mdf::detail {

namespace {

constexpr std::size_t dz_header_size = 24;        // dz_org_block_type .. dz_data_length
constexpr std::uint16_t known_hl_flags = 0x000FU; // equal length, time/angle/distance values

[[noreturn]] void ThrowUnsupportedBlock(std::string_view type, std::uint64_t offset)
{
    if (type == "LD" || type == "DV" || type == "DI") {
        throw Error(errc::UnsupportedFeature,
                    std::format("column-oriented data blocks (##{}) are not supported yet", type), offset);
    }
    throw Error(errc::InvalidLink, std::format("data link points to a ##{} block", type), offset);
}

class Resolver
{
public:
    Resolver(const FileSource& source, std::string_view block_type, const Diagnostics& diagnostics,
             const std::stop_token& stop, std::vector<DataStream::Fragment>& fragments, std::uint64_t& size)
        : m_source(source), m_type(block_type), m_diag(diagnostics), m_stop(stop), m_fragments(fragments), m_size(size)
    {}

    void Resolve(std::uint64_t link)
    {
        const auto block = mdf4::Block::ReadHeader(m_source, link);
        if (block.Type() == "DL") {
            ResolveList(link);
        } else if (block.Type() == "HL") {
            ResolveHeaderList(link);
        } else {
            AddDataBlock(block);
        }
    }

    [[nodiscard]] bool Compressed() const noexcept { return m_compressed; }

private:
    void AddDataBlock(const mdf4::Block& block)
    {
        if (block.Type() == m_type) {
            if (block.DataSize() != 0) {
                m_fragments.push_back({block.DataOffset(), block.DataSize(), m_size});
                m_size += block.DataSize();
            }
            return;
        }
        if (block.Type() == "DZ") {
            AddZipped(block);
            return;
        }
        ThrowUnsupportedBlock(block.Type(), block.Offset());
    }

    void AddZipped(const mdf4::Block& block)
    {
        if (block.DataSize() < dz_header_size) {
            throw Error(errc::FormatError, "##DZ block too short", block.Offset());
        }
        std::byte header[dz_header_size];
        m_source.Read(block.DataOffset(), header);
        const std::string_view org_type(reinterpret_cast<const char*>(header), 2);
        const auto zip_type = static_cast<std::uint8_t>(header[2]);
        const std::uint32_t parameter = LoadLe<std::uint32_t>(header + 4);
        const std::uint64_t org_length = LoadLe<std::uint64_t>(header + 8);
        const std::uint64_t data_length = LoadLe<std::uint64_t>(header + 16);

        if (org_type != m_type) {
            if (org_type == "DV" || org_type == "DI") {
                ThrowUnsupportedBlock(org_type, block.Offset());
            }
            throw Error(errc::InvalidLink,
                        std::format("##DZ block replaces a ##{} block, expected ##{}", org_type, m_type),
                        block.Offset());
        }
        if (!IsKnownZipType(zip_type)) {
            throw Error(errc::UnsupportedFeature,
                        std::format("compression type {} is not supported", static_cast<unsigned>(zip_type)),
                        block.Offset());
        }
        if (data_length > block.DataSize() - dz_header_size) {
            throw Error(errc::FormatError,
                        std::format("##DZ block holds {} bytes, but dz_data_length is {}",
                                    block.DataSize() - dz_header_size, data_length),
                        block.Offset());
        }
        if (org_length == 0) {
            return;
        }
        DataStream::Fragment f;
        f.fileOffset = block.DataOffset() + dz_header_size;
        f.size = org_length;
        f.logicalOffset = m_size;
        f.compressedSize = data_length;
        f.blockOffset = block.Offset();
        f.zipParameter = parameter;
        f.zipType = zip_type;
        f.compressed = true;
        m_fragments.push_back(f);
        m_size += org_length;
        m_compressed = true;
    }

    void ResolveHeaderList(std::uint64_t link)
    {
        const auto hl = mdf4::Block::Read(m_source, link);
        auto r = hl.DataReader();
        const std::uint16_t flags = r.U16();
        const std::uint8_t zip_type = r.U8();
        if ((flags & ~known_hl_flags) != 0) {
            throw Error(errc::UnsupportedFeature, std::format("##HL block has unknown flags 0x{:04X}", flags), link);
        }
        if (!IsKnownZipType(zip_type)) {
            throw Error(errc::UnsupportedFeature,
                        std::format("compression type {} is not supported", static_cast<unsigned>(zip_type)), link);
        }
        if (hl.Link(0) != 0) {
            const auto first = mdf4::Block::ReadHeader(m_source, hl.Link(0));
            if (first.Type() != "DL") {
                throw Error(errc::InvalidLink, std::format("##HL block links to a ##{} block", first.Type()), link);
            }
            ResolveList(hl.Link(0));
        }
    }

    void ResolveList(std::uint64_t link)
    {
        std::unordered_set<std::uint64_t> visited;
        for (std::uint64_t dl_link = link; dl_link != 0;) {
            ThrowIfCancelled(m_stop);
            if (!visited.insert(dl_link).second) {
                throw Error(errc::FormatError, "cycle in data list", dl_link);
            }
            const auto dl = mdf4::Block::Read(m_source, dl_link);
            if (dl.Type() != "DL") {
                throw Error(errc::InvalidLink, std::format("data list link points to a ##{} block", dl.Type()),
                            dl_link);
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
                    m_diag.Warning({"DL", dl_link}, "NIL data block link {} ignored", i);
                    continue;
                }
                AddDataBlock(mdf4::Block::ReadHeader(m_source, data_link));
            }
            dl_link = dl.Link(0);
        }
    }

    const FileSource& m_source;
    std::string_view m_type;
    const Diagnostics& m_diag;
    const std::stop_token& m_stop;
    std::vector<DataStream::Fragment>& m_fragments;
    std::uint64_t& m_size;
    bool m_compressed = false;
};

} // namespace

DataStream DataStream::Open(const FileSource& source, std::uint64_t link, std::string_view block_type,
                            BlockCache* cache, const Diagnostics& diagnostics, const std::stop_token& stop)
{
    DataStream stream;
    stream.m_source = &source;
    stream.m_cache = cache;
    if (link != 0) {
        Resolver resolver(source, block_type, diagnostics, stop, stream.m_fragments, stream.m_size);
        resolver.Resolve(link);
        stream.m_compressed = resolver.Compressed();
    }
    return stream;
}

DataStream DataStream::OpenRaw(const FileSource& source, std::uint64_t offset, std::uint64_t size)
{
    DataStream stream;
    stream.m_source = &source;
    if (size != 0) {
        stream.m_fragments.push_back({offset, size, 0});
        stream.m_size = size;
    }
    return stream;
}

std::shared_ptr<const std::vector<std::byte>> DataStream::Decompressed(const Fragment& f) const
{
    const auto load = [&] {
        ViewBuffer compressed;
        const auto data = m_source->View(f.fileOffset, NarrowCast<std::size_t>(f.compressedSize), compressed.bytes);
        try {
            return Decompress(static_cast<ZipType>(f.zipType), data, f.size, f.zipParameter);
        } catch (const Error& e) {
            if (e.code() != errc::DecompressionError) {
                throw;
            }
            throw Error(e.code(), std::format("##DZ block: {}", e.what()), f.blockOffset);
        }
    };
    if (m_cache != nullptr) {
        return m_cache->GetOrLoad(f.blockOffset, load);
    }
    return std::make_shared<const std::vector<std::byte>>(load());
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
        if (f.compressed) {
            const auto block = Decompressed(f);
            std::memcpy(dst.data() + done, block->data() + within, n);
        } else {
            m_source->Read(f.fileOffset + within, dst.subspan(done, n));
        }
        done += n;
        ++index;
    }
}

std::span<const std::byte> DataStream::View(std::uint64_t offset, std::size_t size, ViewBuffer& buffer) const
{
    CheckRange(offset, size);
    if (size == 0) {
        return {};
    }
    const Fragment& f = m_fragments[FindFragment(offset)];
    const std::uint64_t within = offset - f.logicalOffset;
    if (within + size <= f.size) {
        if (f.compressed) {
            buffer.pin = Decompressed(f);
            return {buffer.pin->data() + within, size};
        }
        return m_source->View(f.fileOffset + within, size, buffer.bytes);
    }
    buffer.bytes.resize(size);
    Read(offset, buffer.bytes);
    return buffer.bytes;
}

} // namespace mdf::detail
