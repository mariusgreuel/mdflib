#include "detail/io/file_source.hpp"

#include "detail/diagnostics.hpp"
#include "detail/util/path.hpp"

#include <mdf/error.hpp>

#include <cstring>
#include <format>

namespace mdf::detail {

void FileSource::check_range(std::uint64_t offset, std::uint64_t count) const
{
    const std::uint64_t file_size = size();
    if (offset > file_size || count > file_size - offset) {
        throw Error(errc::truncated_file,
                    std::format("read of {} bytes beyond end of '{}' (size {})", count, path_to_utf8(path_), file_size),
                    offset);
    }
}

namespace {

class MemorySource final : public FileSource
{
public:
    MemorySource(std::vector<std::byte> data, std::filesystem::path name)
        : FileSource(std::move(name)), data_(std::move(data))
    {}

    [[nodiscard]] std::uint64_t size() const noexcept override { return data_.size(); }

    void read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        check_range(offset, dst.size());
        if (!dst.empty()) {
            std::memcpy(dst.data(), data_.data() + offset, dst.size());
        }
    }

    [[nodiscard]] std::span<const std::byte> view(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& /*scratch*/) const override
    {
        check_range(offset, count);
        return std::span<const std::byte>(data_).subspan(static_cast<std::size_t>(offset), count);
    }

    [[nodiscard]] bool is_memory_mapped() const noexcept override { return true; }

private:
    std::vector<std::byte> data_;
};

} // namespace

std::unique_ptr<FileSource> make_memory_source(std::vector<std::byte> data, std::filesystem::path name)
{
    return std::make_unique<MemorySource>(std::move(data), std::move(name));
}

std::unique_ptr<FileSource> open_file_source(const std::filesystem::path& path, IoMode mode,
                                             const Diagnostics& diagnostics)
{
    switch (mode) {
    case IoMode::memory_mapped:
        return open_mapped_file(path);
    case IoMode::buffered:
        return open_buffered_file(path);
    case IoMode::automatic:
        break;
    }

    // 32-bit address spaces are too small to map large measurement files.
    if constexpr (sizeof(void*) >= 8) {
        if (memory_mapping_supported()) {
            try {
                return open_mapped_file(path);
            } catch (const Error& e) {
                diagnostics.info({}, "memory mapping failed, using buffered I/O: {}", e.what());
            }
        }
    }
    return open_buffered_file(path);
}

} // namespace mdf::detail
