# Architecture

Status markers: **[done]** implemented and tested · **[planned]** designed, not implemented.
Rationale for the choices is in [decisions.md](decisions.md).

## 1. Layers

```
+-----------------------------------------------------------------+
| Public API (namespace mdf, include/mdf/*.hpp)                   |
|   File, DataGroup, ChannelGroup, Channel, Conversion,  [done:   |
|   SourceInfo, Header, HistoryEntry, Error, Logger      metadata]|
|   SampleReader, Writer                                [planned] |
+-----------------------------------------------------------------+
| Version-neutral model (mdf::detail::model)               [done] |
+--------------------------+--------------------------------------+
| MDF3 parser/writer       | MDF4 parser: metadata          [done] |
| (detail::mdf3) [planned] | MDF4 writer                 [planned] |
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
src/                      error.cpp, logger.cpp, version.cpp
src/api/                  public handle classes (file, groups, channel, types)
src/detail/               internals, namespace mdf::detail
  io/                     FileSource implementations
  util/                   endian, byte reader/writer, float16, narrow_cast, path, cancellation
  data/                   bit fields (later: data pipeline)
  model/                  version-neutral model (model.hpp)
  mdf4/                   block reader, metadata parser
  id_block.*              64-byte ID block (MDF 3 and 4)
  file_impl.*             FileImpl + open_file(): version dispatch
  access.hpp              constructs public handles (private constructors)
  diagnostics.hpp         logging front-end
tests/
  unit/                   tests of internals (link mdflib_obj directly)
  api/                    tests of the public API (link mdflib::mdflib)
  support/                test helpers: TempFile, RecordingLogger, Mdf4Builder
  package/                consumer project for find_package(mdflib)
examples/mdfdump/         prints the structure and metadata of a file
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
- `mdf/types.hpp`: `IoMode`, `Version{number}` (`major_number()`/`minor_number()`; the names
  major/minor are avoided because glibc defines them as macros), and the enums `ChannelType`,
  `SyncType`, `DataType`, `ConversionType`, `SourceType`, `BusType`. The enums use the MDF 4
  numeric values, preserve unknown values, and each has a `to_string`.
- `mdf/file.hpp`: `OpenOptions{logger, io_mode}`,
  `File::open(path, options, std::stop_token)`, and a move-only `File` with: path, version,
  version string, program ID, finalized state and flags, `header()`, `history()`,
  `data_group(i)`/`data_groups()`, `find_channel(name)`.
  - `Header`: start time (`TimePoint` = `time_point<system_clock, nanoseconds>`), local-time
    flag, time zone and DST offsets, start angle and distance, comment (TX text and raw XML),
    author/department/project/subject, `property(name)`.
  - `HistoryEntry`: time, tool id/vendor/version, user name, comment.
- `mdf/data_group.hpp`:
  - `DataGroup`: comment, record ID size, `is_sorted()`, channel groups.
  - `ChannelGroup`: name, comment, record ID, `sample_count()`, flags, `is_variable_length()`,
    data/invalidation bytes, channels, `master()`, `find_channel()`, `source()`.
- `mdf/channel.hpp`:
  - `Channel`: name, `unit()` (falls back to the conversion's unit), comment, type, sync
    type, data type, `is_master()`, byte/bit offset, bit count, flags, invalidation bit,
    precision, value range, limits, `conversion()`, `source()`.
  - `SourceInfo`: name, path, comment, type, bus type, simulated.
- `mdf/conversion.hpp`: `Conversion`: type, name, unit, comment, precision, physical range,
  `values()`, `bit_masks()`, references (`reference_text(i)` / `reference_conversion(i)`),
  `formula()`, `inverse()`. These are the raw parameters; evaluation follows in milestone 4.

Handle design: `DataGroup`, `Channel`, etc. are copyable, non-owning views holding pointers
into the immutable model. They remain valid while the `File` (or a `File` it was moved into)
lives. Their constructors are private; `detail::Access` creates them. Collections are returned
as `std::vector` of handles, alongside count + index accessors that throw `errc::out_of_range`.

### Planned [planned]
- `ChannelGroup::sample_range(t_begin, t_end)` → `SampleRange` (binary search on the master
  channel; if the master is not monotonic, a linear scan is used and a warning logged).
- `Conversion::apply(double)`, `to_text(raw)`.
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

## 6. MDF4 metadata parsing (implemented)

- **Opening** (`detail/file_impl.cpp`): open the FileSource, parse the ID block, then dispatch
  on `id_ver`. 400–499 go to the MDF4 parser; above 430 a warning is logged. 300–399 are
  rejected as `unsupported_version` until milestone 7; anything else is `unsupported_version`.
  An unfinalized file (`UnFinMF `) is opened with a warning and its flags are exposed.
- **Blocks** (`detail/mdf4/block.*`): `Block::read` checks that the header fits in the file,
  starts with `##`, has `length ≥ 24 + 8·link_count`, and ends within the file. It returns the
  type, the links (missing ones read as NIL) and a data span (zero-copy when mapped).
- **Parser** (`detail/mdf4/parser.cpp`): HD (must be at 64), the FH chain, and DG → CG → CN.
  CC (recursive refs and inverse) and SI are deduplicated by file offset. TX/MD are read with
  pugixml: the `<TX>` text plus the raw XML. HD `<common_properties>` and the FH tool fields
  are extracted.
- **Error policy** (decision D12):
  - Mandatory structure (HD; the DG/CG/CN/FH chains: wrong type, outside the file, cycle, too
    few links, short data) throws.
  - Optional sub-blocks (TX/MD/CC/SI) are logged as warnings and treated as NIL. OS I/O errors
    and cancellation always propagate.
  - Extra links and unknown enum values are logged as warnings.
  - Unsupported features are reported once at `info` level.
- **Master selection**: master or virtual master; sync type time is preferred.
- **Cancellation**: checked for every block in every chain.

## 7. Planned internals

1. **MDF3 block parsing.** Fixed-layout blocks with 32-bit links, mapped into the same model.
2. **Text/metadata.** MDF4 is done. MDF3 TX still needs converting from Latin-1/code page to UTF-8.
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
