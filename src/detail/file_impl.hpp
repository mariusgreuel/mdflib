#pragma once

#include <mdf/file.hpp>

#include "detail/data/block_cache.hpp"
#include "detail/io/file_source.hpp"
#include "detail/model/model.hpp"

#include <filesystem>
#include <memory>
#include <stop_token>

namespace mdf::detail {

/// State behind a public mdf::File.
struct FileImpl
{
    std::unique_ptr<FileSource> source;
    model::File model;
    Logger* logger = nullptr;
    std::unique_ptr<BlockCache> cache; ///< decompressed data blocks, shared by all readers
};

/// Opens the file, identifies the MDF version and parses all metadata.
[[nodiscard]] std::unique_ptr<FileImpl> OpenFile(const std::filesystem::path& path, const OpenOptions& options,
                                                 std::stop_token stop);

} // namespace mdf::detail
