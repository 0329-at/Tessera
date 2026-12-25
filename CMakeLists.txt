cmake_minimum_required(VERSION 3.30)
project(Tessera VERSION 1.0.0 LANGUAGES CXX)

add_library(tessera INTERFACE)
add_library(tessera::tessera ALIAS tessera)
target_include_directories(tessera INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(tessera INTERFACE cxx_std_26)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(WARNING "Tessera currently supports GCC only; other compilers are not tested")
endif()

function(tessera_enable_warnings target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
endfunction()

option(TESSERA_BUILD_DEMO "Build the std::print demo" ON)
if(TESSERA_BUILD_DEMO)
    add_executable(tessera_demo src/main.cpp)
    target_link_libraries(tessera_demo PRIVATE tessera::tessera)
    set_target_properties(tessera_demo PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

    tessera_enable_warnings(tessera_demo)
    # libstdc++'s <print> symbols live in the separate stdc++exp library.
    target_link_libraries(tessera_demo PRIVATE stdc++exp)
endif()

option(TESSERA_BUILD_TESTS "Build the Tessera test executable" ON)
if(TESSERA_BUILD_TESTS)
    enable_testing()
    include(FetchContent)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
        URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(googletest)
    add_executable(tessera_tests
        tests/tessera_tests.cpp
        tests/hash_verification_test.cpp
        tests/refactor_tests.cpp
        tests/adaptive_tests.cpp
        tests/resource_tests.cpp)
    # The suite supplies its own main: the xmake gtest package ships gtest/gmock
    # but not the separate gtest_main archive.
    target_link_libraries(tessera_tests PRIVATE tessera::tessera GTest::gtest)
    set_target_properties(tessera_tests PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    tessera_enable_warnings(tessera_tests)
    # This test translation unit instantiates several large compile-time tables.
    target_compile_options(tessera_tests PRIVATE -fconstexpr-ops-limit=1000000000)
    add_test(NAME tessera_tests COMMAND tessera_tests)
    foreach(case IN ITEMS duplicate budget)
        if(case STREQUAL "duplicate")
            set(expected "duplicate key")
        else()
            set(expected "exceeds max_table_bytes")
        endif()
        add_test(NAME reject_${case}
            COMMAND ${CMAKE_COMMAND}
                -DCOMPILER=${CMAKE_CXX_COMPILER}
                -DINCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/include
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_fail_${case}.cpp
                "-DEXPECTED=${expected}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_compile_failure.cmake)
    endforeach()
endif()

option(TESSERA_BUILD_BENCHMARKS "Build standalone lookup benchmarks" OFF)
if(TESSERA_BUILD_BENCHMARKS)
    add_executable(tessera_lookup_benchmark benchmarks/lookup.cpp)
    target_link_libraries(tessera_lookup_benchmark PRIVATE tessera::tessera)
    tessera_enable_warnings(tessera_lookup_benchmark)
    target_compile_options(tessera_lookup_benchmark PRIVATE
        -O3 -fconstexpr-ops-limit=1000000000)
    add_executable(tessera_runtime_matrix EXCLUDE_FROM_ALL benchmarks/runtime_matrix.cpp)
    target_link_libraries(tessera_runtime_matrix PRIVATE tessera::tessera)
    tessera_enable_warnings(tessera_runtime_matrix)
    target_compile_options(tessera_runtime_matrix PRIVATE
        -O3 -fconstexpr-ops-limit=1000000000)
endif()
