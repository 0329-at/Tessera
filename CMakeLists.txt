cmake_minimum_required(VERSION 3.28)
project(Tessera VERSION 1.0.0 LANGUAGES CXX)

add_library(tessera INTERFACE)
add_library(tessera::tessera ALIAS tessera)
target_include_directories(tessera INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(tessera INTERFACE cxx_std_23)

function(tessera_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

option(TESSERA_BUILD_DEMO "Build the std::print demo (needs C++23 <print>)" ON)
if(TESSERA_BUILD_DEMO)
    add_executable(tessera_demo src/main.cpp)
    target_link_libraries(tessera_demo PRIVATE tessera::tessera)
    set_target_properties(tessera_demo PROPERTIES
        CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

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
        CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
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
    # Large tables need a higher constant-evaluation allowance for competitors.
    set(TESSERA_BENCHMARK_SIZES "64;256;1024;4096;16384" CACHE STRING
        "Semicolon-separated key counts for tessera_bench_<N> targets")
    foreach(n IN LISTS TESSERA_BENCHMARK_SIZES)
        add_executable(tessera_bench_${n} benchmarks/tessera_benchmarks.cpp)
        target_compile_definitions(tessera_bench_${n} PRIVATE TESSERA_BENCH_N=${n})
        target_link_libraries(tessera_bench_${n} PRIVATE
            tessera::tessera benchmark::benchmark frozen::frozen unordered_dense::unordered_dense)
        set_target_properties(tessera_bench_${n} PROPERTIES
            CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        tessera_enable_warnings(tessera_bench_${n})
        if(n GREATER_EQUAL 4096)
            if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                target_compile_options(tessera_bench_${n} PRIVATE
                    -fconstexpr-ops-limit=1000000000)
            elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                target_compile_options(tessera_bench_${n} PRIVATE
                    -fconstexpr-steps=1000000000)
            endif()
        endif()
        if(n GREATER_EQUAL 16384)
            # frozen's constexpr constructor exceeds GCC's practical evaluation
            # memory at this size, even with the raised operation allowance.
            target_compile_definitions(tessera_bench_${n} PRIVATE TESSERA_BENCH_WITH_FROZEN=0)
        endif()
    endforeach()

    # Workload-shaped suite: realistic variable-length keys and mixed traffic.
    set(TESSERA_SCENARIO_SIZES "256;4096;16384" CACHE STRING
        "Semicolon-separated key counts for tessera_scenarios_<N> targets")
    foreach(n IN LISTS TESSERA_SCENARIO_SIZES)
        add_executable(tessera_scenarios_${n} benchmarks/tessera_scenarios.cpp)
        target_compile_definitions(tessera_scenarios_${n} PRIVATE TESSERA_SCENARIO_N=${n})
        target_link_libraries(tessera_scenarios_${n} PRIVATE
            tessera::tessera benchmark::benchmark frozen::frozen unordered_dense::unordered_dense)
        set_target_properties(tessera_scenarios_${n} PROPERTIES
            CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        tessera_enable_warnings(tessera_scenarios_${n})
        if(n GREATER_EQUAL 4096)
            if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                target_compile_options(tessera_scenarios_${n} PRIVATE
                    -fconstexpr-ops-limit=1000000000)
            elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                target_compile_options(tessera_scenarios_${n} PRIVATE
                    -fconstexpr-steps=1000000000)
            endif()
        endif()
        if(n GREATER_EQUAL 16384)
            # Keep the same documented frozen constexpr-memory limit as above.
            target_compile_definitions(tessera_scenarios_${n} PRIVATE TESSERA_SCENARIO_WITH_FROZEN=0)
        endif()
    endforeach()
endif()
