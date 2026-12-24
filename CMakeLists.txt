cmake_minimum_required(VERSION 3.30)
project(Tessera VERSION 1.0.0 LANGUAGES CXX)

add_library(tessera INTERFACE)
add_library(tessera::tessera ALIAS tessera)
target_include_directories(tessera INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(tessera INTERFACE cxx_std_26)

function(tessera_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

option(TESSERA_BUILD_DEMO "Build the std::print demo" ON)
if(TESSERA_BUILD_DEMO)
    add_executable(tessera_demo src/main.cpp)
    target_link_libraries(tessera_demo PRIVATE tessera::tessera)
    set_target_properties(tessera_demo PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

    tessera_enable_warnings(tessera_demo)
    # libstdc++'s <print> symbols live in the separate stdc++exp library. clang in
    # GNU mode also uses libstdc++ on the Linux CI runner.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR
       (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU"))
        target_link_libraries(tessera_demo PRIVATE stdc++exp)
    endif()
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
    add_executable(tessera_tests tests/tessera_tests.cpp)
    # The suite supplies its own main: the xmake gtest package ships gtest/gmock
    # but not the separate gtest_main archive.
    target_link_libraries(tessera_tests PRIVATE tessera::tessera GTest::gtest)
    set_target_properties(tessera_tests PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    tessera_enable_warnings(tessera_tests)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(tessera_tests PRIVATE -fconstexpr-ops-limit=1000000000)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(tessera_tests PRIVATE -fconstexpr-steps=1000000000)
    elseif(MSVC)
        # This test translation unit instantiates several large compile-time tables.
        target_compile_options(tessera_tests PRIVATE /constexpr:steps1000000000 /bigobj)
    endif()
    add_test(NAME tessera_tests COMMAND tessera_tests)
endif()

function(tessera_add_benchmark_targets prefix source size_define sizes_var frozen_define)
    foreach(n IN LISTS ${sizes_var})
        set(target ${prefix}_${n})
        add_executable(${target} ${source})
        target_compile_definitions(${target} PRIVATE ${size_define}=${n})
        target_link_libraries(${target} PRIVATE
            tessera::tessera benchmark::benchmark frozen::frozen unordered_dense::unordered_dense)
        set_target_properties(${target} PROPERTIES
            CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        tessera_enable_warnings(${target})
        # This translation unit instantiates several compile-time tables (Tessera
        # plus the competitors), so it needs a raised constant-evaluation
        # allowance at every size, not only for the large ones.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE -fconstexpr-ops-limit=1000000000)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${target} PRIVATE -fconstexpr-steps=1000000000)
        endif()
        # frozen's constexpr constructor exceeds GCC's practical evaluation memory
        # at this size, even with the raised operation allowance.
        if(n GREATER_EQUAL 16384)
            target_compile_definitions(${target} PRIVATE ${frozen_define}=0)
        endif()
    endforeach()
endfunction()

option(TESSERA_BUILD_BENCHMARKS
    "Build the Google Benchmark comparison suite (fetches pinned third-party sources)" OFF)
if(TESSERA_BUILD_BENCHMARKS)
    include(FetchContent)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    set(frozen.installation OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(google_benchmark
        URL https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz
        URL_HASH SHA256=acc5c7c0fbed855c4aaa2d7c3c36fb82b0c15c28f4e151e3f679c2fc0aa404af
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_Declare(frozen
        URL https://github.com/serge-sans-paille/frozen/archive/refs/tags/1.2.0.tar.gz
        URL_HASH SHA256=ed8339c017d7c5fe019ac2c642477f435278f0dc643c1d69d3f3b1e95915e823
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_Declare(unordered_dense
        URL https://github.com/martinus/unordered_dense/archive/refs/tags/v5.4.0.tar.gz
        URL_HASH SHA256=76748ef4b3386fa6df5afc3433984bcc37582de7bced8ffbf5f6de04252efb98
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(google_benchmark frozen unordered_dense)

    # One executable per N keeps template instantiation and constexpr work bounded.
    set(TESSERA_BENCHMARK_SIZES "64;256;1024;4096;16384" CACHE STRING
        "Semicolon-separated key counts for tessera_bench_<N> targets")
    # Workload-shaped suite: realistic variable-length keys and mixed traffic.
    set(TESSERA_SCENARIO_SIZES "256;4096;16384" CACHE STRING
        "Semicolon-separated key counts for tessera_scenarios_<N> targets")

    tessera_add_benchmark_targets(tessera_bench benchmarks/tessera_benchmarks.cpp
        TESSERA_BENCH_N TESSERA_BENCHMARK_SIZES TESSERA_BENCH_WITH_FROZEN)
    tessera_add_benchmark_targets(tessera_scenarios benchmarks/tessera_scenarios.cpp
        TESSERA_SCENARIO_N TESSERA_SCENARIO_SIZES TESSERA_SCENARIO_WITH_FROZEN)

    # Real vocabularies at their natural sizes: chemical elements, RNA codons
    # and stock tickers.  One executable; the datasets are fixed.
    add_executable(tessera_datasets benchmarks/tessera_datasets.cpp)
    target_include_directories(tessera_datasets PRIVATE src)
    target_compile_definitions(tessera_datasets PRIVATE TESSERA_DATASETS_WITH_FROZEN=1)
    target_link_libraries(tessera_datasets PRIVATE
        tessera::tessera benchmark::benchmark frozen::frozen unordered_dense::unordered_dense)
    set_target_properties(tessera_datasets PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    tessera_enable_warnings(tessera_datasets)
    # Several compile-time tables in one translation unit.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(tessera_datasets PRIVATE -fconstexpr-ops-limit=1000000000)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(tessera_datasets PRIVATE -fconstexpr-steps=1000000000)
    endif()
endif()
