//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// mdfdump - prints the structure and metadata of an MDF file.
//
// Usage: mdfdump [--verbose] [--buffered] [--values N] [--scan] <file>
//   --verbose   also print info-level diagnostics and per-channel details
//   --buffered  use buffered I/O instead of memory mapping
//   --values N  print the first N samples of every channel group
//   --scan      stream all numeric channels and print min/max and throughput

#include <mdf/mdf.hpp>

#include <chrono>
#include <cstdlib>
#include <format>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::string FormatTime(mdf::TimePoint tp)
{
    using namespace std::chrono;
    const auto day = floor<days>(tp);
    const year_month_day ymd{day};
    const hh_mm_ss hms{tp - day};
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:09}", static_cast<int>(ymd.year()),
                       static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()), hms.hours().count(),
                       hms.minutes().count(), hms.seconds().count(), hms.subseconds().count());
}

std::string FormatOffsets(const std::optional<std::chrono::minutes>& tz, const std::optional<std::chrono::minutes>& dst)
{
    if (!tz) {
        return {};
    }
    return std::format(" (tz {:+} min, dst {:+} min)", tz->count(), dst ? dst->count() : 0);
}

void PrintConversion(const mdf::Conversion& cc, std::string_view indent)
{
    std::cout << std::format("{}conversion: {}", indent, mdf::ToString(cc.Type()));
    if (!cc.Name().empty()) {
        std::cout << std::format(" '{}'", cc.Name());
    }
    if (cc.Type() == mdf::ConversionType::Algebraic) {
        std::cout << std::format(" {}", cc.Formula());
    }
    if (!cc.Values().empty()) {
        std::cout << " values=[";
        for (std::size_t i = 0; i < cc.Values().size(); ++i) {
            std::cout << (i != 0 ? ", " : "") << cc.Values()[i];
        }
        std::cout << "]";
    }
    std::cout << '\n';
    for (std::size_t i = 0; i < cc.ReferenceCount(); ++i) {
        if (const auto text = cc.ReferenceText(i)) {
            std::cout << std::format("{}  ref[{}] = \"{}\"\n", indent, i, *text);
        } else if (const auto nested = cc.ReferenceConversion(i)) {
            std::cout << std::format("{}  ref[{}] = conversion {}\n", indent, i, mdf::ToString(nested->Type()));
        }
    }
}

void PrintChannel(std::size_t index, const mdf::Channel& ch, bool verbose)
{
    std::cout << std::format("      [{:3}] {:<32} {:<10} {:<15} {:<14} byte {:>5} bit {} bits {:>3}{}\n", index,
                             ch.Name(), ch.Unit().empty() ? "-" : ch.Unit(), mdf::ToString(ch.Type()),
                             mdf::ToString(ch.DataType()), ch.ByteOffset(), ch.BitOffset(), ch.BitCount(),
                             ch.IsMaster() ? std::format("  master ({})", mdf::ToString(ch.SyncType())) : "");
    if (const auto parent = ch.Parent()) {
        std::cout << std::format("            member of: {}\n", parent->Name());
    }
    if (const auto array = ch.Array()) {
        std::string dims;
        for (const auto n : array->dimensions) {
            dims += std::format("{}[{}]", dims.empty() ? "" : " x ", n);
        }
        std::cout << std::format("            array: {} {}, {}{}\n", mdf::ToString(array->type),
                                 mdf::ToString(array->storage), dims,
                                 array->fixedAxes.empty() ? "" : ", fixed axes");
    }
    if (const auto size = ch.SizeChannel()) {
        std::cout << std::format("            size channel: {}\n", size->Name());
    }
    if (!verbose) {
        return;
    }
    if (!ch.Comment().empty()) {
        std::cout << std::format("            comment: {}\n", ch.Comment());
    }
    if (ch.HasInvalidationBit()) {
        std::cout << std::format("            invalidation bit: {}\n", ch.InvalidationBitPosition());
    }
    if (const auto src = ch.Source()) {
        std::cout << std::format("            source: {} ({}, {})\n", src->Name(), mdf::ToString(src->Type()),
                                 mdf::ToString(src->BusType()));
    }
    if (const auto cc = ch.Conversion()) {
        PrintConversion(*cc, "            ");
    }
}

void PrintValues(const mdf::ChannelGroup& cg, std::uint64_t count)
{
    if (count == 0 || cg.ChannelCount() == 0) {
        return;
    }
    try {
        const auto channels = cg.Channels();
        std::vector<std::vector<std::string>> columns;
        for (const auto& ch : channels) {
            if (ch.DataType() >= mdf::DataType::ByteArray && ch.DataType() <= mdf::DataType::ComplexBe) {
                std::vector<std::string> hex;
                for (const auto& bytes : ch.ReadBytes({0, count})) {
                    std::string s;
                    for (const auto b : bytes) {
                        s += std::format("{:02X}", static_cast<unsigned>(b));
                    }
                    hex.push_back(std::move(s));
                }
                columns.push_back(std::move(hex));
            } else {
                columns.push_back(ch.ReadText({0, count}));
            }
        }
        std::cout << "      sample";
        for (const auto& ch : channels) {
            std::cout << std::format(" | {}", ch.Name());
        }
        std::cout << '\n';
        const std::size_t rows = columns.empty() ? 0 : columns.front().size();
        for (std::size_t r = 0; r < rows; ++r) {
            std::cout << std::format("      {:6}", r);
            for (const auto& column : columns) {
                std::cout << std::format(" | {}", r < column.size() ? column[r] : "");
            }
            std::cout << '\n';
        }
    } catch (const mdf::Error& e) {
        std::cout << std::format("      (values not available: {})\n", e.what());
    }
}

/// Streams all numeric channels of every channel group and prints statistics.
void Scan(const mdf::File& file)
{
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    std::uint64_t total_samples = 0;
    std::uint64_t total_bytes = 0;
    const auto groups = file.DataGroups();
    for (std::size_t d = 0; d < groups.size(); ++d) {
        for (const auto& cg : groups[d].ChannelGroups()) {
            std::vector<mdf::Channel> numeric;
            for (const auto& ch : cg.Channels()) {
                if (ch.IsNumeric()) {
                    numeric.push_back(ch);
                }
            }
            if (numeric.empty()) {
                continue;
            }
            try {
                mdf::SampleReader reader(cg, numeric);
                std::vector<double> min(numeric.size(), std::numeric_limits<double>::infinity());
                std::vector<double> max(numeric.size(), -std::numeric_limits<double>::infinity());
                std::uint64_t samples = 0;
                while (reader.Next()) {
                    for (std::size_t c = 0; c < numeric.size(); ++c) {
                        for (const double v : reader.Physical(c)) {
                            min[c] = std::min(min[c], v);
                            max[c] = std::max(max[c], v);
                        }
                    }
                    samples += reader.ChunkSampleCount();
                }
                total_samples += samples;
                total_bytes += samples * (cg.DataBytes() + cg.InvalidationBytes() + groups[d].RecordIdSize());
                std::cout << std::format("DG {} CG '{}': {} samples\n", d, cg.Name(), samples);
                for (std::size_t c = 0; c < numeric.size(); ++c) {
                    std::cout << std::format("  {:<32} min {:<14} max {}\n", numeric[c].Name(), min[c], max[c]);
                }
            } catch (const mdf::Error& e) {
                std::cout << std::format("DG {} CG '{}': not readable: {}\n", d, cg.Name(), e.what());
            }
        }
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    std::cout << std::format("scanned {} samples, {:.1f} MiB of records in {:.3f} s ({:.0f} MiB/s)\n", total_samples,
                             static_cast<double>(total_bytes) / 1048576.0, seconds,
                             static_cast<double>(total_bytes) / 1048576.0 / std::max(seconds, 1e-9));
}

void Dump(const mdf::File& file, bool verbose, std::uint64_t values)
{
    std::cout << std::format("File:     {}\n", file.Path().string());
    std::cout << std::format("Version:  {} ({}), program '{}'{}\n", file.VersionString(), file.Version().number,
                             file.ProgramId(),
                             file.IsFinalized() ? ""
                                                : std::format(", NOT finalized (0x{:04X}/0x{:04X})",
                                                              file.UnfinalizedFlags(), file.CustomUnfinalizedFlags()));

    const auto h = file.Header();
    std::cout << std::format("Start:    {} {}{}\n", FormatTime(h.StartTime()), h.IsLocalTime() ? "local" : "UTC",
                             FormatOffsets(h.TimezoneOffset(), h.DstOffset()));
    for (const auto& [label, value] :
         {std::pair{"Author", h.Author()}, std::pair{"Department", h.Department()}, std::pair{"Project", h.Project()},
          std::pair{"Subject", h.Subject()}, std::pair{"Comment", h.Comment()}}) {
        if (!value.empty()) {
            std::cout << std::format("{:<12}{}\n", std::string(label) + ":", value);
        }
    }

    const auto history = file.History();
    if (!history.empty()) {
        std::cout << "History:\n";
        for (const auto& e : history) {
            std::cout << std::format("  {} {} {} ({}) {}\n", FormatTime(e.Time()), e.ToolId(), e.ToolVersion(),
                                     e.ToolVendor(), e.Comment());
        }
    }

    const auto groups = file.DataGroups();
    for (std::size_t d = 0; d < groups.size(); ++d) {
        const auto& dg = groups[d];
        std::cout << std::format("DG {}: record ID size {}, {}{}\n", d, dg.RecordIdSize(),
                                 dg.IsSorted() ? "sorted" : "unsorted",
                                 dg.Comment().empty() ? "" : std::format(", '{}'", dg.Comment()));
        const auto cgs = dg.ChannelGroups();
        for (std::size_t c = 0; c < cgs.size(); ++c) {
            const auto& cg = cgs[c];
            std::cout << std::format("  CG {}: '{}' record ID {}, {} samples, {} data bytes, {} invalidation bytes{}\n",
                                     c, cg.Name(), cg.RecordId(), cg.SampleCount(), cg.DataBytes(),
                                     cg.InvalidationBytes(), cg.IsVariableLength() ? ", variable length" : "");
            if (const auto main = cg.MainGroup()) {
                std::cout << std::format("    remote master: CG '{}'\n", main->Name());
            }
            const auto channels = cg.Channels();
            for (std::size_t i = 0; i < channels.size(); ++i) {
                PrintChannel(i, channels[i], verbose);
            }
            PrintValues(cg, values);
        }
    }
}

/// Reads all values of one channel and prints the time taken (benchmarks).
void ReadOne(const mdf::File& file, std::string_view name)
{
    const auto channel = file.FindChannel(name);
    if (!channel) {
        throw mdf::Error(mdf::errc::InvalidArgument, std::format("no channel '{}'", name));
    }
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto values = channel->ReadRaw();
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    // Record bytes the reader has to go through: the whole records of the channel's group.
    const auto group = channel->Group();
    const double mib = static_cast<double>(values.size()) *
                       static_cast<double>(group.DataBytes() + group.InvalidationBytes()) / 1048576.0;
    std::cout << std::format("read {} values of '{}' in {:.3f} s ({:.0f} Mvalues/s), {:.1f} MiB of records\n",
                             values.size(), name, seconds,
                             static_cast<double>(values.size()) / 1e6 / std::max(seconds, 1e-9), mib);
}

int Usage()
{
    std::cerr << "usage: mdfdump [--verbose] [--buffered] [--values N] [--scan] [--read CHANNEL] <file>\n";
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    bool verbose = false;
    std::uint64_t values = 0;
    bool scan = false;
    std::string read;
    mdf::OpenOptions options;
    std::string path;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--verbose" || arg == "-v") {
            verbose = true;
        } else if (arg == "--buffered") {
            options.ioMode = mdf::IoMode::Buffered;
        } else if (arg == "--scan") {
            scan = true;
        } else if (arg == "--read" && i + 1 < argc) {
            read = argv[++i];
        } else if (arg == "--values" && i + 1 < argc) {
            values = std::stoull(argv[++i]);
        } else if (arg.starts_with("-") || !path.empty()) {
            return Usage();
        } else {
            path = arg;
        }
    }
    if (path.empty()) {
        return Usage();
    }

    mdf::StreamLogger logger(std::cerr, verbose ? mdf::Severity::Info : mdf::Severity::Warning);
    options.logger = &logger;
    try {
        const auto file = mdf::File::Open(path, options);
        if (!read.empty()) {
            ReadOne(file, read);
        } else if (scan) {
            Scan(file);
        } else {
            Dump(file, verbose, values);
        }
        return EXIT_SUCCESS;
    } catch (const mdf::Error& e) {
        std::cerr << "mdfdump: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
