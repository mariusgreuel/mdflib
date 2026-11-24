# mdflib

C++20 library for reading and writing ASAM MDF 3.x and 4.x measurement files.

> Status: early development (project scaffolding). See
> [docs/mdflib-core-requirements.md](docs/mdflib-core-requirements.md) for the goals.

## Getting the sources

Third-party libraries are git submodules:

```sh
git clone --recursive <url>
# or, in an existing clone:
git submodule update --init --recursive
```

| Submodule           | Purpose                                  |
|---------------------|------------------------------------------|
| `external/zlib-ng`  | Deflate (DZ blocks), native `zng_` API   |
| `external/zstd`     | ZStandard (DZ blocks, MDF 4.3)           |
| `external/lz4`      | LZ4 frames (DZ blocks, MDF 4.3)          |
| `external/pugixml`  | XML metadata (MD blocks)                 |
| `external/googletest` | Unit tests                             |

All third-party code is compiled into mdflib with hidden symbol visibility;
consumers need nothing but mdflib itself.

## Building

Requirements: CMake 3.25+, Ninja, and MSVC 2022+, GCC 13+ or Clang 17+ / AppleClang 15+
(`std::format` is required).

```sh
cmake --preset linux-gcc-debug        # or windows-msvc-debug, macos-debug, ...
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

On Windows run the commands from a *Developer Command Prompt* (x64).

| CMake option              | Default | Description                              |
|---------------------------|---------|------------------------------------------|
| `BUILD_SHARED_LIBS`       | `OFF`   | Build mdflib as a shared library         |
| `MDF_BUILD_TESTS`         | top-level | Build unit tests                       |
| `MDF_BUILD_EXAMPLES`      | top-level | Build examples                         |
| `MDF_INSTALL`             | top-level | Generate install rules                 |
| `MDF_WARNINGS_AS_ERRORS`  | top-level | Treat warnings as errors               |
| `MDF_ENABLE_SANITIZERS`   | `OFF`   | ASan + UBSan                             |

### Big-endian testing

```sh
sudo apt-get install g++-s390x-linux-gnu qemu-user
cmake -S . -B build/s390x -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/s390x-linux-gnu.cmake \
      -DMDF_TEST_EXPECT_BIG_ENDIAN=ON
cmake --build build/s390x && ctest --test-dir build/s390x
```

## Using mdflib

```cmake
find_package(mdflib REQUIRED)          # after cmake --install
target_link_libraries(app PRIVATE mdflib::mdflib)
# or: add_subdirectory(mdflib)
```
