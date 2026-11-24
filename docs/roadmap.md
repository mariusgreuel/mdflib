# Roadmap

Each milestone ends with a commit (the table names it by hash or, for the latest, by subject), all tests passing on the local toolchains, and this file
updated (status, commit, notes). Acceptance criteria are written so a reviewer can verify them.

| # | Milestone | Status | Commit |
|---|---|---|---|
| 1 | Scaffolding | done | `c6450aa` |
| 2 | Foundation: I/O, byte order, bit fields, errors, logging | done | `4b98856` |
| 3 | MDF4 parser → model → public metadata API, `mdfdump` | done | "Add MDF4 metadata parser and public metadata API" |
| 4 | MDF4 data: DT/DL/SD/VLSD, invalidation, range + streaming reads, conversions | next | |
| 5 | Compression: DZ/HL decode (all zip types), LRU cache | planned | |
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
- `detail::mdf4::Block` (generic block reader), `parse_id_block`, `detail::mdf4::parse`
  producing `detail::model::File`.
- Public `File`, `Header`, `HistoryEntry`, `DataGroup`, `ChannelGroup`, `Channel`,
  `Conversion`, `SourceInfo`, plus enum `to_string`.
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
      missing HD: well-defined `mdf::Error` (`invalid_link` / `format_error` /
      `truncated_file`) with the file offset
- [x] A non-MDF or empty file gives `errc::not_an_mdf_file`; MDF 3.30 and 5.00 give
      `unsupported_version`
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

## 4 — MDF4 data (next)

Scope:
- Record layout and decoding for every data type: integers, floats incl. float16, strings
  (UTF-8, UTF-16 LE/BE, Latin-1), byte arrays, MIME types.
- Invalidation bits.
- Data storage: DT, DL, SD, and VLSD channel groups.
- `SampleReader` and range reads; raw, physical and text values.
- All MDF4 conversions, plus the formula evaluator.

Acceptance:
- [ ] Every conversion type gives the expected result for spec-derived vectors, including nested CCs
- [ ] Sample ranges at block boundaries are correct, for DL with equal-length blocks and with an offset table
- [ ] Cancellation during a long read throws `OperationCancelled`
- [ ] Memory stays bounded when streaming a large generated file

## 5 — Compression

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
- [ ] `sample_range(t_begin, t_end)` works with monotonic and non-monotonic masters
- [ ] Benchmark: streaming read of a file larger than RAM, memory stays bounded
- [ ] Doxygen builds; README has usage examples
