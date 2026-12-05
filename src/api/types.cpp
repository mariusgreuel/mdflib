//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include <mdf/types.hpp>

namespace mdf {

std::string_view ToString(ChannelType value) noexcept
{
    switch (value) {
    case ChannelType::FixedLength:
        return "fixed_length";
    case ChannelType::VariableLength:
        return "variable_length";
    case ChannelType::Master:
        return "master";
    case ChannelType::VirtualMaster:
        return "virtual_master";
    case ChannelType::Synchronization:
        return "synchronization";
    case ChannelType::MaximumLength:
        return "maximum_length";
    case ChannelType::VirtualData:
        return "virtual_data";
    case ChannelType::VariableLengthSize:
        return "variable_length_size";
    }
    return "unknown";
}

std::string_view ToString(SyncType value) noexcept
{
    switch (value) {
    case SyncType::None:
        return "none";
    case SyncType::Time:
        return "time";
    case SyncType::Angle:
        return "angle";
    case SyncType::Distance:
        return "distance";
    case SyncType::Index:
        return "index";
    }
    return "unknown";
}

std::string_view ToString(DataType value) noexcept
{
    switch (value) {
    case DataType::UnsignedLe:
        return "unsigned_le";
    case DataType::UnsignedBe:
        return "unsigned_be";
    case DataType::SignedLe:
        return "signed_le";
    case DataType::SignedBe:
        return "signed_be";
    case DataType::FloatLe:
        return "float_le";
    case DataType::FloatBe:
        return "float_be";
    case DataType::StringLatin1:
        return "string_latin1";
    case DataType::StringUtf8:
        return "string_utf8";
    case DataType::StringUtf16Le:
        return "string_utf16_le";
    case DataType::StringUtf16Be:
        return "string_utf16_be";
    case DataType::ByteArray:
        return "byte_array";
    case DataType::MimeSample:
        return "mime_sample";
    case DataType::MimeStream:
        return "mime_stream";
    case DataType::CanOpenDate:
        return "canopen_date";
    case DataType::CanOpenTime:
        return "canopen_time";
    case DataType::ComplexLe:
        return "complex_le";
    case DataType::ComplexBe:
        return "complex_be";
    case DataType::StringBom:
        return "string_bom";
    }
    return "unknown";
}

std::string_view ToString(ConversionType value) noexcept
{
    switch (value) {
    case ConversionType::Identity:
        return "identity";
    case ConversionType::Linear:
        return "linear";
    case ConversionType::Rational:
        return "rational";
    case ConversionType::Algebraic:
        return "algebraic";
    case ConversionType::TableInterpolated:
        return "table_interpolated";
    case ConversionType::Table:
        return "table";
    case ConversionType::ValueRangeToValue:
        return "value_range_to_value";
    case ConversionType::ValueToText:
        return "value_to_text";
    case ConversionType::RangeToText:
        return "range_to_text";
    case ConversionType::TextToValue:
        return "text_to_value";
    case ConversionType::TextToText:
        return "text_to_text";
    case ConversionType::BitfieldText:
        return "bitfield_text";
    case ConversionType::Polynomial:
        return "polynomial";
    case ConversionType::Exponential:
        return "exponential";
    case ConversionType::Logarithmic:
        return "logarithmic";
    }
    return "unknown";
}

std::string_view ToString(SourceType value) noexcept
{
    switch (value) {
    case SourceType::Other:
        return "other";
    case SourceType::Ecu:
        return "ecu";
    case SourceType::Bus:
        return "bus";
    case SourceType::Io:
        return "io";
    case SourceType::Tool:
        return "tool";
    case SourceType::User:
        return "user";
    }
    return "unknown";
}

std::string_view ToString(BusType value) noexcept
{
    switch (value) {
    case BusType::None:
        return "none";
    case BusType::Other:
        return "other";
    case BusType::Can:
        return "can";
    case BusType::Lin:
        return "lin";
    case BusType::Most:
        return "most";
    case BusType::FlexRay:
        return "flexray";
    case BusType::KLine:
        return "k_line";
    case BusType::Ethernet:
        return "ethernet";
    case BusType::Usb:
        return "usb";
    }
    return "unknown";
}

std::string_view ToString(ArrayType value) noexcept
{
    switch (value) {
    case ArrayType::Array:
        return "array";
    case ArrayType::ScalingAxis:
        return "scaling_axis";
    case ArrayType::LookUp:
        return "look_up";
    case ArrayType::IntervalAxis:
        return "interval_axis";
    case ArrayType::ClassificationResult:
        return "classification_result";
    }
    return "unknown";
}

std::string_view ToString(ArrayStorage value) noexcept
{
    switch (value) {
    case ArrayStorage::CnTemplate:
        return "cn_template";
    case ArrayStorage::CgTemplate:
        return "cg_template";
    case ArrayStorage::DgTemplate:
        return "dg_template";
    case ArrayStorage::ChannelReferences:
        return "channel_references";
    }
    return "unknown";
}

} // namespace mdf
