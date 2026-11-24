# mdf_set_project_options(<target>)
# Applies the project-wide warning level and conformance flags to a target
# owned by mdflib (never to third-party targets).
function(mdf_set_project_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            /permissive-
            /utf-8
            /Zc:__cplusplus
            /Zc:preprocessor
            /w14242 # conversion, possible loss of data
            /w14254 # larger bit field assigned to smaller
            /w14263 # member function does not override base virtual
            /w14265 # class has virtual functions but non-virtual destructor
            /w14287 # unsigned/negative constant mismatch
            /w14296 # expression is always true/false
            /w14311 # pointer truncation
            /w14826 # conversion is sign-extended
            /w14905 /w14906 # string literal casts
            /w14928 # illegal copy-initialization
        )
        if(MDF_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Wcast-align
            -Woverloaded-virtual
            -Wnull-dereference
            -Wdouble-promotion
            -Wformat=2
            -Wimplicit-fallthrough
        )
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE
                -Wmisleading-indentation
                -Wduplicated-cond
                -Wduplicated-branches
                -Wlogical-op
                -Wuseless-cast
            )
        endif()
        if(MDF_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
