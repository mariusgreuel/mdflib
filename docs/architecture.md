# Architecture

Status markers: **[done]** implemented and tested · **[planned]** designed, not implemented.
Rationale for the choices is in [decisions.md](decisions.md).

## 1. Layers

```
+-----------------------------------------------------------------+
| Public API (namespace mdf, include/mdf/*.hpp)                   |
|   File, DataGroup, ChannelGroup, Channel, Conversion,           |
|   SourceInfo, Header, HistoryEntry, SampleReader,               |
|   Error, Logger                                          [done] |
|   Writer, ChannelGroupWriter (MDF 4.x and 3.x)           [done] |
+-----------------------------------------------------------------+
| Version-neutral model (mdf::detail::model)               [done] |
+--------------------------+--------------------------------------+
| MDF3 parser, MDF3 output | MDF4 parser: metadata         [done] |
| (detail::mdf3)    [done] | Writer core + MDF4 output     [done] |
+--------------------------+--------------------------------------+
| Data pipeline (detail::data): DT/DL/SD, VLSD, HL/DZ,    [done] |
|   record decoding, LRU block cache, unsorted index       [done] |
| Conversions (detail::conv) + formula evaluator           [done] |
| Codecs (detail::codec): deflate, zstd, lz4, transpose    [done] |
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
  codec/                  Decompress/Compress (zlib-ng, zstd, lz4), transposition
  util/                   endian, byte reader/writer, float16, narrow_cast, path, text, cancellation
  data/                   bit fields, DataStream, BlockCache, ChannelDecoder, GroupReader, ChannelReader
  conv/                   Converter (CC evaluation), Formula
  model/                  version-neutral model (model.hpp)
  mdf3/                   MDF 3 parser, MDF 3 output of the writer
  mdf4/                   block reader, metadata parser, writer (core + MDF 4 output)
  id_block.*              64-byte ID block (MDF 3 and 4)
  file_impl.*             FileImpl + open_file(): version dispatch
  access.hpp              constructs public handles (private constructors)
  diagnostics.hpp         logging front-end
tests/
  unit/                   tests of internals (link mdflib_obj directly)
  api/                    tests of the public API (link mdflib::mdflib)
  integration/            tests with the reference files in tests/data (part of mdf_api_tests)
  data/                   reference MDF files written by other tools (README.md)
  support/                test helpers: TempFile, RecordingLogger, Mdf4Builder, Mdf3Builder
  package/                consumer project for find_package(mdflib)
examples/mdfdump/         prints the structure and metadata of a file
examples/mdfgen/          writes synthetic files (MDF 4 or 3)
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
builds. Version: generated `mdf/version.hpp` (`mdf::version_*`, `mdf::LibraryVersion()`).

## 4. Public API

### Implemented [done]
- `mdf/error.hpp`: `enum class errc`, `MdfCategory()`, `make_error_code`,
  `class Error : std::system_error` (with `FileOffset()`), `class OperationCancelled`.
- `mdf/logger.hpp`: `Severity`, `LogContext{blockId, fileOffset}`, abstract `Logger`
  (must be thread-safe), `NullLogger()`, `StreamLogger(ostream&, min_severity)`.
- `mdf/types.hpp`: `IoMode`, `Version{number}` (`MajorNumber()`/`MinorNumber()`; the names
  major/minor are avoided because glibc defines them as macros), and the enums `ChannelType`,
  `SyncType`, `DataType`, `ConversionType`, `SourceType`, `BusType`. The enums use the MDF 4
  numeric values, preserve unknown values, and each has a `ToString`.
- `mdf/file.hpp`: `OpenOptions{logger, ioMode, blockCacheSize}`,
  `File::Open(path, options, std::stop_token)`, and a move-only `File` with: path, version,
  version string, program ID, finalized state and flags, `Header()`, `History()`,
  `DataGroup(i)`/`DataGroups()`, `FindChannel(name)`.
  - `Header`: start time (`TimePoint` = `time_point<system_clock, nanoseconds>`), local-time
    flag, time zone and DST offsets, start angle and distance, comment (TX text and raw XML),
    author/department/project/subject, `Property(name)`.
  - `HistoryEntry`: time, tool id/vendor/version, user name, comment.
- `mdf/data_group.hpp`:
  - `DataGroup`: comment, record ID size, `IsSorted()`, channel groups.
  - `ChannelGroup`: name, comment, record ID, `SampleCount()`, flags, `IsVariableLength()`,
    data/invalidation bytes, channels, `Master()`, `FindChannel()`, `Source()`.
- `mdf/channel.hpp`:
  - `Channel`: name, `Unit()` (falls back to the conversion's unit), comment, type, sync
    type, data type, `Index()` (position in the channel group), `IsMaster()`, byte/bit
    offset, bit count, flags, invalidation bit, precision, value range, limits,
    `Conversion()`, `Source()`.
  - `SourceInfo`: name, path, comment, type, bus type, simulated.
- `mdf/conversion.hpp`: `Conversion`: type, name, unit, comment, precision, physical range,
  `Values()`, `BitMasks()`, references (`ReferenceText(i)` / `ReferenceConversion(i)`),
  `Formula()`, `Inverse()`, `Convert(double)` / `Convert(string_view)` → `ConvertedValue`
  (`std::variant<std::monostate, double, std::string>`).
- `mdf/types.hpp`: `SampleRange{first, count}` (clipped; the default is all samples).
- Data access on `Channel` (decision D17): `IsNumeric()`, `AvailableSampleCount()`, `ReadRaw`,
  `ReadPhysical`, `ReadText`, `ReadBytes`, `ReadInvalid`, `ReadRawInto(span<double|int64_t|uint64_t>)`,
  `ReadPhysicalInto(span<double>)`. Each takes `(SampleRange, std::stop_token)`.
- `mdf/sample_reader.hpp`: `SampleReader(group, channels, range, chunk_size)`, then
  `Next(stop)`, `Seek(range)` (continue with another range; call `Next()` afterwards),
  `ChunkFirstSample()`, `ChunkSampleCount()`, `Raw(i)`, `Physical(i)`, `Invalid(i)`.
  Numeric channels of one group only. Pimpl, move-only.

Handle design: `DataGroup`, `Channel`, etc. are copyable, non-owning views holding pointers
into the immutable model (and, for data access, the `FileImpl` and parent groups). They remain
valid while the `File` (or a `File` it was moved into) lives. Their constructors are private;
`detail::Access` creates them and exposes their internals to the implementation. Collections
are returned as `std::vector` of handles, alongside count + index accessors that throw
`errc::OutOfRange`. `DataGroup`, `ChannelGroup` and `Channel` compare equal (`==`) when they refer
to the same object of the same file (a `Channel` also to the same array element), e.g. to find
the group that `ChannelGroup::MainGroup()` returns.

### Time ranges [done]
- `ChannelGroup::FindSampleRange(begin, end)` → `SampleRange` of master values in [begin, end):
  binary search, or a linear scan (warning) if the probes show a non-monotonic master (D23).

Writer API (implemented, `mdf/writer.hpp`): `Writer::Create(path, WriterOptions{version,
compression, blockSize, programId, logger, stop})`, header setters, `AddChannelGroup()` →
`ChannelGroupWriter` with `AddChannel(ChannelSpec)`, `Set*` per channel, `AppendRecord()`, and
`Finalize()`. The destructor finalizes, but never throws. `Version{300}` .. `Version{330}` write MDF 3; `WriterOptions::version` lists the supported versions.

## 5. Foundation (implemented)

### 5.1 FileSource (`src/detail/io/`)
Interface: `Size()`, `Read(offset, span)` (copy), `View(offset, size, scratch)`, which is
zero-copy when mapped and otherwise fills `scratch`, plus `IsMemoryMapped()` and `Path()`.
Every access is range-checked (overflow-safe) and throws `errc::truncated_file` with the
offset. All implementations are thread-safe.

| Implementation | File | Notes |
|---|---|---|
| Memory-mapped | `mapped_file.cpp` | Win32 `CreateFileMappingW`/`MapViewOfFile`; POSIX `mmap(PROT_READ, MAP_PRIVATE)`. Empty files are not mapped. Handles closed after mapping. |
| Buffered | `buffered_file.cpp` | `std::ifstream` + mutex, reads in ≤1 GiB chunks |
| Memory | `file_source.cpp` | Owns a `std::vector<std::byte>`; used by tests and in-memory data |

`OpenFileSource(path, IoMode, Diagnostics)` selects the implementation (see D4).

### 5.2 Byte order (`src/detail/util/endian.hpp`)
`ByteSwap` (constexpr; compiler intrinsics at run time), `Load<T>/Store<T>(ptr, endian)` and the
`Le/Be` shorthands. All are memcpy-based, so unaligned access is safe. Block fields are always
little-endian. Channel values follow the channel's byte order.

### 5.3 ByteReader / ByteWriter (`byte_reader.hpp`, `byte_writer.hpp`)
- `ByteReader`: bounds-checked sequential little-endian reader over a span. It knows the
  absolute file offset of its data and throws `errc::format_error` at that offset on
  truncation. Supports `Bytes(n)`, `Chars(n)`, `Skip`, `Seek`.
- `ByteWriter`: appends to a `std::vector<std::byte>`. Supports `FixedString`, `Zeros`,
  `Align(n)`, and `Patch<T>(pos, v)` for links that are only known later.

### 5.4 Bit fields (`src/detail/data/bit_field.hpp`)
`BitLayout{byteOffset, bitOffset 0..7, bitCount 1..64, byteOrder}` with `ReadBits`,
`ReadSignedBits`, `SignExtend` and `WriteBits` (preserves neighbouring bits). See D7.
Bulk decoding with fast paths for byte-aligned values is in `ChannelDecoder::RawBulk` (D23).

### 5.5 Other
- `float16.hpp`: `HalfToDouble`, `DoubleToHalf` (round-to-nearest-even, Inf/NaN preserved).
- `diagnostics.hpp`: `Diagnostics` wraps `Logger*` (never null) with `std::format` helpers
  `Debug/Info/Warning/Error(LogContext, fmt, args...)`. It formats only when a real logger is
  attached.
- `cancellation.hpp`: `ThrowIfCancelled(std::stop_token)`.
- `path.hpp`: `PathToUtf8()` for messages (never throws on Windows).

## 6. MDF4 metadata parsing (implemented)

- **Opening** (`detail/file_impl.cpp`): open the FileSource, parse the ID block, then dispatch
  on `id_ver`. 400–499 go to the MDF4 parser (above 430 a warning is logged), 300–399 to the
  MDF3 parser (section 6a); anything else is `UnsupportedVersion`.
  An unfinalized file (`UnFinMF `) is opened with a warning and its flags are exposed.
- **Blocks** (`detail/mdf4/block.*`): `Block::Read` checks that the header fits in the file,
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

## 6a. MDF3 parsing (implemented)

`detail/mdf3/parser.cpp`, mapping rules in decision D21.
- **Blocks:** CHAR[2] type + UINT16 size, 32-bit links. Fields use the ID block's default byte
  order (`ByteReader` takes a `std::endian`). The size must reach the spec minimum. Fields added
  in later versions (HD time stamp 3.20, CG SR link 3.30, CN long name / display name /
  additional byte offset) are read only if the block is long enough. CC blocks are read by
  parameter count.
- **Chains:** HD → DG → CG → CN with cycle detection. CC and CE are deduplicated by offset. TX
  texts and fixed CHAR fields are decoded from the code page.
- **Data:** `DataGroup::rawData`. `GroupReader` opens the region with `OpenRawData`: the sum of
  record size × count over the channel groups, clipped to the file. The record size includes the
  trailing record ID (`DataGroup::RecordSize`).
- Same error policy as MDF4 (D12).

## 7. Data access (implemented)

```
Channel::Read* / SampleReader
   └─ ChannelReader (detail/data/channel_reader.*)       one per call / per reader
        ├─ GroupReader  (group_reader.*)  records of a DG, chunked, count clipped
        │    ├─ UnsortedIndex (unsorted_index.*) unsorted DGs: sparse positions per CG, per File
        │    └─ DataStream (data_stream.*) [GD→] DT | DZ | [HL→]DL→(DT|DZ)… → fragments,
        │         │                       or LD→(DV|DZ)…+(DI|DZ)… → value + invalidation streams
        │         ├─ codec (detail/codec/codec.*) inflate / zstd / lz4 + un-transpose
        │         └─ BlockCache (block_cache.*) per File, LRU by DZ offset, byte budget
        ├─ ChannelDecoder (channel_decoder.*) value class, BitLayout, field bytes, invalidation
        ├─ Converter (detail/conv/converter.*) CC evaluation; Formula (formula.*) for cc_type 3
        ├─ SignalData (group_reader.*)    VLSD: SD/DZ blocks (UINT32 len, bytes) or a VLSD CG;
        │                                  VLSC: VD blocks (no length) or a VLSC CG
        └─ SizeReader (channel_reader.*)  MLSD/VLSC size channel, maybe in another CG
```

- **DataStream** reads only block headers (`Block::ReadHeader`), so huge DT blocks are never
  copied. Fragment sizes come from the block headers (D18). DZ fragments are decompressed on
  first access, through the file's `BlockCache` (D19). `View(offset, size, ViewBuffer&)` gives a
  zero-copy span when the range lies inside one fragment: into the mapping, or into a cached
  decompressed block pinned by the `ViewBuffer`. Ranges crossing fragments are copied.
- **Chunking:** `RecordsPerChunk` keeps chunks of `Channel::Read*` around 4 MiB of records.
  `SampleReader` uses its own chunk size (default 65,536 records).
- **Value classes:** Unsigned, Signed, Float (16/32/64 bit), Index (virtual channels: raw value
  = sample index, times the sampling rate of an MDF 3 virtual time channel), Text (Latin-1,
  UTF-8, UTF-16 LE/BE, BOM → UTF-8 via `util/text.*`), Bytes.
  A VLSD channel holds a little-endian offset into the signal data.
- **Conversion range semantics** follow the channel: `[min, max]` for integers, `[min, max)` for
  floats. Nested scale conversions are limited to depth 16, which also stops cycles.
- **Unsorted data groups** (decision D22): `FileImpl::IndexFor` builds an `UnsortedIndex` on
  first use, with one cancellable scan, and caches it per data group. `GroupReader::Records`
  gathers a chunk's records (record IDs included, so the decoders are unchanged) from the
  nearest index entry, or from its cursor. VLSD channel groups are read as the n-th VL record
  of sample n.
- **Column storage** (decision D24): `DataStream::OpenColumns` resolves an LD chain (or a single
  DV block) into a value and an invalidation stream with the same block cuts; `GroupReader`
  interleaves them into ordinary records per chunk. LD time/angle/distance values are kept as
  block hints for `FindSampleRange`.
- **Logical groups and compositions** (D24): `model::ResolveReferences` (`detail/model/resolve.*`)
  runs after parsing. It resolves remote masters (`mainDg`/`mainCg`, `sampleLimit`), size
  channels, array axes and quantities, and MDF 3 CD references. Structure members are
  channels of the flat group list (`parent`, `members`, `array`); array elements are channel
  handles with an element index. `ResolveElement`
  turns an element index into a byte/bit offset shift and, for CG/DG templates, a
  `RecordSelector` (record ID or data link and cycle count) for `GroupReader`.
- **Not supported yet:** custom compression (254) is `errc::UnsupportedFeature` when read.
  Logged once at `info` level when parsing, and skipped: channel lists, variants, unions and
  data streams (CL/CV/CU/DS), dynamic array sizes (the maximum size is used), sample reduction
  (SR), channel attachments, VAX floating-point channels (MDF 3).

## 8. Threading

A `File` can be read from several threads at once. The model is immutable after opening, and
every read creates its own decoder state. The block cache and the unsorted index cache are
locked. `GroupReader`, `SampleReader` and `Writer` are single-threaded objects.

## 9. Writer (implemented)

`detail/mdf4/writer.*` (decisions D20, D21):
- `WriterImpl` owns the `FileSink`, the header data and the groups. `WriterGroup` lays out the
  record, holds the current values and builds each record. `BlockStream` buffers records or
  signal data up to `blockSize`.
- **MDF 4 output:** DT/SD blocks (DZ if compressed and smaller), DL lists and an HL block for
  compressed lists. Metadata is written by `Finalize()`, then the HD and ID blocks are patched.
- **MDF 3 output** (`detail/mdf3/writer.cpp`): the same record building. Data is one contiguous
  region per data group: the first stream to flush writes into the file, the others spool to
  `SpoolFile`s that `Finalize()` copies in. Metadata is MDF 3 blocks without alignment, and the
  file is limited to 4 GiB.
- **Column output** (D24): `StartColumns` splits the group into a main column (master and
  virtual channels) and one column per other channel. `AppendColumns` copies each record's fields
  into the columns, and `ColumnStream` cuts DV/DI blocks at the same records and writes the LD
  block (sample offsets, time hints, zip info for 4.30) in `Finalize()`.
