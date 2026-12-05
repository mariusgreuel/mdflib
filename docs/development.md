# Development guide

## Prerequisites

- CMake ≥ 3.25 and Ninja (the presets use Ninja)
- MSVC 2022+ (Visual Studio 18 is used locally), GCC 13+, or Clang 17+ / AppleClang 15+
- Submodules: `git submodule update --init --recursive`

## Build and test

```sh
cmake --preset <preset>
cmake --build --preset <preset>
ctest --preset <preset>
```

| Preset | Platform |
|---|---|
| `windows-msvc-debug`, `windows-msvc-release`, `windows-msvc-shared-debug` | Windows (run from an x64 Developer Command Prompt) |
| `linux-gcc-debug`, `linux-gcc-release`, `linux-gcc-asan` | Linux GCC (`-asan` = ASan + UBSan) |
| `linux-clang-debug`, `linux-clang-release` | Linux Clang |
| `macos-debug`, `macos-release` | macOS |

Build trees go to `build/<preset>`, installs to `install/<preset>` (both git-ignored).

### Windows without a Developer Command Prompt
Load the MSVC environment first, e.g. with a batch file:
```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake --preset windows-msvc-debug && cmake --build --preset windows-msvc-debug && ctest --preset windows-msvc-debug
```
CMake and Ninja ship with Visual Studio (`Common7\IDE\CommonExtensions\Microsoft\CMake`).

### Linux via WSL (no Ninja installed)
```sh
cmake -S . -B build/wsl-gcc-debug -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug
cmake --build build/wsl-gcc-debug -j$(nproc)
ctest --test-dir build/wsl-gcc-debug
# sanitizers:
cmake -S . -B build/wsl-gcc-asan -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DMDF_ENABLE_SANITIZERS=ON
```

### Big-endian (s390x under QEMU)
```sh
sudo apt-get install g++-s390x-linux-gnu qemu-user
cmake -S . -B build/s390x -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/s390x-linux-gnu.cmake \
      -DMDF_TEST_EXPECT_BIG_ENDIAN=ON
cmake --build build/s390x && ctest --test-dir build/s390x
```
`MDF_TEST_EXPECT_BIG_ENDIAN` makes `Platform.ByteOrderMatchesExpectation` fail unless the
tests really run on a big-endian CPU.

### Install and package check
```sh
cmake --install build/<preset> --prefix install/<preset>
cmake -S tests/package -B build/pkg -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=$PWD/install/<preset>
cmake --build build/pkg && ctest --test-dir build/pkg
```

## CMake options

| Option | Default | Meaning |
|---|---|---|
| `BUILD_SHARED_LIBS` | OFF | Shared mdflib |
| `MDF_BUILD_TESTS` / `MDF_BUILD_EXAMPLES` / `MDF_INSTALL` | ON if top-level | |
| `MDF_WARNINGS_AS_ERRORS` | ON if top-level | `/WX` / `-Werror` |
| `MDF_ENABLE_SANITIZERS` | OFF | ASan+UBSan (MSVC: ASan) |
| `MDF_TEST_EXPECT_BIG_ENDIAN` | OFF | see above |

## CI

`.github/workflows/ci.yml`:
- **Matrix:** Windows MSVC (static debug, shared release), Linux GCC (debug, shared release,
  ASan), Linux Clang (debug, shared release), macOS (debug, shared release). Every job builds,
  tests, installs and builds the package consumer (the ASan job skips the consumer).
- **Big-endian job:** cross-compiles for s390x and runs the tests under QEMU.

## Tests

- Framework: GoogleTest + GMock. Tests are discovered at test time (`gtest_discover_tests`, `PRE_TEST`).
- `tests/unit/*`: internals; they include `detail/...` headers directly. Add new files to
  `mdf_unit_tests` in `tests/CMakeLists.txt`.
- `tests/api/*`: public API only (`mdf_api_tests`).
- Helpers: `tests/support/temp_file.hpp` (`mdf::test::TempFile`).
- Test data: `tests/data/` (`MDF_TEST_DATA_DIR`). It holds the reference files from other tools; see
  `tests/data/README.md` for their origin and expected content. Prefer files generated in tests; keep
  binary fixtures small and documented. External sample files are optional and must be
  skipped when absent.
- Every bug fix gets a regression test. Parser robustness tests use hand-built corrupted
  input (truncated blocks, bad links, cycles, unknown blocks, future versions).

## Conventions

- C++20, no compiler extensions, warnings as errors (see `cmake/CompilerWarnings.cmake`;
  GCC has `-Wconversion -Wsign-conversion -Wuseless-cast -Wold-style-cast` among others).
- Formatting: `.clang-format` (LLVM base, 4 spaces, 120 columns). EditorConfig: LF, UTF-8.
- Naming (decision D15; encoded in `.clang-tidy`):

  | Kind | Style | Example |
  |---|---|---|
  | Types, concepts, type aliases | PascalCase | `ChannelGroup`, `BitLayout` |
  | Functions and member functions | PascalCase | `File::Open`, `ReadBits`, `SampleCount()` |
  | Data members (struct/class), public | camelCase | `byteOffset`, `startTimeNs` |
  | Data members, private/protected | `m_` + camelCase | `m_file`, `m_baseOffset` |
  | Enum values | PascalCase | `errc::InvalidLink`, `DataType::FloatLe` |
  | Local variables, parameters | snake_case | `link_count`, `file_size` |
  | Namespaces, files, macros | snake_case / snake_case / UPPER_CASE | `mdf::detail`, `byte_reader.hpp`, `MDF_API` |
  | Namespace-scope constants | snake_case | `id_block_size`, `no_index` |

  Exceptions: `mdf::errc` stays lowercase to mirror `std::errc`. Names required by the
  standard library keep their spelling: `make_error_code`
  (ADL hook) and `std::error_category` overrides (`name`, `message`,
  `default_error_condition`). A member function may share its name with a type
  (`Channel::DataType()`, `File::Header()`); inside such classes, refer to the type as
  `mdf::DataType`.
- Check naming with clang-tidy (ships with Visual Studio under `VC\Tools\Llvm\x64\bin`):
  ```sh
  clang-tidy -p build/windows-msvc-debug --quiet --extra-arg=-Wno-unused-command-line-argument \
      $(git ls-files "src/*.cpp" "tests/*.cpp" "examples/*.cpp" | grep -v tests/package)
  ```
  Expected output: none. Not yet part of CI.
- Public headers in `include/mdf/` contain only API; everything else lives in `src/detail/`
  (`namespace mdf::detail`).
- Exported classes: no STL data members (use pimpl); mark them with `MDF_API`.
- Errors: see decisions D2. Never invent OS error codes; never throw for recoverable issues
  (log them instead).
- Long-running operations take a `std::stop_token` and call `detail::ThrowIfCancelled`
  at block/chunk granularity.
- Commit messages: imperative summary line, body explaining what and why.

## Dependency updates

Submodules are pinned to release tags (see decisions D9). To update one:
```sh
git -C external/<name> fetch --tags
git -C external/<name> checkout <tag>     # tag must be >= 2 weeks old
git add external/<name>
```
Then run the full test matrix and update D9 in [decisions.md](decisions.md).

## Continuing the work

1. Read [roadmap.md](roadmap.md) to find the next milestone and its acceptance criteria.
2. Check [architecture.md](architecture.md) for the planned design of that layer.
3. Implement it with tests, verify on the available toolchains, tick the acceptance boxes,
   record the commit in the roadmap table, and add any new decisions to
   [decisions.md](decisions.md).

## Tools

`mdfgen [--records N] [--compression none|deflate|zstd|lz4] [--no-transpose] [--block-size BYTES] [--text] [--mdf3 | --version X.YY] [--columns] [--channels N] <file>`
writes a synthetic file (time, counter, sine, optional text) for benchmarks and interoperability
checks. `--version X.YY` selects the MDF version (3.00 .. 3.30, 4.00 .. 4.30; `--mdf3` = 3.30).
`--columns` writes column-oriented storage (MDF 4.20+), `--channels N` adds N uint32
channels `c0`..`c(N-1)`.

`mdfdump [--verbose] [--buffered] [--values N] [--scan] [--read CHANNEL] <file>` (built with
`MDF_BUILD_EXAMPLES`, output in `build/<preset>/bin`):
- Without options, it prints version, header, history and the DG/CG/CN structure.
- `--verbose` adds comments, sources, conversions and info-level diagnostics.
- `--values N` prints the first N samples of every channel group, as text.
- `--scan` streams all numeric channels with `SampleReader` and prints min/max per channel
  plus throughput. Use a release build for performance numbers.
- `--read CHANNEL` reads all values of one channel and prints the time taken (the benchmark of
  milestone 10).
- Remote master groups, structure members, arrays and size channels are shown in the structure.

Use it to check parser or decoder changes against real files manually.

## Test helpers

- `tests/support/mdf4_builder.hpp`: `Mdf4Builder` assembles MDF4 files block by block. It has
  typed helpers (`Dg`, `Cg`, `Cn`, `Cc`, `Si`, `Fh`, `Tx`, `Md`, `Header`) taking
  designated-initializer field structs, plus `Block()` for arbitrary or broken blocks,
  `SetLink()` / `Chain()` for linking, and `Raw()` for byte-level corruption. It validates
  nothing, by design.
- `tests/support/mdf3_builder.hpp`: `Mdf3Builder` does the same for MDF 3 (`Header`, `Dg`, `Cg`,
  `Cn`, `Cc`, `Ce`, `Tx`, `Raw`, `SetNext`/`SetU32`), in either byte order.
- `tests/support/recording_logger.hpp`: `RecordingLogger` with `Count(text, min_severity)`.
- GCC note: give struct members used with designated initializers a default member
  initializer (`{}`), otherwise `-Wmissing-field-initializers` fires.

## Reference material

`_old/mdflib_v0/` (git-ignored, will be deleted eventually) holds an earlier draft of the
library. It may be consulted to cross-check block layouts or behaviour. The specifications in
`docs/` remain authoritative, and the draft may contain bugs. Its code must not be committed or
copied. Only the data files in `_old/mdflib_v0/tests/` (`compare_*_expected.dat/.mf4`: MDF 3.10,
3.30, 4.00, 4.10, written by other tools) may be copied to `tests/data/` for verification.

## API documentation

`cmake/Documentation.cmake` adds the target `mdflib_docs` when Doxygen is found (top-level builds
only). It generates HTML from `include/mdf/*.hpp` and `README.md` into `<build>/docs/html`:
```sh
cmake --build --preset <preset> --target mdflib_docs
```
`mdf::detail` is excluded. Document public API in the headers with `///` comments.

The README usage examples are compiled and run by `tests/api/readme_examples_test.cpp`; update
both together.
