//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/mdf4/parser.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "detail/mdf4/block.hpp"
#include "detail/model/resolve.hpp"
#include "detail/util/cancellation.hpp"

#include <pugixml.hpp>

#include <limits>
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

constexpr std::size_t ca_fixed_data_size = 16;
constexpr unsigned max_composition_depth = 16;

/// Only content errors in optional blocks are recoverable; OS I/O failures and
/// cancellation always propagate.
bool IsRecoverable(const Error& e) noexcept
{
    return e.code().category() == MdfCategory() && e.code() != errc::IoError && e.code() != errc::OperationCancelled;
}

/// TX/MD payload: UTF-8 up to the first NUL, without a UTF-8 BOM.
std::string TextUntilNul(std::span<const std::byte> data)
{
    std::string_view s(reinterpret_cast<const char*>(data.data()), data.size());
    s = s.substr(0, s.find('\0'));
    if (s.starts_with("\xEF\xBB\xBF")) {
        s.remove_prefix(3);
    }
    return std::string(s);
}

LogContext ContextOf(const Block& block) noexcept
{
    return {block.Type(), block.Offset()};
}

std::optional<std::pair<double, double>> OptionalRange(bool valid, double min, double max)
{
    return valid ? std::optional<std::pair<double, double>>({min, max}) : std::nullopt;
}

class Parser
{
public:
    Parser(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
        : m_source(source), m_id(id), m_diag(diagnostics), m_stop(std::move(stop))
    {}

    model::File Run()
    {
        m_file.version = Version{m_id.version};
        m_file.versionString = m_id.versionString;
        m_file.programId = m_id.programId;
        m_file.finalized = m_id.IsFinalized();
        m_file.unfinalizedFlags = m_id.unfinalizedFlags;
        m_file.customUnfinalizedFlags = m_id.customUnfinalizedFlags;

        if (m_id.version > newest_supported_version) {
            m_diag.Warning({{}, 0}, "MDF version {} is newer than {}; unknown content is skipped", m_id.version,
                           newest_supported_version);
        }
        if (!m_file.finalized) {
            m_diag.Warning({{}, 0},
                           "file is not finalized (flags 0x{:04X}, custom 0x{:04X}); sample counts and data "
                           "lengths may be wrong",
                           m_id.unfinalizedFlags, m_id.customUnfinalizedFlags);
        }

        const Block hd = ReadExpected(64, "HD", "header");
        ParseHeader(hd);
        ParseHistory(hd.Link(1));
        WalkChain(hd.Link(0), "DG", "data group", 0,
                  [&](const Block& dg) { m_file.dataGroups.push_back(ParseDataGroup(dg)); });
        model::ResolveReferences(m_file, m_diag);
        return std::move(m_file);
    }

private:
    // --- generic helpers ---------------------------------------------------

    Block ReadExpected(std::uint64_t link, std::string_view type, std::string_view what) const
    {
        Block block = Block::Read(m_source, link);
        if (block.Type() != type) {
            throw Error(errc::InvalidLink,
                        std::format("{} link points to a ##{} block, expected ##{}", what, block.Type(), type), link);
        }
        return block;
    }

    /// Follows a linked list of blocks of one type; throws on cycles.
    template <typename F>
    void WalkChain(std::uint64_t first, std::string_view type, std::string_view what, std::size_t next_link, F&& visit)
    {
        std::unordered_set<std::uint64_t> visited;
        for (std::uint64_t link = first; link != nil;) {
            ThrowIfCancelled(m_stop);
            if (!visited.insert(link).second) {
                throw Error(errc::FormatError, std::format("cycle in {} list", what), link);
            }
            const Block block = ReadExpected(link, type, what);
            link = block.Link(next_link);
            visit(block);
        }
    }

    void CheckLinks(const Block& block, std::size_t expected) const
    {
        if (block.LinkCount() < expected) {
            throw Error(errc::FormatError,
                        std::format("##{} block has {} links, expected {}", block.Type(), block.LinkCount(), expected),
                        block.Offset());
        }
        if (block.LinkCount() > expected) {
            m_diag.Warning(ContextOf(block), "{} extra links ignored (newer MDF version?)",
                           block.LinkCount() - expected);
        }
    }

    static void RequireData(const Block& block, std::size_t size)
    {
        if (block.Data().size() < size) {
            throw Error(errc::FormatError,
                        std::format("##{} block data section has {} bytes, expected {}", block.Type(),
                                    block.Data().size(), size),
                        block.Offset());
        }
    }

    void ReportOnce(std::string_view feature, const LogContext& context)
    {
        if (m_reported.emplace(feature).second) {
            m_diag.Info(context, "{} not supported yet; ignored", feature);
        }
    }

    /// Reads an optional TX or MD block. Returns nullopt for NIL or on (logged) errors.
    /// If `doc` is given, the parsed XML of an MD block is left in it.
    std::optional<model::Comment> ReadText(std::uint64_t link, std::string_view what, const LogContext& owner,
                                           pugi::xml_document* doc = nullptr) const
    {
        if (link == nil) {
            return std::nullopt;
        }
        try {
            const Block block = Block::Read(m_source, link);
            if (block.Type() == "TX") {
                return model::Comment{TextUntilNul(block.Data()), {}};
            }
            if (block.Type() == "MD") {
                model::Comment md;
                md.xml = TextUntilNul(block.Data());
                pugi::xml_document local;
                pugi::xml_document& d = doc != nullptr ? *doc : local;
                const auto result = d.load_buffer(md.xml.data(), md.xml.size());
                if (result) {
                    md.text = d.document_element().child_value("TX");
                } else {
                    m_diag.Warning(ContextOf(block), "invalid XML in {}: {}", what, result.description());
                }
                return md;
            }
            m_diag.Warning(owner, "{} link points to a ##{} block, expected ##TX or ##MD; ignored", what, block.Type());
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "{} ignored: {}", what, e.what());
        }
        return std::nullopt;
    }

    model::Comment Comment(std::uint64_t link, std::string_view what, const LogContext& owner,
                           pugi::xml_document* doc = nullptr) const
    {
        auto text = ReadText(link, what, owner, doc);
        return text ? std::move(*text) : model::Comment{};
    }

    std::string Name(std::uint64_t link, std::string_view what, const LogContext& owner) const
    {
        auto text = ReadText(link, what, owner);
        return text ? std::move(text->text) : std::string{};
    }

    // --- HD / FH -----------------------------------------------------------

    void ParseHeader(const Block& hd)
    {
        CheckLinks(hd, hd_link_count);
        RequireData(hd, hd_data_size);
        auto r = hd.DataReader();

        auto& h = m_file.header;
        h.startTimeNs = static_cast<std::int64_t>(r.U64());
        const std::int16_t tz = r.I16();
        const std::int16_t dst = r.I16();
        const std::uint8_t time_flags = r.U8();
        h.timeClass = r.U8();
        const std::uint8_t flags = r.U8();
        r.Skip(1);
        const double angle = r.F64();
        const double distance = r.F64();

        h.localTime = (time_flags & 0x01U) != 0;
        if ((time_flags & 0x02U) != 0) {
            h.tzOffsetMin = tz;
            h.dstOffsetMin = dst;
        }
        if ((flags & 0x01U) != 0) {
            h.startAngleRad = angle;
        }
        if ((flags & 0x02U) != 0) {
            h.startDistanceM = distance;
        }

        pugi::xml_document doc;
        h.comment = Comment(hd.Link(5), "header comment", ContextOf(hd), &doc);
        for (const auto e : doc.document_element().child("common_properties").children("e")) {
            h.properties.emplace_back(e.attribute("name").value(), e.text().get());
        }

        if (hd.Link(2) != nil) {
            ReportOnce("channel hierarchy (CH blocks)", ContextOf(hd));
        }
        if (hd.Link(3) != nil) {
            ReportOnce("attachments (AT blocks)", ContextOf(hd));
        }
        if (hd.Link(4) != nil) {
            ReportOnce("events (EV blocks)", ContextOf(hd));
        }
    }

    void ParseHistory(std::uint64_t first)
    {
        WalkChain(first, "FH", "file history", 0, [&](const Block& fh) {
            CheckLinks(fh, fh_link_count);
            RequireData(fh, fh_data_size);
            auto r = fh.DataReader();

            model::HistoryEntry entry;
            entry.timeNs = static_cast<std::int64_t>(r.U64());
            const std::int16_t tz = r.I16();
            const std::int16_t dst = r.I16();
            const std::uint8_t time_flags = r.U8();
            entry.localTime = (time_flags & 0x01U) != 0;
            if ((time_flags & 0x02U) != 0) {
                entry.tzOffsetMin = tz;
                entry.dstOffsetMin = dst;
            }

            pugi::xml_document doc;
            entry.comment = Comment(fh.Link(1), "file history comment", ContextOf(fh), &doc);
            const auto root = doc.document_element();
            entry.toolId = root.child_value("tool_id");
            entry.toolVendor = root.child_value("tool_vendor");
            entry.toolVersion = root.child_value("tool_version");
            entry.userName = root.child_value("user_name");
            m_file.history.push_back(std::move(entry));
        });
    }

    // --- DG / CG / CN ------------------------------------------------------

    model::DataGroup ParseDataGroup(const Block& dgb)
    {
        CheckLinks(dgb, dg_link_count);
        RequireData(dgb, dg_data_size);
        auto r = dgb.DataReader();

        model::DataGroup dg;
        dg.fileOffset = dgb.Offset();
        dg.recordIdSize = r.U8();
        if (dg.recordIdSize != 0 && dg.recordIdSize != 1 && dg.recordIdSize != 2 && dg.recordIdSize != 4 &&
            dg.recordIdSize != 8) {
            m_diag.Warning(ContextOf(dgb), "invalid record ID size {}", dg.recordIdSize);
        }
        dg.dataLink = dgb.Link(2);
        dg.comment = Comment(dgb.Link(3), "data group comment", ContextOf(dgb));

        WalkChain(dgb.Link(1), "CG", "channel group", 0,
                  [&](const Block& cg) { dg.channelGroups.push_back(ParseChannelGroup(cg)); });
        RegisterTemplateRecords(dg, ContextOf(dgb));
        return dg;
    }

    /// CG-template arrays: elements 1..N-1 use record IDs cg_record_id + k.
    void RegisterTemplateRecords(model::DataGroup& dg, const LogContext& ctx)
    {
        for (model::Index g = 0; g < dg.channelGroups.size(); ++g) {
            const auto& cg = dg.channelGroups[g];
            for (const auto& ch : cg.channels) {
                if (ch.array == model::no_index) {
                    continue;
                }
                auto& array = m_file.arrays[ch.array];
                if (array.storage == ArrayStorage::DgTemplate && !array.dataLinks.empty() &&
                    array.dataLinks.front() != dg.dataLink) {
                    m_diag.Warning(ctx, "array '{}': ca_data[0] differs from dg_data; dg_data is used", ch.name);
                    array.dataLinks.front() = dg.dataLink;
                }
                if (array.storage != ArrayStorage::CgTemplate) {
                    continue;
                }
                if (dg.recordIdSize == 0) {
                    m_diag.Warning(ctx, "array '{}' with CG template storage in a data group without record IDs",
                                   ch.name);
                }
                array.firstTemplateRecord = dg.templateRecords.size();
                const std::uint64_t n = array.TemplateCount();
                for (std::uint64_t k = 1; k < n; ++k) {
                    dg.templateRecords.push_back({cg.recordId + k, g});
                }
            }
        }
    }

    model::ChannelGroup ParseChannelGroup(const Block& cgb)
    {
        RequireData(cgb, cg_data_size);
        auto r = cgb.DataReader();

        model::ChannelGroup cg;
        cg.fileOffset = cgb.Offset();
        cg.recordId = r.U64();
        cg.cycleCount = r.U64();
        cg.flags = r.U16();
        cg.pathSeparator = r.U16();
        r.Skip(4);
        cg.dataBytes = r.U32();
        cg.invalidationBytes = r.U32();

        const bool remote_master = (cg.flags & 0x08U) != 0;
        CheckLinks(cgb, cg_link_count + (remote_master ? 1U : 0U));

        const auto ctx = ContextOf(cgb);
        cg.acquisitionName = Name(cgb.Link(2), "acquisition name", ctx);
        cg.source = ParseSource(cgb.Link(3), ctx);
        cg.comment = Comment(cgb.Link(5), "channel group comment", ctx);
        if (cgb.Link(4) != nil) {
            ReportOnce("sample reduction (SR blocks)", ctx);
        }
        if (remote_master && cgb.Link(6) != nil) {
            const auto master = Block::ReadHeader(m_source, cgb.Link(6));
            if (master.Type() != "CG") {
                throw Error(errc::InvalidLink,
                            std::format("remote master link points to a ##{} block, expected ##CG", master.Type()),
                            cgb.Offset());
            }
            if (cgb.Link(6) != cgb.Offset()) {
                cg.remoteMasterLink = cgb.Link(6);
            }
        }

        if (cg.IsVlsd() || cg.IsVlsc()) {
            if (cgb.Link(1) != nil) {
                m_diag.Warning(ctx, "variable length channel group must not contain channels; ignored");
            }
            return cg;
        }

        WalkChain(cgb.Link(1), "CN", "channel", 0,
                  [&](const Block& cn) { (void)ParseChannelTree(cn, cg.channels, model::no_index, 0); });

        for (std::size_t i = 0; i < cg.channels.size(); ++i) {
            const auto& ch = cg.channels[i];
            if (ch.parent != model::no_index ||
                (ch.type != ChannelType::Master && ch.type != ChannelType::VirtualMaster)) {
                continue;
            }
            const bool better = cg.master == model::no_index ||
                                (ch.syncType == SyncType::Time && cg.channels[cg.master].syncType != SyncType::Time);
            if (better) {
                cg.master = static_cast<model::Index>(i);
            }
        }
        return cg;
    }

    model::Channel ParseChannel(const Block& cnb)
    {
        RequireData(cnb, cn_data_size);
        auto r = cnb.DataReader();

        model::Channel ch;
        ch.fileOffset = cnb.Offset();
        ch.type = static_cast<ChannelType>(r.U8());
        ch.syncType = static_cast<SyncType>(r.U8());
        ch.dataType = static_cast<DataType>(r.U8());
        ch.bitOffset = r.U8();
        ch.byteOffset = r.U32();
        ch.bitCount = r.U32();
        ch.flags = r.U32();
        ch.invalidationBitPos = r.U32();
        const std::uint8_t precision = r.U8();
        r.Skip(1); // cn_alignment (data stream mode only)
        const std::uint16_t attachment_count = r.U16();
        const double range_min = r.F64();
        const double range_max = r.F64();
        const double limit_min = r.F64();
        const double limit_max = r.F64();
        const double ext_min = r.F64();
        const double ext_max = r.F64();

        if ((ch.flags & (1U << 2U)) != 0) {
            ch.precision = precision;
        }
        ch.valueRange = OptionalRange((ch.flags & (1U << 3U)) != 0, range_min, range_max);
        ch.limit = OptionalRange((ch.flags & (1U << 4U)) != 0, limit_min, limit_max);
        ch.limitExtended = OptionalRange((ch.flags & (1U << 5U)) != 0, ext_min, ext_max);

        const bool default_x = (ch.flags & (1U << 12U)) != 0;
        const bool vlsc = ch.type == ChannelType::VariableLengthSize;
        CheckLinks(cnb, cn_link_count + attachment_count + (default_x ? 3U : 0U) + (vlsc ? 1U : 0U));

        const auto ctx = ContextOf(cnb);
        ch.compositionLink = cnb.Link(1);
        ch.name = Name(cnb.Link(2), "channel name", ctx);
        ch.source = ParseSource(cnb.Link(3), ctx);
        ch.conversion = ParseConversion(cnb.Link(4), ctx);
        ch.dataLink = cnb.Link(5);
        if (auto unit = ReadText(cnb.Link(6), "channel unit", ctx)) {
            ch.unit = std::move(*unit);
            ch.hasUnit = true;
        }
        ch.comment = Comment(cnb.Link(7), "channel comment", ctx);

        if (static_cast<unsigned>(ch.type) > 7U) {
            m_diag.Warning(ctx, "unknown channel type {}", static_cast<unsigned>(ch.type));
        }
        if (static_cast<unsigned>(ch.syncType) > 4U) {
            m_diag.Warning(ctx, "unknown sync type {}", static_cast<unsigned>(ch.syncType));
        }
        if (static_cast<unsigned>(ch.dataType) > 17U) {
            m_diag.Warning(ctx, "unknown data type {}", static_cast<unsigned>(ch.dataType));
        }
        if (ch.bitOffset > 7U) {
            m_diag.Warning(ctx, "invalid bit offset {}", ch.bitOffset);
        }
        if (ch.type == ChannelType::MaximumLength) {
            ch.sizeLink = ch.dataLink;
        } else if (vlsc) {
            ch.sizeLink = cnb.Link(cn_link_count + attachment_count + (default_x ? 3U : 0U));
        }
        if (attachment_count != 0) {
            ReportOnce("channel attachments", ctx);
        }
        return ch;
    }

    /// Parses a channel and its composition (structure members, array) into
    /// `out` (depth-first); returns the channel's index.
    model::Index ParseChannelTree(const Block& cnb, std::vector<model::Channel>& out, model::Index parent,
                                  unsigned depth)
    {
        const auto index = static_cast<model::Index>(out.size());
        out.push_back(ParseChannel(cnb));
        out[index].parent = parent;
        if (parent != model::no_index) {
            out[parent].members.push_back(index);
        }
        if (out[index].compositionLink != nil) {
            ParseComposition(out[index].compositionLink, out, index, depth + 1U, ContextOf(cnb));
        }
        return index;
    }

    void ParseComposition(std::uint64_t link, std::vector<model::Channel>& out, model::Index owner, unsigned depth,
                          const LogContext& ctx)
    {
        if (depth > max_composition_depth) {
            throw Error(errc::FormatError, "channel composition nested too deeply", link);
        }
        const std::string type(Block::ReadHeader(m_source, link).Type()); // the header is a temporary
        if (type == "CN") {
            WalkChain(link, "CN", "structure member", 0,
                      [&](const Block& cn) { (void)ParseChannelTree(cn, out, owner, depth); });
        } else if (type == "CA") {
            ParseArray(link, out, owner, depth, ctx);
        } else if (type == "CL" || type == "CV" || type == "CU" || type == "DS") {
            ReportOnce("channel lists, variants, unions and data streams (CL/CV/CU/DS blocks)", ctx);
        } else {
            m_diag.Warning(ctx, "composition link points to a ##{} block; ignored", type);
        }
    }

    /// Reads `count` link triples starting at link `first`; keeps the CN links.
    static std::vector<std::uint64_t> ChannelLinks(const Block& block, std::size_t first, std::size_t count)
    {
        std::vector<std::uint64_t> links;
        for (std::size_t i = 0; i < count; ++i) {
            links.push_back(block.Link(first + 3U * i + 2U));
        }
        return links;
    }

    static std::uint64_t CheckedProduct(const std::vector<std::uint64_t>& dims, std::uint64_t offset)
    {
        std::uint64_t n = 1;
        for (const auto d : dims) {
            if (d == 0 || n > std::numeric_limits<std::uint32_t>::max() / d) {
                throw Error(errc::FormatError, "invalid channel array dimensions", offset);
            }
            n *= d;
        }
        return n;
    }

    /// Parses a CABLOCK chain (array of arrays: CN template dimensions are
    /// appended, spec 6.21.2) and attaches it to channel `owner`.
    void ParseArray(std::uint64_t link, std::vector<model::Channel>& out, model::Index owner, unsigned depth,
                    const LogContext& ctx)
    {
        model::ChannelArray array;
        bool first = true;
        std::unordered_set<std::uint64_t> visited;
        for (std::uint64_t next = link; next != nil;) {
            ThrowIfCancelled(m_stop);
            if (!visited.insert(next).second || ++depth > max_composition_depth) {
                throw Error(errc::FormatError, "cycle in channel array composition", next);
            }
            const Block ca = ReadExpected(next, "CA", "channel array");
            RequireData(ca, ca_fixed_data_size);
            auto r = ca.DataReader();
            const auto type = static_cast<ArrayType>(r.U8());
            const auto storage = static_cast<ArrayStorage>(r.U8());
            const std::uint16_t ndim = r.U16();
            const std::uint32_t flags = r.U32();
            const std::int32_t byte_base = r.I32();
            const std::uint32_t bit_base = r.U32();
            if (ndim == 0) {
                throw Error(errc::FormatError, "channel array without dimensions", ca.Offset());
            }
            if (static_cast<unsigned>(storage) > 2U) {
                throw Error(errc::FormatError,
                            std::format("unknown array storage type {}", static_cast<unsigned>(storage)), ca.Offset());
            }
            RequireData(ca, ca_fixed_data_size + 8U * ndim);
            std::vector<std::uint64_t> dims(ndim);
            std::uint64_t axis_count = 0;
            for (auto& d : dims) {
                d = r.U64();
                axis_count += d;
            }
            const std::uint64_t count = CheckedProduct(dims, ca.Offset());
            const bool dynamic = (flags & 0x01U) != 0;
            const bool input = (flags & 0x02U) != 0;
            const bool output = (flags & 0x04U) != 0;
            const bool comparison = (flags & 0x08U) != 0;
            const bool axis = (flags & 0x10U) != 0;
            const bool fixed_axis = (flags & 0x20U) != 0;
            const bool inverse = (flags & 0x40U) != 0;
            const bool templ = storage != ArrayStorage::CnTemplate;

            std::size_t links = 1U + (storage == ArrayStorage::DgTemplate ? count : 0U);
            const std::size_t dynamic_first = links;
            links += dynamic ? 3U * ndim : 0U;
            const std::size_t input_first = links;
            links += input ? 3U * ndim : 0U;
            const std::size_t output_first = links;
            links += output ? 3U : 0U;
            const std::size_t comparison_first = links;
            links += comparison ? 3U : 0U;
            const std::size_t conversion_first = links;
            links += axis ? ndim : 0U;
            const std::size_t axis_first = links;
            links += axis && !fixed_axis ? 3U * ndim : 0U;
            (void)dynamic_first;
            CheckLinks(ca, links);
            RequireData(ca, ca_fixed_data_size + 8U * ndim + (fixed_axis ? 8U * axis_count : 0U) +
                                (templ ? 8U * count : 0U));

            if (!first && templ) {
                m_diag.Warning(ContextOf(ca), "nested channel array must use CN template storage; ignored");
                break;
            }
            if (first && templ && (out[owner].parent != model::no_index)) {
                m_diag.Warning(ContextOf(ca),
                               "CG/DG template storage is only allowed for direct children of a channel group; "
                               "array ignored");
                return;
            }
            if (dynamic) {
                ReportOnce("dynamic array sizes (the maximum size is used)", ContextOf(ca));
            }

            // Factors f(d) (spec 6.20, "Calculation of Byte offsets").
            std::vector<std::int64_t> byte_factors(ndim, 0);
            std::vector<std::uint64_t> bit_factors(ndim, 0);
            if (!templ) {
                std::int64_t fb = byte_base;
                std::uint64_t fi = bit_base;
                if (inverse) {
                    for (std::size_t d = 0; d < ndim; ++d) {
                        byte_factors[d] = fb;
                        bit_factors[d] = fi;
                        fb *= static_cast<std::int64_t>(dims[d]);
                        fi *= dims[d];
                    }
                } else {
                    for (std::size_t d = ndim; d-- > 0;) {
                        byte_factors[d] = fb;
                        bit_factors[d] = fi;
                        fb *= static_cast<std::int64_t>(dims[d]);
                        fi *= dims[d];
                    }
                }
            }

            if (first) {
                array.type = type;
                array.storage = storage;
                array.flags = flags;
                array.templateDims = templ ? ndim : 0U;
                if (fixed_axis) {
                    for (const auto d : dims) {
                        std::vector<double> values(d);
                        for (auto& v : values) {
                            v = r.F64();
                        }
                        array.axisValues.push_back(std::move(values));
                    }
                }
                if (templ) {
                    array.cycleCounts.resize(count);
                    for (auto& c : array.cycleCounts) {
                        c = r.U64();
                    }
                }
                if (storage == ArrayStorage::DgTemplate) {
                    for (std::size_t k = 0; k < count; ++k) {
                        array.dataLinks.push_back(ca.Link(1U + k));
                    }
                }
                if (input) {
                    array.inputLinks = ChannelLinks(ca, input_first, ndim);
                }
                if (output) {
                    array.outputLink = ca.Link(output_first + 2U);
                }
                if (comparison) {
                    array.comparisonLink = ca.Link(comparison_first + 2U);
                }
                if (axis) {
                    for (std::size_t d = 0; d < ndim; ++d) {
                        array.axisConversions.push_back(ParseConversion(ca.Link(conversion_first + d), ContextOf(ca)));
                    }
                    if (!fixed_axis) {
                        array.axisLinks = ChannelLinks(ca, axis_first, ndim);
                    }
                }
            }
            array.dimensions.insert(array.dimensions.end(), dims.begin(), dims.end());
            array.byteFactors.insert(array.byteFactors.end(), byte_factors.begin(), byte_factors.end());
            array.bitFactors.insert(array.bitFactors.end(), bit_factors.begin(), bit_factors.end());
            (void)CheckedProduct(array.dimensions, ca.Offset());
            first = false;

            next = nil;
            if (const std::uint64_t composition = ca.Link(0); composition != nil) {
                const std::string composed(Block::ReadHeader(m_source, composition).Type());
                if (composed == "CA") {
                    next = composition;
                } else {
                    ParseComposition(composition, out, owner, depth + 1U, ContextOf(ca));
                }
            }
        }
        out[owner].array = static_cast<model::Index>(m_file.arrays.size());
        m_file.arrays.push_back(std::move(array));
        (void)ctx;
    }

    // --- SI / CC -----------------------------------------------------------

    model::Index ParseSource(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return model::no_index;
        }
        if (const auto it = m_sources.find(link); it != m_sources.end()) {
            return it->second;
        }
        try {
            const Block sib = Block::Read(m_source, link);
            if (sib.Type() != "SI") {
                m_diag.Warning(owner, "source link points to a ##{} block, expected ##SI; ignored", sib.Type());
                return model::no_index;
            }
            CheckLinks(sib, si_link_count);
            RequireData(sib, si_data_size);
            auto r = sib.DataReader();

            model::SourceInfo si;
            si.fileOffset = link;
            si.type = static_cast<SourceType>(r.U8());
            si.busType = static_cast<BusType>(r.U8());
            si.simulated = (r.U8() & 0x01U) != 0;
            const auto ctx = ContextOf(sib);
            si.name = Name(sib.Link(0), "source name", ctx);
            si.path = Name(sib.Link(1), "source path", ctx);
            si.comment = Comment(sib.Link(2), "source comment", ctx);

            const auto index = static_cast<model::Index>(m_file.sources.size());
            m_file.sources.push_back(std::move(si));
            m_sources.emplace(link, index);
            return index;
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "source information ignored: {}", e.what());
            return model::no_index;
        }
    }

    model::Index ParseConversion(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return model::no_index;
        }
        if (const auto it = m_conversions.find(link); it != m_conversions.end()) {
            return it->second;
        }
        if (!m_conversionsInProgress.insert(link).second) {
            m_diag.Warning(owner, "cyclic conversion reference ignored");
            return model::no_index;
        }
        struct Guard
        {
            std::unordered_set<std::uint64_t>& set;
            std::uint64_t key;
            ~Guard() { set.erase(key); }
        } const guard{m_conversionsInProgress, link};

        try {
            const Block ccb = Block::Read(m_source, link);
            if (ccb.Type() != "CC") {
                m_diag.Warning(owner, "conversion link points to a ##{} block, expected ##CC; ignored", ccb.Type());
                return model::no_index;
            }
            const auto index = ParseConversionBlock(ccb);
            m_conversions.emplace(link, index);
            return index;
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "conversion ignored: {}", e.what());
            return model::no_index;
        }
    }

    model::Index ParseConversionBlock(const Block& ccb)
    {
        RequireData(ccb, cc_fixed_data_size);
        auto r = ccb.DataReader();

        model::Conversion cc;
        cc.fileOffset = ccb.Offset();
        cc.type = static_cast<ConversionType>(r.U8());
        const std::uint8_t precision = r.U8();
        cc.flags = r.U16();
        const std::uint16_t ref_count = r.U16();
        const std::uint16_t val_count = r.U16();
        const double phys_min = r.F64();
        const double phys_max = r.F64();

        CheckLinks(ccb, cc_link_count + ref_count);
        RequireData(ccb, cc_fixed_data_size + 8U * val_count);

        if ((cc.flags & 0x01U) != 0) {
            cc.precision = precision;
        }
        cc.physicalRange = OptionalRange((cc.flags & 0x02U) != 0, phys_min, phys_max);
        if (cc.type == ConversionType::BitfieldText) {
            cc.masks.reserve(val_count);
            for (std::uint16_t i = 0; i < val_count; ++i) {
                cc.masks.push_back(r.U64());
            }
        } else {
            cc.values.reserve(val_count);
            for (std::uint16_t i = 0; i < val_count; ++i) {
                cc.values.push_back(r.F64());
            }
        }
        if (static_cast<unsigned>(cc.type) > 11U) {
            m_diag.Warning(ContextOf(ccb), "unknown conversion type {}", static_cast<unsigned>(cc.type));
        }

        const auto ctx = ContextOf(ccb);
        cc.name = Name(ccb.Link(0), "conversion name", ctx);
        cc.unit = Comment(ccb.Link(1), "conversion unit", ctx);
        cc.comment = Comment(ccb.Link(2), "conversion comment", ctx);
        cc.inverse = ParseConversion(ccb.Link(3), ctx);

        cc.refs.reserve(ref_count);
        for (std::size_t i = 0; i < ref_count; ++i) {
            cc.refs.push_back(ParseConversionRef(ccb.Link(cc_link_count + i), ctx));
        }

        const auto index = static_cast<model::Index>(m_file.conversions.size());
        m_file.conversions.push_back(std::move(cc));
        return index;
    }

    model::ConversionRef ParseConversionRef(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return std::monostate{};
        }
        try {
            const Block block = Block::Read(m_source, link);
            if (block.Type() == "TX") {
                return TextUntilNul(block.Data());
            }
            if (block.Type() == "CC") {
                const auto index = ParseConversion(link, owner);
                if (index == model::no_index) {
                    return std::monostate{};
                }
                return index;
            }
            if (block.Type() == "MD") {
                if (auto text = ReadText(link, "conversion reference", owner)) {
                    return std::move(text->text);
                }
                return std::monostate{};
            }
            m_diag.Warning(owner, "conversion reference points to a ##{} block; ignored", block.Type());
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "conversion reference ignored: {}", e.what());
        }
        return std::monostate{};
    }

    const FileSource& m_source;
    const IdBlock& m_id;
    const Diagnostics& m_diag;
    std::stop_token m_stop;
    model::File m_file;
    std::unordered_map<std::uint64_t, model::Index> m_conversions;
    std::unordered_map<std::uint64_t, model::Index> m_sources;
    std::unordered_set<std::uint64_t> m_conversionsInProgress;
    std::unordered_set<std::string_view> m_reported;
};

} // namespace

model::File Parse(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
{
    return Parser(source, id, diagnostics, std::move(stop)).Run();
}

} // namespace mdf::detail::mdf4
