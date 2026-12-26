cmake_minimum_required(VERSION 3.30)
project(Tessera VERSION 1.0.0 LANGUAGES CXX)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

add_library(tessera INTERFACE)
add_library(tessera::tessera ALIAS tessera)
target_include_directories(tessera INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_features(tessera INTERFACE cxx_std_26)
# std::define_static_array in <meta> is still behind GCC's reflection flag.
target_compile_options(tessera INTERFACE -freflection)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(WARNING "Tessera currently supports GCC only; other compilers are not tested")
endif()

function(tessera_enable_warnings target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
endfunction()

# Defaults are ON for a top-level build and OFF when Tessera is embedded via
# add_subdirectory or FetchContent.
option(TESSERA_BUILD_DEMO "Build the std::print demo" ${PROJECT_IS_TOP_LEVEL})
if(TESSERA_BUILD_DEMO)
    add_executable(tessera_demo src/main.cpp)
    target_link_libraries(tessera_demo PRIVATE tessera::tessera)
    set_target_properties(tessera_demo PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

    tessera_enable_warnings(tessera_demo)
    # libstdc++'s <print> symbols live in the separate stdc++exp library.
    target_link_libraries(tessera_demo PRIVATE stdc++exp)
endif()

option(TESSERA_BUILD_TESTS "Build the Tessera test executable" ${PROJECT_IS_TOP_LEVEL})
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
        tests/test_main.cpp
        tests/hash_verification_test.cpp
        tests/phastr_map_tests.cpp
        tests/phastr_edges_tests.cpp
        tests/phastr_resource_tests.cpp
        tests/phastr_multilevel_tests.cpp)
    # The suite supplies its own main so both build systems use the same entry.
    target_link_libraries(tessera_tests PRIVATE tessera::tessera GTest::gtest)
    set_target_properties(tessera_tests PROPERTIES
        CXX_STANDARD 26 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    tessera_enable_warnings(tessera_tests)
    # This test translation unit instantiates several large compile-time tables.
    target_compile_options(tessera_tests PRIVATE -fconstexpr-ops-limit=1000000000)
    add_test(NAME tessera_tests COMMAND tessera_tests)
    add_test(NAME reject_duplicate
        COMMAND ${CMAKE_COMMAND}
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DINCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/include
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_fail_duplicate.cpp
            "-DEXPECTED=duplicate key"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_compile_failure.cmake)
endif()

install(TARGETS tessera EXPORT TesseraTargets)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT TesseraTargets
    FILE TesseraTargets.cmake
    NAMESPACE tessera::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)
configure_package_config_file(
    cmake/TesseraConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/TesseraConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/TesseraConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/TesseraConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/TesseraConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Tessera)
