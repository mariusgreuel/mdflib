# Roadmap

Each milestone ends with a commit (the table names it by hash or, for the latest, by subject), all tests passing on the local toolchains, and this file
updated (status, commit, notes). Acceptance criteria are written so a reviewer can verify them.

| # | Milestone | Status |
|---|---|---|---|
| 1 | Scaffolding | done |
| 2 | Foundation: I/O, byte order, bit fields, errors, logging | done |
| 3 | MDF4 parser → model → public metadata API, `mdfdump` | done |
| 4 | MDF4 data: DT/DL/SD/VLSD, invalidation, range + streaming reads, conversions | done |
| 5 | Compression: DZ/HL decode (all zip types), LRU cache | done |
| 6 | MDF4 writer (uncompressed, then compressed), round-trip tests | done |
| 7 | MDF3 parser, data, conversions, MDF3 writer | done |
| 8 | Unsorted data (both versions) | done |
| 9 | Time-range selection, performance tuning, benchmarks, docs (README, Doxygen) | done | "Add time ranges, bulk decoding and usage docs" |
| 10 | Data signals: column storage (LD/DV/DI), remote masters, MLSD, VLSC, compositions | done |

---

## 1 — Scaffolding (done)

Delivered: CMake project, presets, warning and sanitizer modules, submodules, export header,
install and package config, GoogleTest setup, CI workflow, README.

Acceptance (verified):
- [x] Configure, build and test with `windows-msvc-debug`, `-release` and `-shared-debug`
- [x] `cmake --install` followed by the `tests/package` consumer works, static and shared (Windows)
- [x] The shared DLL exports only mdflib symbols (`dumpbin /exports`)
- [x] Each third-party library builds and passes a compress/parse round-trip test

## 2 — Foundation (done)

Delivered: `mdf::Error`/`errc`, `Logger`/`StreamLogger`, `Diagnostics`, the `FileSource`
variants (mapped, buffered, memory), endian helpers, `ByteReader`/`ByteWriter`, bit fields,
float16, cancellation helper. 57 tests.

Acceptance (verified):
- [x] Bit extraction reproduces both spec examples: 16182 (LE) and 12087 (BE), MDF 4.3 figures 45/46
- [x] Bit read and write match a bit-by-bit reference for every offset (0..7), width (1..64)
      and byte order; writes leave neighbouring bits unchanged
- [x] float16: all 65,536 values round-trip; ties round to even; overflow gives Inf
- [x] A missing file reports the OS error code (it compares equal to `std::errc::no_such_file_or_directory`)
      in every IoMode
- [x] FileSource: range checks (including overflow), empty files, concurrent reads from 8 threads
- [x] Tests pass on MSVC (static and shared), GCC 15 (WSL) and GCC 15 with ASan/UBSan

Not yet verified (no CI run so far): Clang, macOS, s390x big-endian.

## 3 — MDF4 parser and metadata API (done)

Delivered:
- `detail::mdf4::Block` (generic block reader), `ParseIdBlock`, `detail::mdf4::Parse`
  producing `detail::model::File`.
- Public `File`, `Header`, `HistoryEntry`, `DataGroup`, `ChannelGroup`, `Channel`,
  `Conversion`, `SourceInfo`, plus enum `ToString`.
- `examples/mdfdump`.
- Test helper `tests/support/mdf4_builder.hpp` and 34 new tests (91 in total).

Scope:
- Read the ID block (`MDF     ` / `UnFinMF `; version number and string) and the HD block.
- Follow the DG → CG → CN → CC/SI/TX/MD chains into the version-neutral model.
- Handle the generic block header. Skip unknown blocks and extra links, and log a warning
  for each.
- Validate every link and detect cycles.
- Public `File`, `DataGroup`, `ChannelGroup`, `Channel` with their metadata (names, units,
  comments, data types, bit layout, conversion summary).
- `examples/mdfdump`: prints the structure of a file.

Acceptance (verified):
- [x] Hand-built MDF4 files (`Mdf4Builder`) parse into the expected model: HD with XML
      properties, FH, DG/CG/CN, shared CC/SI (each parsed once), nested CC, VLSD channel group,
      master selection (time preferred)
- [x] Unknown block type, extra links, longer data section, future version (4.50/4.99): file
      opens, warnings are logged, no exception is thrown
- [x] Broken optional blocks (TX/MD/CC/SI link outside the file, wrong type, invalid XML,
      conversion cycle): logged as warnings, treated as NIL
- [x] Link beyond EOF, link cycle (DG, CN), wrong block type, too few links, truncated data,
      missing HD: well-defined `mdf::Error` (`InvalidLink` / `FormatError` /
      `TruncatedFile`) with the file offset
- [x] A non-MDF or empty file gives `errc::not_an_mdf_file`; MDF 3.30 and 5.00 give
      `UnsupportedVersion`
- [x] Cancellation during parsing throws `OperationCancelled`
- [x] Tests pass on MSVC (static, shared, release), GCC 15, and GCC 15 with ASan/UBSan
- [x] `mdfdump` lists the two real MDF4 files in `_old/mdflib_v0/tests/` (4.00 and 4.10,
      written by other tools) without warnings, also under ASan
- [x] Install and package consumer work with the new headers (static and shared, Windows)

Notes:
- Channel compositions (CA/CL/CV/CU/DS), attachments, events, channel hierarchy, sample
  reduction and remote masters are recognised but skipped. Each is reported once at `info`
  level, and component channels are not listed.
- Not yet verified (no CI run so far): Clang, macOS, s390x big-endian.

## 4 — MDF4 data (done)

Delivered:
- `detail::DataStream`: DT/SD blocks and DL chains resolved into fragments; zero-copy views when
  memory-mapped; `Block::ReadHeader` so large data blocks are never copied.
- `detail::ChannelDecoder`: integers of 1–64 bits at any bit offset (LE/BE), float16/32/64,
  fixed-length strings (Latin-1, UTF-8, UTF-16 LE/BE, BOM), byte arrays/MIME/CANopen/complex
  (raw bytes), VLSD via SD blocks, virtual master/data channels, invalidation bits, record IDs.
- `detail::Converter`: all 12 CC types with nested scale conversions (depth-limited), plus
  `detail::Formula`, a C-like subset of the ASAM formula syntax (decision D16).
- `detail::GroupReader`: chunked record access, sample count clipped to the records present.
- Public API (decision D17):
  - `Channel::AvailableSampleCount`, `ReadRaw`, `ReadPhysical`, `ReadText`, `ReadBytes`,
    `ReadInvalid`, `ReadRawInto` (double / int64 / uint64) and `ReadPhysicalInto`.
  - `Conversion::Convert`, `SampleRange`, `ConvertedValue`, `mdf::SampleReader`.
- `mdfdump --values N` (print samples) and `--scan` (stream everything, report throughput).
- `tests/data/`: the five reference files from `_old/mdflib_v0/tests` (see its README).
- 57 new tests (148 in total).

Scope:
- Record layout and decoding for every data type: integers, floats incl. float16, strings
  (UTF-8, UTF-16 LE/BE, Latin-1), byte arrays, MIME types.
- Invalidation bits.
- Data storage: DT, DL, SD, and VLSD channel groups. VLSD *channel groups* belong to unsorted
  data, so they move to milestone 8.
- `SampleReader` and range reads; raw, physical and text values.
- All MDF4 conversions, plus the formula evaluator.

Acceptance (verified):
- [x] Every conversion type gives the expected result for vectors derived from the spec, including
      nested scale conversions, NIL links (undefined), integer vs. float range semantics, the
      tie rule of the table without interpolation, bitfield text assembly, and cyclic references
- [x] Sample ranges at block boundaries are correct: DL with an offset table whose blocks cut
      through records, equal-length DL, chained DLs, empty blocks and NIL entries; VLSD values
      over a DL of two SD blocks
- [x] Cancellation during reads and in `SampleReader::Next` throws `OperationCancelled`
- [x] Memory stays bounded when streaming a large generated file. A 4 GiB file (268M records,
      3 channels; generated by a scratch script, not committed) was streamed with
      `mdfdump --scan` in release mode:

      | Mode | Peak private memory | Throughput |
      |---|---|---|
      | Memory-mapped | 12 MiB | 321 MiB/s |
      | Buffered | 5 MiB (9 MiB working set) | 149 MiB/s |

      The mapped mode's 2 GiB working set consists of file pages the OS can reclaim.
- [x] Reference files: `compare_sincos_410` matches sin/cos(2πt) within one quantization step
      (including the INT8 overflow in the file); `compare_mdf_400` has the expected linear
      sequences, and every one of its 23 channels is readable
- [x] Tests pass on MSVC (static, shared, release), GCC 15, and GCC 15 with ASan/UBSan;
      clang-tidy naming check is clean

Notes:
  milestone 5), unsorted data groups and VLSD channel groups (milestone 8), column storage
  (LD/DV/DI), MLSD and VLSC channels.
- Performance has not been tuned yet (milestone 9). Decoding goes through the generic bit
  extractor for every value.
## 5 — Compression (done)

Delivered:
- `detail/codec`: `Decompress` / `Compress` for Deflate (zlib-ng, zlib format), ZStd frames and
  LZ4 frames, plus `Transpose` / `Untranspose` (MDF 4.3 6.37.2). Compression is in place for the
  writer (milestone 6) and the tests.
- `DataStream` handles DZ blocks, used directly or inside DL chains preceded by an HL block. DZ
  blocks can also hold VLSD signal data. Plain and DZ blocks may be mixed in one list.
- `detail::BlockCache`: thread-safe LRU of decompressed blocks shared by all readers of a file.
  The budget is set with `OpenOptions::blockCacheSize` (default 64 MiB; 0 disables caching).
  Views pin cached blocks (`ViewBuffer`), so eviction never invalidates data in use (decision D19).
- 31 new tests (179 in total).

Acceptance (verified):
- [x] DZ zip types 0–5 decode correctly:
  - Round trip for each type over 0 / 1 / 1000 / 70000 records.
  - Data produced by the libraries directly decodes too: a zlib stream from `zng_compress`
    (also transposed), and concatenated ZStd and LZ4 frames.
  - The transposition example worked through in the spec (8 bytes, 3 columns) gives the
    expected result.
  - A file with HL → DL → [transposed Deflate, plain DT, ZStd, transposed LZ4] reads correctly,
    with `SampleReader` chunks crossing block boundaries.
- [x] HL/DZ random access decompresses only the blocks it needs: reading 2 samples from block 3
      gives exactly 1 cache miss; reading the same block again gives a hit; a range over blocks
      0–2 decompresses only the two compressed blocks among them
- [x] Corrupt compressed data gives `errc::DecompressionError` with the DZ block's file offset.
      Wrong original length and truncated data are detected for every zip type.
- [x] Invalid structure is reported:
  - Unknown HL flags or zip type (including custom compression, 254) → `UnsupportedFeature`.
  - A DZ replacing the wrong block type, or an HL not pointing to a DL → `InvalidLink`.
  - `dz_data_length` larger than the block → `FormatError`.
- [x] Memory stays bounded. A 4 GiB file (268M records, 1024 transposed-Deflate DZ blocks under
      an HL, 33 MiB on disk; generated by a scratch script) was streamed with `mdfdump --scan`
      in release mode:

      | Mode | Peak private memory | Throughput |
      |---|---|---|
      | Memory-mapped | 76 MiB | 227 MiB/s |
      | Buffered | 76 MiB | 254 MiB/s |

      The 76 MiB is the 64 MiB cache budget plus reader buffers.
- [x] Tests pass on MSVC (static, shared, release), GCC 15, and GCC 15 with ASan/UBSan.
      UBSan found a `memcpy(nullptr, …, 0)` in the transposition, now fixed. The clang-tidy naming
      check is clean.

Not yet verified: interoperability with DZ files written by other tools. No such file is
available; a file written by e.g. asammdf or CANape would close this gap.
## 6 — MDF4 writer (done)

Delivered:
- Public `mdf::Writer`, `ChannelGroupWriter`, `WriterOptions`, `Compression`, `ChannelSpec` and
  `ConversionSpec` (`include/mdf/writer.hpp`, decision D20).
- `detail::WriterImpl` / `WriterGroup` / `BlockStream` (`src/detail/mdf4/writer.*`) and
  `detail::FileSink` (`src/detail/io/file_sink.*`).
- Text encoding from UTF-8 into Latin-1, UTF-16 LE/BE and BOM form (`util/text`).
- `examples/mdfgen` writes synthetic files, for benchmarks and interoperability checks.
- 25 new tests (204 in total).

Acceptance (verified):
- [x] Round trip for every data type × compression setting (none, Deflate, Deflate without
      transposition, ZStd, LZ4). Covered:
      - Integers of 8/12/16/64 bits LE/BE, including int64 min and uint64 > 2^63.
      - float16/32/64.
      - Fixed-length Latin-1/UTF-8/UTF-16 BE strings, and VLSD UTF-8/UTF-16 LE strings
        (sample and hold).
      - Fixed and VLSD byte arrays, a virtual channel, and invalidation bits.

      Each is read back as raw, physical, text, bytes and invalid flags. The 997-byte block size
      forces DL/HL lists for both records and signal data.
- [x] Conversions round-trip: linear, rational, algebraic, both table types, range→value,
      value→text, range→text, text→value, text→text
- [x] Default output version 4.10; ZStd/LZ4 → 4.30. An explicit version that is too old, MDF 3
      (milestone 7), or a block size of 0 is rejected before the file is created.
- [x] Metadata round-trips: start time (ns, local flag, time zone), comment and
      author/department/project/subject/custom properties (XML-escaped), FH entry with the tool
      version, group name and comment, channel unit, comment and precision
- [x] Saturation and rounding, text truncation at character boundaries, incompressible
      blocks stored as plain DT, several channel groups written interleaved
- [x] Lifecycle: misuse errors; the destructor finalizes; cancellation via
      `WriterOptions::stop` leaves the file marked `UnFinMF ` and the destructor does not retry
- [x] Memory stays bounded. 268M records (3.5 GiB of records) written with `mdfgen` in release
      mode:

      | Compression | Peak private memory | Throughput | File size |
      |---|---|---|---|
      | None | 6 MiB | 99 MiB/s | 3.5 GiB |
      | ZStd | 15 MiB | 143 MiB/s | 9.3 MiB |

      Reading them back with `mdfdump --scan` runs at 408 and 354 MiB/s.
- [x] Tests pass on MSVC (static, shared, release), GCC 15, and GCC 15 with ASan/UBSan;
      clang-tidy is clean
- [ ] Output opens in an independent tool (e.g. asammdf). **Not verified yet**: no such tool
      is available here. To check it, create a file with `mdfgen --text --compression zstd
      out.mf4` and open it in asammdf, CANape or another MDF viewer.

Not in v1 (decision D20): source information (SI), attachments, events, MDF3 output
(milestone 7), appending to existing files, nested scale conversions and bitfield text in
`ConversionSpec`.

## 7 — MDF3 (done)

Delivered:
- `detail::mdf3::Parse` (`src/detail/mdf3/parser.*`): ID/HD/TX/DG/CG/CN/CC/CE blocks in either
  byte order, into the version-neutral model (decision D21). `File::Open` dispatches 3.00–3.99.
- Data: raw MDF 3 data blocks (`DataStream::OpenRaw`, clipped to the end of the file), record IDs
  before and after records, virtual time channels with a sampling rate.
- Conversions: all MDF 3 types. New `ConversionType::Polynomial`, `Exponential`, `Logarithmic`;
  step semantics for MDF 3 tables; date/time conversions as CANopen date/time channels.
- Text: Windows-1252 encoding (`TextEncoding::Windows1252`), code page selection.
- Writer: `WriterOptions::version = Version{330}` writes MDF 3.30 (`src/detail/mdf3/writer.cpp`);
  interleaved groups spool to temporary files. `mdfgen --mdf3`.
- Test helper `tests/support/mdf3_builder.hpp`; 17 new tests (221 in total).

Acceptance (verified):
- [x] Parse and write MDF 3.3 files, including:
  - The default byte order from the ID block: a big-endian file (ID block, block fields and
    data in Motorola order) with default-order and explicit little-endian channels.
  - Motorola signals: bit fields at bit offset 6 and big-endian integers/floats.
  - All MDF 3 conversions, each checked against its formula: linear, both tables (MDF 3 step
    semantics), polynomial with the two's complement rule, both forms of exponential and
    logarithmic, rational, formula, text table, text range table with its default entry, 1:1,
    date. A table larger than the UINT16 block size is read from its count.
  - Latin-1 / Windows-1252 text: code page 1252 comment with é and €, Latin-1 string channels.
- [x] Round trip MDF3 → read through the same public API as MDF4:
  - Every writable type: integers 8–64 bits LE/BE, float32/64, Latin-1 strings, byte arrays,
    CANopen date, virtual time.
  - Linear/rational/algebraic/table/text conversions, unit-only channels, names longer than
    31 characters, channels beyond byte 8191 (additional byte offset).
  - Header metadata and start time with time zone.
  - Three interleaved groups through spool files, which are removed afterwards. Unsupported
    specifications are rejected.
- [x] Reference files: `compare_sincos_330` gives the same physical values as its MDF 4.10 twin,
      and the same start time (17:00 UTC). `compare_mdf_310` and `compare_mdf_330` match
      `compare_mdf_400` channel by channel (name, unit, data type, all values as text).
      Parsing them logs no warnings.
- [x] Robustness: DG cycle, CN link beyond EOF or to the wrong block, invalid record ID count,
      short HD → `mdf::Error`. A broken CC/TX link is logged and treated as NIL. A data block
      beyond EOF is clipped with a warning.
- [x] Memory stays bounded: 250M records (3.3 GiB, MDF 3.30) written with `mdfgen --mdf3` in
      release mode at 5.7 MiB peak private memory and 162 MiB/s. `mdfdump --scan` reads them
      back at 414 MiB/s with 10.5 MiB peak private memory.
- [x] Tests pass on MSVC (static, shared, release) and GCC 15 with ASan/UBSan

Notes:
- Unsorted MDF 3 files (several channel groups per data group) are parsed; reading their data
  is milestone 8.
- Not yet verified: MDF 3 files written by mdflib opened in another tool (no such tool here).

## 8 — Unsorted data (done)

Delivered:
- `detail::UnsortedIndex` / `RecordWalker` (`src/detail/data/unsorted_index.*`): sparse record
  index per channel group, built by one cancellable scan and cached per data group in
  `FileImpl` (decision D22).
- `GroupReader` reads unsorted groups through the index. `SignalData` reads VLSD channel
  groups (n-th VL record = sample n). Both MDF 3 (one or two record IDs) and MDF 4 are covered.
- `GroupReader`/`SignalData` take the `FileImpl`; `ChannelReader::Bytes/Text` take the sample index.
- 12 new tests (233 in total).

Acceptance (verified):
- [x] Unsorted files with record IDs of 1, 2, 4 and 8 bytes; VLSD records mixed in:
  - MDF 4: three channel groups, one of them a VLSD channel group whose VL records come
    before or after their parent records, split over three DT blocks that cut through records.
  - All values, texts, range reads across index entries and block boundaries, and
    `SampleReader` streaming, each in memory-mapped and buffered mode.
  - MDF 3 with one and two record IDs.
- [x] Range reads without a full sorted copy; the index build can be cancelled:
  - A requested stop throws `OperationCancelled` from `ReadRaw` and `AvailableSampleCount`, and
    the next read succeeds.
  - Unknown record IDs and truncated records end the data with a warning.
  - Memory stays bounded. A generated unsorted file (200M + 100M interleaved records, 2.7 GiB;
    scratch generator, not committed) was streamed with `mdfdump --scan` in release mode:

    | Mode | Peak private memory | Throughput |
    |---|---|---|
    | Memory-mapped | 13 MiB | 253 MiB/s |
    | Buffered | 8 MiB | 180 MiB/s |

    The index for this file takes 2.3 MiB.
- [x] Tests pass on MSVC (static, shared, release) and GCC 15 with ASan/UBSan

Notes:
- The writer always writes sorted files (one channel group per data group).
- Not supported: VLSC channels (MDF 4.3 size channel), whose VL records are still indexed.

## 9 — Finish (done)

Delivered:
- `ChannelGroup::FindSampleRange(begin, end, stop)` (decision D23).
- Bulk decoding/conversion (`ChannelDecoder::RawBulk`, `Converter::ToDoubleBulk`) used by
  `SampleReader` and the numeric range reads; direct stores of byte-aligned values in the writer.
- README usage examples (reading, time ranges, streaming, writing), compiled and run by
  `tests/api/readme_examples_test.cpp`; Doxygen target `mdflib_docs` (`cmake/Documentation.cmake`).
- 8 new tests (241 in total).

Acceptance:
- [x] `FindSampleRange(t_begin, t_end)` works with monotonic and non-monotonic masters:
  - Binary search for non-decreasing masters, in sorted, ZStd-compressed and MDF 3 files, and
    for virtual masters: interval edges, empty ranges (insertion point), plateaus.
  - Sawtooth and NaN masters are detected and scanned with a warning.
  - NaN bounds and groups without a master are rejected; cancellation works.
- [x] Benchmark: streaming read of a file larger than RAM, memory stays bounded. 3 billion
      records (40 GiB of records, 42 GB file, uncompressed MDF 4.10) on a machine with 31.7 GB
      RAM, written with `mdfgen` and read with `mdfdump --scan`, release build:

      | Step | Peak private memory | Throughput |
      |---|---|---|
      | Write | 6 MiB | 176 MiB/s |
      | Read, memory-mapped | 84 MiB | 355 MiB/s |
      | Read, buffered | 6 MiB | 209 MiB/s |

  - Mapped mode: the 84 MiB are page tables for the 42 GB mapping (8 bytes per 4 KiB page). Its
    25 GB working set is file cache that the OS reclaims. These reads are limited by the disk.
  - From the OS cache (1 GiB file), bulk decoding raised `--scan` throughput from 453 to
    1065 MiB/s; unsorted data went from 251 to 312 MiB/s.
- [ ] Doxygen builds. **Not verified**: Doxygen is not installed here. The target is defined
      and is skipped when Doxygen is missing. README has usage examples [x].
- [x] Tests pass on MSVC (static, shared, release) and GCC 15 with ASan/UBSan; clang-tidy is clean;
      install + package consumer works (Windows, static)

## 10 — Data signals (done)

Goal: read every signal layout of MDF 4.1–4.3 that milestones 4–8 left out. Today these either
throw `UnsupportedFeature` when read (LD/DV/DI, MLSD, VLSC) or are skipped at `info` level
when parsing, so their channels are not listed (compositions, remote masters, MDF 3 CD blocks).
Write column-oriented files too, so the main new layout gets round-trip tests and a benchmark.

Scope, in the order of work:
1. **Column-oriented storage** (MDF 4.2; spec 6.14.3, 6.26.4, 6.27, 6.28, 6.36):
   - `DataStream` resolves `dg_data` → LD chains (`ld_ld_next`) or a single DV block. Values
     come from DV blocks and invalidation bytes from DI blocks, each plain or as DZ. Plain and DZ
     blocks may be mixed, with no HL block.
   - Block boundaries come from `ld_equal_sample_count` (flag bit 0) or `ld_sample_offset`.
     `ld_inval_data` is present only with flag bit 31. A NIL DI entry means all records of that
     block are valid.
   - DV records are `cg_data_bytes` long and DI records `cg_inval_bytes`. `ChannelDecoder` reads
     the invalidation bit from a second source, so `GroupReader` needs a value and an
     invalidation cursor.
   - `ld_time_values` / angle / distance values (flag bits 1–3) let `FindSampleRange` pick the
     block before it searches inside it.
2. **Remote masters** (`cg_cg_master`, MDF 4.2): channel groups that link to the same main
   group form a *logical group* with one master and one sample count. A channel's master, its
   `FindSampleRange` and `SampleReader` across channels of the logical group all work as they
   do in a single group. This is what makes column storage usable.
3. **MLSD channels** (`cn_type` 5, MDF 4.1): the value is the first *n* bytes of the reserved
   range. *n* is the physical value of the size channel that `cn_data` links to, in the same
   logical group, rounded as in spec 6.4.1. Text and byte-array reads only.
4. **VLSC channels** (`cn_type` 7, MDF 4.3, spec 6.14.6, 6.34): the record holds the offset
   into the VD data and the size channel gives the length. Covers VD blocks, DL/HL/DZ of VD,
   VLSC channel groups (`cg_flags` bit 5) in unsorted data (already indexed, decision D22),
   and unfinalized files (`id_unfin_flags` bits 7 and 8, handled like bits 5 and 6).
5. **Channel compositions** (spec 6.18, 6.20, 6.21):
   - Structures: a `cn_composition` link to a CN chain. Members become child channels that
     read like ordinary channels; nested structures included.
   - Arrays (CA): storage types CN template, CG template and DG template. Fixed dimensions,
     the inverse layout flag (bit 6), byte and invalidation-bit offset bases. Axis and
     comparison links are exposed as metadata. Elements are readable one at a time.
   - MDF 3 channel dependencies (CD blocks) map to the same model, as the MDF 3 counterpart of
     CN-template arrays.
6. **Writer**: `WriterOptions` gets a column layout. Each channel gets its own channel group
   whose remote master is the group of the master channel, with data in LD → DV/DI, optionally
   as DZ. Output version 4.20 or later; `mdfgen --columns`.

Deferred (candidate milestone 11): channel lists, variants, unions and data streams
(CL/CV/CU/DS: dynamic data, MDF 4.3); dynamic array sizes (CA flag bit 0); sample reduction
(SR/RD/RV/RI); synchronization channels (`cn_type` 4, data in attachments); VAX floats in
MDF 3; custom compression (254). Events, attachments and channel hierarchy are not signal
data and stay out of scope.

Decide first and record as decision D24: how logical groups appear in the public API (for
example `ChannelGroup::MainGroup()`, or merged listings), and how composition members and
array elements are exposed (for example `Channel::Members()`, `Channel::ArrayShape()`,
`Channel::Element({i, j})`).

Delivered:
- Decision D24 (logical groups, compositions, column storage, sized channels, writer layout).
- Reading: LD/DV/DI (plain or DZ), GD guard blocks, remote masters (`ChannelGroup::MainGroup()`,
  `Master()` and `FindSampleRange` through the main group, LD time hints), MLSD and VLSC
  (`Channel::SizeChannel()`), structures (`Parent()`, `Members()`), arrays with CN/CG/DG template
  storage and MDF 3 CD blocks (`Array()`, `ElementCount()`, `Element()`, `ElementIndex()`,
  `AxisChannels()`). `SampleReader` takes channels of the whole logical group and element handles.
- Writing: `WriterOptions::layout` and `AddChannelGroup(name, comment, DataLayout)`;
  `mdfgen --columns --channels N`, `mdfdump --read CHANNEL`; `mdfdump` shows remote masters,
  members, arrays and size channels.
- `model::ResolveReferences` (`detail/model/resolve.*`) resolves cross-group links after parsing.
- Tests: `tests/api/data_signals_test.cpp`, `tests/unit/column_data_test.cpp`, a README example
  (34 new tests, 287 in total). `Mdf4Builder` gained LD, DV, DI, VD, GD and CA blocks.

Acceptance:
- [x] Column storage: hand-built files (`Mdf4Builder` with LD/DV/DI) read the expected values,
      texts and invalid flags in range reads and in `SampleReader`, memory-mapped and buffered
      (`ColumnStorageIo.*`, `ColumnStorage.*`, `ColumnData.*`). The row-oriented twins are
      compared in the writer tests. Cases:
      - A chain of two or more LD blocks, with both equal sample counts and sample offsets.
      - NIL DI entries, and no `ld_inval_data` at all (flag bit 31 clear).
      - DV and DI as DZ (every zip type), mixed with plain blocks.
      - A single DV block linked directly from `dg_data`, also behind a GD block.
      - Ranges and chunks that cross DV block boundaries.
- [x] Reading one channel of a column-stored group decompresses only that channel's DV blocks:
      reading one of 100 channels (deflate, 5 blocks per channel) gives exactly 5 cache misses
      (`ColumnData.ReadingOneChannelDecompressesOnlyItsBlocks`).
- [x] Remote masters: a channel without a master in its own group reports the main group's
      master, and `FindSampleRange` works through it (with the LD time hints; wrong but
      monotonic hints are trusted, decreasing ones ignored). Different `cg_cycle_count` values in
      one logical group give a warning and the smallest count. A `cg_cg_master` that points to
      the wrong block type, beyond EOF or into a cycle gives `InvalidLink`.
- [x] Invalid structure is reported: an LD that mixes DV and DT, a DL that holds a DV, a NIL
      `ld_data` entry, or an LD in an unsorted data group → `FormatError`. A DV whose length is
      not a multiple of `cg_data_bytes` is clipped with a warning.
- [x] MLSD: strings (Latin-1, UTF-8, UTF-16) and byte arrays with size 0, partial and full. The
      size channel may have a linear conversion (rounded) or live in another group of the
      logical group. A size larger than the reserved range is clipped with a warning.
- [x] VLSC: values from a VD block, from DL → VD and from DZ, and from a VLSC channel group in an
      unsorted file. An offset or size beyond the VD data gives a warning and an empty value.
      Unfinalized files with bits 7/8 set read correctly.
- [x] Structures: the spec example in 6.18.1 (figure 18: 24-bit structure with two members,
      one invalidation bit each) lists its members, and their values match. Nested structures
      and 12-bit members also work.
- [x] Arrays: hand-built files modeled on the spec 6.20 cases (not the figures byte for byte).
      Covered: one and two dimensions, CN template with and without inverse layout, CG and DG
      template, fixed axis values with an axis conversion, per-element invalidation bits
      (`ca_inval_bit_base`), and arrays of structures.
- [x] An MDF 3 file with a CD block lists its dependent signals as array elements
- [x] The parser no longer logs "not supported yet" for the features above, and still logs it once
      for each deferred one (`Mdf4Parser.UnsupportedFeaturesReportedOnce`, with a CL block)
- [x] Writer: column round trip for every data type (integers LE/BE incl. 13 bits, float16/32/64
      LE/BE, fixed and VLSD texts and bytes, invalidation bits) × compression setting (none,
      deflate, zstd, lz4; transposed or not); the file is 4.20 or later (4.10 and 3.30 are
      rejected); mixing column and row layouts in one file works. Benchmark: release build,
      1,000,000 records of time + counter + sine + 100 uint32 channels (`mdfgen --channels 100
      [--columns]`), reading channel `c42` with `mdfdump --read c42`, file in the OS cache:

      | Layout | Compression | File size | Records read | Read time | Throughput |
      |---|---|---|---|---|---|
      | Row | none | 395 MiB | 394.8 MiB | 0.104 s | 10 M values/s |
      | Column | none | 395 MiB | 3.8 MiB | 0.003 s | 370 M values/s |
      | Row | zstd | 1.0 MiB | 394.8 MiB | 0.600 s | 2 M values/s |
      | Column | zstd | 0.7 MiB | 3.8 MiB | 0.005 s | 200 M values/s |

      Writing the column layout is slower than the row layout (119 vs. 286 MiB/s uncompressed):
      every record is split into 101 column records.
- [x] Docs: decision D24, the "Not supported yet" list in `architecture.md`, and a README example
      that reads an array channel (compiled and run by `ReadmeExamples.ArraysAndStructures`)
- [x] Tests pass on MSVC (static, shared, release) and GCC 15 with ASan/UBSan (which found a
      dangling `string_view` in the composition parser that MSVC missed); clang-tidy is clean on
      the changed files; install + package consumer works (Windows, static release; `tests/package`
      now requests version 1.0 to match the project version 1.0.0).

Not verifiable here: files with column storage, MLSD, VLSC or arrays written by other tools
(e.g. CANape, asammdf). None is available, so every test file is hand-built.
