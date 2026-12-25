#include <tessera/tessera.hpp>
constexpr tessera::build_options options{.max_table_bytes = 1};
constexpr auto table = tessera::make_map<int, int, 3, tessera::default_hash<int>, std::equal_to<>, options>(
    std::array<std::pair<int,int>,3>{{{1,10},{100000,20},{200000,30}}});