#include <tessera/tessera.hpp>
#include <tessera/legacy.hpp>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
volatile std::uint64_t sink = 0;
template <class F>
std::uint64_t measure(std::string_view label, std::size_t count, F lookup) {
    std::uint64_t sum = 0;
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < count; ++i) sum += lookup(i);
    const auto elapsed = std::chrono::duration<double, std::nano>(
        std::chrono::steady_clock::now() - start).count();
    sink = sum;
    std::cout << label << ',' << elapsed / count << ',' << sum << '\n';
    return sum;
}
template <std::size_t N, bool Dense>
consteval auto integer_keys() {
    std::array<std::uint64_t, N> keys{};
    for (std::size_t i = 0; i < N; ++i)
        keys[i] = Dense ? i : tessera::detail::mix64(i + 51);
    return keys;
}
template <std::size_t N>
consteval auto string_storage() {
    std::array<std::array<char, 12>, N> text{};
    for (std::size_t i = 0; i < N; ++i) {
        const std::string_view pattern = "symbol-0000";
        for (std::size_t j = 0; j < pattern.size(); ++j) text[i][j] = pattern[j];
        text[i][7] = static_cast<char>('A' + (i / 26) % 26);
        text[i][8] = static_cast<char>('A' + i % 26);
    }
    return text;
}
template <std::size_t N> inline constexpr auto strings = string_storage<N>();
template <std::size_t N>
consteval auto string_keys() {
    std::array<std::string_view, N> keys{};
    for (std::size_t i = 0; i < N; ++i) keys[i] = {strings<N>[i].data(), 11};
    return keys;
}
template <const auto& Keys>
void run(std::string_view name, std::size_t count) {
    constexpr auto N = Keys.size();
    using K = typename std::remove_cvref_t<decltype(Keys)>::value_type;
    constexpr auto old = tessera::make_phastr_map([] {
        std::array<std::pair<K, std::size_t>, N> entries{};
        for (std::size_t i = 0; i < N; ++i) entries[i] = {Keys[i], i};
        return entries;
    }());
    constexpr auto adaptive = tessera::make_map([] {
        std::array<std::pair<K, std::size_t>, N> entries{};
        for (std::size_t i = 0; i < N; ++i) entries[i] = {Keys[i], i};
        return entries;
    }());
    std::unordered_map<K, std::size_t> standard;
    for (std::size_t i = 0; i < N; ++i) standard.emplace(Keys[i], i);
    std::vector<K> queries(count);
    std::vector<std::string> owned;
    if constexpr (std::same_as<K, std::string_view>) owned.resize(count);
    std::uint64_t random = 0x123456789abcdefULL;
    auto next = [&] { random ^= random << 13; random ^= random >> 7; random ^= random << 17; return random; };
    const auto report = adaptive.report();
    std::cout << "# " << name << " N=" << N << " backend="
              << tessera::backend_name(report.algorithm) << " metadata="
              << report.metadata_bytes << " attempts=" << report.search_attempts << '\n';
    for (int mode = 0; mode < 3; ++mode) {
        std::uint64_t expected = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto source = next() % N;
            const bool hit = mode == 0 || (mode == 2 && (next() & 1));
            if constexpr (std::same_as<K, std::string_view>) {
                owned[i] = std::string(Keys[source]);
                if (!hit) owned[i][0] = '!';
                queries[i] = owned[i];
            } else queries[i] = hit ? Keys[source] : static_cast<K>(N + 10000 + source);
            expected += hit ? source : N;
        }
        const std::string prefix = std::string(name) + (mode == 0 ? "/hit/" : mode == 1 ? "/miss/" : "/mixed/");
        const auto adaptive_sum = measure(prefix + "stl_adaptive", count, [&](std::size_t i) {
            const auto found = adaptive.find(queries[i]);
            return found == adaptive.end() ? N : found->second;
        });
        const auto b = measure(prefix + "phastr", count, [&](std::size_t i) {
            const auto found = old.find(queries[i]);
            return found == old.end() ? N : found->second;
        });
        const auto c = measure(prefix + "unordered", count, [&](std::size_t i) {
            const auto found = standard.find(queries[i]);
            return found == standard.end() ? N : found->second;
        });
        if (adaptive_sum != expected || b != expected || c != expected) {
            std::cerr << "Query checksum mismatch\n"; std::exit(1);
        }
    }
}
}
inline constexpr auto dense8 = integer_keys<8, true>();
inline constexpr auto dense128 = integer_keys<128, true>();
inline constexpr auto sparse8 = integer_keys<8, false>();
inline constexpr auto sparse128 = integer_keys<128, false>();
inline constexpr auto text8 = string_keys<8>();
inline constexpr auto text128 = string_keys<128>();
int main(int argc, char** argv) {
    const auto count = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 500000;
    if (count == 0) return 1;
    std::cout << "# Independent hot-cache queries, elapsed ns/query including loop overhead\n";
    std::cout << "workload,ns_per_query,checksum\n";
    run<dense8>("dense8", count);
    run<dense128>("dense128", count);
    run<sparse8>("sparse8", count);
    run<sparse128>("sparse128", count);
    run<text8>("string8", count);
    run<text128>("string128", count);
}