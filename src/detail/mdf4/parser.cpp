#include "detail/mdf4/parser.hpp"

#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/util/cancellation.hpp"

#include <mdf/error.hpp>

#include <pugixml.hpp>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace mdf::detail::mdf4 {

namespace {

constexpr std::uint64_t nil = 0;
constexpr std::uint16_t newest_supported_version = 430;

// Fixed data section sizes (bytes) of the blocks parsed here.
constexpr std::size_t hd_data_size = 32;
constexpr std::size_t fh_data_size = 16;
constexpr std::size_t dg_data_size = 8;
constexpr std::size_t cg_data_size = 32;
constexpr std::size_t si_data_size = 8;
constexpr std::size_t cn_data_size = 72;
constexpr std::size_t cc_fixed_data_size = 24;

// Link counts (without optional/variable parts).
constexpr std::size_t hd_link_count = 6;
constexpr std::size_t fh_link_count = 2;
constexpr std::size_t dg_link_count = 4;
constexpr std::size_t cg_link_count = 6;
constexpr std::size_t si_link_count = 3;
constexpr std::size_t cn_link_count = 8;
constexpr std::size_t cc_link_count = 4;

/// Only content errors in optional blocks are recoverable; OS I/O failures and
/// cancellation always propagate.
bool is_recoverable(const Error& e) noexcept
{
    return e.code().category() == mdf_category() && e.code() != errc::io_error &&
           e.code() != errc::operation_cancelled;
}

/// TX/MD payload: UTF-8 up to the first NUL, without a UTF-8 BOM.
std::string text_until_nul(std::span<const std::byte> data)
{
    std::string_view s(reinterpret_cast<const char*>(data.data()), data.size());
    s = s.substr(0, s.find('\0'));
    if (s.starts_with("\xEF\xBB\xBF")) {
        s.remove_prefix(3);
    }
    return std::string(s);
}

LogContext context_of(const Block& block) noexcept
{
    return {block.type(), block.offset()};
}

std::optional<std::pair<double, double>> optional_range(bool valid, double min, double max)
{
    return valid ? std::optional<std::pair<double, double>>({min, max}) : std::nullopt;
}

class Parser
{
public:
    Parser(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
        : source_(source), id_(id), diag_(diagnostics), stop_(std::move(stop))
    {}

    model::File run()
    {
        file_.version = Version{id_.version};
        file_.version_string = id_.version_string;
        file_.program_id = id_.program_id;
        file_.finalized = id_.is_finalized();
        file_.unfinalized_flags = id_.unfinalized_flags;
        file_.custom_unfinalized_flags = id_.custom_unfinalized_flags;

        if (id_.version > newest_supported_version) {
            diag_.warning({{}, 0}, "MDF version {} is newer than {}; unknown content is skipped", id_.version,
                          newest_supported_version);
        }
        if (!file_.finalized) {
            diag_.warning({{}, 0},
                          "file is not finalized (flags 0x{:04X}, custom 0x{:04X}); sample counts and data "
                          "lengths may be wrong",
                          id_.unfinalized_flags, id_.custom_unfinalized_flags);
        }

        const Block hd = read_expected(64, "HD", "header");
        parse_header(hd);
        parse_history(hd.link(1));
        walk_chain(hd.link(0), "DG", "data group", 0,
                   [&](const Block& dg) { file_.data_groups.push_back(parse_data_group(dg)); });
        return std::move(file_);
    }

private:
    // --- generic helpers ---------------------------------------------------

    Block read_expected(std::uint64_t link, std::string_view type, std::string_view what) const
    {
        Block block = Block::read(source_, link);
        if (block.type() != type) {
            throw Error(errc::invalid_link,
                        std::format("{} link points to a ##{} block, expected ##{}", what, block.type(), type), link);
        }
        return block;
    }

    /// Follows a linked list of blocks of one type; throws on cycles.
    template <typename F>
    void walk_chain(std::uint64_t first, std::string_view type, std::string_view what, std::size_t next_link,
                    F&& visit)
    {
        std::unordered_set<std::uint64_t> visited;
        for (std::uint64_t link = first; link != nil;) {
            throw_if_cancelled(stop_);
            if (!visited.insert(link).second) {
                throw Error(errc::format_error, std::format("cycle in {} list", what), link);
            }
            const Block block = read_expected(link, type, what);
            link = block.link(next_link);
            visit(block);
        }
    }

    void check_links(const Block& block, std::size_t expected) const
    {
        if (block.link_count() < expected) {
            throw Error(errc::format_error,
                        std::format("##{} block has {} links, expected {}", block.type(), block.link_count(),
                                    expected),
                        block.offset());
        }
        if (block.link_count() > expected) {
            diag_.warning(context_of(block), "{} extra links ignored (newer MDF version?)",
                          block.link_count() - expected);
        }
    }

    static void require_data(const Block& block, std::size_t size)
    {
        if (block.data().size() < size) {
            throw Error(errc::format_error,
                        std::format("##{} block data section has {} bytes, expected {}", block.type(),
                                    block.data().size(), size),
                        block.offset());
        }
    }

    void report_once(std::string_view feature, const LogContext& context)
    {
        if (reported_.emplace(feature).second) {
            diag_.info(context, "{} not supported yet; ignored", feature);
        }
    }

    /// Reads an optional TX or MD block. Returns nullopt for NIL or on (logged) errors.
    /// If `doc` is given, the parsed XML of an MD block is left in it.
    std::optional<model::Comment> read_text(std::uint64_t link, std::string_view what, const LogContext& owner,
                                            pugi::xml_document* doc = nullptr) const
    {
        if (link == nil) {
            return std::nullopt;
        }
        try {
            const Block block = Block::read(source_, link);
            if (block.type() == "TX") {
                return model::Comment{text_until_nul(block.data()), {}};
            }
            if (block.type() == "MD") {
                model::Comment md;
                md.xml = text_until_nul(block.data());
                pugi::xml_document local;
                pugi::xml_document& d = doc != nullptr ? *doc : local;
                const auto result = d.load_buffer(md.xml.data(), md.xml.size());
                if (result) {
                    md.text = d.document_element().child_value("TX");
                } else {
                    diag_.warning(context_of(block), "invalid XML in {}: {}", what, result.description());
                }
                return md;
            }
            diag_.warning(owner, "{} link points to a ##{} block, expected ##TX or ##MD; ignored", what,
                          block.type());
        } catch (const Error& e) {
            if (!is_recoverable(e)) {
                throw;
            }
            diag_.warning(owner, "{} ignored: {}", what, e.what());
        }
        return std::nullopt;
    }

    model::Comment comment(std::uint64_t link, std::string_view what, const LogContext& owner,
                           pugi::xml_document* doc = nullptr) const
    {
        auto text = read_text(link, what, owner, doc);
        return text ? std::move(*text) : model::Comment{};
    }

    std::string name(std::uint64_t link, std::string_view what, const LogContext& owner) const
    {
        auto text = read_text(link, what, owner);
        return text ? std::move(text->text) : std::string{};
    }

    // --- HD / FH -----------------------------------------------------------

    void parse_header(const Block& hd)
    {
        check_links(hd, hd_link_count);
        require_data(hd, hd_data_size);
        auto r = hd.data_reader();

        auto& h = file_.header;
        h.start_time_ns = static_cast<std::int64_t>(r.u64());
        const std::int16_t tz = r.i16();
        const std::int16_t dst = r.i16();
        const std::uint8_t time_flags = r.u8();
        h.time_class = r.u8();
        const std::uint8_t flags = r.u8();
        r.skip(1);
        const double angle = r.f64();
        const double distance = r.f64();

        h.local_time = (time_flags & 0x01U) != 0;
        if ((time_flags & 0x02U) != 0) {
            h.tz_offset_min = tz;
            h.dst_offset_min = dst;
        }
        if ((flags & 0x01U) != 0) {
            h.start_angle_rad = angle;
        }
        if ((flags & 0x02U) != 0) {
            h.start_distance_m = distance;
        }

        pugi::xml_document doc;
        h.comment = comment(hd.link(5), "header comment", context_of(hd), &doc);
        for (const auto e : doc.document_element().child("common_properties").children("e")) {
            h.properties.emplace_back(e.attribute("name").value(), e.text().get());
        }

        if (hd.link(2) != nil) {
            report_once("channel hierarchy (CH blocks)", context_of(hd));
        }
        if (hd.link(3) != nil) {
            report_once("attachments (AT blocks)", context_of(hd));
        }
        if (hd.link(4) != nil) {
            report_once("events (EV blocks)", context_of(hd));
        }
    }

    void parse_history(std::uint64_t first)
    {
        walk_chain(first, "FH", "file history", 0, [&](const Block& fh) {
            check_links(fh, fh_link_count);
            require_data(fh, fh_data_size);
            auto r = fh.data_reader();

            model::HistoryEntry entry;
            entry.time_ns = static_cast<std::int64_t>(r.u64());
            const std::int16_t tz = r.i16();
            const std::int16_t dst = r.i16();
            const std::uint8_t time_flags = r.u8();
            entry.local_time = (time_flags & 0x01U) != 0;
            if ((time_flags & 0x02U) != 0) {
                entry.tz_offset_min = tz;
                entry.dst_offset_min = dst;
            }

            pugi::xml_document doc;
            entry.comment = comment(fh.link(1), "file history comment", context_of(fh), &doc);
            const auto root = doc.document_element();
            entry.tool_id = root.child_value("tool_id");
            entry.tool_vendor = root.child_value("tool_vendor");
            entry.tool_version = root.child_value("tool_version");
            entry.user_name = root.child_value("user_name");
            file_.history.push_back(std::move(entry));
        });
    }

    // --- DG / CG / CN ------------------------------------------------------

    model::DataGroup parse_data_group(const Block& dgb)
    {
        check_links(dgb, dg_link_count);
        require_data(dgb, dg_data_size);
        auto r = dgb.data_reader();

        model::DataGroup dg;
        dg.file_offset = dgb.offset();
        dg.record_id_size = r.u8();
        if (dg.record_id_size != 0 && dg.record_id_size != 1 && dg.record_id_size != 2 && dg.record_id_size != 4 &&
            dg.record_id_size != 8) {
            diag_.warning(context_of(dgb), "invalid record ID size {}", dg.record_id_size);
        }
        dg.data_link = dgb.link(2);
        dg.comment = comment(dgb.link(3), "data group comment", context_of(dgb));

        walk_chain(dgb.link(1), "CG", "channel group", 0,
                   [&](const Block& cg) { dg.channel_groups.push_back(parse_channel_group(cg)); });
        return dg;
    }

    model::ChannelGroup parse_channel_group(const Block& cgb)
    {
        require_data(cgb, cg_data_size);
        auto r = cgb.data_reader();

        model::ChannelGroup cg;
        cg.file_offset = cgb.offset();
        cg.record_id = r.u64();
        cg.cycle_count = r.u64();
        cg.flags = r.u16();
        cg.path_separator = r.u16();
        r.skip(4);
        cg.data_bytes = r.u32();
        cg.invalidation_bytes = r.u32();

        const bool remote_master = (cg.flags & 0x08U) != 0;
        check_links(cgb, cg_link_count + (remote_master ? 1U : 0U));

        const auto ctx = context_of(cgb);
        cg.acquisition_name = name(cgb.link(2), "acquisition name", ctx);
        cg.source = parse_source(cgb.link(3), ctx);
        cg.comment = comment(cgb.link(5), "channel group comment", ctx);
        if (cgb.link(4) != nil) {
            report_once("sample reduction (SR blocks)", ctx);
        }
        if (remote_master) {
            report_once("remote master channel groups", ctx);
        }

        if (cg.is_vlsd() || cg.is_vlsc()) {
            if (cgb.link(1) != nil) {
                diag_.warning(ctx, "variable length channel group must not contain channels; ignored");
            }
            return cg;
        }

        walk_chain(cgb.link(1), "CN", "channel", 0,
                   [&](const Block& cn) { cg.channels.push_back(parse_channel(cn)); });

        for (std::size_t i = 0; i < cg.channels.size(); ++i) {
            const auto& ch = cg.channels[i];
            if (ch.type != ChannelType::master && ch.type != ChannelType::virtual_master) {
                continue;
            }
            const bool better = cg.master == model::no_index ||
                                (ch.sync_type == SyncType::time && cg.channels[cg.master].sync_type != SyncType::time);
            if (better) {
                cg.master = static_cast<model::Index>(i);
            }
        }
        return cg;
    }

    model::Channel parse_channel(const Block& cnb)
    {
        require_data(cnb, cn_data_size);
        auto r = cnb.data_reader();

        model::Channel ch;
        ch.file_offset = cnb.offset();
        ch.type = static_cast<ChannelType>(r.u8());
        ch.sync_type = static_cast<SyncType>(r.u8());
        ch.data_type = static_cast<DataType>(r.u8());
        ch.bit_offset = r.u8();
        ch.byte_offset = r.u32();
        ch.bit_count = r.u32();
        ch.flags = r.u32();
        ch.invalidation_bit_pos = r.u32();
        const std::uint8_t precision = r.u8();
        r.skip(1); // cn_alignment (data stream mode only)
        const std::uint16_t attachment_count = r.u16();
        const double range_min = r.f64();
        const double range_max = r.f64();
        const double limit_min = r.f64();
        const double limit_max = r.f64();
        const double ext_min = r.f64();
        const double ext_max = r.f64();

        if ((ch.flags & (1U << 2U)) != 0) {
            ch.precision = precision;
        }
        ch.value_range = optional_range((ch.flags & (1U << 3U)) != 0, range_min, range_max);
        ch.limit = optional_range((ch.flags & (1U << 4U)) != 0, limit_min, limit_max);
        ch.limit_extended = optional_range((ch.flags & (1U << 5U)) != 0, ext_min, ext_max);

        const bool default_x = (ch.flags & (1U << 12U)) != 0;
        const bool vlsc = ch.type == ChannelType::variable_length_size;
        check_links(cnb, cn_link_count + attachment_count + (default_x ? 3U : 0U) + (vlsc ? 1U : 0U));

        const auto ctx = context_of(cnb);
        ch.composition_link = cnb.link(1);
        ch.name = name(cnb.link(2), "channel name", ctx);
        ch.source = parse_source(cnb.link(3), ctx);
        ch.conversion = parse_conversion(cnb.link(4), ctx);
        ch.data_link = cnb.link(5);
        if (auto unit = read_text(cnb.link(6), "channel unit", ctx)) {
            ch.unit = std::move(*unit);
            ch.has_unit = true;
        }
        ch.comment = comment(cnb.link(7), "channel comment", ctx);

        if (static_cast<unsigned>(ch.type) > 7U) {
            diag_.warning(ctx, "unknown channel type {}", static_cast<unsigned>(ch.type));
        }
        if (static_cast<unsigned>(ch.sync_type) > 4U) {
            diag_.warning(ctx, "unknown sync type {}", static_cast<unsigned>(ch.sync_type));
        }
        if (static_cast<unsigned>(ch.data_type) > 17U) {
            diag_.warning(ctx, "unknown data type {}", static_cast<unsigned>(ch.data_type));
        }
        if (ch.bit_offset > 7U) {
            diag_.warning(ctx, "invalid bit offset {}", ch.bit_offset);
        }
        if (ch.composition_link != nil) {
            report_once("channel compositions (structures, arrays, ...)", ctx);
        }
        if (attachment_count != 0) {
            report_once("channel attachments", ctx);
        }
        return ch;
    }

    // --- SI / CC -----------------------------------------------------------

    model::Index parse_source(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return model::no_index;
        }
        if (const auto it = sources_.find(link); it != sources_.end()) {
            return it->second;
        }
        try {
            const Block sib = Block::read(source_, link);
            if (sib.type() != "SI") {
                diag_.warning(owner, "source link points to a ##{} block, expected ##SI; ignored", sib.type());
                return model::no_index;
            }
            check_links(sib, si_link_count);
            require_data(sib, si_data_size);
            auto r = sib.data_reader();

            model::SourceInfo si;
            si.file_offset = link;
            si.type = static_cast<SourceType>(r.u8());
            si.bus_type = static_cast<BusType>(r.u8());
            si.simulated = (r.u8() & 0x01U) != 0;
            const auto ctx = context_of(sib);
            si.name = name(sib.link(0), "source name", ctx);
            si.path = name(sib.link(1), "source path", ctx);
            si.comment = comment(sib.link(2), "source comment", ctx);

            const auto index = static_cast<model::Index>(file_.sources.size());
            file_.sources.push_back(std::move(si));
            sources_.emplace(link, index);
            return index;
        } catch (const Error& e) {
            if (!is_recoverable(e)) {
                throw;
            }
            diag_.warning(owner, "source information ignored: {}", e.what());
            return model::no_index;
        }
    }

    model::Index parse_conversion(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return model::no_index;
        }
        if (const auto it = conversions_.find(link); it != conversions_.end()) {
            return it->second;
        }
        if (!conversions_in_progress_.insert(link).second) {
            diag_.warning(owner, "cyclic conversion reference ignored");
            return model::no_index;
        }
        struct Guard
        {
            std::unordered_set<std::uint64_t>& set;
            std::uint64_t key;
            ~Guard() { set.erase(key); }
        } const guard{conversions_in_progress_, link};

        try {
            const Block ccb = Block::read(source_, link);
            if (ccb.type() != "CC") {
                diag_.warning(owner, "conversion link points to a ##{} block, expected ##CC; ignored", ccb.type());
                return model::no_index;
            }
            const auto index = parse_conversion_block(ccb);
            conversions_.emplace(link, index);
            return index;
        } catch (const Error& e) {
            if (!is_recoverable(e)) {
                throw;
            }
            diag_.warning(owner, "conversion ignored: {}", e.what());
            return model::no_index;
        }
    }

    model::Index parse_conversion_block(const Block& ccb)
    {
        require_data(ccb, cc_fixed_data_size);
        auto r = ccb.data_reader();

        model::Conversion cc;
        cc.file_offset = ccb.offset();
        cc.type = static_cast<ConversionType>(r.u8());
        const std::uint8_t precision = r.u8();
        cc.flags = r.u16();
        const std::uint16_t ref_count = r.u16();
        const std::uint16_t val_count = r.u16();
        const double phys_min = r.f64();
        const double phys_max = r.f64();

        check_links(ccb, cc_link_count + ref_count);
        require_data(ccb, cc_fixed_data_size + 8U * val_count);

        if ((cc.flags & 0x01U) != 0) {
            cc.precision = precision;
        }
        cc.physical_range = optional_range((cc.flags & 0x02U) != 0, phys_min, phys_max);
        if (cc.type == ConversionType::bitfield_text) {
            cc.masks.reserve(val_count);
            for (std::uint16_t i = 0; i < val_count; ++i) {
                cc.masks.push_back(r.u64());
            }
        } else {
            cc.values.reserve(val_count);
            for (std::uint16_t i = 0; i < val_count; ++i) {
                cc.values.push_back(r.f64());
            }
        }
        if (static_cast<unsigned>(cc.type) > 11U) {
            diag_.warning(context_of(ccb), "unknown conversion type {}", static_cast<unsigned>(cc.type));
        }

        const auto ctx = context_of(ccb);
        cc.name = name(ccb.link(0), "conversion name", ctx);
        cc.unit = comment(ccb.link(1), "conversion unit", ctx);
        cc.comment = comment(ccb.link(2), "conversion comment", ctx);
        cc.inverse = parse_conversion(ccb.link(3), ctx);

        cc.refs.reserve(ref_count);
        for (std::size_t i = 0; i < ref_count; ++i) {
            cc.refs.push_back(parse_conversion_ref(ccb.link(cc_link_count + i), ctx));
        }

        const auto index = static_cast<model::Index>(file_.conversions.size());
        file_.conversions.push_back(std::move(cc));
        return index;
    }

    model::ConversionRef parse_conversion_ref(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return std::monostate{};
        }
        try {
            const Block block = Block::read(source_, link);
            if (block.type() == "TX") {
                return text_until_nul(block.data());
            }
            if (block.type() == "CC") {
                const auto index = parse_conversion(link, owner);
                if (index == model::no_index) {
                    return std::monostate{};
                }
                return index;
            }
            if (block.type() == "MD") {
                if (auto text = read_text(link, "conversion reference", owner)) {
                    return std::move(text->text);
                }
                return std::monostate{};
            }
            diag_.warning(owner, "conversion reference points to a ##{} block; ignored", block.type());
        } catch (const Error& e) {
            if (!is_recoverable(e)) {
                throw;
            }
            diag_.warning(owner, "conversion reference ignored: {}", e.what());
        }
        return std::monostate{};
    }

    const FileSource& source_;
    const IdBlock& id_;
    const Diagnostics& diag_;
    std::stop_token stop_;
    model::File file_;
    std::unordered_map<std::uint64_t, model::Index> conversions_;
    std::unordered_map<std::uint64_t, model::Index> sources_;
    std::unordered_set<std::uint64_t> conversions_in_progress_;
    std::unordered_set<std::string_view> reported_;
};

} // namespace

model::File parse(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
{
    return Parser(source, id, diagnostics, std::move(stop)).run();
}

} // namespace mdf::detail::mdf4
