# Third-party dependencies, all vendored as git submodules in external/.
#
# zstd, lz4 and pugixml are compiled as OBJECT libraries and become part of
# the mdflib binary. zlib-ng has a non-trivial configure step and is built as
# its own static library via its CMake project (native zng_* API, so it never
# clashes with a system zlib in the consumer's process).
#
# All third-party code is built with hidden symbol visibility so a shared
# mdflib only exports mdflib's own API.

set(MDF_EXTERNAL_DIR "${PROJECT_SOURCE_DIR}/external")

foreach(probe
        "zlib-ng/zlib-ng.h.in"
        "zstd/lib/zstd.h"
        "lz4/lib/lz4.h"
        "pugixml/src/pugixml.hpp")
    if(NOT EXISTS "${MDF_EXTERNAL_DIR}/${probe}")
        message(FATAL_ERROR
            "Missing third-party sources (${probe}). "
            "Run: git submodule update --init --recursive")
    endif()
endforeach()

# ---------------------------------------------------------------------------
# zlib-ng (static, native API)
# ---------------------------------------------------------------------------
block(SCOPE_FOR VARIABLES)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(ZLIB_COMPAT OFF)
    set(ZLIB_ALIASES OFF)
    set(WITH_GZFILEOP OFF)
    set(WITH_GTEST OFF)
    set(SKIP_INSTALL_ALL ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    add_subdirectory("${MDF_EXTERNAL_DIR}/zlib-ng"
                     "${PROJECT_BINARY_DIR}/external/zlib-ng" EXCLUDE_FROM_ALL SYSTEM)
endblock()

# ---------------------------------------------------------------------------
# zstd (object library)
# ---------------------------------------------------------------------------
file(GLOB MDF_ZSTD_SOURCES CONFIGURE_DEPENDS
    "${MDF_EXTERNAL_DIR}/zstd/lib/common/*.c"
    "${MDF_EXTERNAL_DIR}/zstd/lib/compress/*.c"
    "${MDF_EXTERNAL_DIR}/zstd/lib/decompress/*.c")
add_library(mdf_zstd OBJECT ${MDF_ZSTD_SOURCES})
target_include_directories(mdf_zstd SYSTEM PUBLIC "${MDF_EXTERNAL_DIR}/zstd/lib")
target_compile_definitions(mdf_zstd
    PUBLIC  ZSTDLIB_VISIBLE= ZSTDERRORLIB_VISIBLE=
    PRIVATE ZSTD_DISABLE_ASM=1)

# ---------------------------------------------------------------------------
# lz4 (object library, frame API)
# ---------------------------------------------------------------------------
add_library(mdf_lz4 OBJECT
    "${MDF_EXTERNAL_DIR}/lz4/lib/lz4.c"
    "${MDF_EXTERNAL_DIR}/lz4/lib/lz4hc.c"
    "${MDF_EXTERNAL_DIR}/lz4/lib/lz4frame.c"
    "${MDF_EXTERNAL_DIR}/lz4/lib/xxhash.c")
target_include_directories(mdf_lz4 SYSTEM PUBLIC "${MDF_EXTERNAL_DIR}/lz4/lib")
target_compile_definitions(mdf_lz4
    PUBLIC  LZ4LIB_VISIBILITY= LZ4FLIB_VISIBILITY=
    PRIVATE XXH_NAMESPACE=MDF_LZ4_)

# ---------------------------------------------------------------------------
# pugixml (object library)
# ---------------------------------------------------------------------------
add_library(mdf_pugixml OBJECT "${MDF_EXTERNAL_DIR}/pugixml/src/pugixml.cpp")
target_include_directories(mdf_pugixml SYSTEM PUBLIC "${MDF_EXTERNAL_DIR}/pugixml/src")
target_compile_features(mdf_pugixml PRIVATE cxx_std_20)

foreach(tgt mdf_zstd mdf_lz4 mdf_pugixml)
    set_target_properties(${tgt} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        FOLDER "external")
endforeach()

# mdf_link_internals(<target> <PRIVATE|PUBLIC>)
# Links the mdflib implementation objects plus all third-party code directly
# into <target>. Object libraries only contribute their objects when linked
# directly, hence this helper instead of a transitive interface target.
function(mdf_link_internals target scope)
    target_link_libraries(${target} ${scope}
        $<BUILD_INTERFACE:mdflib_obj>
        $<BUILD_INTERFACE:mdf_zstd>
        $<BUILD_INTERFACE:mdf_lz4>
        $<BUILD_INTERFACE:mdf_pugixml>
        $<BUILD_INTERFACE:zlib-ng>)
endfunction()
