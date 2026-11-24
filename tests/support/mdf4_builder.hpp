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
    static constexpr std::uint64_t hd_offset = 64;

    struct HdFields
    {
        std::uint64_t dg_first = 0, fh_first = 0, ch_first = 0, at_first = 0, ev_first = 0, comment = 0;
        std::uint64_t start_time_ns = 0;
        std::int16_t tz_offset_min = 0, dst_offset_min = 0;
        std::uint8_t time_flags = 0, time_class = 0, flags = 0;
        double start_angle = 0.0, start_distance = 0.0;
    };

    struct FhFields
    {
        std::uint64_t next = 0, comment = 0;
        std::uint64_t time_ns = 0;
        std::int16_t tz_offset_min = 0, dst_offset_min = 0;
        std::uint8_t time_flags = 0;
    };

    struct DgFields
    {
        std::uint64_t next = 0, cg_first = 0, data = 0, comment = 0;
        std::uint8_t record_id_size = 0;
    };

    struct CgFields
    {
        std::uint64_t next = 0, cn_first = 0, acq_name = 0, acq_source = 0, sr_first = 0, comment = 0;
        std::optional<std::uint64_t> master{}; // only written if set
        std::uint64_t record_id = 0, cycle_count = 0;
        std::uint16_t flags = 0, path_separator = 0;
        std::uint32_t data_bytes = 0, inval_bytes = 0;
    };

    struct CnFields
    {
        std::uint64_t next = 0, composition = 0, name = 0, source = 0, conversion = 0, data = 0, unit = 0,
                      comment = 0;
        std::vector<std::uint64_t> extra_links{}; // attachments, default X, size channel, or garbage
        std::uint8_t type = 0, sync_type = 0, data_type = 0, bit_offset = 0;
        std::uint32_t byte_offset = 0, bit_count = 8, flags = 0, inval_bit_pos = 0;
        std::uint8_t precision = 0xFF, alignment = 0;
        std::uint16_t attachment_count = 0;
        double range_min = 0, range_max = 0, limit_min = 0, limit_max = 0, ext_min = 0, ext_max = 0;
        std::size_t extra_data = 0; // zero bytes appended to the data section
    };

    struct CcFields
    {
        std::uint64_t name = 0, unit = 0, comment = 0, inverse = 0;
        std::vector<std::uint64_t> refs{};
        std::uint8_t type = 0, precision = 0;
        std::uint16_t flags = 0;
        double phys_min = 0, phys_max = 0;
        std::vector<double> values{};
        std::vector<std::uint64_t> masks{}; // written instead of values if non-empty
    };

    struct SiFields
    {
        std::uint64_t name = 0, path = 0, comment = 0;
        std::uint8_t type = 0, bus_type = 0, flags = 0;
    };

    explicit Mdf4Builder(std::uint16_t version = 420, std::string_view file_id = "MDF     ")
    {
        detail::ByteWriter w(buf_);
        w.fixed_string(file_id, 8);
        const std::string vers = std::to_string(version / 100) + "." + std::to_string(version % 100);
        w.fixed_string(vers, 8);
        w.fixed_string("mdftest", 8);
        w.zeros(4);
        w.u16(version);
        w.zeros(30); // id_reserved2
        w.u16(0);    // id_unfin_flags
        w.u16(0);    // id_custom_unfin_flags
        header(HdFields{});
    }

    /// (Re)writes the HD block at offset 64. Must be called before other blocks are added
    /// if it is to stay at 64; later calls patch it in place.
    void header(const HdFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u64(f.start_time_ns);
        w.i16(f.tz_offset_min);
        w.i16(f.dst_offset_min);
        w.u8(f.time_flags);
        w.u8(f.time_class);
        w.u8(f.flags);
        w.u8(0);
        w.f64(f.start_angle);
        w.f64(f.start_distance);
        const std::vector<std::uint64_t> links{f.dg_first, f.fh_first, f.ch_first, f.at_first, f.ev_first, f.comment};
        if (buf_.size() == hd_offset) {
            (void)block("HD", links, data);
        } else {
            for (std::size_t i = 0; i < links.size(); ++i) {
                set_link(hd_offset, i, links[i]);
            }
            std::copy(data.begin(), data.end(), buf_.begin() + static_cast<std::ptrdiff_t>(hd_offset + 24 + 48));
        }
    }

    /// Appends a generic block (8-byte aligned) and returns its offset.
    std::uint64_t block(std::string_view type, const std::vector<std::uint64_t>& links,
                        std::span<const std::byte> data = {})
    {
        detail::ByteWriter w(buf_);
        w.align(8);
        const std::uint64_t offset = buf_.size();
        w.fixed_string("##", 2);
        w.fixed_string(type, 2);
        w.zeros(4);
        w.u64(24 + 8 * links.size() + data.size());
        w.u64(links.size());
        for (const auto link : links) {
            w.u64(link);
        }
        w.bytes(data);
        return offset;
    }

    void set_link(std::uint64_t block_offset, std::size_t index, std::uint64_t target)
    {
        detail::ByteWriter(buf_).patch<std::uint64_t>(detail::narrow_cast<std::size_t>(block_offset + 24 + 8 * index),
                                                      target);
    }

    /// Links blocks into a list via their link at `next_index` (0 for all standard lists).
    void chain(std::initializer_list<std::uint64_t> blocks, std::size_t next_index = 0)
    {
        const std::uint64_t* prev = nullptr;
        for (const auto& b : blocks) {
            if (prev != nullptr) {
                set_link(*prev, next_index, b);
            }
            prev = &b;
        }
    }

    std::uint64_t tx(std::string_view text) { return text_block("TX", text); }
    std::uint64_t md(std::string_view xml) { return text_block("MD", xml); }

    std::uint64_t fh(const FhFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u64(f.time_ns);
        w.i16(f.tz_offset_min);
        w.i16(f.dst_offset_min);
        w.u8(f.time_flags);
        w.zeros(3);
        return block("FH", {f.next, f.comment}, data);
    }

    std::uint64_t dg(const DgFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u8(f.record_id_size);
        w.zeros(7);
        return block("DG", {f.next, f.cg_first, f.data, f.comment}, data);
    }

    std::uint64_t cg(const CgFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u64(f.record_id);
        w.u64(f.cycle_count);
        w.u16(f.flags);
        w.u16(f.path_separator);
        w.zeros(4);
        w.u32(f.data_bytes);
        w.u32(f.inval_bytes);
        std::vector<std::uint64_t> links{f.next, f.cn_first, f.acq_name, f.acq_source, f.sr_first, f.comment};
        if (f.master) {
            links.push_back(*f.master);
        }
        return block("CG", links, data);
    }

    std::uint64_t cn(const CnFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u8(f.type);
        w.u8(f.sync_type);
        w.u8(f.data_type);
        w.u8(f.bit_offset);
        w.u32(f.byte_offset);
        w.u32(f.bit_count);
        w.u32(f.flags);
        w.u32(f.inval_bit_pos);
        w.u8(f.precision);
        w.u8(f.alignment);
        w.u16(f.attachment_count);
        for (const double v : {f.range_min, f.range_max, f.limit_min, f.limit_max, f.ext_min, f.ext_max}) {
            w.f64(v);
        }
        w.zeros(f.extra_data);
        std::vector<std::uint64_t> links{f.next, f.composition, f.name, f.source, f.conversion, f.data, f.unit,
                                         f.comment};
        links.insert(links.end(), f.extra_links.begin(), f.extra_links.end());
        return block("CN", links, data);
    }

    std::uint64_t cc(const CcFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u8(f.type);
        w.u8(f.precision);
        w.u16(f.flags);
        w.u16(static_cast<std::uint16_t>(f.refs.size()));
        w.u16(static_cast<std::uint16_t>(f.masks.empty() ? f.values.size() : f.masks.size()));
        w.f64(f.phys_min);
        w.f64(f.phys_max);
        if (f.masks.empty()) {
            for (const double v : f.values) {
                w.f64(v);
            }
        } else {
            for (const auto m : f.masks) {
                w.u64(m);
            }
        }
        std::vector<std::uint64_t> links{f.name, f.unit, f.comment, f.inverse};
        links.insert(links.end(), f.refs.begin(), f.refs.end());
        return block("CC", links, data);
    }

    std::uint64_t si(const SiFields& f)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.u8(f.type);
        w.u8(f.bus_type);
        w.u8(f.flags);
        w.zeros(5);
        return block("SI", {f.name, f.path, f.comment}, data);
    }

    [[nodiscard]] const std::vector<std::byte>& bytes() const noexcept { return buf_; }
    [[nodiscard]] std::vector<std::byte>& raw() noexcept { return buf_; }

private:
    std::uint64_t text_block(std::string_view type, std::string_view text)
    {
        std::vector<std::byte> data;
        detail::ByteWriter w(data);
        w.fixed_string(text, text.size());
        w.u8(0);
        w.align(8);
        return block(type, {}, data);
    }

    std::vector<std::byte> buf_;
};

} // namespace mdf::test
