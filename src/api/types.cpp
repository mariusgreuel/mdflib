#include <mdf/types.hpp>

namespace mdf {

std::string_view to_string(ChannelType value) noexcept
{
    switch (value) {
    case ChannelType::fixed_length:
        return "fixed_length";
    case ChannelType::variable_length:
        return "variable_length";
    case ChannelType::master:
        return "master";
    case ChannelType::virtual_master:
        return "virtual_master";
    case ChannelType::synchronization:
        return "synchronization";
    case ChannelType::maximum_length:
        return "maximum_length";
    case ChannelType::virtual_data:
        return "virtual_data";
    case ChannelType::variable_length_size:
        return "variable_length_size";
    }
    return "unknown";
}

std::string_view to_string(SyncType value) noexcept
{
    switch (value) {
    case SyncType::none:
        return "none";
    case SyncType::time:
        return "time";
    case SyncType::angle:
        return "angle";
    case SyncType::distance:
        return "distance";
    case SyncType::index:
        return "index";
    }
    return "unknown";
}

std::string_view to_string(DataType value) noexcept
{
    switch (value) {
    case DataType::unsigned_le:
        return "unsigned_le";
    case DataType::unsigned_be:
        return "unsigned_be";
    case DataType::signed_le:
        return "signed_le";
    case DataType::signed_be:
        return "signed_be";
    case DataType::float_le:
        return "float_le";
    case DataType::float_be:
        return "float_be";
    case DataType::string_latin1:
        return "string_latin1";
    case DataType::string_utf8:
        return "string_utf8";
    case DataType::string_utf16_le:
        return "string_utf16_le";
    case DataType::string_utf16_be:
        return "string_utf16_be";
    case DataType::byte_array:
        return "byte_array";
    case DataType::mime_sample:
        return "mime_sample";
    case DataType::mime_stream:
        return "mime_stream";
    case DataType::canopen_date:
        return "canopen_date";
    case DataType::canopen_time:
        return "canopen_time";
    case DataType::complex_le:
        return "complex_le";
    case DataType::complex_be:
        return "complex_be";
    case DataType::string_bom:
        return "string_bom";
    }
    return "unknown";
}

std::string_view to_string(ConversionType value) noexcept
{
    switch (value) {
    case ConversionType::identity:
        return "identity";
    case ConversionType::linear:
        return "linear";
    case ConversionType::rational:
        return "rational";
    case ConversionType::algebraic:
        return "algebraic";
    case ConversionType::table_interpolated:
        return "table_interpolated";
    case ConversionType::table:
        return "table";
    case ConversionType::value_range_to_value:
        return "value_range_to_value";
    case ConversionType::value_to_text:
        return "value_to_text";
    case ConversionType::range_to_text:
        return "range_to_text";
    case ConversionType::text_to_value:
        return "text_to_value";
    case ConversionType::text_to_text:
        return "text_to_text";
    case ConversionType::bitfield_text:
        return "bitfield_text";
    }
    return "unknown";
}

std::string_view to_string(SourceType value) noexcept
{
    switch (value) {
    case SourceType::other:
        return "other";
    case SourceType::ecu:
        return "ecu";
    case SourceType::bus:
        return "bus";
    case SourceType::io:
        return "io";
    case SourceType::tool:
        return "tool";
    case SourceType::user:
        return "user";
    }
    return "unknown";
}

std::string_view to_string(BusType value) noexcept
{
    switch (value) {
    case BusType::none:
        return "none";
    case BusType::other:
        return "other";
    case BusType::can:
        return "can";
    case BusType::lin:
        return "lin";
    case BusType::most:
        return "most";
    case BusType::flexray:
        return "flexray";
    case BusType::k_line:
        return "k_line";
    case BusType::ethernet:
        return "ethernet";
    case BusType::usb:
        return "usb";
    }
    return "unknown";
}

} // namespace mdf
