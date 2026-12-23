// A short tour of Tessera. Every table below is solved during constant
// evaluation; main() only performs lookups and formats results with std::print.
#include <tessera/tessera.hpp>

#include <array>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <utility>

using namespace std::literals;

inline constexpr auto http_items = std::to_array<std::pair<std::string_view, int>>({
    {"OK", 200}, {"CREATED", 201}, {"NO CONTENT", 204}, {"NOT FOUND", 404}});
inline constexpr auto http_status = tessera::make_map(http_items);

struct endpoint {
    std::string_view handler;
    std::uint32_t body_limit;
};

inline constexpr auto api_items = std::to_array<std::pair<std::string_view, endpoint>>({
    {"/health", endpoint{"health", 0}},
    {"/users", endpoint{"list_users", 0}},
    {"/users/:id", endpoint{"get_user", 0}},
    {"POST /users", endpoint{"create_user", 4096}},
    {"DELETE /users/42", endpoint{"delete_user", 0}}});
inline constexpr auto api = tessera::make_map(api_items);

static_assert(http_status.at("NO CONTENT"sv) == 204);
static_assert(api.contains("POST /users"));             // heterogeneous const char* query
static_assert(api.find("PATCH /users/42"sv) == api.end()); // never assumes a hit

// make_map deduces Key, Value and N from the std::array. A C array also works:
// tessera::make_map(route_array).  C++26 also allows a consteval function to
// catch a missing at():
consteval bool missing_key_is_catchable() {
    try {
        (void)http_status.at("TEAPOT"sv);
    } catch (const tessera::out_of_range&) {
        return true;
    }
    return false;
}
static_assert(missing_key_is_catchable());

// A C array of std::pair entries from compile-time data.
inline constexpr std::pair<int, int> route_pairs[] = {{1, 100}, {2, 101}, {4, 104}, {5, 105}};
inline constexpr auto route_ids = tessera::make_map(route_pairs);

consteval std::int32_t route_id(const auto& routes, std::int32_t path) {
    const auto it = routes.find(path);
    return it == routes.end() ? -1 : it->second;
}
static_assert(route_id(route_ids, 4) == 104);
static_assert(route_id(route_ids, 9) == -1);

int main() {
    std::print("HTTP status: CREATED -> {}\n", http_status.at("CREATED"sv));

    std::print("\nAPI endpoints (perfect-hash slot order):\n");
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
    std::print("route_id(route_ids, 4) -> {}\n", route_id(route_ids, 4));
    const auto status_copy = http_status;
    std::print("http_status == its copy: {}\n", http_status == status_copy ? "yes" : "no");
    std::print("stored entries: {}\n", http_status.size() + api.size() + route_ids.size());
}
