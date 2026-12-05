# mdflib

C++20 library for reading and writing ASAM MDF 3.x and 4.x measurement files.

> Status: all v1 milestones are implemented (see the [roadmap](docs/roadmap.md)).
> Requirements, decisions, architecture and the development guide are in [docs/](docs/README.md).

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

Include `<mdf/mdf.hpp>`. The API is the same for MDF 3 and MDF 4, sorted and unsorted files.
Errors are reported as `mdf::Error` (a `std::system_error`); recoverable problems in the file
go to an optional `mdf::Logger`.

### Reading metadata and values

```cpp
#include <mdf/mdf.hpp>
#include <iostream>

mdf::StreamLogger log(std::cerr);                          // warnings about damaged content
const auto file = mdf::File::Open("measurement.mf4", {.logger = &log});

std::cout << "MDF " << file.VersionString() << ", author " << file.Header().Author() << '\n';
for (const auto& dg : file.DataGroups()) {
    for (const auto& group : dg.ChannelGroups()) {
        for (const auto& channel : group.Channels()) {
            std::cout << channel.Name() << " [" << channel.Unit() << "]\n";
        }
    }
}

if (const auto speed = file.FindChannel("speed")) {
    std::vector<double> values = speed->ReadPhysical();             // all samples, converted
    std::vector<double> raw = speed->ReadRaw({.first = 100, .count = 50});
    std::vector<std::string> text = speed->ReadText({0, 10});       // e.g. value-to-text results
}
```

`Read*Into(range, span)` variants fill caller-owned buffers; `ReadBytes` returns byte arrays,
`ReadInvalid` the invalidation flags.

### Time ranges and streaming

```cpp
const auto group = file.DataGroup(0).ChannelGroup(0);
const mdf::SampleRange range = group.FindSampleRange(10.0, 20.0);  // master in [10 s, 20 s)

mdf::SampleReader reader(group, {*group.Master(), *group.FindChannel("speed")}, range);
std::stop_source stop;                                   // optional cancellation
while (reader.Next(stop.get_token())) {
    std::span<const double> t = reader.Physical(0);
    std::span<const double> v = reader.Physical(1);      // valid until the next Next()
    // ... process reader.ChunkSampleCount() samples
}
```

`SampleReader` decodes each record once and keeps memory bounded by the chunk size, so files
larger than RAM can be processed. Every long-running call takes an optional `std::stop_token`
and throws `mdf::OperationCancelled` when a stop is requested. `reader.Seek(range)` continues
with another range without resolving the data blocks again, which makes scattered reads (e.g.
every n-th sample for a preview) cheap. `Channel::Index()` is the channel's position in its
channel group.

### Arrays, structures and column storage

```cpp
const auto map = file.FindChannel("map");             // a channel array (CA block)
if (const auto array = map->Array()) {
    // array->dimensions, e.g. {2, 3}; array->fixedAxes: physical axis points per dimension
    const std::uint64_t indices[] = {1, 2};
    const std::vector<double> values = map->Element(indices).ReadPhysical();  // map[1][2]
}
for (const auto& member : file.FindChannel("status")->Members()) {  // structure members
    std::cout << member.Name() << ' ' << member.ReadRaw().size() << '\n';
}
```

An array channel reads as its first element; `Element(k)` and `Element({i, j})` return a
handle for any element, which reads and streams like a channel. Structure members are listed
in their group after their parent. MDF 3 channel dependencies (CD blocks) appear as arrays
whose elements are the referenced channels.

Column-oriented files (MDF 4.2, LD/DV/DI blocks) read like row-oriented ones. Each channel
group of a *logical group* reports the master of its main group (`ChannelGroup::MainGroup()`),
and a `SampleReader` accepts channels from all groups of the logical group. Writing with
`options.layout = mdf::DataLayout::Column` stores every channel in a group of its own, so
reading one channel of a wide group reads only that channel's blocks.

### Writing

```cpp
mdf::WriterOptions options;
options.compression = {.algorithm = mdf::CompressionAlgorithm::Zstd};  // MDF 4.30, transposed
// options.version = mdf::Version{330};                                // or an MDF 3 file (3.00 .. 3.30)

auto writer = mdf::Writer::Create("out.mf4", options);
writer.SetAuthor("me");
auto group = writer.AddChannelGroup("10 ms");
const auto t = group.AddChannel(mdf::ChannelSpec::Time());
auto spec = mdf::ChannelSpec::Numeric("speed", mdf::DataType::SignedLe, 16, "km/h");
spec.conversion = mdf::ConversionSpec::Linear(0.0, 0.01);              // raw -> physical
const auto speed = group.AddChannel(spec);

for (int i = 0; i < 1000; ++i) {
    group.SetValue(t, i * 0.01);
    group.SetValue(speed, 3000 + i);                                    // raw value
    group.AppendRecord();
}
writer.Finalize();  // also done by the destructor (errors are then only logged)
```

Data is streamed to disk in blocks while records are appended; memory stays bounded.

### Tools

- `mdfdump [--verbose] [--values N] [--scan] [--read CHANNEL] <file>` prints the structure,
  values, or streams all numeric channels (throughput); `--read` times reading one channel.
- `mdfgen [--records N] [--compression ...] [--mdf3 | --version X.YY] [--columns] [--channels N] <file>` writes
  a synthetic file, optionally column-oriented and with N extra channels.

### API documentation

With Doxygen installed, `cmake --build <build-dir> --target mdflib_docs` generates the HTML
reference from the public headers into `<build-dir>/docs/html`.
