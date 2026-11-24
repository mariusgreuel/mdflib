# Architecture

Status markers: **[done]** implemented and tested · **[planned]** designed, not implemented.
Rationale for the choices is in [decisions.md](decisions.md).

## 1. Layers

```
+-----------------------------------------------------------------+
| Public API (namespace mdf, include/mdf/*.hpp)                   |
|   File, DataGroup, ChannelGroup, Channel, Conversion,           |
|   SampleReader, Writer, Error, Logger                           |
+-----------------------------------------------------------------+
| Version-neutral model (mdf::detail::model)            [planned] |
+--------------------------+--------------------------------------+
| MDF3 parser/writer       | MDF4 parser/writer          [planned] |
| (detail::mdf3)           | (detail::mdf4, XML via pugixml)       |
+--------------------------+--------------------------------------+
| Data pipeline (detail::data): DT/DL/HL/DZ/SD/VLSD,    [planned] |
|   record decoding, unsorted index, LRU block cache              |
| Conversions (detail::conv) + formula evaluator        [planned] |
| Codecs (detail::codec): deflate, zstd, lz4, transpose [planned] |
+-----------------------------------------------------------------+
| Foundation                                                [done] |
|   FileSource (mmap / buffered / memory), ByteReader/Writer,     |
|   endian, bit fields, float16, Diagnostics, cancellation        |
+-----------------------------------------------------------------+
```

## 2. Repository layout

```
CMakeLists.txt            top-level build, options
CMakePresets.json         configure/build/test presets per platform
cmake/                    CompilerWarnings, Sanitizers, ThirdParty, Install,
                          mdflibConfig.cmake.in, version.hpp.in, toolchains/
external/                 git submodules (zlib-ng, zstd, lz4, pugixml, googletest)
include/mdf/              public headers only
src/                      public API implementation (*.cpp at top level)
src/detail/               internals, namespace mdf::detail
  io/                     FileSource implementations
  util/                   endian, byte reader/writer, float16, path, cancellation
  data/                   bit fields (later: data pipeline)
  diagnostics.hpp         logging front-end
tests/
  unit/                   tests of internals (link mdflib_obj directly)
  api/                    tests of the public API (link mdflib::mdflib)
  support/                test helpers (TempFile, ...)
  package/                consumer project for find_package(mdflib)
examples/                 mdfdump etc. (planned)
docs/                     this documentation
.github/workflows/ci.yml  CI matrix
```

## 3. Build targets

| Target | Kind | Purpose |
|---|---|---|
| `mdflib_obj` | OBJECT | All implementation sources, compiled once |
| `mdflib` / `mdflib::mdflib` | STATIC or SHARED | Public library = `mdflib_obj` + third-party objects |
| `mdf_zstd`, `mdf_lz4`, `mdf_pugixml` | OBJECT | Vendored sources, hidden visibility |
| `zlib-ng` | STATIC | From zlib-ng's own CMake, native API |
| `mdf_unit_tests` | executable | Internals; built with `MDF_STATIC_DEFINE` |
| `mdf_api_tests` | executable | Public API only |

`mdf_link_internals(<target> <scope>)` (cmake/ThirdParty.cmake) links all objects into a
target. It is needed because object libraries only contribute objects when linked directly.

Export macro: `MDF_API` from the generated `mdf/export.hpp`; `MDF_STATIC_DEFINE` for static
builds. Version: generated `mdf/version.hpp` (`mdf::version_*`, `mdf::library_version()`).

## 4. Public API

### Implemented [done]
- `mdf/error.hpp`: `enum class errc`, `mdf_category()`, `make_error_code`,
  `class Error : std::system_error` (with `file_offset()`), `class OperationCancelled`.
- `mdf/logger.hpp`: `Severity`, `LogContext{block_id, file_offset}`, abstract `Logger`
  (must be thread-safe), `null_logger()`, `StreamLogger(ostream&, min_severity)`.
- `mdf/types.hpp`: `IoMode {automatic, memory_mapped, buffered}`.
- `mdf/version.hpp`, `mdf/export.hpp` (generated), umbrella `mdf/mdf.hpp`.

### Planned [planned]
- `mdf::File::open(path, OpenOptions{logger, io_mode})` → move-only `File` (pimpl).
  `version()`, `header()` (start time as `time_point<system_clock, nanoseconds>`, author,
  comment, ...), `data_groups()`.
- `DataGroup::channel_groups()`; `ChannelGroup::channels()`, `sample_count()`, `master()`,
  `find(name)`, `sample_range(t_begin, t_end)` → `SampleRange` (binary search on the master
  channel; if the master is not monotonic, a linear scan is used and a warning logged).
- `Channel`: name, unit, comment, data type, channel type (fixed, VLSD, master, virtual
  master, sync, max-length, ...), bit count, `conversion()`, `has_invalidation()`.
- `Conversion`: kind, `apply(double)`, `to_text(raw)`.
- Reading: `read<T>(channel, SampleRange, std::stop_token)` → `std::vector<T>`,
  `read_into(channel, range, std::span<T>)`, `read_text(...)`, `read_raw_bytes(...)`, an
  optional invalid-value mask; `ValueKind {raw, physical, text}`.
- `SampleReader`: channel group + channel list + range + chunk size; `next(stop_token)`
  yields per-channel spans. All range reads are built on it.
- `mdf::Writer::create(path, WriterOptions{version, compression{algorithm, transpose, level},
  logger})`, builders for data groups, channel groups and channels, `write_samples(...)` and
  `append_record(...)`, and an explicit `finalize()`. The destructor finalizes too, but never
  throws; a failure there is only logged.

## 5. Foundation (implemented)

### 5.1 FileSource (`src/detail/io/`)
Interface: `size()`, `read(offset, span)` (copy), `view(offset, size, scratch)`, which is
zero-copy when mapped and otherwise fills `scratch`, plus `is_memory_mapped()` and `path()`.
Every access is range-checked (overflow-safe) and throws `errc::truncated_file` with the
offset. All implementations are thread-safe.

| Implementation | File | Notes |
|---|---|---|
| Memory-mapped | `mapped_file.cpp` | Win32 `CreateFileMappingW`/`MapViewOfFile`; POSIX `mmap(PROT_READ, MAP_PRIVATE)`. Empty files are not mapped. Handles closed after mapping. |
| Buffered | `buffered_file.cpp` | `std::ifstream` + mutex, reads in ≤1 GiB chunks |
| Memory | `file_source.cpp` | Owns a `std::vector<std::byte>`; used by tests and in-memory data |

`open_file_source(path, IoMode, Diagnostics)` selects the implementation (see D4).

### 5.2 Byte order (`src/detail/util/endian.hpp`)
`byteswap` (constexpr; compiler intrinsics at run time), `load<T>/store<T>(ptr, endian)` and the
`_le/_be` shorthands. All are memcpy-based, so unaligned access is safe. Block fields are always
little-endian. Channel values follow the channel's byte order.

### 5.3 ByteReader / ByteWriter (`byte_reader.hpp`, `byte_writer.hpp`)
- `ByteReader`: bounds-checked sequential little-endian reader over a span. It knows the
  absolute file offset of its data and throws `errc::format_error` at that offset on
  truncation. Supports `bytes(n)`, `chars(n)`, `skip`, `seek`.
- `ByteWriter`: appends to a `std::vector<std::byte>`. Supports `fixed_string`, `zeros`,
  `align(n)`, and `patch<T>(pos, v)` for links that are only known later.

### 5.4 Bit fields (`src/detail/data/bit_field.hpp`)
`BitLayout{byte_offset, bit_offset 0..7, bit_count 1..64, byte_order}` with `read_bits`,
`read_signed_bits`, `sign_extend` and `write_bits` (preserves neighbouring bits). See D7.
Performance-specialised bulk decoders follow in milestone 4.

### 5.5 Other
- `float16.hpp`: `half_to_double`, `double_to_half` (round-to-nearest-even, Inf/NaN preserved).
- `diagnostics.hpp`: `Diagnostics` wraps `Logger*` (never null) with `std::format` helpers
  `debug/info/warning/error(LogContext, fmt, args...)`. It formats only when a real logger is
  attached.
- `cancellation.hpp`: `throw_if_cancelled(std::stop_token)`.
- `path.hpp`: `path_to_utf8()` for messages (never throws on Windows).

## 6. Planned internals

1. **Block parsing.** MDF3 has fixed-layout blocks with 32-bit links. MDF4 blocks start with a
   generic header (`id`, `length`, `link_count`), followed by the links and the data.
   - Unknown block IDs, extra links and longer blocks (future versions) are tolerated: logged,
     then skipped using `length`.
   - Every link is bounds-checked, and link chains are checked for cycles with a visited set.
2. **Text/metadata.** MDF4 TX (UTF-8) and MD (XML, parsed lazily with pugixml; the raw XML stays
   available). MDF3 TX is converted from Latin-1/code page to UTF-8.
3. **Data pipeline.** A `DataStream` yields contiguous record bytes for a data group, whatever
   the storage: DT/DV, DL (equal-length or offset table), HL→DZ (inflate/zstd/lz4 plus
   un-transpose), SD/VLSD. Decompressed blocks are kept in a bounded LRU cache. A sample index
   is mapped to a block via the DL offsets, and only the blocks needed are decompressed.
4. **Unsorted files.** A one-time, cancellable scan builds a sparse index per record ID (block
   and offset every N records). Sample ranges can then be read without building a sorted copy.
5. **Conversions.**
   - MDF4 CC: identity, linear, rational, algebraic, value table with and without
     interpolation, value range, value→text, range→text, text→value, text→text, bitfield text.
     CC blocks can nest.
   - MDF3 CC: linear, polynomial, exponential, logarithmic, rational, formula, table with and
     without interpolation, text table, text range, date/time.
   - MDF3 formulas and MDF4 algebraic conversions share one small recursive-descent formula
     evaluator, compiled once per CC.
6. **Writer.** Builds the model first, then serialises it for the target version. Data goes in
   DT blocks, or in DL+DZ/HL blocks when compression is on (block size configurable, default
   4 MiB; transposition for fixed-length records). Links are patched once the data is written.
7. **Threading.** A `File` can be read from several threads at once through separate
   `SampleReader`s: the model is immutable after opening and the caches are locked. A `Writer`
   is single-threaded.
