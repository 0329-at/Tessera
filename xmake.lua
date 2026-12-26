-- Build the demo by default; build and run the GoogleTest suite with:
--   xmake build tessera_tests && xmake run tessera_tests
--
-- On Windows/MSYS2 configure xmake with the MinGW platform and SDK first:
--   xmake f -p mingw -a x86_64 --sdk=<MSYS2 ucrt64 prefix> -m release -y
add_rules("mode.debug", "mode.release")

-- Tessera currently targets GCC only. Both this file and CMakeLists.txt build
-- the same sources.

-- Keep compile_commands.json up to date for clangd/clice.
add_rules("plugin.compile_commands.autoupdate")

set_languages("c++26")
set_warnings("all", "extra", "pedantic")

add_requires("gtest 1.17.0", {optional = true})

target("tessera_demo")
    set_kind("binary")
    add_files("src/main.cpp")
    add_includedirs("include", {public = true})
    add_cxflags("-freflection", {force = true})
    -- libstdc++'s <print> symbols live in a separate library on the GCC
    -- platforms that ship it.
    if is_plat("linux") or is_plat("mingw") or is_plat("msys") then
        add_syslinks("stdc++exp")
    end

target("tessera_tests")
    set_kind("binary")
    add_files("tests/test_main.cpp", "tests/hash_verification_test.cpp",
              "tests/phastr_map_tests.cpp", "tests/phastr_edges_tests.cpp",
              "tests/phastr_resource_tests.cpp", "tests/phastr_multilevel_tests.cpp")
    add_includedirs("include")
    add_packages("gtest")
    add_cxflags("-freflection", {force = true})
    -- Large compile-time tables exceed GCC's default constant-evaluation
    -- allowance; CMake passes the same option to this target.
    add_cxflags("-fconstexpr-ops-limit=1000000000")
