//
// Copyright (C) 2026 Marius Greuel
// SPDX-License-Identifier: MIT
//

#include "detail/codec/codec.hpp"

#include <mdf/error.hpp>

#include "detail/util/narrow.hpp"

#include <lz4frame.h>
#include <zlib-ng.h>
#include <zstd.h>

#include <cstring>
#include <format>
#include <limits>
#include <memory>

namespace mdf::detail {

namespace {

[[noreturn]] void Fail(std::string_view algorithm, std::string_view what)
{
    throw Error(errc::DecompressionError, std::format("{}: {}", algorithm, what));
}

std::size_t ToSize(std::uint64_t value, std::string_view algorithm)
{
    if (value > std::numeric_limits<std::size_t>::max()) {
        Fail(algorithm, "data too large for the address space");
    }
    return NarrowCast<std::size_t>(value);
}

void InflateZlib(std::span<const std::byte> in, std::span<std::byte> out)
{
    std::size_t out_size = out.size();
    std::size_t in_size = in.size();
    const int rc = zng_uncompress2(reinterpret_cast<std::uint8_t*>(out.data()), &out_size,
                                   reinterpret_cast<const std::uint8_t*>(in.data()), &in_size);
    if (rc != Z_OK) {
        Fail("deflate", rc == Z_BUF_ERROR ? "data exceeds the original length or is truncated"
                                          : std::format("corrupt data (zlib error {})", rc));
    }
    if (out_size != out.size()) {
        Fail("deflate", std::format("decompressed {} bytes, expected {}", out_size, out.size()));
    }
}

void DecompressZstd(std::span<const std::byte> in, std::span<std::byte> out)
{
    // ZSTD_decompress handles concatenated frames.
    const std::size_t n = ZSTD_decompress(out.data(), out.size(), in.data(), in.size());
    if (ZSTD_isError(n) != 0U) {
        Fail("zstd", ZSTD_getErrorName(n));
    }
    if (n != out.size()) {
        Fail("zstd", std::format("decompressed {} bytes, expected {}", n, out.size()));
    }
}

void DecompressLz4(std::span<const std::byte> in, std::span<std::byte> out)
{
    LZ4F_dctx* raw_ctx = nullptr;
    if (LZ4F_isError(LZ4F_createDecompressionContext(&raw_ctx, LZ4F_VERSION)) != 0U) {
        Fail("lz4", "cannot create decompression context");
    }
    const std::unique_ptr<LZ4F_dctx, decltype(&LZ4F_freeDecompressionContext)> ctx(raw_ctx,
                                                                                   &LZ4F_freeDecompressionContext);
    std::size_t in_pos = 0;
    std::size_t out_pos = 0;
    std::size_t hint = 1;
    // One or more frames; each LZ4F_decompress call consumes input and/or
    // produces output. hint == 0 marks the end of a frame.
    while (in_pos < in.size()) {
        std::size_t dst_size = out.size() - out_pos;
        std::size_t src_size = in.size() - in_pos;
        hint = LZ4F_decompress(ctx.get(), out.data() + out_pos, &dst_size, in.data() + in_pos, &src_size, nullptr);
        if (LZ4F_isError(hint) != 0U) {
            Fail("lz4", LZ4F_getErrorName(hint));
        }
        if (dst_size == 0 && src_size == 0) {
            Fail("lz4", "data exceeds the original length");
        }
        in_pos += src_size;
        out_pos += dst_size;
    }
    if (hint != 0) {
        Fail("lz4", "truncated frame");
    }
    if (out_pos != out.size()) {
        Fail("lz4", std::format("decompressed {} bytes, expected {}", out_pos, out.size()));
    }
}

} // namespace

void Transpose(std::span<const std::byte> in, std::span<std::byte> out, std::size_t columns) noexcept
{
    if (in.empty()) {
        return; // memcpy must not be called with a null pointer
    }
    if (columns <= 1 || in.size() < columns) {
        std::memcpy(out.data(), in.data(), in.size());
        return;
    }
    const std::size_t rows = in.size() / columns;
    for (std::size_t r = 0; r < rows; ++r) {
        const std::byte* src = in.data() + r * columns;
        for (std::size_t c = 0; c < columns; ++c) {
            out[c * rows + r] = src[c];
        }
    }
    const std::size_t done = rows * columns;
    std::memcpy(out.data() + done, in.data() + done, in.size() - done);
}

void Untranspose(std::span<const std::byte> in, std::span<std::byte> out, std::size_t columns) noexcept
{
    if (in.empty()) {
        return;
    }
    if (columns <= 1 || in.size() < columns) {
        std::memcpy(out.data(), in.data(), in.size());
        return;
    }
    const std::size_t rows = in.size() / columns;
    for (std::size_t c = 0; c < columns; ++c) {
        const std::byte* src = in.data() + c * rows;
        for (std::size_t r = 0; r < rows; ++r) {
            out[r * columns + c] = src[r];
        }
    }
    const std::size_t done = rows * columns;
    std::memcpy(out.data() + done, in.data() + done, in.size() - done);
}

std::vector<std::byte> Decompress(ZipType type, std::span<const std::byte> data, std::uint64_t original_size,
                                  std::uint32_t parameter)
{
    std::vector<std::byte> out(ToSize(original_size, "decompression"));
    std::vector<std::byte> transposed;
    const bool transpose = IsTransposed(type) && parameter > 1;
    std::span<std::byte> target = out;
    if (transpose) {
        transposed.resize(out.size());
        target = transposed;
    }

    switch (type) {
    case ZipType::Deflate:
    case ZipType::TransposedDeflate:
        InflateZlib(data, target);
        break;
    case ZipType::Zstd:
    case ZipType::TransposedZstd:
        DecompressZstd(data, target);
        break;
    case ZipType::Lz4:
    case ZipType::TransposedLz4:
        DecompressLz4(data, target);
        break;
    default:
        throw Error(errc::UnsupportedFeature,
                    std::format("compression type {} is not supported", static_cast<unsigned>(type)));
    }

    if (transpose) {
        Untranspose(transposed, out, parameter);
    }
    return out;
}

std::vector<std::byte> Compress(ZipType type, std::span<const std::byte> data, std::uint32_t parameter, int level)
{
    std::vector<std::byte> transposed;
    std::span<const std::byte> input = data;
    if (IsTransposed(type) && parameter > 1) {
        transposed.resize(data.size());
        Transpose(data, transposed, parameter);
        input = transposed;
    }

    std::vector<std::byte> out;
    switch (type) {
    case ZipType::Deflate:
    case ZipType::TransposedDeflate: {
        std::size_t size = zng_compressBound(input.size());
        out.resize(size);
        const int rc = zng_compress2(reinterpret_cast<std::uint8_t*>(out.data()), &size,
                                     reinterpret_cast<const std::uint8_t*>(input.data()), input.size(),
                                     level < 0 ? Z_DEFAULT_COMPRESSION : level);
        if (rc != Z_OK) {
            throw Error(errc::IoError, std::format("deflate compression failed (zlib error {})", rc));
        }
        out.resize(size);
        break;
    }
    case ZipType::Zstd:
    case ZipType::TransposedZstd: {
        out.resize(ZSTD_compressBound(input.size()));
        const std::size_t n =
            ZSTD_compress(out.data(), out.size(), input.data(), input.size(), level < 0 ? ZSTD_CLEVEL_DEFAULT : level);
        if (ZSTD_isError(n) != 0U) {
            throw Error(errc::IoError, std::format("zstd compression failed: {}", ZSTD_getErrorName(n)));
        }
        out.resize(n);
        break;
    }
    case ZipType::Lz4:
    case ZipType::TransposedLz4: {
        LZ4F_preferences_t prefs{};
        prefs.frameInfo.contentSize = input.size();
        prefs.compressionLevel = level < 0 ? 0 : level;
        out.resize(LZ4F_compressFrameBound(input.size(), &prefs));
        const std::size_t n = LZ4F_compressFrame(out.data(), out.size(), input.data(), input.size(), &prefs);
        if (LZ4F_isError(n) != 0U) {
            throw Error(errc::IoError, std::format("lz4 compression failed: {}", LZ4F_getErrorName(n)));
        }
        out.resize(n);
        break;
    }
    default:
        throw Error(errc::InvalidArgument,
                    std::format("compression type {} is not supported", static_cast<unsigned>(type)));
    }
    return out;
}

} // namespace mdf::detail
