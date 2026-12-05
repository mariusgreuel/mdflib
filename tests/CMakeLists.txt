block(SCOPE_FOR VARIABLES)
    set(BUILD_SHARED_LIBS OFF)
    set(INSTALL_GTEST OFF)
    set(BUILD_GMOCK ON)
    set(gtest_force_shared_crt ON)
    add_subdirectory("${MDF_EXTERNAL_DIR}/googletest"
                     "${PROJECT_BINARY_DIR}/external/googletest" EXCLUDE_FROM_ALL SYSTEM)
endblock()

include(GoogleTest)

# mdf_add_test(<name> SOURCES ... [PUBLIC_API])
#   Default: links the implementation objects directly, so internals in
#   mdf::detail are testable for static and shared builds alike.
#   PUBLIC_API: links only against mdflib::mdflib (exported API surface).
function(mdf_add_test name)
    cmake_parse_arguments(ARG "PUBLIC_API" "" "SOURCES" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    if(ARG_PUBLIC_API)
        target_link_libraries(${name} PRIVATE mdflib::mdflib)
        # Header-only test helpers (e.g. Mdf4Builder) use detail/util headers.
        target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
    else()
        mdf_link_internals(${name} PRIVATE)
        # Some internal tests call the compression libraries directly.
        target_link_libraries(${name} PRIVATE mdf_zstd mdf_lz4 zlib-ng)
        target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
        # Consume the objects as if statically linked (no dllimport).
        target_compile_definitions(${name} PRIVATE MDF_STATIC_DEFINE)
    endif()
    target_link_libraries(${name} PRIVATE GTest::gtest_main GTest::gmock)
    target_compile_definitions(${name} PRIVATE
        MDF_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
        $<$<BOOL:${MDF_TEST_EXPECT_BIG_ENDIAN}>:MDF_TEST_EXPECT_BIG_ENDIAN>)
    mdf_set_project_options(${name})
    mdf_enable_sanitizers(${name})
    gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST)
endfunction()

mdf_add_test(mdf_unit_tests SOURCES
    unit/bit_field_test.cpp
    unit/byte_io_test.cpp
    unit/codec_test.cpp
    unit/column_data_test.cpp
    unit/compressed_data_test.cpp
    unit/converter_test.cpp
    unit/endian_test.cpp
    unit/error_logger_test.cpp
    unit/file_source_test.cpp
    unit/float16_test.cpp
    unit/formula_test.cpp
    unit/mdf4_parser_test.cpp
    unit/platform_test.cpp
    unit/text_test.cpp
    unit/thirdparty_test.cpp
)

mdf_add_test(mdf_api_tests PUBLIC_API SOURCES
    api/data_read_test.cpp
    api/data_signals_test.cpp
    api/file_test.cpp
    api/mdf3_test.cpp
    api/readme_examples_test.cpp
    api/time_range_test.cpp
    api/unsorted_test.cpp
    integration/sample_files_test.cpp
    api/version_test.cpp
    api/writer_test.cpp
)
