#pragma once

namespace mdf {

/// How a file is accessed for reading.
enum class IoMode
{
    automatic,     ///< Memory-map on 64-bit platforms, buffered I/O otherwise or on failure
    memory_mapped, ///< Always memory-map; fail if not possible
    buffered,      ///< Buffered I/O via the C++ standard library only
};

} // namespace mdf
