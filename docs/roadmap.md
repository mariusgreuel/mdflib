# Roadmap

Each milestone ends with a commit (the table names it by hash or, for the latest, by subject), all tests passing on the local toolchains, and this file
updated (status, commit, notes). Acceptance criteria are written so a reviewer can verify them.

| # | Milestone | Status | Commit |
|---|---|---|---|
| 1 | Scaffolding | done | `c6450aa` |
| 2 | Foundation: I/O, byte order, bit fields, errors, logging | done | `4b98856` |
| 3 | MDF4 parser → model → public metadata API, `mdfdump` | done | `02d2805` |
| 4 | MDF4 data: DT/DL/SD/VLSD, invalidation, range + streaming reads, conversions | done | "Add MDF4 data access and conversions" |
| 5 | Compression: DZ/HL decode (all zip types), LRU cache | next | |
| 6 | MDF4 writer (uncompressed, then compressed), round-trip tests | planned | |
| 7 | MDF3 parser, data, conversions, MDF3 writer | planned | |
| 8 | Unsorted data (both versions) | planned | |
| 9 | Time-range selection, performance tuning, benchmarks, docs (README, Doxygen) | planned | |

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
- Not supported yet (reported as `errc::UnsupportedFeature`): compressed data (DZ/HL,
  milestone 5), unsorted data groups and VLSD channel groups (milestone 8), column storage
  (LD/DV/DI), MLSD and VLSC channels.
- Performance has not been tuned yet (milestone 9). Decoding goes through the generic bit
  extractor for every value.
## 5 — Compression (next)

Acceptance:
- [ ] DZ zip types 0–5 (Deflate, ZStd, LZ4, each with and without transposition) decode
      correctly. Test data is produced by the libraries directly, plus transposition vectors
      worked out by hand.
- [ ] HL/DZ random access decompresses only the blocks it needs
- [ ] Corrupt compressed data gives `errc::decompression_error`

## 6 — MDF4 writer

Acceptance:
- [ ] Round trip: write every data type × compression setting, read back, compare raw,
      physical and text values
- [ ] The default output version is 4.10; using ZStd/LZ4 raises it to 4.30
- [ ] Output opens in an independent tool (e.g. asammdf) — manual check, documented in the PR

## 7 — MDF3

Acceptance:
- [ ] Parse and write MDF 3.3 files, including the default byte order from the ID block,
      Motorola signals, all MDF3 conversions, and Latin-1 text
- [ ] Round trip MDF3 → read through the same public API as MDF4

## 8 — Unsorted data

Acceptance:
- [ ] Unsorted files with record IDs of 1, 2, 4 and 8 bytes; VLSD records mixed in
- [ ] Range reads without a full sorted copy; the index build can be cancelled

## 9 — Finish

Acceptance:
- [ ] `FindSampleRange(t_begin, t_end)` works with monotonic and non-monotonic masters
- [ ] Benchmark: streaming read of a file larger than RAM, memory stays bounded
- [ ] Doxygen builds; README has usage examples
