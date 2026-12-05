include(GenerateExportHeader)

set(MDF_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/include")

configure_file("${PROJECT_SOURCE_DIR}/cmake/version.hpp.in"
               "${MDF_GENERATED_INCLUDE_DIR}/mdf/version.hpp" @ONLY)

# ---------------------------------------------------------------------------
# mdflib_obj: all implementation sources, compiled once.
# Linked into the public mdflib library and directly into the unit tests, so
# tests can exercise mdf::detail internals regardless of BUILD_SHARED_LIBS.
# ---------------------------------------------------------------------------
add_library(mdflib_obj OBJECT
    error.cpp
    logger.cpp
    version.cpp
    api/channel.cpp
    api/channel_data.cpp
    api/file.cpp
    api/composition.cpp
    api/groups.cpp
    api/sample_reader.cpp
    api/types.cpp
    api/writer.cpp
    detail/codec/codec.cpp
    detail/conv/converter.cpp
    detail/conv/formula.cpp
    detail/data/block_cache.cpp
    detail/data/channel_decoder.cpp
    detail/data/channel_reader.cpp
    detail/data/data_stream.cpp
    detail/data/group_reader.cpp
    detail/data/unsorted_index.cpp
    detail/file_impl.cpp
    detail/id_block.cpp
    detail/mdf3/parser.cpp
    detail/mdf3/writer.cpp
    detail/io/buffered_file.cpp
    detail/io/file_sink.cpp
    detail/io/file_source.cpp
    detail/io/mapped_file.cpp
    detail/mdf4/block.cpp
    detail/mdf4/parser.cpp
    detail/mdf4/writer.cpp
    detail/model/resolve.cpp
    detail/util/text.cpp
)

target_include_directories(mdflib_obj
    PUBLIC
        "${PROJECT_SOURCE_DIR}/include"
        "${MDF_GENERATED_INCLUDE_DIR}"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(mdflib_obj PUBLIC cxx_std_20)
target_link_libraries(mdflib_obj PRIVATE mdf_zstd mdf_lz4 mdf_pugixml zlib-ng)
set_target_properties(mdflib_obj PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
mdf_set_project_options(mdflib_obj)
mdf_enable_sanitizers(mdflib_obj)

if(BUILD_SHARED_LIBS)
    target_compile_definitions(mdflib_obj PRIVATE mdflib_EXPORTS)
else()
    target_compile_definitions(mdflib_obj PUBLIC MDF_STATIC_DEFINE)
endif()

# ---------------------------------------------------------------------------
# mdflib: the public library (static or shared)
# ---------------------------------------------------------------------------
add_library(mdflib)
add_library(mdflib::mdflib ALIAS mdflib)
mdf_link_internals(mdflib PRIVATE)
mdf_enable_sanitizers(mdflib)

generate_export_header(mdflib
    BASE_NAME MDF
    EXPORT_MACRO_NAME MDF_API
    EXPORT_FILE_NAME "${MDF_GENERATED_INCLUDE_DIR}/mdf/export.hpp")

target_include_directories(mdflib PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<BUILD_INTERFACE:${MDF_GENERATED_INCLUDE_DIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_features(mdflib PUBLIC cxx_std_20)

set_target_properties(mdflib PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    DEBUG_POSTFIX d
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LINKER_LANGUAGE CXX)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(mdflib PUBLIC MDF_STATIC_DEFINE)
    # The installed static mdflib needs the zlib-ng archive at link time;
    # the imported target is defined by mdflibConfig.cmake.
    target_link_libraries(mdflib INTERFACE "$<INSTALL_INTERFACE:mdflib::zlibng_static>")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Keep symbols of statically linked third-party archives private.
    target_link_options(mdflib PRIVATE "LINKER:--exclude-libs,ALL")
endif()
