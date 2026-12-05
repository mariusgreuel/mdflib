# Consumer project used by CI to verify the installed mdflib package:
#   cmake -S tests/package -B build-pkg -DCMAKE_PREFIX_PATH=<install-dir>
cmake_minimum_required(VERSION 3.25)
project(mdflib_package_test LANGUAGES CXX)

find_package(mdflib 1.0 REQUIRED CONFIG)

add_executable(package_test main.cpp)
target_link_libraries(package_test PRIVATE mdflib::mdflib)

enable_testing()
add_test(NAME package_test COMMAND package_test)
if(WIN32)
    # Make the installed DLL (shared builds) discoverable at test time.
    set_tests_properties(package_test PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${mdflib_DIR}/../../../bin")
endif()
