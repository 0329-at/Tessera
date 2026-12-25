-- Build the demo by default; build and run the GoogleTest suite with:
--   xmake build tessera_tests && xmake run tessera_tests
add_rules("mode.debug", "mode.release")

-- Tessera currently targets GCC only; the CMake build is the primary path and
-- this file is the optional quick, local iteration path.

-- Keep compile_commands.json up to date for clangd/clice.
add_rules("plugin.compile_commands.autoupdate")

set_languages("c++26")
set_warnings("all", "extra", "pedantic")

add_requires("gtest 1.17.0", {optional = true})

target("tessera_demo")
    set_kind("binary")
    add_files("src/main.cpp")
    add_includedirs("include", {public = true})
    -- libstdc++'s <print> symbols live in a separate library on the GCC
    -- platforms that ship it.
    if is_plat("linux") or is_plat("mingw") or is_plat("msys") then
        add_syslinks("stdc++exp")
    end

target("tessera_tests")
    set_kind("binary")
    add_files("tests/tessera_tests.cpp", "tests/hash_verification_test.cpp",
              "tests/refactor_tests.cpp",
              "tests/adaptive_tests.cpp", "tests/resource_tests.cpp")
    add_includedirs("include")
    add_packages("gtest")
    -- The randomized N=4096 table exceeds GCC's default constant-evaluation
    -- allowance; CMake passes the same option to this target.
    add_cxflags("-fconstexpr-ops-limit=1000000000")

target("tessera_lookup_benchmark")
    set_default(false)
    set_kind("binary")
    add_files("benchmarks/lookup.cpp")
    add_includedirs("include")
    add_cxflags("-O3", "-fconstexpr-ops-limit=1000000000")
