#include <tessera/legacy.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace {

template <std::size_t N>
constexpr bool all_permutations_preserve_entries() {
    std::array<std::pair<int, int>, N> original{};
    std::array<std::uint32_t, N> order{};
    for (std::size_t i = 0; i < N; ++i) {
        original[i] = {static_cast<int>(i), 100 + static_cast<int>(i)};
        order[i] = static_cast<std::uint32_t>(i);
    }
    do {
        auto items = original;
        tessera::detail::permute_items(items, order);
        for (std::size_t slot = 0; slot < N; ++slot)
            if (items[slot] != original[order[slot]]) return false;
    } while (std::next_permutation(order.begin(), order.end()));
    return true;
}

static_assert(all_permutations_preserve_entries<0>());
static_assert(all_permutations_preserve_entries<1>());
static_assert(all_permutations_preserve_entries<2>());
static_assert(all_permutations_preserve_entries<3>());
static_assert(all_permutations_preserve_entries<4>());
static_assert(all_permutations_preserve_entries<5>());
static_assert(all_permutations_preserve_entries<6>());

// Moving consumes the source, so a wrong traversal cannot accidentally pass
// by reading an entry a second time. The optional log makes fixed-point moves
// observable without depending on an exact move count for nontrivial cycles.
struct consuming_value {
    int value = -1;
    int* move_log = nullptr;

    constexpr consuming_value() = default;
    constexpr explicit consuming_value(int v, int* log = nullptr)
        : value(v), move_log(log) {}
    consuming_value(const consuming_value&) = delete;
    consuming_value& operator=(const consuming_value&) = delete;
    constexpr consuming_value(consuming_value&& other) noexcept
        : value(std::exchange(other.value, -1)), move_log(other.move_log) {
        if (move_log && value >= 0) ++move_log[value];
    }
    constexpr consuming_value& operator=(consuming_value&& other) noexcept {
        value = std::exchange(other.value, -1);
        move_log = other.move_log;
        if (move_log && value >= 0) ++move_log[value];
        return *this;
    }
};

// Two fixed points, a two-cycle, and a four-cycle. The four-cycle distinguishes
// the documented destination-to-source order from its inverse.
inline constexpr std::array<std::uint32_t, 8> mixed_order{0, 4, 6, 3, 7, 1, 2, 5};

constexpr auto consuming_items(int* move_log = nullptr) {
    std::array<std::pair<int, consuming_value>, 8> items{};
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].first = 100 + static_cast<int>(i);
        items[i].second.value = static_cast<int>(i);
        items[i].second.move_log = move_log;
    }
    return items;
}

constexpr bool consuming_cycles_preserve_entries() {
    auto items = consuming_items();
    tessera::detail::permute_items(items, mixed_order);
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].first != 100 + static_cast<int>(mixed_order[i]) ||
            items[i].second.value != static_cast<int>(mixed_order[i])) return false;
    return true;
}
static_assert(consuming_cycles_preserve_entries());
static_assert(!std::is_copy_constructible_v<consuming_value>);

// Both members forbid assignment and default construction. This extends the
// existing mapped-only pinned_value test to entry traits and complete map
// behavior, and ensures construction does not require default-filled arrays.
struct rigid_value {
    const int value;
    constexpr explicit rigid_value(int v) : value(v) {}
    rigid_value(const rigid_value&) = delete;
    constexpr rigid_value(rigid_value&&) = default;
    rigid_value& operator=(const rigid_value&) = delete;
    rigid_value& operator=(rigid_value&&) = delete;
    friend constexpr bool operator==(const rigid_value&, const rigid_value&) = default;
};

struct rigid_hash {
    constexpr std::uint64_t operator()(const rigid_value& key) const noexcept {
        return operator()(key.value);
    }
    constexpr std::uint64_t operator()(int key) const noexcept {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(key));
    }
};
struct rigid_equal {
    constexpr bool operator()(const rigid_value& lhs, const rigid_value& rhs) const noexcept {
        return lhs.value == rhs.value;
    }
    constexpr bool operator()(const rigid_value& lhs, int rhs) const noexcept {
        return lhs.value == rhs;
    }
};
using rigid_entry = std::pair<rigid_value, rigid_value>;
static_assert(std::is_move_constructible_v<rigid_entry>);
static_assert(!std::is_move_assignable_v<rigid_entry>);
static_assert(!std::is_copy_constructible_v<rigid_entry>);
static_assert(!std::is_default_constructible_v<rigid_entry>);

inline constexpr std::array<int, 8> rigid_keys{19, -7, 0, 41, 6, 101, -31, 8};
inline constexpr std::array<int, 8> rigid_values{190, -70, 0, 410, 60, 1010, -310, 80};

template <std::size_t... I>
consteval auto make_rigid_map(bool reversed, bool changed, std::index_sequence<I...>) {
    const auto source = [reversed](std::size_t i) {
        return reversed ? rigid_keys.size() - 1 - i : i;
    };
    return tessera::make_phastr_map<rigid_value, rigid_value, sizeof...(I), rigid_hash, rigid_equal>(
        std::array<rigid_entry, sizeof...(I)>{
            rigid_entry{rigid_value{rigid_keys[source(I)]},
                        rigid_value{rigid_values[source(I)] + (changed && source(I) == 4 ? 1 : 0)}}...});
}
inline constexpr auto rigid_map = make_rigid_map(false, false, std::make_index_sequence<8>{});
inline constexpr auto reversed_rigid_map = make_rigid_map(true, false, std::make_index_sequence<8>{});
inline constexpr auto changed_rigid_map = make_rigid_map(false, true, std::make_index_sequence<8>{});

template <class Map>
constexpr bool rigid_map_semantics(const Map& table) {
    if (table.size() != rigid_keys.size() || table.empty()) return false;
    if (table.cbegin() != table.begin() || table.cend() != table.end()) return false;
    std::array<bool, rigid_keys.size()> seen{};
    for (auto it = table.begin(); it != table.end(); ++it) {
        std::size_t source = 0;
        while (source < rigid_keys.size() && rigid_keys[source] != it->first.value) ++source;
        if (source == rigid_keys.size() || seen[source]) return false;
        seen[source] = true;
        if (it->second.value != rigid_values[source] || table.find(it->first.value) != it) return false;
        if (&table.at(it->first.value) != &it->second) return false;
    }
    for (std::size_t i = 0; i < rigid_keys.size(); ++i) {
        if (!seen[i] || !table.contains(rigid_keys[i]) || table.count(rigid_keys[i]) != 1) return false;
        if (table.at(rigid_keys[i]).value != rigid_values[i]) return false;
        if (table.find(rigid_value{rigid_keys[i]}) != table.find(rigid_keys[i])) return false;
    }
    for (int missing : {-100, -1, 1, 7, 42, 102})
        if (table.find(missing) != table.end() || table.contains(missing) || table.count(missing) != 0)
            return false;
    return true;
}
static_assert(rigid_map.verify());
static_assert(reversed_rigid_map.verify());
static_assert(changed_rigid_map.verify());
static_assert(rigid_map_semantics(rigid_map));
static_assert(rigid_map_semantics(reversed_rigid_map));
static_assert(rigid_map == reversed_rigid_map);
static_assert(reversed_rigid_map == rigid_map);
static_assert(!(rigid_map == changed_rigid_map));
static_assert(rigid_map.digest() == changed_rigid_map.digest());
static_assert(std::is_same_v<decltype(rigid_map.at(19)), const rigid_value&>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(*rigid_map.begin())>>);

} // namespace

TEST(RefactorPermutation, EveryPermutationThroughSixEntriesPreservesPairs) {
    EXPECT_TRUE(all_permutations_preserve_entries<0>());
    EXPECT_TRUE(all_permutations_preserve_entries<1>());
    EXPECT_TRUE(all_permutations_preserve_entries<2>());
    EXPECT_TRUE(all_permutations_preserve_entries<3>());
    EXPECT_TRUE(all_permutations_preserve_entries<4>());
    EXPECT_TRUE(all_permutations_preserve_entries<5>());
    EXPECT_TRUE(all_permutations_preserve_entries<6>());
}

TEST(RefactorPermutation, DisjointCyclesKeepMoveOnlyEntriesAndLeaveFixedPointsUntouched) {
    std::array<int, 8> moves{};
    auto items = consuming_items(moves.data());
    moves.fill(0);
    tessera::detail::permute_items(items, mixed_order);
    for (std::size_t slot = 0; slot < items.size(); ++slot) {
        SCOPED_TRACE(slot);
        EXPECT_EQ(items[slot].first, 100 + static_cast<int>(mixed_order[slot]));
        EXPECT_EQ(items[slot].second.value, static_cast<int>(mixed_order[slot]));
        if (mixed_order[slot] == slot) EXPECT_EQ(moves[slot], 0);
        else EXPECT_GT(moves[slot], 0);
    }
}

TEST(RefactorPermutation, IdentityDoesNotMoveEntries) {
    std::array<int, 8> moves{};
    auto items = consuming_items(moves.data());
    moves.fill(0);
    const std::array<std::uint32_t, 8> identity{0, 1, 2, 3, 4, 5, 6, 7};
    tessera::detail::permute_items(items, identity);
    for (std::size_t i = 0; i < items.size(); ++i) {
        EXPECT_EQ(items[i].first, 100 + static_cast<int>(i));
        EXPECT_EQ(items[i].second.value, static_cast<int>(i));
        EXPECT_EQ(moves[i], 0);
    }
}

TEST(RefactorMap, NonAssignableKeyAndValueFallbackPreservesEveryEntry) {
    EXPECT_TRUE(rigid_map_semantics(rigid_map));
    EXPECT_TRUE(rigid_map_semantics(reversed_rigid_map));
    EXPECT_TRUE(rigid_map == reversed_rigid_map);
    EXPECT_TRUE(reversed_rigid_map == rigid_map);
    EXPECT_FALSE(rigid_map == changed_rigid_map);
    EXPECT_FALSE(changed_rigid_map == rigid_map);
    EXPECT_EQ(rigid_map.digest(), changed_rigid_map.digest());
    EXPECT_THROW((void)rigid_map.at(42), tessera::out_of_range);
}

TEST(RefactorMap, MovingFallbackMapPreservesLookupAndIteration) {
    auto original = make_rigid_map(false, false, std::make_index_sequence<8>{});
    auto moved = std::move(original);
    EXPECT_TRUE(rigid_map_semantics(moved));
    EXPECT_TRUE(moved == reversed_rigid_map);
    EXPECT_EQ(moved.digest(), rigid_map.digest());
    EXPECT_THROW((void)moved.at(-1), tessera::out_of_range);
}