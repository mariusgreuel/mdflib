//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/file_impl.hpp"

#include <mdf/error.hpp>

#include "detail/data/group_reader.hpp"
#include "detail/diagnostics.hpp"
#include "detail/id_block.hpp"
#include "detail/mdf3/parser.hpp"
#include "detail/mdf4/parser.hpp"
#include "detail/util/narrow.hpp"

#include <format>

namespace mdf::detail {

std::shared_ptr<const UnsortedIndex> FileImpl::IndexFor(const model::DataGroup& dg, const std::stop_token& stop) const
{
    std::shared_ptr<IndexSlot> slot;
    {
        const std::lock_guard lock(m_indexMutex);
        auto& entry = m_indexes[&dg];
        if (!entry) {
            entry = std::make_shared<IndexSlot>();
        }
        slot = entry;
    }
    const std::lock_guard lock(slot->mutex);
    if (!slot->index) {
        const Diagnostics diagnostics(logger);
        DataStream data = dg.rawData ? OpenRawData(*source, dg, diagnostics)
                                     : DataStream::Open(*source, dg.dataLink, "DT", cache.get(), diagnostics, stop);
        slot->index = std::make_shared<const UnsortedIndex>(UnsortedIndex::Build(std::move(data), dg, diagnostics, stop));
    }
    return slot->index;
}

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
