//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

// mdfgen - writes a synthetic MDF 4 (or MDF 3.30) file with mdf::Writer (benchmarks,
// interoperability checks).
//
// Usage: mdfgen [--records N] [--compression none|deflate|zstd|lz4] [--no-transpose]
//               [--block-size BYTES] [--text] [--mdf3 | --version X.YY] [--columns] [--channels N] <file>
//
// Channel group "synthetic": time (float64 master, 1 ms raster), counter
// (uint32), sine (int16 with linear conversion), optional text (VLSD; with
// MDF 3 a fixed-length 16-byte string). --version selects the MDF version (3.00 .. 3.30,
// 4.00 .. 4.30); --mdf3 is short for --version 3.30. With --columns (MDF 4.20+) every
// channel but the master is stored in a channel group of its own (column-oriented
// storage, LD/DV/DI blocks). --channels N adds N uint32 channels c0..c(N-1)
// (benchmarks of wide groups).

#include <mdf/mdf.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iostream>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace {

int Usage()
{
    std::cerr << "usage: mdfgen [--records N] [--compression none|deflate|zstd|lz4] [--no-transpose]\n"
                 "              [--block-size BYTES] [--text] [--mdf3 | --version X.YY] [--columns]\n"
                 "              [--channels N] <file>\n";
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    std::uint64_t records = 1'000'000;
    mdf::WriterOptions options;
    bool text = false;
    std::size_t extra = 0;
    std::string path;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "--records" && has_value) {
            records = std::stoull(argv[++i]);
        } else if (arg == "--channels" && has_value) {
            extra = std::stoull(argv[++i]);
        } else if (arg == "--block-size" && has_value) {
            options.blockSize = std::stoull(argv[++i]);
        } else if (arg == "--compression" && has_value) {
            const std::string_view name = argv[++i];
            if (name == "none") {
                options.compression.algorithm = mdf::CompressionAlgorithm::None;
            } else if (name == "deflate") {
                options.compression.algorithm = mdf::CompressionAlgorithm::Deflate;
            } else if (name == "zstd") {
                options.compression.algorithm = mdf::CompressionAlgorithm::Zstd;
            } else if (name == "lz4") {
                options.compression.algorithm = mdf::CompressionAlgorithm::Lz4;
            } else {
                return Usage();
            }
        } else if (arg == "--no-transpose") {
            options.compression.transpose = false;
        } else if (arg == "--mdf3") {
            options.version = mdf::Version{330};
        } else if (arg == "--version" && has_value) {
            const std::string_view value = argv[++i]; // "4.20" or "420"
            std::string digits;
            for (const char c : value) {
                if (c != '.') {
                    digits += c;
                }
            }
            if (digits.size() != 3 || digits.find_first_not_of("0123456789") != std::string::npos) {
                return Usage();
            }
            options.version = mdf::Version{static_cast<std::uint16_t>(std::stoi(digits))};
        } else if (arg == "--columns") {
            options.layout = mdf::DataLayout::Column;
        } else if (arg == "--text") {
            text = true;
        } else if (arg.starts_with("-") || !path.empty()) {
            return Usage();
        } else {
            path = arg;
        }
    }
    if (path.empty()) {
        return Usage();
    }

    mdf::StreamLogger logger(std::cerr);
    options.logger = &logger;
    try {
        const auto start = std::chrono::steady_clock::now();
        auto writer = mdf::Writer::Create(path, options);
        writer.SetComment("synthetic data written by mdfgen");
        writer.SetAuthor("mdfgen");
        auto group = writer.AddChannelGroup("synthetic");
        const auto time = group.AddChannel(mdf::ChannelSpec::Time());
        const auto counter = group.AddChannel(mdf::ChannelSpec::Numeric("counter", mdf::DataType::UnsignedLe, 32));
        auto sine_spec = mdf::ChannelSpec::Numeric("sine", mdf::DataType::SignedLe, 16);
        sine_spec.conversion = mdf::ConversionSpec::Linear(0.0, 1.0 / 32767.0);
        const auto sine = group.AddChannel(sine_spec);
        const auto label = text ? group.AddChannel(mdf::ChannelSpec::Text("label", options.version && options.version->MajorNumber() == 3 ? 16U : 0U)) : 0;
        std::vector<std::size_t> extra_channels;
        for (std::size_t c = 0; c < extra; ++c) {
            extra_channels.push_back(group.AddChannel(
                mdf::ChannelSpec::Numeric(std::format("c{}", c), mdf::DataType::UnsignedLe, 32)));
        }

        for (std::uint64_t i = 0; i < records; ++i) {
            const double t = static_cast<double>(i) * 1e-3;
            group.SetValue(time, t);
            group.SetUnsigned(counter, i);
            group.SetValue(sine, 32767.0 * std::sin(2.0 * std::numbers::pi * t));
            if (text) {
                group.SetText(label, std::format("sample {}", i));
            }
            for (std::size_t c = 0; c < extra; ++c) {
                group.SetUnsigned(extra_channels[c], (i + c * 37) % 1000);
            }
            group.AppendRecord();
        }
        writer.Finalize();

        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const double mib = static_cast<double>(records) * (14.0 + 4.0 * static_cast<double>(extra)) / 1048576.0;
        std::cout << std::format("wrote {} records (MDF {}) to {}: {:.1f} MiB of records in {:.3f} s ({:.0f} MiB/s)\n",
                                 records, writer.Version().number, path, mib, seconds,
                                 mib / std::max(seconds, 1e-9));
        return EXIT_SUCCESS;
    } catch (const mdf::Error& e) {
        std::cerr << "mdfgen: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
