#include <tessera/tessera.hpp>

#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto http_methods = tessera::make_map<std::string_view, std::string_view>({
    {"GET"sv, "read"sv},
    {"POST"sv, "create"sv},
    {"PATCH"sv, "partial update"sv},
    {"DELETE"sv, "remove"sv}});

constexpr auto rna_codes = tessera::make_map<std::string_view, char>({
    {"AUG"sv, 'M'},
    {"UAA"sv, '*'},
    {"UGG"sv, 'W'},
    {"UUU"sv, 'F'}});

constexpr auto dense_values = tessera::make_map<int, int>({
    {10, 100}, {11, 200}, {12, 300}, {13, 400}});

static_assert(http_methods.size() == 4);
static_assert(http_methods.contains("POST"sv));
static_assert(http_methods["PATCH"sv] == "partial update"sv);
static_assert(!http_methods.contains("CONNECT"sv));
static_assert(rna_codes["AUG"sv] == 'M');
static_assert(dense_values[12] == 300);

int main() {
    if (const auto found = http_methods.find("POST"sv); found != http_methods.end())
        std::print("{} -> {}\n", found->first, found->second);
    if (const auto found = rna_codes.find("AUG"sv); found != rna_codes.end())
        std::print("{} -> {}\n", found->first, found->second);
    std::print("12 -> {} (known member: {})\n", dense_values[12],
               dense_values.contains(12) ? "yes" : "no");
    std::print("CONNECT present: {}\n", http_methods.contains("CONNECT"sv) ? "yes" : "no");
}
