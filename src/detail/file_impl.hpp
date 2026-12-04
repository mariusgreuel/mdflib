//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#pragma once

#include <mdf/file.hpp>

#include "detail/data/block_cache.hpp"
#include "detail/data/unsorted_index.hpp"
#include "detail/io/file_source.hpp"
#include "detail/model/model.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>

namespace mdf::detail {

/// State behind a public mdf::File.
struct FileImpl
{
    std::unique_ptr<FileSource> source;
    model::File model;
    Logger* logger = nullptr;
    std::unique_ptr<BlockCache> cache; ///< decompressed data blocks, shared by all readers

    /// Record index of an unsorted data group, built on first use (thread-safe;
    /// a cancelled build is not cached).
    [[nodiscard]] std::shared_ptr<const UnsortedIndex> IndexFor(const model::DataGroup& dg,
                                                                const std::stop_token& stop) const;

private:
    struct IndexSlot
    {
        std::mutex mutex;
        std::shared_ptr<const UnsortedIndex> index;
    };
    mutable std::mutex m_indexMutex;
    mutable std::map<const model::DataGroup*, std::shared_ptr<IndexSlot>> m_indexes;
};

/// Opens the file, identifies the MDF version and parses all metadata.
[[nodiscard]] std::unique_ptr<FileImpl> OpenFile(const std::filesystem::path& path, const OpenOptions& options,
                                                 std::stop_token stop);

} // namespace mdf::detail
