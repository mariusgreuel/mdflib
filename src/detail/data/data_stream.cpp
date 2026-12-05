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
#include <optional>
#include <string>
#include <unordered_set>

namespace mdf::detail {

namespace {

constexpr std::size_t dz_header_size = 24;        // dz_org_block_type .. dz_data_length
constexpr std::uint16_t known_hl_flags = 0x000FU; // equal length, time/angle/distance values

constexpr std::uint16_t newest_guard_version = 430;

[[noreturn]] void ThrowUnexpectedBlock(std::string_view type, std::string_view expected, std::uint64_t offset)
{
    if (type == "LD" || type == "DV" || type == "DI") {
        throw Error(errc::FormatError,
                    std::format("##{} block where ##{} data is expected (column-oriented data is only allowed in "
                                "sorted data groups)",
                                type, expected),
                    offset);
    }
    throw Error(errc::InvalidLink, std::format("data link points to a ##{} block", type), offset);
}

/// Follows a GD block (spec 6.39). Data guarded for a newer version is
/// ignored (returns 0), as the specification requires.
std::uint64_t Unguard(const FileSource& source, std::uint64_t link, const Diagnostics* diagnostics)
{
    if (link == 0) {
        return 0;
    }
    if (mdf4::Block::ReadHeader(source, link).Type() != "GD") {
        return link;
    }
    const auto gd = mdf4::Block::Read(source, link);
    if (gd.DataSize() < 2 || gd.LinkCount() < 1) {
        throw Error(errc::FormatError, "##GD block too short", link);
    }
    const std::uint16_t version = gd.DataReader().U16();
    if (version > newest_guard_version) {
        if (diagnostics != nullptr) {
            diagnostics->Warning({"GD", link}, "data guarded for MDF version {} is ignored", version);
        }
        return 0;
    }
    if (gd.Link(0) != 0 && mdf4::Block::ReadHeader(source, gd.Link(0)).Type() == "GD") {
        throw Error(errc::FormatError, "##GD block guards another ##GD block", link);
    }
    return gd.Link(0);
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
            (void)AddDataBlock(block);
        }
    }

    [[nodiscard]] bool Compressed() const noexcept { return m_compressed; }

    /// Adds a data block of the expected type (or a DZ block replacing one);
    /// returns the number of bytes added.
    std::uint64_t AddDataBlock(const mdf4::Block& block)
    {
        if (block.Type() == m_type) {
            if (block.DataSize() != 0) {
                DataStream::Fragment f;
                f.fileOffset = block.DataOffset();
                f.size = block.DataSize();
                f.logicalOffset = m_size;
                m_fragments.push_back(f);
                m_size += block.DataSize();
            }
            return block.DataSize();
        }
        if (block.Type() == "DZ") {
            return AddZipped(block);
        }
        ThrowUnexpectedBlock(block.Type(), m_type, block.Offset());
    }

    /// Adds `size` zero bytes (a NIL invalidation block).
    void AddZeros(std::uint64_t size)
    {
        if (size != 0) {
            DataStream::Fragment f;
            f.size = size;
            f.logicalOffset = m_size;
            f.zero = true;
            m_fragments.push_back(f);
            m_size += size;
        }
    }

    /// Shortens the last `added` bytes to `keep` bytes.
    void Clip(std::uint64_t added, std::uint64_t keep)
    {
        if (added > keep && !m_fragments.empty()) {
            auto& f = m_fragments.back();
            f.size -= added - keep;
            m_size -= added - keep;
            if (f.size == 0) {
                m_fragments.pop_back();
            }
        }
    }

private:

    std::uint64_t AddZipped(const mdf4::Block& block)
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
                ThrowUnexpectedBlock(org_type, m_type, block.Offset());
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
            return 0;
        }
        DataStream::Fragment f;
        f.fileOffset = block.DataOffset() + dz_header_size;
        f.size = org_length;
        f.logicalOffset = m_size;
        f.compressedSize = data_length;
        f.blockOffset = block.Offset();
        f.zipParameter = parameter;
        f.zipType = zip_type;
        f.originalSize = org_length;
        f.compressed = true;
        m_fragments.push_back(f);
        m_size += org_length;
        m_compressed = true;
        return org_length;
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
                (void)AddDataBlock(mdf4::Block::ReadHeader(m_source, data_link));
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
    if (block_type == "DT") {
        link = Unguard(source, link, &diagnostics);
    }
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
            return Decompress(static_cast<ZipType>(f.zipType), data, f.originalSize, f.zipParameter);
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
        if (f.zero) {
            std::memset(dst.data() + done, 0, n);
        } else if (f.compressed) {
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
    if (within + size <= f.size && !f.zero) {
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

namespace {

/// dz_org_block_type of a DZ block.
std::string OriginalType(const FileSource& source, const mdf4::Block& dz)
{
    if (dz.DataSize() < 2) {
        return {};
    }
    std::byte type[2];
    source.Read(dz.DataOffset(), type);
    return {reinterpret_cast<const char*>(type), 2};
}

} // namespace

bool DataStream::IsColumnData(const FileSource& source, std::uint64_t link)
{
    link = Unguard(source, link, nullptr);
    if (link == 0) {
        return false;
    }
    const auto block = mdf4::Block::ReadHeader(source, link);
    if (block.Type() == "LD" || block.Type() == "DV") {
        return true;
    }
    return block.Type() == "DZ" && OriginalType(source, block) == "DV";
}

ColumnData DataStream::OpenColumns(const FileSource& source, std::uint64_t link, std::uint32_t data_bytes,
                                   std::uint32_t inval_bytes, BlockCache* cache, const Diagnostics& diagnostics,
                                   const std::stop_token& stop)
{
    ColumnData out;
    out.values.m_source = &source;
    out.values.m_cache = cache;
    out.invalidation.m_source = &source;
    out.invalidation.m_cache = cache;
    link = Unguard(source, link, &diagnostics);
    if (link == 0) {
        return out;
    }

    Resolver values(source, "DV", diagnostics, stop, out.values.m_fragments, out.values.m_size);
    Resolver inval(source, "DI", diagnostics, stop, out.invalidation.m_fragments, out.invalidation.m_size);
    std::uint64_t sample = 0;

    // Adds a value block; returns its number of complete records.
    const auto add_values = [&](std::uint64_t block_link, const LogContext& ctx) -> std::uint64_t {
        const auto block = mdf4::Block::ReadHeader(source, block_link);
        if (block.Type() != "DV" && block.Type() != "DZ") {
            throw Error(errc::FormatError,
                        std::format("list data references a ##{} block, expected ##DV", block.Type()), block_link);
        }
        const std::uint64_t added = values.AddDataBlock(block);
        if (data_bytes == 0) {
            return 0;
        }
        const std::uint64_t records = added / data_bytes;
        if (added % data_bytes != 0) {
            diagnostics.Warning(ctx, "##DV block of {} bytes is not a multiple of the record size {}; clipped",
                                added, data_bytes);
            values.Clip(added, records * data_bytes);
        }
        return records;
    };

    // Adds the invalidation bytes for `records` records (link 0: all valid).
    const auto add_inval = [&](std::uint64_t block_link, std::uint64_t records, const LogContext& ctx) {
        const std::uint64_t expected = records * inval_bytes;
        if (block_link == 0) {
            inval.AddZeros(expected);
            return;
        }
        const auto block = mdf4::Block::ReadHeader(source, block_link);
        if (block.Type() != "DI" && block.Type() != "DZ") {
            throw Error(errc::FormatError,
                        std::format("list data references a ##{} block, expected ##DI", block.Type()), block_link);
        }
        const std::uint64_t added = inval.AddDataBlock(block);
        if (added != expected) {
            diagnostics.Warning(ctx, "##DI block holds {} bytes, expected {}", added, expected);
            if (added > expected) {
                inval.Clip(added, expected);
            } else {
                inval.AddZeros(expected - added);
            }
        }
    };

    const auto first = mdf4::Block::ReadHeader(source, link);
    if (first.Type() != "LD") {
        // A single DV block: no invalidation data (spec 6.4.6).
        const std::uint64_t records = add_values(link, {"DV", link});
        out.hints.firstSample.push_back(0);
        if (inval_bytes != 0) {
            inval.AddZeros(records * inval_bytes);
        }
        out.values.m_compressed = values.Compressed();
        return out;
    }

    std::unordered_set<std::uint64_t> visited;
    std::optional<std::uint32_t> list_flags;
    for (std::uint64_t ld_link = link; ld_link != 0;) {
        ThrowIfCancelled(stop);
        if (!visited.insert(ld_link).second) {
            throw Error(errc::FormatError, "cycle in list data blocks", ld_link);
        }
        const auto ld = mdf4::Block::Read(source, ld_link);
        if (ld.Type() != "LD") {
            throw Error(errc::InvalidLink, std::format("list data link points to a ##{} block", ld.Type()), ld_link);
        }
        const LogContext ctx{"LD", ld_link};
        if (ld.DataSize() < 8) {
            throw Error(errc::FormatError, "##LD block too short", ld_link);
        }
        auto r = ld.DataReader();
        // ld_flags, ld_zip_info, ld_zip_info_inval, ld_flags_ext (MDF 4.2: one UINT32 ld_flags)
        const std::uint32_t flags = r.U32();
        const std::uint32_t count = r.U32();
        if (list_flags && (*list_flags & 0x0FU) != (flags & 0x0FU)) {
            throw Error(errc::FormatError, "##LD blocks of one list have different flags", ld_link);
        }
        list_flags = flags;
        const bool equal = (flags & 0x01U) != 0;
        const bool has_inval = (flags & 0x80000000U) != 0;
        const unsigned hint_lists = ((flags >> 1U) & 1U) + ((flags >> 2U) & 1U) + ((flags >> 3U) & 1U);
        const std::uint64_t links = 1U + std::uint64_t{count} * (has_inval ? 2U : 1U);
        if (ld.LinkCount() < links) {
            throw Error(errc::FormatError,
                        std::format("##LD block lists {} blocks but has {} links", count, ld.LinkCount()), ld_link);
        }
        const std::uint64_t data_size = 8U + (equal ? 8U : 8U * std::uint64_t{count}) + 8U * count * hint_lists;
        if (ld.DataSize() < data_size) {
            throw Error(errc::FormatError, "##LD block too short for its sample offsets", ld_link);
        }
        std::uint64_t equal_count = 0;
        std::vector<std::uint64_t> offsets;
        if (equal) {
            equal_count = r.U64();
        } else {
            offsets.resize(count);
            for (auto& o : offsets) {
                o = r.U64();
            }
        }
        for (unsigned bit = 1; bit <= 3; ++bit) {
            if ((flags & (1U << bit)) == 0) {
                continue;
            }
            auto& list = bit == 1 ? out.hints.time : bit == 2 ? out.hints.angle : out.hints.distance;
            for (std::uint32_t i = 0; i < count; ++i) {
                list.push_back(r.U64());
            }
        }

        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint64_t data_link = ld.Link(1U + i);
            if (data_link == 0) {
                throw Error(errc::FormatError, std::format("##LD block has a NIL data link ({})", i), ld_link);
            }
            const std::uint64_t records = add_values(data_link, ctx);
            if (!equal && offsets[i] != sample) {
                diagnostics.Warning(ctx, "ld_sample_offset[{}] is {}, but the data blocks hold {} samples before", i,
                                    offsets[i], sample);
            }
            if (equal && records > equal_count) {
                diagnostics.Warning(ctx, "##DV block holds {} samples, more than ld_equal_sample_count {}", records,
                                    equal_count);
            }
            out.hints.firstSample.push_back(sample);
            if (inval_bytes != 0) {
                add_inval(has_inval ? ld.Link(1U + count + i) : 0, records, ctx);
            }
            sample += records;
        }
        ld_link = ld.Link(0);
    }
    const auto blocks = out.hints.firstSample.size();
    for (auto* list : {&out.hints.time, &out.hints.angle, &out.hints.distance}) {
        if (list->size() != blocks) {
            list->clear();
        }
    }
    out.values.m_compressed = values.Compressed();
    out.invalidation.m_compressed = inval.Compressed();
    return out;
}

} // namespace mdf::detail
