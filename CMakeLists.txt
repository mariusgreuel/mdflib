cmake_minimum_required(VERSION 3.25)

project(mdflib
    VERSION 0.1.0
    DESCRIPTION "Library for reading and writing ASAM MDF 3.x and 4.x files"
    LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(BUILD_SHARED_LIBS        "Build mdflib as a shared library"            OFF)
option(MDF_BUILD_TESTS          "Build the mdflib unit tests"                 ${PROJECT_IS_TOP_LEVEL})
option(MDF_BUILD_EXAMPLES       "Build the mdflib examples"                   ${PROJECT_IS_TOP_LEVEL})
option(MDF_INSTALL              "Generate install rules for mdflib"           ${PROJECT_IS_TOP_LEVEL})
option(MDF_WARNINGS_AS_ERRORS   "Treat compiler warnings as errors"           ${PROJECT_IS_TOP_LEVEL})
option(MDF_ENABLE_SANITIZERS    "Build with AddressSanitizer and UBSan"       OFF)
option(MDF_TEST_EXPECT_BIG_ENDIAN "Tests assert a big-endian target (CI)"     OFF)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
if(BUILD_SHARED_LIBS)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include(GNUInstallDirs)
include(cmake/CompilerWarnings.cmake)
include(cmake/Sanitizers.cmake)
include(cmake/ThirdParty.cmake)

add_subdirectory(src)

if(MDF_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(MDF_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(PROJECT_IS_TOP_LEVEL)
    include(cmake/Documentation.cmake)
endif()

if(MDF_INSTALL)
    include(cmake/Install.cmake)
endif()
