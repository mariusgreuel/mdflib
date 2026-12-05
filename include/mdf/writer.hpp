//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/conversion.hpp>
#include <mdf/export.hpp>
#include <mdf/file.hpp>
#include <mdf/types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mdf {

class Logger;

namespace detail {
class WriterImpl;
class WriterGroup;
} // namespace detail

enum class CompressionAlgorithm : std::uint8_t
{
    None,
    Deflate, ///< MDF 4.10+
    Zstd,    ///< MDF 4.30+
    Lz4,     ///< MDF 4.30+
};

struct Compression
{
    CompressionAlgorithm algorithm = CompressionAlgorithm::None;
    /// Transpose record data before compressing (much better ratios for
    /// records). Not applied to variable length signal data.
    bool transpose = true;
    /// Algorithm-specific level; -1 = library default.
    int level = -1;
};

struct WriterOptions
{
    /// MDF version to write: 3.00, 3.01, 3.10, 3.20, 3.30 (MDF 3) or 4.00, 4.10,
    /// 4.11, 4.20, 4.30 (MDF 4). If unset: 4.10, or the oldest version the
    /// compression or layout requires. An explicit version too old for the
    /// selected compression or layout is rejected. MDF 3 before 3.10 has no
    /// big-endian values, before 3.20 no start time stamp and a 2 GiB limit.
    std::optional<Version> version{};
    Compression compression{};
    /// Uncompressed size of each data block in bytes (records are never split).
    std::size_t blockSize = std::size_t{4} << 20U;
    /// Default layout of the channel groups. DataLayout::Column requires MDF
    /// 4.20 or later; if no version is set, 4.20 is written.
    DataLayout layout = DataLayout::Row;
    /// Written to the ID block (at most 8 characters are kept).
    std::string programId = "mdflib";
    /// Not owned; must outlive the Writer. Receives errors from the destructor.
    Logger* logger = nullptr;
    /// Checked whenever a data block is written and during Finalize(); a stop
    /// request makes the operation throw mdf::OperationCancelled and leaves the
    /// file marked as unfinalized.
    std::stop_token stop{};
};

/// A conversion rule to store with a channel (raw -> physical). The writer
/// stores raw values; it never applies conversions itself.
struct ConversionSpec
{
    ConversionType type = ConversionType::Identity;
    std::string name{};
    std::string unit{};
    std::vector<double> values{};                    ///< cc_val, as defined for `type`
    std::vector<std::optional<std::string>> texts{}; ///< cc_ref as texts (nullopt = NIL)
    std::string formula{};                           ///< algebraic conversions

    [[nodiscard]] MDF_API static ConversionSpec Linear(double offset, double factor, std::string unit = {});
    /// phys = (p[0] x^2 + p[1] x + p[2]) / (p[3] x^2 + p[4] x + p[5])
    [[nodiscard]] MDF_API static ConversionSpec Rational(std::span<const double> p, std::string unit = {});
    [[nodiscard]] MDF_API static ConversionSpec Algebraic(std::string formula, std::string unit = {});
    /// Table of (raw, physical) pairs, keys strictly increasing.
    [[nodiscard]] MDF_API static ConversionSpec Table(std::span<const std::pair<double, double>> table,
                                                      bool interpolate, std::string unit = {});
    /// (min, max, physical) triples and a default physical value.
    struct Range
    {
        double min;
        double max;
        double value;
    };
    [[nodiscard]] MDF_API static ConversionSpec RangeToValue(std::span<const Range> ranges, double default_value,
                                                             std::string unit = {});
    /// (raw, text) pairs and an optional default text (nullopt = undefined).
    [[nodiscard]] MDF_API static ConversionSpec ValueToText(std::span<const std::pair<double, std::string>> table,
                                                            std::optional<std::string> default_text = {});
    struct TextRange
    {
        double min;
        double max;
        std::string text;
    };
    [[nodiscard]] MDF_API static ConversionSpec RangeToText(std::span<const TextRange> ranges,
                                                            std::optional<std::string> default_text = {});
    [[nodiscard]] MDF_API static ConversionSpec TextToValue(std::span<const std::pair<std::string, double>> table,
                                                            double default_value);
    /// (input, output) pairs; nullopt output or default = input unchanged.
    [[nodiscard]] MDF_API static ConversionSpec
    TextToText(std::span<const std::pair<std::string, std::optional<std::string>>> table,
               std::optional<std::string> default_text = {});
};

/// Definition of a channel. The writer assigns byte-aligned positions in the
/// record in the order channels are added.
struct ChannelSpec
{
    std::string name{};
    std::string unit{};
    std::string comment{};
    ChannelType type = ChannelType::FixedLength; ///< FixedLength, Master, VirtualMaster, VirtualData, VariableLength
    SyncType syncType = SyncType::None;
    DataType dataType = DataType::FloatLe;
    /// Value size in bits: 1..64 for integers, 16/32/64 for floats, a multiple
    /// of 8 for fixed-length strings and byte arrays, 0 for virtual channels.
    /// Strings and byte arrays with bitCount 0 are stored as variable length
    /// signal data (VLSD).
    std::uint32_t bitCount = 64;
    std::optional<ConversionSpec> conversion{};
    bool hasInvalidationBit = false;
    std::optional<std::uint8_t> precision{};

    /// Time master channel (float64 seconds).
    [[nodiscard]] MDF_API static ChannelSpec Time(std::string name = "time");
    /// Virtual time master: time = offset + interval * sample index; takes no record space.
    [[nodiscard]] MDF_API static ChannelSpec VirtualTime(double interval, double offset = 0.0,
                                                         std::string name = "time");
    [[nodiscard]] MDF_API static ChannelSpec Numeric(std::string name, DataType type, std::uint32_t bit_count,
                                                     std::string unit = {});
    /// UTF-8 string; fixed length (bytes > 0, NUL-padded) or VLSD (bytes == 0).
    [[nodiscard]] MDF_API static ChannelSpec Text(std::string name, std::uint32_t bytes = 0);
    [[nodiscard]] MDF_API static ChannelSpec Bytes(std::string name, std::uint32_t bytes = 0);
};

/// Writes records of one channel group. A cheap handle, valid while its
/// Writer lives. Channels must be added before the first record is appended.
///
/// Values are set per channel and kept between records ("sample and hold");
/// AppendRecord() stores the current values as one record.
class MDF_API ChannelGroupWriter
{
public:
    /// Returns the channel index used by the Set* functions. Throws
    /// errc::InvalidArgument for invalid specifications or after the first record.
    std::size_t AddChannel(const ChannelSpec& spec);
    [[nodiscard]] std::size_t ChannelCount() const noexcept;

    /// Numeric channels: integers are rounded to nearest and saturated to the
    /// value range; floats are converted (float16: round to nearest even).
    void SetValue(std::size_t channel, double raw);
    /// Exact integer values (saturated to the channel's value range).
    void SetInteger(std::size_t channel, std::int64_t raw);
    void SetUnsigned(std::size_t channel, std::uint64_t raw);
    /// String channels: UTF-8 text, converted to the channel's encoding;
    /// fixed-length values are truncated to whole characters and NUL-padded.
    void SetText(std::size_t channel, std::string_view utf8);
    /// Byte array channels; fixed-length values are truncated or zero-padded.
    void SetBytes(std::size_t channel, std::span<const std::byte> bytes);
    /// Requires ChannelSpec::hasInvalidationBit.
    void SetInvalid(std::size_t channel, bool invalid);

    /// Appends the current values as a record.
    void AppendRecord();
    /// Sets the stored numeric channels (in the order they were added,
    /// virtual channels excluded) from `values`, then appends the record.
    void AppendRecord(std::span<const double> values);

    [[nodiscard]] std::uint64_t RecordCount() const noexcept;

private:
    friend class detail::WriterImpl;
    explicit ChannelGroupWriter(detail::WriterGroup* group) noexcept : m_group(group) {}

    detail::WriterGroup* m_group;
};

/// Creates an MDF 4 file. Data is streamed to disk in blocks; metadata is
/// written by Finalize(). Move-only.
///
/// \code
///   auto writer = mdf::Writer::Create("out.mf4");
///   auto group = writer.AddChannelGroup("10ms");
///   const auto t = group.AddChannel(mdf::ChannelSpec::Time());
///   const auto v = group.AddChannel(mdf::ChannelSpec::Numeric("speed", mdf::DataType::FloatLe, 32, "km/h"));
///   for (...) { group.SetValue(t, time); group.SetValue(v, speed); group.AppendRecord(); }
///   writer.Finalize();
/// \endcode
class MDF_API Writer
{
public:
    /// Creates (or truncates) the file. Throws mdf::Error with the OS error
    /// code on I/O failure, errc::InvalidArgument for invalid options.
    [[nodiscard]] static Writer Create(const std::filesystem::path& path, const WriterOptions& options = {});

    Writer(Writer&& other) noexcept;
    Writer& operator=(Writer&& other) noexcept;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    /// Finalizes the file if Finalize() was not called; errors are logged, not thrown.
    ~Writer();

    /// The MDF version being written.
    [[nodiscard]] mdf::Version Version() const noexcept;

    /// Header information; may be set any time before Finalize().
    void SetStartTime(TimePoint time, bool local_time = false);
    void SetTimezone(std::chrono::minutes timezone_offset, std::chrono::minutes dst_offset);
    void SetComment(std::string_view comment);
    void SetAuthor(std::string_view author);
    void SetDepartment(std::string_view department);
    void SetProject(std::string_view project);
    void SetSubject(std::string_view subject);
    /// Additional <common_properties> entry of the header comment.
    void SetProperty(std::string_view name, std::string_view value);

    /// Adds a channel group (stored in its own data group, i.e. sorted) with
    /// the layout of WriterOptions::layout.
    [[nodiscard]] ChannelGroupWriter AddChannelGroup(std::string_view name = {}, std::string_view comment = {});
    /// Adds a channel group with the given layout. DataLayout::Column stores
    /// the master channels in one channel group and every other channel in a
    /// channel group of its own (each in its own data group, LD/DV/DI blocks),
    /// linked to the master's group as remote master. Requires MDF 4.20 or
    /// later; throws errc::InvalidArgument otherwise.
    [[nodiscard]] ChannelGroupWriter AddChannelGroup(std::string_view name, std::string_view comment,
                                                     DataLayout layout);

    /// Writes remaining data and all metadata and closes the file. Throws
    /// mdf::Error on I/O failure and mdf::OperationCancelled. Afterwards the
    /// writer accepts no more data.
    void Finalize();
    [[nodiscard]] bool IsFinalized() const noexcept;

private:
    explicit Writer(detail::WriterImpl* impl) noexcept : m_impl(impl) {}

    detail::WriterImpl* m_impl;
};

} // namespace mdf
