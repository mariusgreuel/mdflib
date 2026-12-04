//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Test helper that assembles MDF 3 files block by block, in either byte
// order, with full control over every field. Not a writer: no validation.

#include "detail/util/endian.hpp"
#include "detail/util/narrow.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mdf::test {

class Mdf3Builder
{
public:
    static constexpr std::uint32_t hdOffset = 64;

    struct HdFields
    {
        std::uint32_t dgFirst = 0, comment = 0, program = 0;
        std::uint16_t dgCount = 0;
        std::string date = "01:06:2000", time = "12:00:00";
        std::string author{}, department{}, project{}, subject{};
        std::uint64_t timestampNs = 0;
        std::int16_t utcOffsetH = 0;
        std::uint16_t timeQuality = 0;
        bool extended = true; // 3.20+ fields
    };

    struct DgFields
    {
        std::uint32_t next = 0, cgFirst = 0, trigger = 0, data = 0;
        std::uint16_t cgCount = 1, recordIds = 0;
    };

    struct CgFields
    {
        std::uint32_t next = 0, cnFirst = 0, comment = 0;
        std::uint16_t recordId = 0, cnCount = 0, recordSize = 0;
        std::uint32_t records = 0, srFirst = 0;
    };

    struct CnFields
    {
        std::uint32_t next = 0, conversion = 0, extension = 0, dependency = 0, comment = 0;
        std::uint16_t channelType = 0;
        std::string shortName{}, description{};
        std::uint16_t startOffset = 0, bitCount = 8, dataType = 0;
        std::uint16_t rangeValid = 0;
        double rangeMin = 0, rangeMax = 0, samplingRate = 0;
        std::uint32_t longName = 0, displayName = 0;
        std::uint16_t extraByteOffset = 0;
        std::size_t size = 228; // 218, 222, 226 or 228
    };

    struct CcFields
    {
        std::uint16_t rangeValid = 0;
        double physMin = 0, physMax = 0;
        std::string unit{};
        std::uint16_t type = 65535;
        std::uint16_t count = 0; // parameter / pair count as stored
        std::vector<std::byte> params{};
        std::size_t declaredSize = 0; // block size field; 0 = actual size
    };

    explicit Mdf3Builder(std::uint16_t version = 330, std::endian order = std::endian::little,
                         std::uint16_t code_page = 0, std::string_view file_id = "MDF     ")
        : m_order(order)
    {
        Chars(file_id, 8);
        Chars(std::to_string(version / 100) + "." + std::to_string(version % 100), 8);
        Chars("mdftest", 8);
        Put<std::uint16_t>(order == std::endian::little ? 0 : 1);
        Put<std::uint16_t>(0);
        Put<std::uint16_t>(version);
        Put<std::uint16_t>(code_page);
        Zeros(28);
        Put<std::uint16_t>(0);
        Put<std::uint16_t>(0);
        Header(HdFields{});
    }

    /// (Re)writes the HD block at offset 64 (keeps its size on later calls).
    void Header(const HdFields& f)
    {
        const std::size_t pos = m_buf.size();
        const bool patch = pos != hdOffset;
        Mdf3Builder tmp(m_order, 0);
        tmp.Put(f.dgFirst);
        tmp.Put(f.comment);
        tmp.Put(f.program);
        tmp.Put(f.dgCount);
        tmp.Chars(f.date, 10);
        tmp.Chars(f.time, 8);
        for (const auto* s : {&f.author, &f.department, &f.project, &f.subject}) {
            tmp.Chars(*s, 32);
        }
        if (f.extended) {
            tmp.Put(f.timestampNs);
            tmp.Put(f.utcOffsetH);
            tmp.Put(f.timeQuality);
            tmp.Chars("Local PC Reference Time", 32);
        }
        if (patch) {
            std::memcpy(m_buf.data() + hdOffset + 4, tmp.m_buf.data(), tmp.m_buf.size());
        } else {
            (void)Block("HD", tmp.m_buf);
        }
    }

    /// Appends a block (CHAR[2] type, UINT16 size, data) and returns its offset.
    std::uint32_t Block(std::string_view type, std::span<const std::byte> data, std::size_t declared_size = 0)
    {
        const auto offset = static_cast<std::uint32_t>(m_buf.size());
        Chars(type, 2);
        Put(static_cast<std::uint16_t>(declared_size != 0 ? declared_size : 4 + data.size()));
        m_buf.insert(m_buf.end(), data.begin(), data.end());
        return offset;
    }

    std::uint32_t Tx(std::string_view text)
    {
        std::vector<std::byte> data(text.size() + 1);
        std::memcpy(data.data(), text.data(), text.size());
        return Block("TX", data);
    }

    std::uint32_t Dg(const DgFields& f)
    {
        Mdf3Builder tmp(m_order, 0);
        tmp.Put(f.next);
        tmp.Put(f.cgFirst);
        tmp.Put(f.trigger);
        tmp.Put(f.data);
        tmp.Put(f.cgCount);
        tmp.Put(f.recordIds);
        tmp.Put<std::uint32_t>(0);
        return Block("DG", tmp.m_buf);
    }

    std::uint32_t Cg(const CgFields& f)
    {
        Mdf3Builder tmp(m_order, 0);
        tmp.Put(f.next);
        tmp.Put(f.cnFirst);
        tmp.Put(f.comment);
        tmp.Put(f.recordId);
        tmp.Put(f.cnCount);
        tmp.Put(f.recordSize);
        tmp.Put(f.records);
        tmp.Put(f.srFirst);
        return Block("CG", tmp.m_buf);
    }

    std::uint32_t Cn(const CnFields& f)
    {
        Mdf3Builder tmp(m_order, 0);
        tmp.Put(f.next);
        tmp.Put(f.conversion);
        tmp.Put(f.extension);
        tmp.Put(f.dependency);
        tmp.Put(f.comment);
        tmp.Put(f.channelType);
        tmp.Chars(f.shortName, 32);
        tmp.Chars(f.description, 128);
        tmp.Put(f.startOffset);
        tmp.Put(f.bitCount);
        tmp.Put(f.dataType);
        tmp.Put(f.rangeValid);
        tmp.Put(f.rangeMin);
        tmp.Put(f.rangeMax);
        tmp.Put(f.samplingRate);
        tmp.Put(f.longName);
        tmp.Put(f.displayName);
        tmp.Put(f.extraByteOffset);
        tmp.m_buf.resize(f.size - 4);
        return Block("CN", tmp.m_buf);
    }

    std::uint32_t Cc(const CcFields& f)
    {
        Mdf3Builder tmp(m_order, 0);
        tmp.Put(f.rangeValid);
        tmp.Put(f.physMin);
        tmp.Put(f.physMax);
        tmp.Chars(f.unit, 20);
        tmp.Put(f.type);
        tmp.Put(f.count);
        tmp.m_buf.insert(tmp.m_buf.end(), f.params.begin(), f.params.end());
        return Block("CC", tmp.m_buf, f.declaredSize);
    }

    /// Parameter bytes in the file's byte order.
    [[nodiscard]] std::vector<std::byte> Reals(std::initializer_list<double> values) const
    {
        Mdf3Builder tmp(m_order, 0);
        for (const double v : values) {
            tmp.Put(v);
        }
        return std::move(tmp.m_buf);
    }

    /// Text table entries (REAL value, CHAR[32] text).
    [[nodiscard]] std::vector<std::byte> TextTable(std::initializer_list<std::pair<double, std::string_view>> e) const
    {
        Mdf3Builder tmp(m_order, 0);
        for (const auto& [v, text] : e) {
            tmp.Put(v);
            tmp.Chars(text, 32);
        }
        return std::move(tmp.m_buf);
    }

    struct RangeEntry
    {
        double lower;
        double upper;
        std::uint32_t text;
    };
    [[nodiscard]] std::vector<std::byte> TextRanges(std::initializer_list<RangeEntry> e) const
    {
        Mdf3Builder tmp(m_order, 0);
        for (const auto& r : e) {
            tmp.Put(r.lower);
            tmp.Put(r.upper);
            tmp.Put(r.text);
        }
        return std::move(tmp.m_buf);
    }

    std::uint32_t Ce(std::span<const std::byte> data) { return Block("CE", data); }

    /// Raw bytes (data blocks), returns their offset.
    std::uint32_t Raw(std::span<const std::byte> data)
    {
        const auto offset = static_cast<std::uint32_t>(m_buf.size());
        m_buf.insert(m_buf.end(), data.begin(), data.end());
        return offset;
    }

    /// Overwrites the first LINK of the block at `offset` (the "next" link of DG/CG/CN).
    void SetNext(std::uint32_t offset, std::uint32_t target) { Store(m_buf.data() + offset + 4, target); }
    void SetU32(std::size_t pos, std::uint32_t v) { Store(m_buf.data() + pos, v); }

    template <typename T>
    void Put(T v)
    {
        const std::size_t pos = m_buf.size();
        m_buf.resize(pos + sizeof(T));
        Store(m_buf.data() + pos, v);
    }

    void Chars(std::string_view s, std::size_t width)
    {
        const std::size_t n = std::min(s.size(), width);
        const auto* p = reinterpret_cast<const std::byte*>(s.data());
        m_buf.insert(m_buf.end(), p, p + n);
        Zeros(width - n);
    }

    void Zeros(std::size_t n) { m_buf.resize(m_buf.size() + n, std::byte{0}); }

    [[nodiscard]] std::endian Order() const noexcept { return m_order; }
    [[nodiscard]] std::vector<std::byte>& Bytes() noexcept { return m_buf; }

private:
    Mdf3Builder(std::endian order, int /*scratch*/) : m_order(order) {}

    template <typename T>
    void Store(std::byte* p, T v) const
    {
        detail::Store<T>(p, v, m_order);
    }

    std::endian m_order;
    std::vector<std::byte> m_buf;
};

} // namespace mdf::test
