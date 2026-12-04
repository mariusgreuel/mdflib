//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/error.hpp>

#include <format>

namespace mdf {

namespace {

class MdfErrorCategory final : public std::error_category
{
public:
    [[nodiscard]] const char* name() const noexcept override { return "mdf"; }

    [[nodiscard]] std::string message(int value) const override
    {
        switch (static_cast<errc>(value)) {
        case errc::IoError:
            return "I/O error";
        case errc::NotAnMdfFile:
            return "not an MDF file";
        case errc::UnsupportedVersion:
            return "unsupported MDF version";
        case errc::FormatError:
            return "invalid MDF format";
        case errc::TruncatedFile:
            return "unexpected end of file";
        case errc::InvalidLink:
            return "invalid block link";
        case errc::UnsupportedFeature:
            return "unsupported MDF feature";
        case errc::DecompressionError:
            return "decompression failed";
        case errc::InvalidArgument:
            return "invalid argument";
        case errc::OutOfRange:
            return "out of range";
        case errc::OperationCancelled:
            return "operation cancelled";
        }
        return "unknown mdf error";
    }

    [[nodiscard]] std::error_condition default_error_condition(int value) const noexcept override
    {
        switch (static_cast<errc>(value)) {
        case errc::InvalidArgument:
            return std::errc::invalid_argument;
        case errc::OutOfRange:
            return std::errc::result_out_of_range;
        case errc::OperationCancelled:
            return std::errc::operation_canceled;
        case errc::IoError:
            return std::errc::io_error;
        default:
            return {value, *this};
        }
    }
};

} // namespace

const std::error_category& MdfCategory() noexcept
{
    static const MdfErrorCategory category;
    return category;
}

Error::Error(std::error_code ec, const std::string& message) : std::system_error(ec, message) {}

Error::Error(std::error_code ec, const std::string& message, std::uint64_t file_offset)
    : std::system_error(ec, std::format("{} (at file offset 0x{:X})", message, file_offset)), m_fileOffset(file_offset),
      m_hasFileOffset(true)
{}

OperationCancelled::OperationCancelled() : Error(errc::OperationCancelled, "mdf") {}

} // namespace mdf
