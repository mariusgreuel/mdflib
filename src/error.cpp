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
        case errc::io_error:
            return "I/O error";
        case errc::not_an_mdf_file:
            return "not an MDF file";
        case errc::unsupported_version:
            return "unsupported MDF version";
        case errc::format_error:
            return "invalid MDF format";
        case errc::truncated_file:
            return "unexpected end of file";
        case errc::invalid_link:
            return "invalid block link";
        case errc::unsupported_feature:
            return "unsupported MDF feature";
        case errc::decompression_error:
            return "decompression failed";
        case errc::invalid_argument:
            return "invalid argument";
        case errc::out_of_range:
            return "out of range";
        case errc::operation_cancelled:
            return "operation cancelled";
        }
        return "unknown mdf error";
    }

    [[nodiscard]] std::error_condition default_error_condition(int value) const noexcept override
    {
        switch (static_cast<errc>(value)) {
        case errc::invalid_argument:
            return std::errc::invalid_argument;
        case errc::out_of_range:
            return std::errc::result_out_of_range;
        case errc::operation_cancelled:
            return std::errc::operation_canceled;
        case errc::io_error:
            return std::errc::io_error;
        default:
            return {value, *this};
        }
    }
};

} // namespace

const std::error_category& mdf_category() noexcept
{
    static const MdfErrorCategory category;
    return category;
}

Error::Error(std::error_code ec, const std::string& message) : std::system_error(ec, message) {}

Error::Error(std::error_code ec, const std::string& message, std::uint64_t file_offset)
    : std::system_error(ec, std::format("{} (at file offset 0x{:X})", message, file_offset)),
      file_offset_(file_offset), has_file_offset_(true)
{}

OperationCancelled::OperationCancelled() : Error(errc::operation_cancelled, "mdf") {}

} // namespace mdf
