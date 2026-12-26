-- Top-level build:
--   xmake build tessera_demo tessera_tests && xmake run tessera_tests
-- Consumer projects can pull the header-only library in with:
--   includes("path/to/Tessera")
--   add_deps("tessera")
--
-- On Windows/MSYS2 configure xmake with the MinGW platform and SDK first:
--   xmake f -p mingw -a x86_64 --sdk=<MSYS2 ucrt64 prefix> -m release -y
add_rules("mode.debug", "mode.release")

-- Keep compile_commands.json up to date for clangd/clice.
add_rules("plugin.compile_commands.autoupdate")

-- Tessera currently targets GCC only. Both this file and CMakeLists.txt build
-- the same sources.
add_requires("gtest 1.17.0", {optional = true})

target("tessera")
    set_kind("headeronly")
    set_languages("c++26")
    add_headerfiles("include/(tessera/**.hpp)")
    add_includedirs("include", {public = true})
    add_cxflags("-freflection", {public = true, force = true})

target("tessera_demo")
    set_kind("binary")
    set_languages("c++26")
    set_warnings("all", "extra", "pedantic")
    add_files("src/main.cpp")
    add_deps("tessera")
    -- libstdc++'s <print> symbols live in a separate library on the GCC
    -- platforms that ship it.
    if is_plat("linux") or is_plat("mingw") or is_plat("msys") then
        add_syslinks("stdc++exp")
    end

target("tessera_tests")
    set_kind("binary")
    set_languages("c++26")
    set_warnings("all", "extra", "pedantic")
    add_files("tests/test_main.cpp", "tests/hash_verification_test.cpp",
              "tests/phastr_map_tests.cpp", "tests/phastr_edges_tests.cpp",
              "tests/phastr_resource_tests.cpp", "tests/phastr_multilevel_tests.cpp")
    add_deps("tessera")
    add_packages("gtest")
    -- Large compile-time tables exceed GCC's default constant-evaluation
    -- allowance; CMake passes the same option to this target.
    add_cxflags("-fconstexpr-ops-limit=1000000000")
