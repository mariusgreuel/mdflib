#include "detail/file_impl.hpp"

#include <mdf/error.hpp>

#include "detail/diagnostics.hpp"
#include "detail/id_block.hpp"
#include "detail/mdf3/parser.hpp"
#include "detail/mdf4/parser.hpp"
#include "detail/util/narrow.hpp"

#include <format>

namespace mdf::detail {

std::unique_ptr<FileImpl> OpenFile(const std::filesystem::path& path, const OpenOptions& options, std::stop_token stop)
{
    const Diagnostics diagnostics(options.logger);

    auto impl = std::make_unique<FileImpl>();
    impl->logger = options.logger;
    impl->cache = std::make_unique<BlockCache>(options.blockCacheSize);
    impl->source = OpenFileSource(path, options.ioMode, diagnostics);

    std::vector<std::byte> scratch;
    const std::size_t id_size =
        impl->source->Size() < id_block_size ? NarrowCast<std::size_t>(impl->source->Size()) : id_block_size;
    const IdBlock id = ParseIdBlock(impl->source->View(0, id_size, scratch));

    if (id.version >= 400 && id.version < 500) {
        impl->model = mdf4::Parse(*impl->source, id, diagnostics, std::move(stop));
    } else if (id.version >= 300 && id.version < 400) {
        impl->model = mdf3::Parse(*impl->source, id, diagnostics, std::move(stop));
    } else {
        throw Error(errc::UnsupportedVersion,
                    std::format("unsupported MDF version {} ('{}')", id.version, id.versionString));
    }
    return impl;
}

} // namespace mdf::detail
