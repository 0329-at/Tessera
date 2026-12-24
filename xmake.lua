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
add_requires("benchmark 1.9.5", {optional = true})
add_requires("frozen 1.2.0", {optional = true})
add_requires("unordered_dense v5.4.0", {optional = true})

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

-- One size per target keeps compile-time work bounded. CMake builds the full
-- 64..16384 sweep; this target is the quick N=1024 Google Benchmark comparison.
target("tessera_benchmark")
    set_kind("binary")
    add_files("benchmarks/tessera_benchmarks.cpp")
    add_includedirs("include")
    add_defines("TESSERA_BENCH_N=1024")
    -- Several compile-time tables in one translation unit exceed GCC's default
    -- constant-evaluation allowance.
    add_cxflags("-fconstexpr-ops-limit=1000000000")
    add_packages("benchmark", "frozen", "unordered_dense")

-- Real vocabularies: chemical elements, RNA codons and stock tickers.
target("tessera_datasets")
    set_kind("binary")
    add_files("benchmarks/tessera_datasets.cpp")
    add_includedirs("include", "src")
    add_defines("TESSERA_DATASETS_WITH_FROZEN=1")
    add_cxflags("-fconstexpr-ops-limit=1000000000")
    add_packages("benchmark", "frozen", "unordered_dense")

-- Multi-dimensional workload suite (variable-length keys, mixed skewed traffic).
-- CMake's tessera_scenarios_<N> targets build the complete 256/4096/16384 sweep.
target("tessera_scenarios")
    set_kind("binary")
    add_files("benchmarks/tessera_scenarios.cpp")
    add_includedirs("include")
    add_defines("TESSERA_SCENARIO_N=1024")
    -- Four datasets plus compile-time frozen tables exceed GCC's default budget.
    add_cxflags("-fconstexpr-ops-limit=1000000000")
    add_packages("benchmark", "frozen", "unordered_dense")
