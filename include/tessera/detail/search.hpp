#ifndef TESSERA_DETAIL_SEARCH_HPP
#define TESSERA_DETAIL_SEARCH_HPP

#include <tessera/options.hpp>
#include <tessera/detail/solver.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>
#include <vector>

namespace tessera::detail {

template <std::size_t N>
using source_id = std::conditional_t<(N <= 255), std::uint8_t,
                  std::conditional_t<(N <= 65535), std::uint16_t, std::uint32_t>>;

struct search_description {
    backend algorithm = backend::empty;
    std::size_t slots = 0;
    std::size_t attempts = 0;
    std::uint64_t seed = 0;
    std::uint64_t minimum = 0;
    bool identity_direct = false;
    std::array<std::size_t, 8> positions{};
    std::size_t position_count = 0;
    std::size_t feature_work = 0;
    std::size_t fallback_attempts = 0;
    std::size_t minimum_length = 0;
    std::size_t maximum_length = 0;
    std::uint64_t length_mask = 0;
    bool shared_first_byte = false;
    unsigned char first_byte = 0;
};

constexpr bool reject_string(std::string_view text, const search_description& d) noexcept {
    if (text.size() < d.minimum_length || text.size() > d.maximum_length) return true;
    if (d.maximum_length < 64 && ((d.length_mask >> text.size()) & 1) == 0) return true;
    return d.shared_first_byte && static_cast<unsigned char>(text.front()) != d.first_byte;
}

constexpr std::uint64_t numeric_code(auto value) noexcept {
    return static_cast<std::uint64_t>(value);
}

constexpr std::uint64_t sampled_signature(std::string_view text,
                                          const search_description& d) noexcept {
    // Length and at most seven selected bytes form an injective feature on
    // the known vocabulary. Arbitrary input still requires full equality.
    std::uint64_t feature = text.size();
    for (std::size_t i = 0; i < d.position_count; ++i) {
        const auto p = d.positions[i];
        const auto byte = p < text.size() ? static_cast<unsigned char>(text[p]) : 0u;
        feature = feature * 257u + byte + 1u;
    }
    return feature;
}

constexpr std::size_t search_slot(std::uint64_t signature, std::uint64_t seed,
                                  std::size_t slots) noexcept {
    return static_cast<std::size_t>(mix64(signature + seed)) & (slots - 1);
}

template <class S>
constexpr void validate_keys(const S& Keys) {
    using K = typename S::key_type;
    static_assert(S::is_string || std::is_integral_v<K> || std::is_enum_v<K>,
                  "Tessera search supports string views, integers and enums");
    static_assert(S::size < (std::numeric_limits<std::uint32_t>::max)());
    std::array<std::size_t, S::size> order{};
    for (std::size_t i = 0; i < S::size; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&Keys](std::size_t a, std::size_t b) {
        return Keys[a] < Keys[b];
    });
    for (std::size_t i = 1; i < S::size; ++i)
        if (Keys[order[i - 1]] == Keys[order[i]])
            throw construction_error{"tessera::make_map duplicate key"};
}

template <class S>
constexpr search_description select_features(const S& keys, std::size_t budget) {
    constexpr auto N = S::size;
    search_description d{};
    d.algorithm = backend::selected_bytes;
    std::array<std::uint64_t, N> features{};
    std::array<std::size_t, N> order{};
    std::size_t max_length = 0;
    for (std::size_t i = 0; i < N; ++i) {
        features[i] = keys[i].size(); order[i] = i;
        max_length = std::max(max_length, keys[i].size());
    }
    auto fallback = [&] { d.algorithm = backend::perfect_hash; d.position_count = 0; return d; };
    if (budget == 0) return fallback();
    for (std::size_t step = 0; step <= 7; ++step) {
        std::sort(order.begin(), order.end(), [&](auto a, auto b) { return features[a] < features[b]; });
        bool unique = true;
        for (std::size_t i = 1; i < N; ++i) unique &= features[order[i-1]] != features[order[i]];
        if (unique) return d;
        if (step == 7) return fallback();
        std::size_t best_score = 0, best_position = max_length;
        for (std::size_t p = 0; p < max_length; ++p) {
            bool selected = false;
            for (std::size_t j = 0; j < d.position_count; ++j) selected |= d.positions[j] == p;
            if (selected) continue;
            if (N > budget - d.feature_work) return fallback();
            d.feature_work += N;
            std::array<std::size_t, 257> histogram{};
            std::array<std::size_t, 257> stamps{};
            std::size_t group = 0, group_size = 0, score = 0;
            for (std::size_t at = 0; at < N; ++at) {
                if (at == 0 || features[order[at]] != features[order[at-1]]) { ++group; group_size = 0; }
                const auto text = keys[order[at]];
                const auto byte = p < text.size() ? static_cast<unsigned char>(text[p]) + 1u : 0u;
                if (stamps[byte] != group) { stamps[byte] = group; histogram[byte] = 0; }
                score += group_size - histogram[byte];
                ++histogram[byte]; ++group_size;
            }
            if (score > best_score) { best_score = score; best_position = p; }
        }
        if (best_score == 0) return fallback();
        d.positions[d.position_count++] = best_position;
        for (std::size_t i = 0; i < N; ++i) features[i] = sampled_signature(keys[i], d);
    }
    return fallback();
}
template <build_options Options, class S>
constexpr search_description search_keys(const S& Keys) {
    using K = typename S::key_type;
    constexpr std::size_t N = S::size;
    using id = source_id<N>;
    validate_keys(Keys);
    search_description d{};
    if constexpr (N == 0) return d;
    if constexpr (N == 1) { d.algorithm = backend::singleton; d.slots = 1; return d; }
    if constexpr (!S::is_string) {
        K lo = Keys[0], hi = Keys[0];
        for (std::size_t i = 1; i < N; ++i) {
            if (Keys[i] < lo) lo = Keys[i];
            if (Keys[i] > hi) hi = Keys[i];
        }
        const std::uint64_t span = numeric_code(hi) - numeric_code(lo);
        const std::size_t multiplier = Options.optimize == objective::table_size ? 2 : 8;
        if (span < N * multiplier && span < Options.max_table_bytes / sizeof(id)) {
            d.algorithm = backend::direct;
            d.minimum = numeric_code(lo);
            d.slots = static_cast<std::size_t>(span) + 1;
            d.identity_direct = d.slots == N;
            for (std::size_t i = 0; i < N; ++i)
                d.identity_direct &= numeric_code(Keys[i]) - d.minimum == i;
            return d;
        }
    }
    if constexpr (S::is_string && N <= 256) d = select_features(Keys, Options.feature_search_budget);
    else d.algorithm = backend::perfect_hash;
    if constexpr (S::is_string) {
        d.minimum_length = Keys[0].size();
        d.maximum_length = Keys[0].size();
        d.shared_first_byte = !Keys[0].empty();
        if (!Keys[0].empty()) d.first_byte = static_cast<unsigned char>(Keys[0].front());
        for (std::size_t i = 0; i < N; ++i) {
            const auto text = Keys[i];
            d.minimum_length = std::min(d.minimum_length, text.size());
            d.maximum_length = std::max(d.maximum_length, text.size());
            if (text.size() < 64) d.length_mask |= std::uint64_t{1} << text.size();
            if (text.empty() || static_cast<unsigned char>(text.front()) != d.first_byte)
                d.shared_first_byte = false;
        }
    }
    std::array<std::uint64_t, N> signatures{};
    for (std::size_t i = 0; i < N; ++i)
        signatures[i] = [&] {
            if constexpr (S::is_string)
                return d.algorithm == backend::selected_bytes ? sampled_signature(Keys[i], d)
                                                               : hash_bytes(Keys[i]);
            else return numeric_code(Keys[i]);
        }();
    // Search power-of-two ranges so the emitted query uses a mask, not division.
    // Small ranges receive a bounded share, leaving budget for sparser tables.
    std::size_t slots = std::bit_ceil(N);
    const auto max_slots = std::min<std::size_t>(Options.max_table_bytes / sizeof(id),
                                                std::bit_ceil(N * 16));
    while (slots <= max_slots && d.attempts < Options.search_budget) {
        std::vector<std::size_t> occupied(slots, 0);
        const auto trials = std::min<std::size_t>(Options.search_budget - d.attempts,
            Options.optimize == objective::table_size ? 2048 : 128);
        for (std::size_t attempt = 0; attempt < trials; ++attempt) {
            ++d.attempts;
            d.seed = mix64(d.attempts * 0x9e3779b97f4a7c15ULL);
            bool collision = false;
            for (std::size_t i = 0; i < N; ++i) {
                const auto slot = search_slot(signatures[i], d.seed, slots);
                if (occupied[slot] == d.attempts) { collision = true; break; }
                occupied[slot] = d.attempts;
            }
            if (!collision) { d.slots = slots; return d; }
        }
        if (slots > max_slots / 2) break;
        slots *= 2;
    }
    d.algorithm = backend::phastr;
    d.slots = N;
    d.position_count = 0;
    return d;
}

} // namespace tessera::detail
#endif