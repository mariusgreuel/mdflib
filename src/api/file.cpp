#include "detail/access.hpp"
#include "detail/file_impl.hpp"

#include <mdf/error.hpp>
#include <mdf/file.hpp>

#include <format>
#include <utility>

namespace mdf {

namespace {

TimePoint to_time_point(std::int64_t ns) noexcept
{
    return TimePoint(std::chrono::nanoseconds(ns));
}

std::optional<std::chrono::minutes> to_minutes(const std::optional<std::int16_t>& m) noexcept
{
    return m ? std::optional<std::chrono::minutes>(std::chrono::minutes(*m)) : std::nullopt;
}

std::string_view find_property(const detail::model::Header& h, std::string_view name) noexcept
{
    for (const auto& [key, value] : h.properties) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

} // namespace

// --- Header -------------------------------------------------------------------

TimePoint Header::start_time() const noexcept { return to_time_point(h_->start_time_ns); }
bool Header::is_local_time() const noexcept { return h_->local_time; }
std::optional<std::chrono::minutes> Header::timezone_offset() const noexcept { return to_minutes(h_->tz_offset_min); }
std::optional<std::chrono::minutes> Header::dst_offset() const noexcept { return to_minutes(h_->dst_offset_min); }
std::uint8_t Header::time_quality_class() const noexcept { return h_->time_class; }
std::optional<double> Header::start_angle() const noexcept { return h_->start_angle_rad; }
std::optional<double> Header::start_distance() const noexcept { return h_->start_distance_m; }
std::string_view Header::comment() const noexcept { return h_->comment.text; }
std::string_view Header::comment_xml() const noexcept { return h_->comment.xml; }
std::string_view Header::author() const noexcept { return find_property(*h_, "author"); }
std::string_view Header::department() const noexcept { return find_property(*h_, "department"); }
std::string_view Header::project() const noexcept { return find_property(*h_, "project"); }
std::string_view Header::subject() const noexcept { return find_property(*h_, "subject"); }

std::optional<std::string_view> Header::property(std::string_view name) const noexcept
{
    for (const auto& [key, value] : h_->properties) {
        if (key == name) {
            return std::string_view(value);
        }
    }
    return std::nullopt;
}

// --- HistoryEntry -------------------------------------------------------------

TimePoint HistoryEntry::time() const noexcept { return to_time_point(e_->time_ns); }
bool HistoryEntry::is_local_time() const noexcept { return e_->local_time; }
std::optional<std::chrono::minutes> HistoryEntry::timezone_offset() const noexcept { return to_minutes(e_->tz_offset_min); }
std::optional<std::chrono::minutes> HistoryEntry::dst_offset() const noexcept { return to_minutes(e_->dst_offset_min); }
std::string_view HistoryEntry::comment() const noexcept { return e_->comment.text; }
std::string_view HistoryEntry::comment_xml() const noexcept { return e_->comment.xml; }
std::string_view HistoryEntry::tool_id() const noexcept { return e_->tool_id; }
std::string_view HistoryEntry::tool_vendor() const noexcept { return e_->tool_vendor; }
std::string_view HistoryEntry::tool_version() const noexcept { return e_->tool_version; }
std::string_view HistoryEntry::user_name() const noexcept { return e_->user_name; }

// --- File ---------------------------------------------------------------------

File File::open(const std::filesystem::path& path, const OpenOptions& options, std::stop_token stop)
{
    return File(detail::open_file(path, options, std::move(stop)).release());
}

File::File(File&& other) noexcept : impl_(std::exchange(other.impl_, nullptr)) {}

File& File::operator=(File&& other) noexcept
{
    if (this != &other) {
        delete impl_;
        impl_ = std::exchange(other.impl_, nullptr);
    }
    return *this;
}

File::~File()
{
    delete impl_;
}

const std::filesystem::path& File::path() const noexcept { return impl_->source->path(); }
Version File::version() const noexcept { return impl_->model.version; }
std::string_view File::version_string() const noexcept { return impl_->model.version_string; }
std::string_view File::program_id() const noexcept { return impl_->model.program_id; }
bool File::is_finalized() const noexcept { return impl_->model.finalized; }
std::uint16_t File::unfinalized_flags() const noexcept { return impl_->model.unfinalized_flags; }
std::uint16_t File::custom_unfinalized_flags() const noexcept { return impl_->model.custom_unfinalized_flags; }

Header File::header() const noexcept
{
    return detail::Access::make<Header>(&impl_->model.header);
}

std::vector<HistoryEntry> File::history() const
{
    std::vector<HistoryEntry> result;
    result.reserve(impl_->model.history.size());
    for (const auto& e : impl_->model.history) {
        result.push_back(detail::Access::make<HistoryEntry>(&e));
    }
    return result;
}

std::size_t File::data_group_count() const noexcept
{
    return impl_->model.data_groups.size();
}

DataGroup File::data_group(std::size_t index) const
{
    const auto& groups = impl_->model.data_groups;
    if (index >= groups.size()) {
        throw Error(errc::out_of_range,
                    std::format("data group index {} out of range (count {})", index, groups.size()));
    }
    return detail::Access::make<DataGroup>(&impl_->model, &groups[index]);
}

std::vector<DataGroup> File::data_groups() const
{
    std::vector<DataGroup> result;
    result.reserve(impl_->model.data_groups.size());
    for (const auto& dg : impl_->model.data_groups) {
        result.push_back(detail::Access::make<DataGroup>(&impl_->model, &dg));
    }
    return result;
}

std::optional<Channel> File::find_channel(std::string_view name) const noexcept
{
    for (const auto& dg : impl_->model.data_groups) {
        for (const auto& cg : dg.channel_groups) {
            for (const auto& ch : cg.channels) {
                if (ch.name == name) {
                    return detail::Access::make<Channel>(&impl_->model, &ch);
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace mdf
