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
