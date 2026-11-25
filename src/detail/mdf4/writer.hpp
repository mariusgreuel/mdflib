#pragma once

// MDF 4 writer: streams record data in DT/DZ blocks while records are
// appended, writes all metadata in Finalize().

#include <mdf/writer.hpp>

#include "detail/data/bit_field.hpp"
#include "detail/data/channel_decoder.hpp"
#include "detail/diagnostics.hpp"
#include "detail/io/file_sink.hpp"
#include "detail/util/text.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace mdf::detail {

class WriterImpl;

/// A data block written to the file and its uncompressed size.
struct WrittenBlock
{
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    bool compressed = false;
};

/// Buffers bytes and writes them as data blocks of at most blockSize bytes.
class BlockStream
{
public:
    BlockStream(WriterImpl& writer, const char* type, std::size_t transpose_columns);

    /// Appends `data`; with `atomic` the bytes are never split across blocks.
    void Append(std::span<const std::byte> data);
    void Flush();
    [[nodiscard]] std::uint64_t TotalSize() const noexcept { return m_total; }
    /// Writes the data list (DL, preceded by HL if compressed) if needed and
    /// returns the link to store in the parent block (0 if no data).
    [[nodiscard]] std::uint64_t WriteLink();

private:
    WriterImpl* m_writer;
    const char* m_type;
    std::size_t m_columns;
    std::vector<std::byte> m_buffer;
    std::vector<WrittenBlock> m_blocks;
    std::uint64_t m_total = 0;
};

struct WriterChannel
{
    ChannelSpec spec;
    ValueClass valueClass = ValueClass::Unsigned;
    TextEncoding encoding = TextEncoding::Utf8;
    bool vlsd = false;
    bool isVirtual = false;
    std::uint32_t byteOffset = 0;
    std::uint32_t storedBitCount = 0; ///< cn_bit_count
    std::size_t fieldSize = 0;
    BitLayout layout;
    std::int32_t invalidationBit = -1;
    std::vector<std::byte> vlsdValue;        ///< current VLSD value (sample and hold)
    std::unique_ptr<BlockStream> signalData; ///< VLSD only
};

class WriterGroup
{
public:
    WriterGroup(WriterImpl& writer, std::string name, std::string comment);

    std::size_t AddChannel(const ChannelSpec& spec);
    [[nodiscard]] std::size_t ChannelCount() const noexcept { return m_channels.size(); }
    void SetValue(std::size_t channel, double raw);
    void SetInteger(std::size_t channel, std::int64_t raw);
    void SetUnsigned(std::size_t channel, std::uint64_t raw);
    void SetText(std::size_t channel, std::string_view utf8);
    void SetBytes(std::size_t channel, std::span<const std::byte> bytes);
    void SetInvalid(std::size_t channel, bool invalid);
    void AppendRecord();
    void AppendRecord(std::span<const double> values);
    [[nodiscard]] std::uint64_t RecordCount() const noexcept { return m_records; }

    /// Writes remaining data and the group's metadata; returns the DG offset.
    [[nodiscard]] std::uint64_t Finalize(std::uint64_t next_dg);

private:
    WriterChannel& Channel(std::size_t index);
    void StartRecords();
    void StoreBits(WriterChannel& ch, std::uint64_t bits);

    WriterImpl* m_writer;
    std::string m_name;
    std::string m_comment;
    std::vector<WriterChannel> m_channels;
    std::vector<std::byte> m_record;
    std::uint32_t m_dataBytes = 0;
    std::uint32_t m_invalidationBits = 0;
    std::uint64_t m_records = 0;
    std::unique_ptr<BlockStream> m_data;
};

class WriterImpl
{
public:
    WriterImpl(const std::filesystem::path& path, const WriterOptions& options);

    [[nodiscard]] Version FileVersion() const noexcept { return m_version; }
    [[nodiscard]] const WriterOptions& Options() const noexcept { return m_options; }
    [[nodiscard]] const Diagnostics& Diag() const noexcept { return m_diagnostics; }
    [[nodiscard]] bool IsFinalized() const noexcept { return m_finalized; }
    /// True after an I/O error or cancellation; the file stays unfinalized.
    [[nodiscard]] bool HasFailed() const noexcept { return m_failed; }

    ChannelGroupWriter AddChannelGroup(std::string_view name, std::string_view comment);
    void SetStartTime(std::int64_t ns, bool local) noexcept;
    void SetTimezone(std::int16_t tz_min, std::int16_t dst_min) noexcept;
    void SetComment(std::string_view comment) { m_comment = comment; }
    void SetProperty(std::string_view name, std::string_view value);
    void Finalize();

    // --- block output helpers (used by groups and block streams) ---
    void CheckWritable() const;
    void CheckCancelled() const;
    /// Writes a block (8-byte aligned) and returns its offset.
    std::uint64_t WriteBlock(std::string_view type, std::span<const std::uint64_t> links,
                             std::span<const std::byte> data);
    /// Writes a data block of `type` ("DT"/"SD"), compressed if configured and
    /// worthwhile.
    WrittenBlock WriteDataBlock(const char* type, std::span<const std::byte> data, std::size_t transpose_columns);
    /// TX block for `text`; 0 for an empty optional text.
    std::uint64_t WriteText(std::string_view text, bool optional = true);
    std::uint64_t WriteXml(std::string_view xml);
    [[nodiscard]] std::uint8_t ListZipType(bool transposed) const noexcept;

private:
    void WriteIdBlock(bool finalized);
    [[nodiscard]] std::vector<std::byte> HeaderData(std::uint64_t dg_first, std::uint64_t fh_first,
                                                    std::uint64_t comment) const;

    WriterOptions m_options;
    Version m_version;
    Diagnostics m_diagnostics;
    FileSink m_sink;
    std::vector<std::unique_ptr<WriterGroup>> m_groups;
    std::int64_t m_startTimeNs = 0;
    bool m_localTime = false;
    std::optional<std::pair<std::int16_t, std::int16_t>> m_timezone;
    std::string m_comment;
    std::vector<std::pair<std::string, std::string>> m_properties;
    bool m_finalized = false;
    bool m_failed = false;
};

} // namespace mdf::detail
