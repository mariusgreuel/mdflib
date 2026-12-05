//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

// Writer: streams record data while records are appended and writes all
// metadata in Finalize(). The record building is version-neutral; MDF 4
// output (DT/DZ/DL/HL blocks) is in this file's .cpp, MDF 3 output in
// detail/mdf3/writer.cpp.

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

inline constexpr std::uint32_t mdf3_max_record_size = 65535;

/// MDF 3 restrictions on channel specifications for file version `version`
/// (detail/mdf3/writer.cpp);
/// throws errc::InvalidArgument.
void ValidateMdf3Channel(const ChannelSpec& spec, std::uint16_t version);

/// A data block written to the file and its uncompressed size.
struct WrittenBlock
{
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    bool compressed = false;
};

/// Buffers bytes and writes them as data blocks of at most blockSize bytes.
///
/// MDF 3 has no data block lists: each data group's records must be one
/// contiguous region. The first stream that flushes writes directly into the
/// file; other streams spool to a temporary file that is copied into the
/// output by WriteLink() during Finalize().
class BlockStream
{
public:
    BlockStream(WriterImpl& writer, const char* type, std::size_t transpose_columns);

    /// Appends `data`; the bytes are never split across blocks.
    void Append(std::span<const std::byte> data);
    void Flush();
    [[nodiscard]] std::uint64_t TotalSize() const noexcept { return m_total; }
    /// Writes the data list (DL, preceded by HL if compressed) if needed and
    /// returns the link to store in the parent block (0 if no data). MDF 3:
    /// returns the offset of the contiguous data.
    [[nodiscard]] std::uint64_t WriteLink();

private:
    void FlushMdf3();
    [[nodiscard]] std::uint64_t WriteLinkMdf3();

    WriterImpl* m_writer;
    const char* m_type;
    std::size_t m_columns;
    std::vector<std::byte> m_buffer;
    std::vector<WrittenBlock> m_blocks;
    std::uint64_t m_total = 0;
    // MDF 3 only
    std::uint64_t m_directOffset = 0; ///< file offset if this stream writes directly into the file
    std::unique_ptr<SpoolFile> m_spool;
};

/// Column-oriented data of one channel group (MDF 4.2): DV blocks with the
/// values and DI blocks with the invalidation bytes, cut at the same records,
/// listed by one LD block.
class ColumnStream
{
public:
    ColumnStream(WriterImpl& writer, std::uint32_t data_bytes, std::uint32_t inval_bytes);

    /// Appends one record. `hint`: raw master value of this record (INT64 or
    /// REAL bits), stored as ld_time_values for the first record of a block.
    void Append(std::span<const std::byte> values, std::span<const std::byte> inval, std::uint64_t hint);
    void Flush();
    /// Writes the LD block (0 if there is no data). `time_values`: store the hints.
    [[nodiscard]] std::uint64_t WriteLink(bool time_values);

private:
    struct Block
    {
        std::uint64_t values = 0;
        std::uint64_t inval = 0; ///< 0 if no invalidation bit is set
        std::uint64_t firstSample = 0;
        std::uint64_t hint = 0;
        bool compressedValues = false;
        bool compressedInval = false;
    };

    WriterImpl* m_writer;
    std::uint32_t m_dataBytes;
    std::uint32_t m_invalBytes;
    std::vector<std::byte> m_values;
    std::vector<std::byte> m_inval;
    bool m_anyInvalid = false;
    std::uint64_t m_records = 0;
    std::uint64_t m_bufferFirst = 0;
    std::uint64_t m_bufferHint = 0;
    std::vector<Block> m_blocks;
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
    WriterGroup(WriterImpl& writer, std::string name, std::string comment, DataLayout layout);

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
    [[nodiscard]] std::uint64_t FinalizeMdf3(std::uint64_t next_dg);
    /// MDF 3: writes buffered records if this group streams directly into the file.
    void FlushDirect();

private:
    /// Column layout: a channel group of one or more channels.
    struct Column
    {
        std::vector<std::size_t> channels;
        std::vector<std::uint32_t> byteOffsets;   ///< per channel: offset in the column record
        std::vector<std::int32_t> invalidBits;    ///< per channel: bit in the column's invalidation bytes
        std::uint32_t dataBytes = 0;
        std::uint32_t invalBits = 0;
        std::unique_ptr<ColumnStream> stream;
        std::vector<std::byte> values;
        std::vector<std::byte> inval;
    };

    WriterChannel& Channel(std::size_t index);
    void StartRecords();
    void StartColumns();
    void AppendColumns();
    [[nodiscard]] std::uint64_t FinalizeColumns(std::uint64_t next_dg);
    [[nodiscard]] std::uint64_t WriteChannels(const std::vector<std::size_t>& channels,
                                              const std::vector<std::uint32_t>* byte_offsets,
                                              const std::vector<std::int32_t>* invalid_bits);
    void StoreBits(WriterChannel& ch, std::uint64_t bits);

    WriterImpl* m_writer;
    std::string m_name;
    std::string m_comment;
    DataLayout m_layout;
    std::vector<Column> m_columns;
    std::optional<std::size_t> m_timeMaster; ///< column layout: channel whose raw values are the LD time hints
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
    [[nodiscard]] bool IsMdf3() const noexcept { return m_version.MajorNumber() == 3; }
    [[nodiscard]] const WriterOptions& Options() const noexcept { return m_options; }
    [[nodiscard]] const Diagnostics& Diag() const noexcept { return m_diagnostics; }
    [[nodiscard]] bool IsFinalized() const noexcept { return m_finalized; }
    /// True after an I/O error or cancellation; the file stays unfinalized.
    [[nodiscard]] bool HasFailed() const noexcept { return m_failed; }

    ChannelGroupWriter AddChannelGroup(std::string_view name, std::string_view comment, DataLayout layout);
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

    // --- MDF 3 output (detail/mdf3/writer.cpp) ---
    /// Writes an MDF 3 block (CHAR[2] type, UINT16 size, `data`); returns its offset.
    std::uint32_t WriteBlock3(std::string_view type, std::span<const std::byte> data);
    /// TX block (Windows-1252); 0 for empty text.
    std::uint32_t WriteText3(std::string_view text);
    /// Appends record bytes; throws if the file would exceed the 4 GiB limit.
    void WriteRaw3(std::span<const std::byte> data);
    /// True if `stream` may write directly into the file (claims it if free).
    bool ClaimDirect(const BlockStream* stream) noexcept;
    [[nodiscard]] bool IsDirect(const BlockStream* stream) const noexcept { return m_direct == stream; }
    [[nodiscard]] std::unique_ptr<SpoolFile> CreateSpool();
    [[nodiscard]] FileSink& Sink() noexcept { return m_sink; }

private:
    void WriteIdBlock(bool finalized);
    [[nodiscard]] std::vector<std::byte> HeaderData(std::uint64_t dg_first, std::uint64_t fh_first,
                                                    std::uint64_t comment) const;
    void WriteIdBlock3(bool finalized);
    [[nodiscard]] std::vector<std::byte> HeaderData3(std::uint32_t dg_first, std::uint32_t comment,
                                                     std::size_t dg_count) const;
    void FinalizeMdf3();

public:
    /// Throws (and marks the writer failed) if an MDF 3 file would end beyond 4 GiB.
    void CheckFileSize3(std::uint64_t end);
    void MarkFailed() noexcept { m_failed = true; }

private:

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
    const BlockStream* m_direct = nullptr; ///< MDF 3: the stream writing directly into the file
    unsigned m_spoolCount = 0;
};

} // namespace mdf::detail
