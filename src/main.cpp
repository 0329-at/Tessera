// A short tour of Tessera. Every map below is built during compilation;
// main() only formats results with C++23 std::print.
#include <tessera/tessera.hpp>

#include <array>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <utility>

using namespace std::literals;

// Explicit Key/Value types make each braced entry usable directly: no array,
// pair object or literal suffix is needed. The entry count is deduced.
inline constexpr auto http_status = tessera::make_map<std::string_view, int>(
    {"OK", 200}, {"CREATED", 201},
    {"NO CONTENT", 204}, {"NOT FOUND", 404});

struct endpoint {
    std::string_view handler;
    std::uint32_t body_limit;
};

inline constexpr auto api = tessera::make_map<std::string_view, endpoint>(
    {"/health", endpoint{"health", 0}},
    {"/users", endpoint{"list_users", 0}},
    {"/users/:id", endpoint{"get_user", 0}},
    {"POST /users", endpoint{"create_user", 4096}},
    {"DELETE /users/42", endpoint{"delete_user", 0}});

static_assert(http_status.at("NO CONTENT"sv) == 204);
static_assert(api.contains("POST /users"));            // heterogeneous const char* query
static_assert(api.find("PATCH /users/42"sv) == api.end()); // never assumes a hit

// Arrays of std::pair remain the natural spelling when entries are data.
// An integer-keyed map also serves as a structural non-type template argument.
inline constexpr auto route_ids = tessera::make_map(std::array{
    std::pair{1, 100},
    std::pair{2, 101},
    std::pair{4, 104},
    std::pair{5, 105},
});

template <auto Routes>
consteval std::int32_t route_id(std::int32_t path) {
    const auto it = Routes.find(path);
    return it == Routes.end() ? -1 : it->second;
}
static_assert(route_id<route_ids>(4) == 104);
static_assert(route_id<route_ids>(9) == -1);

int main() {
    std::print("HTTP status: CREATED -> {}\n", http_status.at("CREATED"sv));

    std::print("\nAPI endpoints (iteration order is unspecified):\n");
    for (const char* request : {"POST /users", "DELETE /nope"}) {
        if (const auto it = api.find(request); it != api.end()) {
            std::print("  {} -> {} (body limit {})\n", request, it->second.handler,
                       it->second.body_limit);
        } else {
            std::print("  {} -> not found\n", request);
        }
    }

    const std::string key = "POST /users"; // owning query type; lookup does not allocate
    std::print("\napi.at(std::string) -> {}\n", api.at(key).handler);
    std::print("route_id<route_ids>(4) -> {}\n", route_id<route_ids>(4));
    const auto status_copy = http_status;
    std::print("http_status == its copy: {}\n", http_status == status_copy ? "yes" : "no");
    std::print("stored entries: {}\n", http_status.size() + api.size() + route_ids.size());
}
