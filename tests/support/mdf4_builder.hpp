//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Test helper that assembles MDF 4 files block by block, with full control
// over every field, so tests can produce both valid and deliberately broken
// files. Not a writer: no validation is performed.

#include "detail/util/byte_writer.hpp"
#include "detail/util/narrow.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mdf::test {

class Mdf4Builder
{
public:
    static constexpr std::uint64_t hdOffset = 64;

    struct HdFields
    {
        std::uint64_t dgFirst = 0, fhFirst = 0, chFirst = 0, atFirst = 0, evFirst = 0, comment = 0;
        std::uint64_t startTimeNs = 0;
        std::int16_t tzOffsetMin = 0, dstOffsetMin = 0;
        std::uint8_t timeFlags = 0, timeClass = 0, flags = 0;
        double startAngle = 0.0, startDistance = 0.0;
    };

    struct FhFields
    {
        std::uint64_t next = 0, comment = 0;
        std::uint64_t timeNs = 0;
        std::int16_t tzOffsetMin = 0, dstOffsetMin = 0;
        std::uint8_t timeFlags = 0;
    };

    struct DgFields
    {
        std::uint64_t next = 0, cgFirst = 0, data = 0, comment = 0;
        std::uint8_t recordIdSize = 0;
    };

    struct CgFields
    {
        std::uint64_t next = 0, cnFirst = 0, acqName = 0, acqSource = 0, srFirst = 0, comment = 0;
        std::optional<std::uint64_t> master{}; // only written if set
        std::uint64_t recordId = 0, cycleCount = 0;
        std::uint16_t flags = 0, pathSeparator = 0;
        std::uint32_t dataBytes = 0, invalBytes = 0;
    };

    struct CnFields
    {
        std::uint64_t next = 0, composition = 0, name = 0, source = 0, conversion = 0, data = 0, unit = 0, comment = 0;
        std::vector<std::uint64_t> extraLinks{}; // attachments, default X, size channel, or garbage
        std::uint8_t type = 0, syncType = 0, dataType = 0, bitOffset = 0;
        std::uint32_t byteOffset = 0, bitCount = 8, flags = 0, invalBitPos = 0;
        std::uint8_t precision = 0xFF, alignment = 0;
        std::uint16_t attachmentCount = 0;
        double rangeMin = 0, rangeMax = 0, limitMin = 0, limitMax = 0, extMin = 0, extMax = 0;
        std::size_t extraData = 0; // zero bytes appended to the data section
    };

    struct CcFields
    {
        std::uint64_t name = 0, unit = 0, comment = 0, inverse = 0;
        std::vector<std::uint64_t> refs{};
        std::uint8_t type = 0, precision = 0;
        std::uint16_t flags = 0;
        double physMin = 0, physMax = 0;
        std::vector<double> values{};
        std::vector<std::uint64_t> masks{}; // written instead of values if non-empty
    };

    struct SiFields
    {
        std::uint64_t name = 0, path = 0, comment = 0;
        std::uint8_t type = 0, busType = 0, flags = 0;
    };

    explicit Mdf4Builder(std::uint16_t version = 420, std::string_view file_id = "MDF     ")
    {
        detail::ByteWriter w(m_buf);
        w.FixedString(file_id, 8);
        const std::string vers = std::to_string(version / 100) + "." + std::to_string(version % 100);
        w.FixedString(vers, 8);
        w.FixedString("mdftest", 8);
        w.Zeros(4);
        w.U16(version);
        w.Zeros(30); // id_reserved2
        w.U16(0);    // id_unfin_flags
        w.U16(0);    // id_custom_unfin_flags
        Header(HdFields{});
    }

    /// (Re)writes the HD block at offset 64. Must be called before other blocks are added
    /// if it is to stay at 64; later calls patch it in place.
    void Header(const HdFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U64(f.startTimeNs);
        w.I16(f.tzOffsetMin);
        w.I16(f.dstOffsetMin);
        w.U8(f.timeFlags);
        w.U8(f.timeClass);
        w.U8(f.flags);
        w.U8(0);
        w.F64(f.startAngle);
        w.F64(f.startDistance);
        const std::vector<std::uint64_t> links{f.dgFirst, f.fhFirst, f.chFirst, f.atFirst, f.evFirst, f.comment};
        if (m_buf.size() == hdOffset) {
            (void)Block("HD", links, data);
        } else {
            for (std::size_t i = 0; i < links.size(); ++i) {
                SetLink(hdOffset, i, links[i]);
            }
            std::copy(data.begin(), data.end(), m_buf.begin() + static_cast<std::ptrdiff_t>(hdOffset + 24 + 48));
        }
    }

    /// Appends a generic block (8-byte aligned) and returns its offset.
    std::uint64_t Block(std::string_view type, const std::vector<std::uint64_t>& links,
                        std::span<const std::byte> data = {})
    {
        detail::ByteWriter w(m_buf);
        w.Align(8);
        const std::uint64_t offset = m_buf.size();
        w.FixedString("##", 2);
        w.FixedString(type, 2);
        w.Zeros(4);
        w.U64(24 + 8 * links.size() + data.size());
        w.U64(links.size());
        for (const auto link : links) {
            w.U64(link);
        }
        w.Bytes(data);
        return offset;
    }

    void SetLink(std::uint64_t block_offset, std::size_t index, std::uint64_t target)
    {
        detail::ByteWriter(m_buf).Patch<std::uint64_t>(detail::NarrowCast<std::size_t>(block_offset + 24 + 8 * index),
                                                       target);
    }

    /// Links blocks into a list via their link at `next_index` (0 for all standard lists).
    void Chain(std::initializer_list<std::uint64_t> blocks, std::size_t next_index = 0)
    {
        const std::uint64_t* prev = nullptr;
        for (const auto& b : blocks) {
            if (prev != nullptr) {
                SetLink(*prev, next_index, b);
            }
            prev = &b;
        }
    }

    std::uint64_t Tx(std::string_view text) { return TextBlock("TX", text); }
    std::uint64_t Md(std::string_view xml) { return TextBlock("MD", xml); }

    std::uint64_t Fh(const FhFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U64(f.timeNs);
        w.I16(f.tzOffsetMin);
        w.I16(f.dstOffsetMin);
        w.U8(f.timeFlags);
        w.Zeros(3);
        return Block("FH", {f.next, f.comment}, data);
    }

    std::uint64_t Dg(const DgFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(f.recordIdSize);
        w.Zeros(7);
        return Block("DG", {f.next, f.cgFirst, f.data, f.comment}, data);
    }

    std::uint64_t Cg(const CgFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U64(f.recordId);
        w.U64(f.cycleCount);
        w.U16(f.flags);
        w.U16(f.pathSeparator);
        w.Zeros(4);
        w.U32(f.dataBytes);
        w.U32(f.invalBytes);
        std::vector<std::uint64_t> links{f.next, f.cnFirst, f.acqName, f.acqSource, f.srFirst, f.comment};
        if (f.master) {
            links.push_back(*f.master);
        }
        return Block("CG", links, data);
    }

    std::uint64_t Cn(const CnFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(f.type);
        w.U8(f.syncType);
        w.U8(f.dataType);
        w.U8(f.bitOffset);
        w.U32(f.byteOffset);
        w.U32(f.bitCount);
        w.U32(f.flags);
        w.U32(f.invalBitPos);
        w.U8(f.precision);
        w.U8(f.alignment);
        w.U16(f.attachmentCount);
        for (const double v : {f.rangeMin, f.rangeMax, f.limitMin, f.limitMax, f.extMin, f.extMax}) {
            w.F64(v);
        }
        w.Zeros(f.extraData);
        std::vector<std::uint64_t> links{f.next,       f.composition, f.name, f.source,
                                         f.conversion, f.data,        f.unit, f.comment};
        links.insert(links.end(), f.extraLinks.begin(), f.extraLinks.end());
        return Block("CN", links, data);
    }

    std::uint64_t Cc(const CcFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(f.type);
        w.U8(f.precision);
        w.U16(f.flags);
        w.U16(static_cast<std::uint16_t>(f.refs.size()));
        w.U16(static_cast<std::uint16_t>(f.masks.empty() ? f.values.size() : f.masks.size()));
        w.F64(f.physMin);
        w.F64(f.physMax);
        if (f.masks.empty()) {
            for (const double v : f.values) {
                w.F64(v);
            }
        } else {
            for (const auto m : f.masks) {
                w.U64(m);
            }
        }
        std::vector<std::uint64_t> links{f.name, f.unit, f.comment, f.inverse};
        links.insert(links.end(), f.refs.begin(), f.refs.end());
        return Block("CC", links, data);
    }

    std::uint64_t Si(const SiFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(f.type);
        w.U8(f.busType);
        w.U8(f.flags);
        w.Zeros(5);
        return Block("SI", {f.name, f.path, f.comment}, data);
    }

    [[nodiscard]] const std::vector<std::byte>& Bytes() const noexcept { return m_buf; }
    [[nodiscard]] std::vector<std::byte>& Raw() noexcept { return m_buf; }

    /// DTBLOCK holding the given record bytes.
    std::uint64_t Dt(std::span<const std::byte> records) { return Block("DT", {}, records); }

    /// SDBLOCK with the given values, each stored as (UINT32 length, bytes).
    /// `offsets` receives the offset of every value (as referenced by records).
    std::uint64_t Sd(const std::vector<std::string>& values, std::vector<std::uint64_t>* offsets = nullptr)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        for (const auto& v : values) {
            if (offsets != nullptr) {
                offsets->push_back(w.Size());
            }
            w.U32(static_cast<std::uint32_t>(v.size()));
            w.FixedString(v, v.size());
        }
        return Block("SD", {}, data);
    }

    /// DZBLOCK replacing a block of type `org_type` (e.g. "DT") whose data
    /// section of `org_length` bytes was compressed into `compressed`.
    std::uint64_t Dz(std::string_view org_type, std::uint8_t zip_type, std::uint32_t parameter,
                     std::uint64_t org_length, std::span<const std::byte> compressed)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.FixedString(org_type, 2);
        w.U8(zip_type);
        w.U8(0);
        w.U32(parameter);
        w.U64(org_length);
        w.U64(compressed.size());
        w.Bytes(compressed);
        return Block("DZ", {}, data);
    }

    /// HLBLOCK in front of the DL list starting at `dl_first`.
    std::uint64_t Hl(std::uint64_t dl_first, std::uint8_t zip_type, std::uint16_t flags = 0)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U16(flags);
        w.U8(zip_type);
        w.Zeros(5);
        return Block("HL", {dl_first}, data);
    }

    /// DLBLOCK referencing `blocks`; written with an offset list (offsets are
    /// taken from `offsets`, or zero) unless `equal_length` is given.
    std::uint64_t Dl(const std::vector<std::uint64_t>& blocks, std::uint64_t next = 0,
                     std::optional<std::uint64_t> equal_length = {}, std::vector<std::uint64_t> offsets = {})
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(equal_length ? 1 : 0);
        w.Zeros(3);
        w.U32(static_cast<std::uint32_t>(blocks.size()));
        if (equal_length) {
            w.U64(*equal_length);
        } else {
            offsets.resize(blocks.size());
            for (const auto o : offsets) {
                w.U64(o);
            }
        }
        std::vector<std::uint64_t> links{next};
        links.insert(links.end(), blocks.begin(), blocks.end());
        return Block("DL", links, data);
    }

    /// Column-oriented data blocks (MDF 4.2).
    std::uint64_t Dv(std::span<const std::byte> values) { return Block("DV", {}, values); }
    std::uint64_t Di(std::span<const std::byte> inval) { return Block("DI", {}, inval); }
    /// VDBLOCK: variable length values without length prefix (MDF 4.3).
    std::uint64_t Vd(std::span<const std::byte> values) { return Block("VD", {}, values); }

    /// GDBLOCK guarding `link` for readers of at least `version`.
    std::uint64_t Gd(std::uint64_t link, std::uint16_t version)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U16(version);
        w.Zeros(6);
        return Block("GD", {link}, data);
    }

    struct LdFields
    {
        std::uint64_t next = 0;
        std::vector<std::uint64_t> data{};
        std::vector<std::uint64_t> inval{}; ///< written (and flag bit 31 set) if non-empty
        std::uint32_t flags = 0;            ///< bits 1..3 select the hint lists; bit 0 is set for equalCount
        std::optional<std::uint64_t> equalCount{};
        std::vector<std::uint64_t> offsets{};            ///< sample offsets (zero-filled to the block count)
        std::vector<std::vector<std::uint64_t>> hints{}; ///< one list per set hint bit, in bit order
    };

    std::uint64_t Ld(const LdFields& f)
    {
        std::uint32_t flags = f.flags | (f.equalCount ? 0x01U : 0x00U) | (f.inval.empty() ? 0U : 0x80000000U);
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U32(flags);
        w.U32(static_cast<std::uint32_t>(f.data.size()));
        if (f.equalCount) {
            w.U64(*f.equalCount);
        } else {
            auto offsets = f.offsets;
            offsets.resize(f.data.size());
            for (const auto o : offsets) {
                w.U64(o);
            }
        }
        for (const auto& list : f.hints) {
            for (const auto h : list) {
                w.U64(h);
            }
        }
        std::vector<std::uint64_t> links{f.next};
        links.insert(links.end(), f.data.begin(), f.data.end());
        links.insert(links.end(), f.inval.begin(), f.inval.end());
        return Block("LD", links, data);
    }

    struct CaFields
    {
        std::uint64_t composition = 0;
        std::vector<std::uint64_t> links{}; ///< all links after ca_composition, in spec order
        std::uint8_t type = 0, storage = 0;
        std::uint32_t flags = 0;
        std::int32_t byteBase = 0;
        std::uint32_t bitBase = 0;
        std::vector<std::uint64_t> dims{};
        std::vector<double> axisValues{};       ///< flag bit 5
        std::vector<std::uint64_t> cycleCounts{}; ///< CG/DG template storage
    };

    std::uint64_t Ca(const CaFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.U8(f.type);
        w.U8(f.storage);
        w.U16(static_cast<std::uint16_t>(f.dims.size()));
        w.U32(f.flags);
        w.U32(static_cast<std::uint32_t>(f.byteBase));
        w.U32(f.bitBase);
        for (const auto d : f.dims) {
            w.U64(d);
        }
        for (const double v : f.axisValues) {
            w.F64(v);
        }
        for (const auto c : f.cycleCounts) {
            w.U64(c);
        }
        std::vector<std::uint64_t> links{f.composition};
        links.insert(links.end(), f.links.begin(), f.links.end());
        return Block("CA", links, data);
    }

private:
    std::uint64_t TextBlock(std::string_view type, std::string_view text)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.FixedString(text, text.size());
        w.U8(0);
        w.Align(8);
        return Block(type, {}, data);
    }

    std::vector<std::byte> m_buf;
};

} // namespace mdf::test
