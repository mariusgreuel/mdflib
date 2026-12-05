//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/mdf3/parser.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/io/file_source.hpp"
#include "detail/model/resolve.hpp"
#include "detail/util/byte_reader.hpp"
#include "detail/util/cancellation.hpp"
#include "detail/util/narrow.hpp"
#include "detail/util/text.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace mdf::detail::mdf3 {

namespace {

constexpr std::uint64_t nil = 0;
constexpr std::uint16_t newest_supported_version = 331;
constexpr std::size_t block_header_size = 4; // CHAR[2] id, UINT16 size

// Minimum block sizes (header included).
constexpr std::size_t hd_size = 164;
constexpr std::size_t hd_size_320 = 208; // with time stamp, UTC offset, time quality, timer id
constexpr std::size_t dg_size = 24;      // without the reserved UINT32
constexpr std::size_t cg_size = 26;
constexpr std::size_t cg_size_330 = 30; // with the SR link
constexpr std::size_t cn_size = 218;
constexpr std::size_t cn_size_long_name = 222;
constexpr std::size_t cn_size_display_name = 226;
constexpr std::size_t cn_size_byte_offset = 228;
constexpr std::size_t cc_size = 46;

// MDF 3 conversion types (CCBLOCK).
constexpr std::uint16_t cc_linear = 0;
constexpr std::uint16_t cc_table_interpolated = 1;
constexpr std::uint16_t cc_table = 2;
constexpr std::uint16_t cc_polynomial = 6;
constexpr std::uint16_t cc_exponential = 7;
constexpr std::uint16_t cc_logarithmic = 8;
constexpr std::uint16_t cc_rational = 9;
constexpr std::uint16_t cc_formula = 10;
constexpr std::uint16_t cc_text_table = 11;
constexpr std::uint16_t cc_text_range = 12;
constexpr std::uint16_t cc_date = 132;
constexpr std::uint16_t cc_time = 133;
constexpr std::uint16_t cc_identity = 65535;

/// Data type value for channels that cannot be decoded (VAX floats, unknown).
constexpr auto undecodable_data_type = static_cast<DataType>(0xFF);

bool IsRecoverable(const Error& e) noexcept
{
    return e.code().category() == MdfCategory() && e.code() != errc::IoError && e.code() != errc::OperationCancelled;
}

std::optional<std::pair<double, double>> OptionalRange(bool valid, double min, double max)
{
    return valid ? std::optional<std::pair<double, double>>({min, max}) : std::nullopt;
}

std::string TrimRight(std::string s)
{
    const auto end = s.find_last_not_of(" \t\r\n");
    s.erase(end == std::string::npos ? 0 : end + 1);
    return s;
}

/// Parses "DD:MM:YYYY" and "HH:MM:SS" (any separator) to ns since 1970.
std::optional<std::int64_t> ParseDateTime(std::string_view date, std::string_view time)
{
    const auto number = [](std::string_view s, std::size_t pos, std::size_t len) -> std::optional<int> {
        if (s.size() < pos + len) {
            return std::nullopt;
        }
        int v = 0;
        for (std::size_t i = pos; i < pos + len; ++i) {
            if (s[i] < '0' || s[i] > '9') {
                return std::nullopt;
            }
            v = v * 10 + (s[i] - '0');
        }
        return v;
    };
    const auto d = number(date, 0, 2);
    const auto m = number(date, 3, 2);
    const auto y = number(date, 6, 4);
    const auto hh = number(time, 0, 2);
    const auto mm = number(time, 3, 2);
    const auto ss = number(time, 6, 2);
    if (!d || !m || !y || !hh || !mm || !ss || *hh > 23 || *mm > 59 || *ss > 60) {
        return std::nullopt;
    }
    const std::chrono::year_month_day ymd{std::chrono::year{*y}, std::chrono::month{static_cast<unsigned>(*m)},
                                          std::chrono::day{static_cast<unsigned>(*d)}};
    if (!ymd.ok()) {
        return std::nullopt;
    }
    const auto t = std::chrono::sys_days(ymd) + std::chrono::hours(*hh) + std::chrono::minutes(*mm) +
                   std::chrono::seconds(*ss);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}

/// An MDF 3 block: CHAR[2] id, UINT16 size (whole block), fields.
class Block
{
public:
    Block() = default;
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    Block(Block&&) noexcept = default; // vector move keeps the buffer, so m_bytes stays valid
    Block& operator=(Block&&) noexcept = default;
    ~Block() = default;

    [[nodiscard]] std::string_view Type() const noexcept { return {m_id, 2}; }
    [[nodiscard]] std::uint64_t Offset() const noexcept { return m_offset; }
    /// Bytes of the block (header included), at least the requested minimum.
    [[nodiscard]] std::size_t Size() const noexcept { return m_bytes.size(); }
    /// Reader positioned after the 4-byte header.
    [[nodiscard]] ByteReader Reader(std::endian order) const noexcept
    {
        return ByteReader(m_bytes.subspan(block_header_size), m_offset + block_header_size, order);
    }
    [[nodiscard]] LogContext Context() const noexcept { return {Type(), m_offset}; }

    /// Reads the block at `offset`. If `min_size` exceeds the block size field
    /// (which overflows for large CC/TX blocks), `min_size` bytes are read.
    static Block Read(const FileSource& source, std::uint64_t offset, std::endian order, std::size_t min_size = 0)
    {
        if (offset > source.Size() || source.Size() - offset < block_header_size) {
            throw Error(errc::InvalidLink, "link points outside the file", offset);
        }
        Block b;
        b.m_offset = offset;
        std::byte header[block_header_size];
        source.Read(offset, header);
        b.m_id[0] = static_cast<char>(header[0]);
        b.m_id[1] = static_cast<char>(header[1]);
        const auto is_upper = [](char c) { return c >= 'A' && c <= 'Z'; };
        if (!is_upper(b.m_id[0]) || !is_upper(b.m_id[1])) {
            throw Error(errc::InvalidLink, "link does not point to a block", offset);
        }
        std::size_t size = Load<std::uint16_t>(header + 2, order);
        if (size < block_header_size) {
            throw Error(errc::FormatError, std::format("{} block size {} is too small", b.Type(), size), offset);
        }
        size = std::max(size, min_size);
        if (source.Size() - offset < size) {
            throw Error(errc::TruncatedFile, std::format("{} block extends beyond the end of the file", b.Type()),
                        offset);
        }
        b.m_bytes = source.View(offset, size, b.m_storage);
        return b;
    }

private:
    char m_id[2] = {};
    std::uint64_t m_offset = 0;
    std::span<const std::byte> m_bytes;
    std::vector<std::byte> m_storage;
};

class Parser
{
public:
    Parser(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
        : m_source(source), m_id(id), m_diag(diagnostics), m_stop(std::move(stop)),
          m_order(id.byteOrder == 0 ? std::endian::little : std::endian::big)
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
                           "file is not finalized (flags 0x{:04X}, custom 0x{:04X}); sample counts may be wrong",
                           m_id.unfinalizedFlags, m_id.customUnfinalizedFlags);
        }
        if (m_id.floatFormat != 0) {
            m_diag.Warning({{}, 0}, "non-IEEE default floating-point format {} is not supported; IEEE 754 assumed",
                           m_id.floatFormat);
        }
        SelectEncoding();

        const Block hd = ReadExpected(64, "HD", "header", hd_size);
        const std::uint64_t dg_first = ParseHeader(hd);
        WalkChain(dg_first, "DG", "data group", dg_size,
                  [&](const Block& dg) { m_file.dataGroups.push_back(ParseDataGroup(dg)); });
        model::ResolveReferences(m_file, m_diag);
        return std::move(m_file);
    }

private:
    // --- generic helpers ---------------------------------------------------

    void SelectEncoding()
    {
        switch (m_id.codePage) {
        case 0:
        case 1252:
            m_encoding = TextEncoding::Windows1252;
            break;
        case 28591:
            m_encoding = TextEncoding::Latin1;
            break;
        case 65001:
            m_encoding = TextEncoding::Utf8;
            break;
        default:
            m_encoding = TextEncoding::Windows1252;
            m_diag.Info({{}, 0}, "code page {} is not supported; texts are decoded as Windows-1252", m_id.codePage);
        }
    }

    [[nodiscard]] std::string Decode(std::span<const std::byte> bytes) const { return DecodeText(bytes, m_encoding); }
    [[nodiscard]] std::string Fixed(ByteReader& r, std::size_t n) const { return TrimRight(Decode(r.Bytes(n))); }

    [[nodiscard]] Block ReadExpected(std::uint64_t link, std::string_view type, std::string_view what,
                                     std::size_t min_size) const
    {
        Block block = Block::Read(m_source, link, m_order);
        if (block.Type() != type) {
            throw Error(errc::InvalidLink,
                        std::format("{} link points to a {} block, expected {}", what, block.Type(), type), link);
        }
        if (block.Size() < min_size) {
            throw Error(errc::FormatError,
                        std::format("{} block has {} bytes, expected at least {}", type, block.Size(), min_size),
                        link);
        }
        return block;
    }

    /// Follows a linked list; the "next" link is the first field of each block.
    template <typename F>
    void WalkChain(std::uint64_t first, std::string_view type, std::string_view what, std::size_t min_size,
                   F&& visit)
    {
        std::unordered_set<std::uint64_t> visited;
        for (std::uint64_t link = first; link != nil;) {
            ThrowIfCancelled(m_stop);
            if (!visited.insert(link).second) {
                throw Error(errc::FormatError, std::format("cycle in {} list", what), link);
            }
            const Block block = ReadExpected(link, type, what, min_size);
            link = block.Reader(m_order).U32();
            visit(block);
        }
    }

    void ReportOnce(std::string_view feature, const LogContext& context)
    {
        if (m_reported.emplace(feature).second) {
            m_diag.Info(context, "{} not supported yet; ignored", feature);
        }
    }

    /// Optional TX block; nullopt for NIL or on (logged) errors.
    std::optional<std::string> ReadText(std::uint64_t link, std::string_view what, const LogContext& owner) const
    {
        if (link == nil) {
            return std::nullopt;
        }
        try {
            const Block block = Block::Read(m_source, link, m_order);
            if (block.Type() == "TX") {
                auto r = block.Reader(m_order);
                return Decode(r.Bytes(r.Remaining()));
            }
            m_diag.Warning(owner, "{} link points to a {} block, expected TX; ignored", what, block.Type());
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "{} ignored: {}", what, e.what());
        }
        return std::nullopt;
    }

    // --- HD ----------------------------------------------------------------

    std::uint64_t ParseHeader(const Block& hd)
    {
        auto r = hd.Reader(m_order);
        const std::uint64_t dg_first = r.U32();
        const std::uint64_t comment = r.U32();
        const std::uint64_t program = r.U32();
        (void)r.U16(); // number of data groups (redundant)
        const std::string date(r.Chars(10));
        const std::string time(r.Chars(8));

        auto& h = m_file.header;
        for (const char* key : {"author", "department", "project", "subject"}) {
            auto value = Fixed(r, 32);
            if (!value.empty()) {
                h.properties.emplace_back(key, std::move(value));
            }
        }

        std::uint64_t timestamp = 0;
        std::int16_t utc_offset_h = 0;
        if (m_id.version >= 320 && hd.Size() >= hd_size_320) {
            timestamp = r.U64();
            utc_offset_h = r.I16();
            h.timeClass = static_cast<std::uint8_t>(r.U16());
        }
        if (timestamp != 0) {
            // Local time without DST = UTC + UTC offset.
            h.startTimeNs = static_cast<std::int64_t>(timestamp) - std::int64_t{utc_offset_h} * 3'600'000'000'000;
            h.tzOffsetMin = static_cast<std::int16_t>(utc_offset_h * 60);
            h.dstOffsetMin = std::int16_t{0};
        } else if (const auto local = ParseDateTime(date, time)) {
            h.startTimeNs = *local;
            h.localTime = true;
        } else {
            m_diag.Warning(hd.Context(), "invalid start date/time '{} {}'", date, time);
        }

        if (auto text = ReadText(comment, "file comment", hd.Context())) {
            h.comment.text = std::move(*text);
        }
        if (program != nil) {
            m_diag.Debug(hd.Context(), "program-specific data (PR block) ignored");
        }
        return dg_first;
    }

    // --- DG / CG / CN ------------------------------------------------------

    model::DataGroup ParseDataGroup(const Block& dgb)
    {
        auto r = dgb.Reader(m_order);
        (void)r.U32(); // next
        const std::uint64_t cg_first = r.U32();
        const std::uint64_t trigger = r.U32();

        model::DataGroup dg;
        dg.fileOffset = dgb.Offset();
        dg.rawData = true;
        dg.dataLink = r.U32();
        (void)r.U16(); // number of channel groups (redundant)
        const std::uint16_t record_ids = r.U16();
        if (record_ids > 2) {
            throw Error(errc::FormatError, std::format("invalid number of record IDs {}", record_ids), dgb.Offset());
        }
        dg.recordIdSize = record_ids == 0 ? 0 : 1;
        dg.trailingRecordId = record_ids == 2;
        if (trigger != nil) {
            ReportOnce("trigger blocks (TR)", dgb.Context());
        }

        WalkChain(cg_first, "CG", "channel group", cg_size,
                  [&](const Block& cg) { dg.channelGroups.push_back(ParseChannelGroup(cg)); });
        if (dg.channelGroups.size() > 1 && dg.recordIdSize == 0) {
            throw Error(errc::FormatError, "data group with several channel groups has no record IDs", dgb.Offset());
        }
        return dg;
    }

    model::ChannelGroup ParseChannelGroup(const Block& cgb)
    {
        auto r = cgb.Reader(m_order);
        (void)r.U32(); // next
        const std::uint64_t cn_first = r.U32();
        const std::uint64_t comment = r.U32();

        model::ChannelGroup cg;
        cg.fileOffset = cgb.Offset();
        cg.recordId = r.U16();
        (void)r.U16(); // number of channels (redundant)
        cg.dataBytes = r.U16();
        cg.cycleCount = r.U32();
        if (m_id.version >= 330 && cgb.Size() >= cg_size_330 && r.U32() != nil) {
            ReportOnce("sample reduction (SR blocks)", cgb.Context());
        }
        if (auto text = ReadText(comment, "channel group comment", cgb.Context())) {
            cg.comment.text = std::move(*text);
        }

        WalkChain(cn_first, "CN", "channel", cn_size, [&](const Block& cn) { cg.channels.push_back(ParseChannel(cn)); });

        for (std::size_t i = 0; i < cg.channels.size(); ++i) {
            const auto type = cg.channels[i].type;
            if (type == ChannelType::Master || type == ChannelType::VirtualMaster) {
                if (cg.master == model::no_index) {
                    cg.master = static_cast<model::Index>(i);
                } else {
                    m_diag.Warning(cgb.Context(), "more than one time channel; '{}' is used",
                                   cg.channels[cg.master].name);
                }
            }
        }
        return cg;
    }

    DataType MapDataType(std::uint16_t type, const LogContext& ctx)
    {
        const bool big = m_order == std::endian::big;
        switch (type) {
        case 0:
            return big ? DataType::UnsignedBe : DataType::UnsignedLe;
        case 1:
            return big ? DataType::SignedBe : DataType::SignedLe;
        case 2:
        case 3:
            return big ? DataType::FloatBe : DataType::FloatLe;
        case 4:
        case 5:
        case 6:
            ReportOnce("VAX floating-point channels", ctx);
            return undecodable_data_type;
        case 7:
            return DataType::StringLatin1;
        case 8:
            return DataType::ByteArray;
        case 9:
            return DataType::UnsignedBe;
        case 10:
            return DataType::SignedBe;
        case 11:
        case 12:
            return DataType::FloatBe;
        case 13:
            return DataType::UnsignedLe;
        case 14:
            return DataType::SignedLe;
        case 15:
        case 16:
            return DataType::FloatLe;
        default:
            m_diag.Warning(ctx, "unknown data type {}", type);
            return undecodable_data_type;
        }
    }

    model::Channel ParseChannel(const Block& cnb)
    {
        const auto ctx = cnb.Context();
        auto r = cnb.Reader(m_order);
        (void)r.U32(); // next
        const std::uint64_t cc = r.U32();
        const std::uint64_t ce = r.U32();
        const std::uint64_t cd = r.U32();
        const std::uint64_t comment = r.U32();
        const std::uint16_t channel_type = r.U16();
        std::string short_name = Fixed(r, 32);
        std::string description = Fixed(r, 128);
        const std::uint16_t start_offset = r.U16();
        const std::uint16_t bit_count = r.U16();
        const std::uint16_t data_type = r.U16();
        const bool range_valid = r.U16() != 0;
        const double range_min = r.F64();
        const double range_max = r.F64();
        const double sampling_rate = r.F64();
        const std::uint64_t long_name = cnb.Size() >= cn_size_long_name ? r.U32() : nil;
        if (cnb.Size() >= cn_size_display_name) {
            (void)r.U32(); // display name
        }
        const std::uint16_t extra_byte_offset = cnb.Size() >= cn_size_byte_offset ? r.U16() : 0;

        model::Channel ch;
        ch.fileOffset = cnb.Offset();
        auto name = ReadText(long_name, "long signal name", ctx);
        ch.name = name && !name->empty() ? std::move(*name) : std::move(short_name);
        auto text = ReadText(comment, "channel comment", ctx);
        ch.comment.text = text && !text->empty() ? std::move(*text) : std::move(description);

        ch.byteOffset = std::uint32_t{extra_byte_offset} + start_offset / 8U;
        ch.bitOffset = static_cast<std::uint8_t>(start_offset % 8U);
        ch.bitCount = bit_count;
        ch.dataType = MapDataType(data_type, ctx);
        ch.valueRange = OptionalRange(range_valid, range_min, range_max);

        if (channel_type == 1) {
            ch.syncType = SyncType::Time;
            ch.type = ChannelType::Master;
            if (bit_count == 0) {
                ch.type = ChannelType::VirtualMaster;
                ch.dataType = DataType::UnsignedLe;
                ch.samplingRate = sampling_rate;
            }
        } else if (channel_type != 0) {
            m_diag.Warning(ctx, "unknown channel type {}; treated as data channel", channel_type);
        }

        ch.conversion = ParseConversion(cc, ctx);
        if (ch.conversion != model::no_index && ch.dataType == DataType::ByteArray) {
            if (const auto it = m_dateTime.find(ch.conversion); it != m_dateTime.end()) {
                if (it->second == cc_date && bit_count == 56) {
                    ch.dataType = DataType::CanOpenDate;
                } else if (it->second == cc_time && bit_count == 48) {
                    ch.dataType = DataType::CanOpenTime;
                }
            }
        }
        ch.source = ParseSource(ce, ctx);
        if (cd != nil) {
            ch.array = ParseDependency(cd, ctx);
        }
        return ch;
    }

    /// CD block: the element channels of a compound signal, as an array with
    /// ArrayStorage::ChannelReferences. Broken blocks are logged and ignored.
    model::Index ParseDependency(std::uint64_t link, const LogContext& owner)
    {
        try {
            const Block cd = ReadExpected(link, "CD", "dependency", 8);
            auto r = cd.Reader(m_order);
            const std::uint16_t type = r.U16();
            const std::uint16_t count = r.U16();
            if (type == 0 || count == 0) {
                return model::no_index;
            }
            if (cd.Size() < 8U + 12U * count) {
                throw Error(errc::FormatError, "CD block too short for its dependencies", link);
            }
            model::ChannelArray array;
            array.storage = ArrayStorage::ChannelReferences;
            std::vector<std::uint64_t> groups;
            for (std::uint16_t i = 0; i < count; ++i) {
                (void)r.U32(); // DG
                const std::uint64_t cg = r.U32();
                array.elementLinks.push_back(r.U32());
                if (std::find(groups.begin(), groups.end(), cg) == groups.end()) {
                    groups.push_back(cg);
                }
            }
            if (type >= 256) {
                const std::size_t ndim = type - 256U;
                std::uint64_t product = ndim == 0 ? 0 : 1;
                if (cd.Size() >= 8U + 12U * count + 2U * ndim) {
                    for (std::size_t d = 0; d < ndim; ++d) {
                        array.dimensions.push_back(r.U16());
                        product *= array.dimensions.back();
                    }
                }
                if (product != count) {
                    m_diag.Warning(cd.Context(), "dimensions do not match the {} dependencies; one dimension is used",
                                   count);
                    array.dimensions.assign(1, count);
                }
            } else if (type == 2 && groups.size() > 1 && count % groups.size() == 0) {
                array.dimensions = {groups.size(), count / groups.size()};
            } else {
                array.dimensions = {count};
            }
            array.byteFactors.assign(array.dimensions.size(), 0);
            array.bitFactors.assign(array.dimensions.size(), 0);
            const auto index = static_cast<model::Index>(m_file.arrays.size());
            m_file.arrays.push_back(std::move(array));
            return index;
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "channel dependency ignored: {}", e.what());
            return model::no_index;
        }
    }

    // --- CE / CC -----------------------------------------------------------

    model::Index ParseSource(std::uint64_t link, const LogContext& owner)
    {
        if (link == nil) {
            return model::no_index;
        }
        if (const auto it = m_sources.find(link); it != m_sources.end()) {
            return it->second;
        }
        try {
            const Block ce = Block::Read(m_source, link, m_order);
            if (ce.Type() != "CE") {
                m_diag.Warning(owner, "extension link points to a {} block, expected CE; ignored", ce.Type());
                return model::no_index;
            }
            auto r = ce.Reader(m_order);
            const std::uint16_t type = r.U16();
            model::SourceInfo si;
            si.fileOffset = link;
            if (type == 2) { // DIM
                const std::uint16_t module = r.U16();
                const std::uint32_t address = r.U32();
                si.path = Fixed(r, 80);
                si.name = Fixed(r, 32);
                si.type = SourceType::Ecu;
                si.comment.text = std::format("module {}, address 0x{:X}", module, address);
            } else if (type == 19) { // Vector CAN
                const std::uint32_t id = r.U32();
                const std::uint32_t channel = r.U32();
                si.name = Fixed(r, 36);
                si.path = Fixed(r, 36);
                si.type = SourceType::Bus;
                si.busType = BusType::Can;
                si.comment.text = std::format("CAN message 0x{:X}, channel {}", id, channel);
            } else {
                m_diag.Warning(ce.Context(), "unknown extension type {}; ignored", type);
                return model::no_index;
            }
            const auto index = static_cast<model::Index>(m_file.sources.size());
            m_file.sources.push_back(std::move(si));
            m_sources.emplace(link, index);
            return index;
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "channel extension ignored: {}", e.what());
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
        try {
            auto index = ParseConversionBlock(link, owner);
            if (index != model::no_index) {
                m_conversions.emplace(link, index);
            }
            return index;
        } catch (const Error& e) {
            if (!IsRecoverable(e)) {
                throw;
            }
            m_diag.Warning(owner, "conversion ignored: {}", e.what());
            return model::no_index;
        }
    }

    model::Index ParseConversionBlock(std::uint64_t link, const LogContext& owner)
    {
        const Block header = Block::Read(m_source, link, m_order);
        if (header.Type() != "CC") {
            m_diag.Warning(owner, "conversion link points to a {} block, expected CC; ignored", header.Type());
            return model::no_index;
        }
        if (header.Size() < cc_size) {
            throw Error(errc::FormatError, std::format("CC block has {} bytes", header.Size()), link);
        }
        auto r = header.Reader(m_order);
        const bool range_valid = r.U16() != 0;
        const double phys_min = r.F64();
        const double phys_max = r.F64();
        const std::string unit = Fixed(r, 20);
        const std::uint16_t type = r.U16();
        const std::uint16_t count = r.U16();

        // The UINT16 block size overflows for large tables, so the parameter
        // size is computed from the count.
        std::size_t params = 0;
        switch (type) {
        case cc_linear:
        case cc_polynomial:
        case cc_exponential:
        case cc_logarithmic:
        case cc_rational:
            params = 8U * count;
            break;
        case cc_table_interpolated:
        case cc_table:
            params = 16U * count;
            break;
        case cc_text_table:
            params = 40U * count;
            break;
        case cc_text_range:
            params = 20U * count;
            break;
        default:
            break;
        }
        const Block ccb = params != 0 ? Block::Read(m_source, link, m_order, cc_size + params) : Block{};
        const Block& block = params != 0 ? ccb : header;
        r = block.Reader(m_order);
        r.Skip(cc_size - block_header_size);
        const auto ctx = block.Context();

        model::Conversion cc;
        cc.fileOffset = link;
        cc.unit.text = unit;
        cc.physicalRange = OptionalRange(range_valid, phys_min, phys_max);
        const auto read_values = [&](std::size_t n) {
            cc.values.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                cc.values.push_back(r.F64());
            }
        };
        const auto require = [&](std::size_t needed, std::string_view what) {
            if (count < needed) {
                m_diag.Warning(ctx, "{} conversion with {} parameters, expected {}", what, count, needed);
            }
        };

        switch (type) {
        case cc_linear:
            cc.type = ConversionType::Linear;
            require(2, "linear");
            read_values(count);
            break;
        case cc_polynomial:
            cc.type = ConversionType::Polynomial;
            require(6, "polynomial");
            read_values(count);
            break;
        case cc_exponential:
        case cc_logarithmic:
            cc.type = type == cc_exponential ? ConversionType::Exponential : ConversionType::Logarithmic;
            require(7, type == cc_exponential ? "exponential" : "logarithmic");
            read_values(count);
            break;
        case cc_rational:
            cc.type = ConversionType::Rational;
            require(6, "rational");
            read_values(count);
            break;
        case cc_table_interpolated:
        case cc_table:
            cc.type = type == cc_table ? ConversionType::Table : ConversionType::TableInterpolated;
            cc.stepTable = type == cc_table;
            read_values(2U * count);
            break;
        case cc_formula:
            cc.type = ConversionType::Algebraic;
            cc.refs.emplace_back(TrimRight(Decode(r.Bytes(r.Remaining()))));
            break;
        case cc_text_table:
            cc.type = ConversionType::ValueToText;
            for (std::uint16_t i = 0; i < count; ++i) {
                cc.values.push_back(r.F64());
                cc.refs.emplace_back(TrimRight(Decode(r.Bytes(32))));
            }
            cc.refs.emplace_back(std::monostate{}); // no default
            break;
        case cc_text_range: {
            cc.type = ConversionType::RangeToText;
            model::ConversionRef default_text;
            for (std::uint16_t i = 0; i < count; ++i) {
                const double lower = r.F64();
                const double upper = r.F64();
                const std::uint64_t tx = r.U32();
                model::ConversionRef text;
                if (auto s = ReadText(tx, "text range entry", ctx)) {
                    text = std::move(*s);
                }
                if (i == 0) {
                    default_text = std::move(text); // first entry: default text
                } else {
                    cc.values.push_back(lower);
                    cc.values.push_back(upper);
                    cc.refs.push_back(std::move(text));
                }
            }
            cc.refs.push_back(std::move(default_text));
            break;
        }
        case cc_date:
        case cc_time:
            cc.type = ConversionType::Identity;
            break;
        case cc_identity:
            cc.type = ConversionType::Identity;
            break;
        default:
            m_diag.Warning(ctx, "unknown conversion type {}; treated as 1:1", type);
            cc.type = ConversionType::Identity;
            break;
        }

        const auto index = static_cast<model::Index>(m_file.conversions.size());
        m_file.conversions.push_back(std::move(cc));
        if (type == cc_date || type == cc_time) {
            m_dateTime.emplace(index, type);
        }
        return index;
    }

    const FileSource& m_source;
    const IdBlock& m_id;
    const Diagnostics& m_diag;
    std::stop_token m_stop;
    std::endian m_order;
    TextEncoding m_encoding = TextEncoding::Windows1252;
    model::File m_file;
    std::unordered_map<std::uint64_t, model::Index> m_conversions;
    std::unordered_map<std::uint64_t, model::Index> m_sources;
    std::unordered_map<model::Index, std::uint16_t> m_dateTime; ///< date/time conversions (132/133)
    std::unordered_set<std::string_view> m_reported;
};

} // namespace

model::File Parse(const FileSource& source, const IdBlock& id, const Diagnostics& diagnostics, std::stop_token stop)
{
    return Parser(source, id, diagnostics, std::move(stop)).Run();
}

} // namespace mdf::detail::mdf3
