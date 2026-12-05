# Decisions

Record of how the requirements in [mdflib-core-requirements.md](mdflib-core-requirements.md)
were interpreted and which design choices were made. Add new entries at the end of the
relevant section; do not silently change existing ones — mark them *superseded* instead.

## 1. Clarified requirements (agreed with the project owner)

| # | Topic | Decision |
|---|---|---|
| R1 | "Fallback to C++ standard library only" | Applies to **file I/O**: memory mapping (Win32 / POSIX) where available, otherwise buffered `std::ifstream`. Third-party libraries (zlib-ng, zstd, lz4, pugixml) are **always required**. |
| R2 | Writing scope (v1) | Create new **MDF 3.3** and **MDF 4.x** files, including **compressed** data (DZ/HL; Deflate, ZStd, LZ4, each with or without transposition). |
| R3 | Writing — out of scope for v1 | Streaming append / unfinalized files; modifying existing files. The design must not preclude adding them later. |
| R4 | Reading scope (v1) | Sorted **and unsorted** files. |
| R5 | Reading — deferred | Column storage (MDF 4.2+; implemented in milestone 10, D24), repair of unfinalized files, events (EV), attachments (AT), sample reduction (SR), bus logging. The parser must skip these gracefully and log what it skipped. |
| R6 | Third-party libraries | git submodules: zlib-ng, zstd, lz4, pugixml, googletest. |
| R7 | Cancellation token | `std::stop_token` (C++20). |
| R8 | Data access API | Range reads (into `std::vector` or caller-provided `std::span`; raw, physical or text values) **plus** chunked streaming over the same engine; several channels of one channel group can be read in one pass. |
| R9 | MDF4 output version | 4.10 by default; automatically raised to 4.30 if a 4.30 feature is used (ZStd/LZ4). Can be overridden. Selectable versions: 4.00, 4.10, 4.11, 4.20, 4.30, and MDF 3.00, 3.01, 3.10, 3.20, 3.30 (D21). |
| R10 | Build outputs / toolchains | Static and shared (`BUILD_SHARED_LIBS`), CMake install + package config. MSVC 2022+, GCC 13+, Clang 17+ / AppleClang 15+. |

## 2. Design decisions

### D1 — Version-neutral internal model
MDF3 and MDF4 parsers both produce one internal model (`mdf::detail::model`). The public API
wraps only that model, so it is identical for both versions (requirement: unified interface,
MDF3/MDF4 hidden in `detail`).

### D2 — Error handling
- Fatal errors throw `mdf::Error`, derived from `std::system_error`, carrying a
  `std::error_code` and optionally the file offset.
- OS errors keep their original code: `GetLastError()` → `std::system_category()`,
  POSIX syscalls `errno` → `std::system_category()`, C/C++ library `errno` →
  `std::generic_category()`. They are never translated into mdflib codes.
- mdflib's own failures use `mdf::errc` with `mdf::MdfCategory()`.
- `std::ifstream` provides no error code. On open failure the `errno` set by the C runtime is
  used if non-zero, otherwise `mdf::errc::IoError`. A short read always reports `IoError`.
- Cancellation throws `mdf::OperationCancelled` (`errc::OperationCancelled`).
- Non-fatal problems (unknown blocks, recoverable format violations, fallbacks) go to the
  `mdf::Logger` interface and never throw.

### D3 — Exported classes avoid STL members
Classes exported from the shared library hold no STL members (MSVC C4251). Example:
`mdf::Error` stores the offset as `uint64_t` + `bool`, not `std::optional`. Public classes
with state will use the pimpl idiom.

### D4 — File access
- `IoMode::Automatic` maps on 64-bit platforms and falls back to buffered I/O if mapping
  fails (logged at `info`). 32-bit builds use buffered I/O by default (address space).
- The whole file is mapped read-only; the OS pages it in on demand, so files larger than RAM
  work. Known limitation: if another process truncates a mapped file, access faults
  (SIGBUS / access violation). `IoMode::Buffered` is the documented workaround.

### D5 — Third-party integration
- zstd, lz4 and pugixml are compiled as CMake OBJECT libraries from their sources and become
  part of the mdflib binary.
- zlib-ng is built via its own CMake project as a static library using the **native `zng_*`
  API** (not zlib-compat), so it cannot clash with a system zlib in the consumer's process.
- All third-party code is built with hidden symbol visibility; zstd/lz4 visibility macros are
  set to empty. Linux shared builds also link with `--exclude-libs,ALL`. Verified on Windows:
  the DLL exports only mdflib symbols.
- A static mdflib cannot absorb the zlib-ng archive, so the install ships it and
  `mdflibConfig.cmake` defines the imported target `mdflib::zlibng_static`.
- XML library: pugixml (fast DOM, single source file). Deflate: zlib-ng (faster than zlib).

### D6 — Testability of internals
All implementation sources compile once into the OBJECT library `mdflib_obj`. The public
library and the internal unit tests both link those objects, so `mdf::detail` code is testable
even when mdflib is built as a DLL. A separate test target (`mdf_api_tests`) links only the
public `mdflib::mdflib`.

### D7 — Bit extraction semantics
Implemented exactly as ASAM MDF 4.3 §6.26.5.2: take `ceil((bit_offset + bit_count) / 8)`
bytes, reverse them for big-endian, shift right by `bit_offset`, mask. Values may span 9 bytes
(bit offset 7, 64 bits). MDF3 start bits are split into byte and bit offset
(`BitLayout::from_bit_position`) and decoded the same way.

### D8 — Compiler minimum raised to GCC 13 / Clang 17
GCC 12 lacks `std::format`, which mdflib uses for messages. (Supersedes the GCC 12+/Clang 16+
originally planned.)

### D9 — Dependency versions
Submodules are pinned to release tags at least two weeks old when chosen:
zlib-ng 2.3.3, zstd v1.5.7, lz4 v1.11.1, pugixml v1.16, googletest v1.18.0.
(zstd v1.6.0 was skipped because it had only just been released.)

### D10 — Strings
All public strings are UTF-8 `std::string`. MDF3 texts (Latin-1 / code page) are converted
to UTF-8 when read. Paths are `std::filesystem::path`.

### D11 — Time
Absolute times use `std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>`.

### D12 — Parser error policy (MDF4 metadata)
- **Fatal (throws `mdf::Error`):** broken mandatory structure. This covers the HD block, and in
  the DG/CG/CN/FH chains: a link outside the file, a link to the wrong block type, a cycle, too
  few links, or a data section shorter than the spec requires. Without these, the file's layout
  cannot be trusted.
- **Recoverable (warning, link treated as NIL):** a broken optional sub-block (TX, MD, CC, SI),
  invalid XML (the raw XML is kept), or a cyclic conversion reference.
- **Always propagated:** OS I/O errors and cancellation, even from optional blocks.
- **Tolerated:** extra links, longer data sections, unknown block types in optional links,
  unknown enum values, and versions 4.31–4.99 (warning). Version 5.00 or higher is rejected,
  because the major version signals an incompatible format.
- **Skipped features:** reported once per file at `info` level, e.g. compositions,
  attachments, events, channel hierarchy, sample reduction.

### D13 — Public handle classes
`DataGroup`, `ChannelGroup`, `Channel`, `Conversion`, `SourceInfo`, `Header` and `HistoryEntry`
are small copyable views (raw pointers into the immutable model), valid while their `File`
lives. This keeps them cheap and free of STL data members (D3). `File` owns its `FileImpl`
through a raw pointer (pimpl, move-only). Collections are returned as `std::vector` of handles.
Metadata sizes are small, so the copies are negligible.

### D14 — Comments and units
TX and MD blocks are both exposed as `text`: the TX content, or the `<TX>` element of the XML.
For MD blocks the raw XML is also available (`CommentXml()`). `Channel::Unit()` falls back to
the conversion's unit when the channel has no `cn_md_unit`, as the spec requires.

### D15 — Naming convention
Requested by the project owner after milestone 3, and applied to all existing code:
- **PascalCase:** types, functions and member functions, enum values.
- **camelCase:** data members. Private and protected data members get an `m_` prefix; public
  struct members get no prefix.
- **snake_case (unchanged):** local variables, parameters, namespaces, file names and
  namespace-scope constants. The request did not cover these.

The full table, with examples, is in [development.md](development.md#conventions). It is
encoded in `.clang-tidy` (`readability-identifier-naming`).

Exceptions:
- `mdf::errc` mirrors `std::errc`.
- `make_error_code` is an ADL customisation point.
- `std::error_category` overrides keep the standard's names.

Planned names follow the same rules. `ChannelGroup::sample_range` becomes `FindSampleRange`,
because `SampleRange` is the name of the result type.

### D16 — Formula syntax for algebraic conversions
The spec references the ASAM MCD-2 MC FORMULA syntax, a subset of the ASAM General Expression
Syntax. That syntax is not part of the specs in `docs/`, so `detail::Formula` implements the
C-like subset found in practice:
- **Variable:** `X` (also `x`, `X1`, `x1`).
- **Operators:** arithmetic, comparison, logical, and bitwise (`& | ^ ~ << >>`).
- **Functions:** `abs sqrt exp ln log log10 pow sin cos tan asin acos atan atan2 sinh cosh tanh floor
  ceil min max`.

Choices where tools differ:
- `^` is bitwise XOR, as in C; powers use `pow(a, b)`.
- `log` is base 10; `ln` is the natural logarithm.

An invalid formula is logged once, and its values evaluate to NaN.

### D17 — Data access API
- **Range reads on `Channel`:** `ReadRaw`, `ReadPhysical`, `ReadText`, `ReadBytes`,
  `ReadInvalid`, plus `...Into(span)` variants that fill caller-owned buffers.
  - Ranges are clipped to the samples present.
  - The value kind must fit the channel (e.g. no `ReadRaw` on strings). Otherwise
    `errc::InvalidArgument` is thrown.
  - Each call resolves the data blocks again; streaming is `SampleReader`'s job.
- **Raw values** are returned as `double`. Integers above 2^53 lose precision, so exact
  integer access goes through `ReadRawInto(span<int64_t/uint64_t>)`.
- **Physical values** are numbers. A conversion result that is a text or undefined yields NaN.
  `ReadText` returns the text form: strings, text-table results, or numbers in shortest
  round-trip form. An undefined result is an empty string.
- **`SampleReader`** streams several numeric channels of one channel group in chunks. Each
  record is decoded once, and memory is bounded by the chunk size. Spans stay valid until the
  next `Next()`.
- **`Conversion::Convert`** converts a single value, using floating-point range semantics,
  since a conversion may be shared between channels of different types. Channel reads use the
  channel's actual integer or float semantics.
- **Virtual channels:** the raw value is the sample index (MDF 4.3 cn_type 3/6).

### D18 — Robust data block handling
- Fragment sizes come from each block's header, never from `dl_offset` or `dl_equal_length`.
  This survives inconsistent DL metadata.
- NIL entries in a DL are skipped with a warning (unfinalized files).
- Empty data blocks are allowed.
- If the data holds fewer records than `cg_cycle_count`, the available records are read and a
  warning is logged.
- A VLSD offset or length outside the signal data throws `errc::FormatError`.

### D19 — Compressed data and the block cache
- **Where it plugs in:** a DZ block is a fragment of a `DataStream`, like a plain data block.
  It's resolved from its 24-byte DZ header only; nothing is decompressed when the stream opens.
- **Validation:**
  - DZ blocks are accepted directly or in DL chains. The spec requires an HL in front of DLs with
    DZ blocks, but a missing HL is tolerated.
  - Plain and DZ blocks may be mixed in one list.
  - `dz_org_block_type` must match the expected type (DT or SD).
- **Unsupported:** unknown HL flags, unknown zip types and custom compression (254) are rejected
  as `UnsupportedFeature`. The spec says readers must not process such lists.
- **Cache:** decompressed blocks go into one cache per `File`, shared by all readers. It is an
  LRU keyed by the DZ block's file offset, with a byte budget from
  `OpenOptions::blockCacheSize`, 64 MiB by default.
  - Sequential scans therefore decompress every block once.
  - Repeated range reads of the same region hit the cache.
  - The most recently used block is always kept.
  - Loads run outside the lock, so readers on several threads decompress in parallel.
- **Pinned views:** `DataStream::View` returns zero-copy spans into cached blocks and keeps them
  alive through `ViewBuffer::pin`. Eviction therefore never invalidates a span in use.
- **Validation of decompressed data:** the output must be exactly `dz_org_data_length` bytes;
  any mismatch, corruption or truncation is `errc::DecompressionError`, carrying the DZ block
  offset.

### D20 — MDF4 writer design
- **Streaming:** records are buffered per channel group and written as data blocks of
  `WriterOptions::blockSize` bytes (default 4 MiB). A record is never split across blocks.
  Metadata is written by `Finalize()`, children before parents, so every link is known when a
  block is written. Only the HD and ID blocks are patched afterwards. Memory is bounded by
  the block size per channel group and per VLSD channel.
- **Groups:** each channel group gets its own data group, so the output is always sorted.
  Groups may be written interleaved.
- **Finalization state:** the file is created as `UnFinMF `, with custom flag 0x0001 meaning
  "mdflib: metadata not written". Only a successful `Finalize()` writes `MDF     `.
  - The destructor finalizes, but never throws; errors are logged.
  - After an I/O error or cancellation the writer refuses further calls, and the destructor
    does not retry.
- **Compression:** applied per block. Record blocks are transposed by the record length if
  `Compression::transpose` is set. Signal data is never transposed.
  - A block whose compressed form plus 24 bytes is not smaller is stored plain, as the spec
    recommends.
  - Lists that contain DZ blocks get an HL block.
- **Version:** 4.10 by default; 4.30 if ZStd/LZ4 is used. An explicit version must be at least
  the one the compression needs: 4.10 for Deflate, 4.30 for ZStd/LZ4.
- **Values:** the writer stores raw values and never applies conversions.
  - Values persist between records ("sample and hold"), including VLSD values. Each record
    still gets its own copy of the VLSD value in the signal data, so offsets increase strictly.
  - Numbers are rounded to nearest and saturated to the channel's range.
  - Text is given as UTF-8 and converted to the channel's encoding. Fixed-length fields are
    truncated at a character boundary and NUL-padded.
- **Layout:** channels are byte-aligned in the order they are added. VLSD offsets are 64-bit.
  Invalidation bits are numbered in order.
- **Scope of v1:** no SI, AT or EV blocks; `ConversionSpec` has no nested scale conversions or
  bitfield text.

### D21 — MDF 3 reading and writing
- **One model:** the MDF 3 parser (`detail/mdf3/parser.*`) fills the same model as MDF 4, so the
  public API is identical. A few version-neutral model fields cover what MDF 4 has no field for:
  - `DataGroup::rawData`: the data link points to the records themselves (no block header).
  - `DataGroup::trailingRecordId`: "two record IDs", i.e. a UINT8 before and after each record.
  - `Channel::samplingRate`: an MDF 3 virtual time channel (0 bits). Its raw value is
    `index * sampling rate`, so exact integer reads (`ReadRawInto(int64/uint64)`) are rejected.
  - `Conversion::stepTable`: the MDF 3 table without interpolation picks the next lower key,
    while MDF 4 picks the nearest one.
- **Byte order:** the ID block's default byte order applies to all block fields (including the
  ID block's own integers) and to data types 0–3. Types 9–16 carry an explicit byte order. The
  model always stores the explicit MDF 4 data types. VAX floats (types 4–6) are reported once and
  cannot be decoded.
- **Text:** metadata texts are decoded from the ID block's code page: 0 and 1252 as Windows-1252,
  28591 as Latin-1, 65001 as UTF-8; others as Windows-1252, logged at `info`. String channels
  (type 7) are Latin-1 (`DataType::StringLatin1`), because the code page does not apply to them.
- **Names and comments:** the long name TX block wins over the 32-character short name. The
  comment is the TX comment, or the 128-character description if there is none. MDF 3 units
  are stored in the conversion, so `Channel::Unit()` falls back to it.
- **Start time:** the 3.20+ time stamp is "local time without DST" = UTC + UTC offset, converted
  to UTC with the offset exposed (DST offset 0). Without a time stamp the date/time strings
  are used and flagged as local time.
- **Conversions:** mapped to the MDF 4 layout where one exists, so `Values()` and the references
  read the same for both versions:
  - Text tables get a NIL default at the end; the default entry of a text range table moves
    from the front to the end. Range semantics are those of MDF 4.
  - Formula text becomes an algebraic conversion (`X1` is accepted).
  - Polynomial, exponential and logarithmic conversions have no MDF 4 counterpart. They are the
    new `ConversionType` values 128–130 (outside the MDF 4 range), with P1..P6/P7 as values. The
    polynomial applies P6 only to values above P6/2 − 1, as the spec describes.
  - The date/time conversions (132/133) turn 7/6-byte arrays into `CanOpenDate`/`CanOpenTime`
    channels with an identity conversion.
  - The number of parameters, not the UINT16 block size, determines how much of a CC block is
    read, because the block size overflows for large tables.
- **Other blocks:** CE becomes source information (DIM → ECU: name = ECU id, path =
  description; Vector CAN → bus CAN: name = message, path = sender). TR, SR, CD and PR blocks are
  reported once and skipped. Block sizes smaller than the spec minimum throw `FormatError`;
  fields added by later versions are read only when the block is long enough.
- **Writer (versions 3.00, 3.01, 3.10, 3.20, 3.30; originally 3.30 only):** shares the record
  building with MDF 4; only the output differs (`detail/mdf3/writer.cpp`). The version decides
  the version-dependent fields: big-endian data types need 3.10, the HD time stamp and time
  quality are written from 3.20 (before, files are limited to 2 GiB because LINKs are signed),
  the CG sample reduction link and the ID code page from 3.30.
  - Each data group's records must be one contiguous region, since MDF 3 has no data lists. The
    first group that flushes a block writes straight into the file. Other groups spool to
    temporary files next to the output (`<file>.~mdflib<N>.tmp`), which `Finalize()` appends
    before writing that group's metadata. So memory stays bounded, and a single group (the usual
    case) is written without copying. Temporary files are removed in every case.
  - Not available in MDF 3, and rejected with `InvalidArgument`: compression, VLSD, invalidation
    bits, float16, MIME/complex types, non-time masters, value-range-to-value and text-to-x
    conversions, text tables with a default, formulas over 255 characters, records over
    65,535 bytes, conversion blocks over 64 KiB.
  - Files are limited to 4 GiB and groups to 2^32 − 1 records (`UnsupportedFeature`, raised as
    soon as the limit is reached).
  - String channels are written as Latin-1, metadata as Windows-1252 (code page 1252 in the ID
    block). A unit without conversion is written as a 1:1 conversion, since only CC blocks hold
    units. A virtual time channel stores the factor of its linear conversion as the sampling rate.
  - Header properties other than author, department, project and subject cannot be stored and
    are logged at `info`. The group name is used as the CG comment if there is no comment.

### D22 — Unsorted data
- **Index instead of sorting:** a data group with several channel groups is read through
  `detail::UnsortedIndex`. One sequential scan identifies every record by its record ID and
  stores the stream position of every 1024th record per channel group: 8 bytes per 1024
  records. A range read starts at the nearest index entry and walks forward, skipping other
  groups' records. No sorted copy is made, and memory stays bounded for any file size.
- **Lifetime:** the index is built on first data access to the group, through
  `FileImpl::IndexFor`, and shared by all readers of the `File`. Readers of other data groups are
  not blocked. The build honours the read's `std::stop_token`; a cancelled build is not cached.
  `SampleReader` builds the index in its constructor, which has no stop token.
- **Sequential reads** keep a cursor (record index, position, and the buffered window), so
  consecutive chunks continue where the last one ended instead of starting at an index entry.
- **Record layout:** fixed-length records are the record ID (1, 2, 4 or 8 bytes, little-endian;
  MDF 3: 1 byte, optionally repeated after the record) plus the channel group's record bytes.
  VL records of VLSD/VLSC channel groups are record ID, UINT32 length, value.
- **VLSD channel groups:** a VLSD channel whose `cn_data` points to a VLSD channel group of the
  same data group takes the value of sample n from the n-th VL record (spec 6.14.4). The offset
  stored in the parent record is not used. This also works for unfinalized files whose offsets
  were never updated (`id_unfin_flags` bit 6).
- **Damaged data:** an unknown record ID or a truncated record ends the scan with a warning. Later
  bytes are ignored and the sample counts are clipped to the records found. An unsorted group
  without record IDs is a `FormatError`. If two channel groups share a record ID, the first
  one keeps it (warning).

### D23 — Time ranges and decoding performance
- **`ChannelGroup::FindSampleRange(begin, end)`** returns the samples whose physical master
  value lies in the half-open interval [begin, end). This matches `SampleRange`, and adjacent
  windows don't overlap.
  - **Monotonic master:** the master is assumed non-decreasing, and the range is found by
    binary search, O(log n) single-record reads. This works for sorted, unsorted and
    compressed groups, and for virtual masters.
  - **Detection:** a full monotonicity check would cost a full scan. Instead, every probe must
    lie between the values already seen on either side, and the first value must not exceed the
    last. A violation, or a NaN, switches to a linear scan with a warning. The result then spans
    from the first to the last sample in the interval, and may include samples outside it.
    A non-monotonic master that passes every probe is not detected; the result is then that
    of a binary search.
  - **Empty results:** `count` 0, with `first` at the insertion point.
  - **Errors:** NaN bounds, or no numeric master, are `InvalidArgument`.
- **Bulk decoding:** `ChannelDecoder::RawBulk` and `Converter::ToDoubleBulk` decode and convert
  a whole chunk per channel. The type dispatch moves out of the per-value loop.
  - Byte-aligned 8/16/32/64-bit integers and 32/64-bit floats are loaded directly, with a byte
    swap if needed. Other layouts use the generic bit extractor.
  - Identity and linear conversions run as plain loops.
  - They are used by `SampleReader` and by the numeric range reads (`ReadRaw`, `ReadPhysical`,
    `Read*Into`).
  - The writer stores byte-aligned values directly too.

### D24 — Data signals: logical groups, compositions and column storage
- **Logical groups** (remote masters, `cg_cg_master`): groups stay as they are in the file, so
  the DG/CG listing matches other tools. A group with a remote master links to its main group:
  - `ChannelGroup::MainGroup()` returns the main group. `Master()` falls back to the main
    group's master, and `FindSampleRange` searches through that master.
  - `SampleReader` accepts channels from every group of the logical group. Each group gets its
    own `GroupReader`; the chunks stay aligned because all groups have the same samples.
  - The sample count of every group is the smallest `cg_cycle_count` in the logical group, with
    a warning if they differ. A remote master link to a block that is not a CG, beyond EOF or
    into a cycle is `InvalidLink` when the file is opened; a link to the group itself is ignored.
- **Compositions** stay in the flat channel list of their group (`ChannelGroup::Channels()`), in
  depth-first order: a structure or array channel, then its members. `Channel::Parent()` and
  `Channel::Members()` give the tree. Code that only iterates channels keeps working, and every
  member reads like an ordinary channel.
- **Arrays** (CABLOCK; MDF 3 CDBLOCK): the array channel describes element 0. `Channel::Array()`
  returns an `ArrayInfo` (type, storage, flags, dimensions, fixed axes as physical values),
  `ElementCount()` the number of elements, and `Element(k)` / `Element({i, j, ...})` a handle for
  one element (row-major order, the last dimension varies fastest).
  - An element handle is a `Channel` with an element index (`ElementIndex()`). It reads, streams
    in a `SampleReader` and reports `ByteOffset()` / `InvalidationBitPosition()` like a channel.
    Its `Members()` carry the element, so the members of an array of structures are reached as
    `s.Element(k).Members()`.
  - CN template: the element offsets come from the spec 6.20 factors, for the inverse layout too.
    Nested CA blocks (array of arrays) append their dimensions.
  - CG template: element t is read from the records with ID `cg_record_id + t`; DG template from
    `ca_data[t]`. Each element has its own cycle count (`ca_cycle_count`). Template storage is
    only allowed for direct children of a channel group (spec); otherwise the array is ignored
    with a warning.
  - MDF 3 CD blocks map to `ArrayStorage::ChannelReferences`: `Element(k)` returns the
    referenced channel itself.
  - Axis, input, output and comparison quantities are resolved to channels where they exist;
    `AxisChannels()` exposes the axes. Dynamic array sizes use the maximum size (deferred).
- **Column storage** (LD/DV/DI): `DataStream::OpenColumns` turns an LD chain or a single DV
  block into two streams, values and invalidation bytes. `GroupReader` interleaves them into
  ordinary records per chunk, so decoders, `SampleReader` and range reads are unchanged.
  - NIL DI entries and lists without `ld_inval_data` read as all valid. A DV that is not a
    multiple of the record size is clipped with a warning; NIL `ld_data` entries, LD in an
    unsorted group, and DT blocks in an LD (or DV blocks in a DL) are `FormatError`.
  - The LD time/angle/distance values narrow `FindSampleRange` to one block before the binary
    search. Hints that are not non-decreasing are ignored.
  - GD blocks are followed when their version is 4.30 or older; newer guarded data is skipped
    with a warning.
- **Sized channels:** MLSD (`cn_type` 5) values are the first *n* bytes of the field, VLSC
  (`cn_type` 7) values the *n* bytes at the record's offset in the VD data (or the n-th record of
  a VLSC channel group). *n* is the rounded physical value of the size channel, which may live in
  another group of the logical group (`Channel::SizeChannel()`). Out-of-range sizes are clipped
  (MLSD) or give an empty value (VLSC), each with one warning per read.
- **Writer:** `WriterOptions::layout` / `AddChannelGroup(name, comment, DataLayout::Column)`.
  The main group holds the master and virtual channels; every other channel gets a DG/CG of its
  own with a remote master, sharing the acquisition name and comment. Data is LD → DV (+ DI only
  for blocks with invalid values, NIL otherwise), cut at the same records, with time hints if
  there is a time master, and DZ when compression pays off. Column layout requires MDF 4.20
  (the default version is raised to 4.20).
- **Deferred:** CL/CV/CU/DS (dynamic data), dynamic array sizes, sample reduction,
  synchronization channels, VAX floats, custom compression. The parser logs each once at
  `info` level.
