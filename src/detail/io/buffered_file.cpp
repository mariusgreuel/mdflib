// Buffered FileSource using only the C++ standard library (portable fallback
// when memory mapping is unavailable or not wanted).

#include "detail/io/file_source.hpp"

#include "detail/util/path.hpp"

#include <mdf/error.hpp>

#include <algorithm>
#include <cerrno>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <mutex>
#include <system_error>

namespace mdf::detail {

namespace {

/// The standard streams expose no error code. The C library underneath does
/// set errno on open failure on all supported platforms, so capture it if
/// present; otherwise report a generic mdf::errc::io_error (never invent one).
std::error_code stream_error(int saved_errno) noexcept
{
    if (saved_errno != 0) {
        return {saved_errno, std::generic_category()};
    }
    return errc::io_error;
}

class BufferedFile final : public FileSource
{
public:
    explicit BufferedFile(const std::filesystem::path& path) : FileSource(path)
    {
        std::error_code ec;
        const auto status = std::filesystem::status(path, ec);
        if (!ec && std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) {
            throw Error(std::make_error_code(std::errc::invalid_argument),
                        std::format("'{}' is not a regular file", path_to_utf8(path)));
        }

        errno = 0;
        stream_.open(path, std::ios::in | std::ios::binary);
        if (!stream_.is_open()) {
            throw Error(stream_error(errno), std::format("cannot open file '{}'", path_to_utf8(path)));
        }

        stream_.seekg(0, std::ios::end);
        const std::streamoff end = stream_.tellg();
        if (!stream_ || end < 0) {
            throw Error(errc::io_error, std::format("cannot determine size of '{}'", path_to_utf8(path)));
        }
        size_ = static_cast<std::uint64_t>(end);
    }

    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    void read(std::uint64_t offset, std::span<std::byte> dst) const override
    {
        check_range(offset, dst.size());
        if (dst.empty()) {
            return;
        }
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            throw Error(errc::unsupported_feature, "file offset not representable by std::streamoff", offset);
        }

        const std::scoped_lock lock(mutex_);
        stream_.clear();
        stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);

        // Read in chunks that are guaranteed to fit std::streamsize.
        constexpr std::size_t max_chunk = std::size_t{1} << 30U;
        std::size_t done = 0;
        while (stream_ && done < dst.size()) {
            const std::size_t chunk = std::min(dst.size() - done, max_chunk);
            stream_.read(reinterpret_cast<char*>(dst.data() + done), static_cast<std::streamsize>(chunk));
            done += static_cast<std::size_t>(stream_.gcount());
        }
        if (done != dst.size()) {
            // The file shrank after opening, or the read failed.
            throw Error(errc::io_error,
                        std::format("read of {} bytes from '{}' failed", dst.size(), path_to_utf8(path())), offset);
        }
    }

    [[nodiscard]] std::span<const std::byte> view(std::uint64_t offset, std::size_t count,
                                                  std::vector<std::byte>& scratch) const override
    {
        scratch.resize(count);
        read(offset, scratch);
        return scratch;
    }

    [[nodiscard]] bool is_memory_mapped() const noexcept override { return false; }

private:
    mutable std::mutex mutex_;
    mutable std::ifstream stream_;
    std::uint64_t size_ = 0;
};

} // namespace

std::unique_ptr<FileSource> open_buffered_file(const std::filesystem::path& path)
{
    return std::make_unique<BufferedFile>(path);
}

} // namespace mdf::detail
