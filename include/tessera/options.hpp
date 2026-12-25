#ifndef TESSERA_OPTIONS_HPP
#define TESSERA_OPTIONS_HPP
#include <cstddef>
#include <string_view>
namespace tessera {
enum class objective { lookup_latency, table_size };
struct build_options {
    objective optimize = objective::lookup_latency;
    std::size_t search_budget = 100'000;
    std::size_t max_table_bytes = 65'536;
    std::size_t feature_search_budget = 1'000'000;
    std::size_t phastr_attempt_budget = 1000;
};
enum class backend { empty, singleton, direct, selected_bytes, perfect_hash, phastr };
struct build_report {
    backend algorithm{};
    std::size_t key_count = 0;
    std::size_t slot_count = 0;
    std::size_t metadata_bytes = 0;
    std::size_t search_attempts = 0;
    std::size_t selected_byte_count = 0;
    std::size_t feature_work = 0;
    std::size_t fallback_attempts = 0;
};
constexpr std::string_view backend_name(backend value) noexcept {
    switch (value) {
    case backend::empty: return "empty";
    case backend::singleton: return "singleton";
    case backend::direct: return "direct";
    case backend::selected_bytes: return "selected_bytes";
    case backend::perfect_hash: return "perfect_hash";
    case backend::phastr: return "phastr";
    }
    return "unknown";
}
} // namespace tessera
#endif
