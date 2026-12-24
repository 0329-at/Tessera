-- Build the demo by default; build and run the GoogleTest suite with:
--   xmake build tessera_tests && xmake run tessera_tests
add_rules("mode.debug", "mode.release")

-- Let xmake detect the host toolchain. The CMake build is the cross-platform
-- contract; this file is the optional quick, local iteration path.

-- Keep compile_commands.json up to date for clangd/clice.
add_rules("plugin.compile_commands.autoupdate")

set_languages("c++26")
set_warnings("all", "extra", "pedantic")

add_requires("gtest 1.17.0", {optional = true})

target("tessera_demo")
    set_kind("binary")
    add_files("src/main.cpp")
    add_includedirs("include", {public = true})
    -- libstdc++'s <print> symbols live in a separate library.  The CMake build,
    -- which is the cross-platform contract, links it only for GCC and for clang
    -- in GNU mode; here it is linked on the platforms that ship libstdc++.
    if is_plat("linux") or is_plat("mingw") or is_plat("msys") then
        add_syslinks("stdc++exp")
    end

target("tessera_tests")
    set_kind("binary")
    add_files("tests/tessera_tests.cpp")
    add_includedirs("include")
    add_packages("gtest")
    -- The randomized N=4096 table exceeds GCC's default constant-evaluation
    -- allowance; CMake passes the same option to this target.
    add_cxflags("-fconstexpr-ops-limit=1000000000")
