#ifndef BUILD_EMPTY
#define BUILD_EMPTY 0
#endif
#ifndef PROBE_N
#define PROBE_N 8
#endif
#ifndef KEY_KIND
#define KEY_KIND 0
#endif
#ifndef KEY_LENGTH
#define KEY_LENGTH 12
#endif
#ifndef BUDGET
#define BUDGET 100000
#endif
#include <tessera/tessera.hpp>
#include <iostream>
#if BUILD_EMPTY
int main() { return 0; }
#else
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
using key_type = std::conditional_t<KEY_KIND == 2, std::string_view, std::uint64_t>;
inline constexpr auto text_storage = [] {
    std::array<std::array<char, KEY_LENGTH + 1>, PROBE_N> out{};
    for (std::size_t i = 0; i < PROBE_N; ++i) {
        for (std::size_t j = 0; j < KEY_LENGTH; ++j) out[i][j] = static_cast<char>('a' + ((i + 17 * j) % 26));
        auto x = i;
        for (std::size_t j = 0; j < 6 && j < KEY_LENGTH; ++j) { out[i][KEY_LENGTH - 1 - j] = static_cast<char>('A' + x % 26); x /= 26; }
    }
    return out;
}();
consteval auto make_entries() {
    std::array<std::pair<key_type, std::size_t>, PROBE_N> entries{};
    for (std::size_t i = 0; i < PROBE_N; ++i) {
#if KEY_KIND == 2
        entries[i] = {std::string_view{text_storage[i].data(), KEY_LENGTH}, i};
#elif KEY_KIND == 0
        entries[i] = {i, i};
#else
        std::uint64_t x = (i + 1) * 0x9e3779b97f4a7c15ULL; x ^= x >> 29; entries[i] = {x, i};
#endif
    }
    return entries;
}
constexpr tessera::build_options options{.search_budget = BUDGET};
constexpr auto table = tessera::make_map<key_type, std::size_t, PROBE_N, tessera::default_hash<key_type>, std::equal_to<>, options>(make_entries());
int main() {
    constexpr auto r = table.report();
    std::cout << "backend,attempts,metadata_bytes,slots,selected_bytes,sizeof_map_bytes\n" << tessera::backend_name(r.algorithm) << ',' << r.search_attempts << ',' << r.metadata_bytes << ',' << r.slot_count << ',' << r.selected_byte_count << ',' << sizeof(table) << '\n';
    return table.verify() ? 0 : 1;
}
#endif
