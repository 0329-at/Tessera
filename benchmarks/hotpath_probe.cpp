#include <tessera/tessera.hpp>
#include <array>
#include <cstdint>
#include <string_view>

constexpr auto dense = tessera::make_map<int, int>({{10,0},{11,1},{12,2},{13,3}});
constexpr auto words = tessera::make_map<std::string_view, int>({
    {"prefix_alpha",0},{"prefix_bravo",1},{"prefix_delta",2},{"prefix_gamma",3}});
using Dense = decltype(dense);
using Words = decltype(words);

extern "C" __attribute__((noinline)) int dense_visible(int key) {
    const auto found = dense.find(key);
    return found == dense.end() ? -1 : found->second;
}
extern "C" __attribute__((noinline)) int dense_opaque(const Dense& table, int key) {
    const auto found = table.find(key);
    return found == table.end() ? -1 : found->second;
}
extern "C" __attribute__((noinline)) int string_visible(const char* data, std::size_t length) {
    const auto found = words.find(std::string_view{data,length});
    return found == words.end() ? -1 : found->second;
}
extern "C" __attribute__((noinline)) int string_opaque(const Words& table, const char* data, std::size_t length) {
    const auto found = table.find(std::string_view{data,length});
    return found == table.end() ? -1 : found->second;
}