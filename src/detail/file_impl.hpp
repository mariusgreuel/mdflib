#pragma once

#include "detail/io/file_source.hpp"
#include "detail/model/model.hpp"

#include <mdf/file.hpp>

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
};

/// Opens the file, identifies the MDF version and parses all metadata.
[[nodiscard]] std::unique_ptr<FileImpl> open_file(const std::filesystem::path& path, const OpenOptions& options,
                                                  std::stop_token stop);

} // namespace mdf::detail
