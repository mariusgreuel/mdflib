// mdfdump - prints the structure and metadata of an MDF file.
//
// Usage: mdfdump [--verbose] [--buffered] <file>
//   --verbose   also print info-level diagnostics and per-channel details
//   --buffered  use buffered I/O instead of memory mapping

#include <mdf/mdf.hpp>

#include <chrono>
#include <cstdlib>
#include <format>
#include <iostream>
#include <string>
#include <string_view>

namespace {

std::string format_time(mdf::TimePoint tp)
{
    using namespace std::chrono;
    const auto day = floor<days>(tp);
    const year_month_day ymd{day};
    const hh_mm_ss hms{tp - day};
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:09}", static_cast<int>(ymd.year()),
                       static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()), hms.hours().count(),
                       hms.minutes().count(), hms.seconds().count(), hms.subseconds().count());
}

std::string format_offsets(const std::optional<std::chrono::minutes>& tz, const std::optional<std::chrono::minutes>& dst)
{
    if (!tz) {
        return {};
    }
    return std::format(" (tz {:+} min, dst {:+} min)", tz->count(), dst ? dst->count() : 0);
}

void print_conversion(const mdf::Conversion& cc, std::string_view indent)
{
    std::cout << std::format("{}conversion: {}", indent, mdf::to_string(cc.type()));
    if (!cc.name().empty()) {
        std::cout << std::format(" '{}'", cc.name());
    }
    if (cc.type() == mdf::ConversionType::algebraic) {
        std::cout << std::format(" {}", cc.formula());
    }
    if (!cc.values().empty()) {
        std::cout << " values=[";
        for (std::size_t i = 0; i < cc.values().size(); ++i) {
            std::cout << (i != 0 ? ", " : "") << cc.values()[i];
        }
        std::cout << "]";
    }
    std::cout << '\n';
    for (std::size_t i = 0; i < cc.reference_count(); ++i) {
        if (const auto text = cc.reference_text(i)) {
            std::cout << std::format("{}  ref[{}] = \"{}\"\n", indent, i, *text);
        } else if (const auto nested = cc.reference_conversion(i)) {
            std::cout << std::format("{}  ref[{}] = conversion {}\n", indent, i, mdf::to_string(nested->type()));
        }
    }
}

void print_channel(std::size_t index, const mdf::Channel& ch, bool verbose)
{
    std::cout << std::format("      [{:3}] {:<32} {:<10} {:<15} {:<14} byte {:>5} bit {} bits {:>3}{}\n", index,
                             ch.name(), ch.unit().empty() ? "-" : ch.unit(), mdf::to_string(ch.type()),
                             mdf::to_string(ch.data_type()), ch.byte_offset(), ch.bit_offset(), ch.bit_count(),
                             ch.is_master() ? std::format("  master ({})", mdf::to_string(ch.sync_type())) : "");
    if (!verbose) {
        return;
    }
    if (!ch.comment().empty()) {
        std::cout << std::format("            comment: {}\n", ch.comment());
    }
    if (ch.has_invalidation_bit()) {
        std::cout << std::format("            invalidation bit: {}\n", ch.invalidation_bit_position());
    }
    if (const auto src = ch.source()) {
        std::cout << std::format("            source: {} ({}, {})\n", src->name(), mdf::to_string(src->type()),
                                 mdf::to_string(src->bus_type()));
    }
    if (const auto cc = ch.conversion()) {
        print_conversion(*cc, "            ");
    }
}

void dump(const mdf::File& file, bool verbose)
{
    std::cout << std::format("File:     {}\n", file.path().string());
    std::cout << std::format("Version:  {} ({}), program '{}'{}\n", file.version_string(), file.version().number,
                             file.program_id(),
                             file.is_finalized() ? ""
                                                 : std::format(", NOT finalized (0x{:04X}/0x{:04X})",
                                                               file.unfinalized_flags(),
                                                               file.custom_unfinalized_flags()));

    const auto h = file.header();
    std::cout << std::format("Start:    {} {}{}\n", format_time(h.start_time()), h.is_local_time() ? "local" : "UTC",
                             format_offsets(h.timezone_offset(), h.dst_offset()));
    for (const auto& [label, value] :
         {std::pair{"Author", h.author()}, std::pair{"Department", h.department()}, std::pair{"Project", h.project()},
          std::pair{"Subject", h.subject()}, std::pair{"Comment", h.comment()}}) {
        if (!value.empty()) {
            std::cout << std::format("{:<12}{}\n", std::string(label) + ":", value);
        }
    }

    const auto history = file.history();
    if (!history.empty()) {
        std::cout << "History:\n";
        for (const auto& e : history) {
            std::cout << std::format("  {} {} {} ({}) {}\n", format_time(e.time()), e.tool_id(), e.tool_version(),
                                     e.tool_vendor(), e.comment());
        }
    }

    const auto groups = file.data_groups();
    for (std::size_t d = 0; d < groups.size(); ++d) {
        const auto& dg = groups[d];
        std::cout << std::format("DG {}: record ID size {}, {}{}\n", d, dg.record_id_size(),
                                 dg.is_sorted() ? "sorted" : "unsorted",
                                 dg.comment().empty() ? "" : std::format(", '{}'", dg.comment()));
        const auto cgs = dg.channel_groups();
        for (std::size_t c = 0; c < cgs.size(); ++c) {
            const auto& cg = cgs[c];
            std::cout << std::format("  CG {}: '{}' record ID {}, {} samples, {} data bytes, {} invalidation bytes{}\n",
                                     c, cg.name(), cg.record_id(), cg.sample_count(), cg.data_bytes(),
                                     cg.invalidation_bytes(), cg.is_variable_length() ? ", variable length" : "");
            const auto channels = cg.channels();
            for (std::size_t i = 0; i < channels.size(); ++i) {
                print_channel(i, channels[i], verbose);
            }
        }
    }
}

int usage()
{
    std::cerr << "usage: mdfdump [--verbose] [--buffered] <file>\n";
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    bool verbose = false;
    mdf::OpenOptions options;
    std::string path;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--verbose" || arg == "-v") {
            verbose = true;
        } else if (arg == "--buffered") {
            options.io_mode = mdf::IoMode::buffered;
        } else if (arg.starts_with("-") || !path.empty()) {
            return usage();
        } else {
            path = arg;
        }
    }
    if (path.empty()) {
        return usage();
    }

    mdf::StreamLogger logger(std::cerr, verbose ? mdf::Severity::info : mdf::Severity::warning);
    options.logger = &logger;
    try {
        const auto file = mdf::File::open(path, options);
        dump(file, verbose);
        return EXIT_SUCCESS;
    } catch (const mdf::Error& e) {
        std::cerr << "mdfdump: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
