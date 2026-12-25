# Tessera

Tessera 是一个仅头文件的 C++26 只读映射库，适用于固定键集合。库本身没有外部库依赖，使用 `std::string_view` 和 `std::string` 等标准库键类型。支持的构建环境为 GCC 16 与 C++26。

公共入口为 `<tessera/tessera.hpp>`。使用下面的 STL 风格 `make_map` 工厂创建映射，由构建器自动选择后端。

## STL 风格初始化

指定一次键和值的类型，再提供普通花括号键值对。工厂自动推导元素数量，构造和后端选择均在常量求值期间完成。

```cpp
#include <tessera/tessera.hpp>
#include <string_view>

constexpr auto codes = tessera::make_map<int, std::string_view>({
    {200, "OK"},
    {404, "Not Found"},
    {500, "Internal Error"}
});
static_assert(codes.at(200) == "OK");

constexpr auto methods = tessera::make_map<std::string_view, int>({
    {"GET", 1},
    {"POST", 2},
    {"PATCH", 3}
});
static_assert(methods.contains("GET"));

auto found = methods.find("POST");
if (found != methods.end()) {
    int code = found->second;
    // 使用 code。
}
```

返回类型为 `adaptive_map<Key, Value, N>`。map 按声明顺序保存键值对，并提供只读迭代器。值不需要默认构造函数。map 只读，不提供插入、删除、`operator[]` 或值修改。

### 数组构造

也可以传入已有的 `std::array<std::pair<Key, Value>, N>`，数组内容必须能在常量求值期间使用。空 map 可通过无参数工厂构造。

```cpp
#include <array>
#include <utility>

constexpr std::array<std::pair<int, int>, 2> entries{{
    {10, 100}, {11, 200}
}};
constexpr auto numbers = tessera::make_map(entries);
constexpr auto empty = tessera::make_map<int, int>();
static_assert(numbers.at(10) == 100);
static_assert(empty.empty());
```

`adaptive_map` 也可以直接从同样的数组构造。其模板参数依次为 `Key`、`Value`、`N`、`Hash`、`Equal` 和 `Options`，后三项具有默认值。数组工厂提供相同的模板参数。自定义哈希与相等策略需要支持构造期间的常量求值。

## 查询与字符串键

公开查询和检查 API 包括以下操作。

| 操作 | 结果 |
| --- | --- |
| `find(query)` | 指向键值对的只读迭代器，未命中时返回 `end()` |
| `contains(query)` | 返回 `bool` 表示是否存在 |
| `count(query)` | 命中返回 `1`，未命中返回 `0` |
| `at(query)` | 返回值的只读引用，未命中时抛出 `tessera::out_of_range` |
| `value_assume_present(query)` | 返回值的只读引用，前置条件是键必须存在 |
| `size()`、`empty()` | 元素数量与是否为空 |
| `begin()`、`end()`、`cbegin()`、`cend()` | 按声明顺序只读迭代 |
| `verify()` | 编译期验证每个保存的键均能找到 |
| `report()` | 返回构造与元数据统计 |

使用默认策略时，字符串键 map 接受字符串字面量、`const char*`、`std::string_view` 和 `std::string` 查询。普通字符串查询每次查找只转换一次视图，查找和相等检查复用该视图。整数和枚举查询必须与键类型相同，不支持的查询由编译期约束拒绝。

`std::string_view` 键借用字符存储。字符串字面量具有足够的生命周期，其他被引用的存储必须比 map 存活更久。`std::string` 键拥有字符，仍需遵守标准库和常量求值规则。尤其是，动态分配的字符串存储通常不能从常量求值中保留到持久的 `constexpr` 对象。Tessera 不提供独立的字符串类。

## 构建报告

`report()` 返回 `build_report`，`backend_name(report.algorithm)` 返回所选后端名称。

| 字段 | 含义 |
| --- | --- |
| `algorithm` | 所选查询后端 |
| `key_count` | 保存的键值对数量 |
| `slot_count` | 所选布局的逻辑槽数 |
| `metadata_bytes` | 持久查找状态的 `sizeof`，不包含保存的键值对 |
| `search_attempts` | 在各槽规模下尝试的种子候选总数 |
| `selected_byte_count` | 所选布局保留的字符串字节位置数量 |
| `feature_work` | 候选字符串字节位置评分所扫描的键数 |
| `fallback_attempts` | PHastR 末层放置尝试数 |

构建器会在以下内部路径中选择。

- `empty` 与 `singleton` 处理零个和一个键。
- `direct` 处理整数范围，包括支持的带空洞或乱序声明布局。连续且按顺序声明的范围可以直接计算声明位置。
- `selected_bytes` 选择至多七个字符串字节位置，与长度组合后搜索无冲突槽映射。
- `perfect_hash` 执行一般单候选种子搜索。
- `phastr` 保留 PHastR 作为内部后备路径与对照基线，在其他搜索路径不可用或未成功时使用。

对于 `selected_bytes` 与 `perfect_hash`，查询计算一个候选槽并检查完整键。字符串长度或前缀检查可能提前拒绝查询。direct 路径验证范围映射。后端选择属于实现细节，不提供普适的速度保证。

三个工作量计数器分别对应不同构建阶段，不能换算为编译器操作数或耗时。每评分一个候选字节位置，`feature_work` 增加 `N`，不包含排序、签名更新、重复键验证和其他准备工作。`fallback_attempts` 统计末层尝试，不包含 PHastR 前层放置和哈希工作。最终选定后端之前，未成功搜索路径已经消耗的工作量也会保留在计数器中。

对象类型和存储容量取决于模板参数。使用默认策略时，整数、枚举和标准字符串键在 `2 <= N <= 256` 范围内的快速槽容量为 `bit_ceil(16 * N)`。整数和枚举 map 在 `257 <= N <= 4096` 范围内使用 `bit_ceil(2 * N)` 容量，因此只要键范围符合该容量与元数据预算，仍可使用 `direct`。其他配置没有快速槽存储，在两个或更多键时使用 PHastR。字符串特征选择适用于不超过 256 个键的集合。

快速存储和后备存储共用一个 variant，其大小足以容纳最大的备选状态。因此，即使逻辑布局很小，map 类型仍保留预定容量，包括直接查询不需要源位置表的情形。`metadata_bytes` 包含描述信息、预留容量、对齐和 variant 开销。评估存储时应结合 `sizeof(map)`，仅凭 `slot_count` 无法推断对象大小。

## 构建选项与限制

可通过 `adaptive_map` 或数组工厂的 `Options` 模板参数传入常量 `build_options`。

| 选项 | 默认值 | 约束范围 |
| --- | --- | --- |
| `optimize` | `objective::lookup_latency` | 构建目标，也可选 `objective::table_size` |
| `search_budget` | `100'000` | 各槽规模下尝试的种子候选总数 |
| `feature_search_budget` | `1'000'000` | 候选字符串字节位置评分所扫描的键数 |
| `phastr_attempt_budget` | `1000` | PHastR 末层放置尝试数 |
| `max_table_bytes` | `65'536` | 持久查找元数据，包含预留容量 |

```cpp
constexpr tessera::build_options options{
    .search_budget = 4096,
    .feature_search_budget = 100'000,
    .phastr_attempt_budget = 1000
};
constexpr auto tuned = tessera::make_map<
    int, int, 2, tessera::default_hash<int>, std::equal_to<>, options>(entries);
```

示例复用了数组构造示例中的 `entries`。各预算独立生效。

- `feature_search_budget = 0` 跳过贪心特征选择。若完整评分一个候选位置会超过剩余预算，便停止特征选择，转而使用完整键签名进行种子搜索。
- `search_budget = 0` 跳过种子搜索。direct 布局仍可成功，其他输入可能需要 PHastR。
- PHastR 耗尽 `phastr_attempt_budget` 后若仍需要末层放置尝试，构造失败。预算为零时不允许执行此类尝试。
- `max_table_bytes` 在搜索开始前按 map 类型的持久查找状态检查。超出限制将导致常量求值失败。选择较小的逻辑布局无法缩小固定存储。
- 这些选项不限制总编译耗时或编译器内存。重复检查、排序、哈希、PHastR 前层放置和编译器自身开销仍会消耗资源。应结合编译器常量求值限额、外部超时和受控构建并发进行资源保护。
- 构造使用 `consteval`。键和值必须适合常量求值，重复键在构造时被拒绝。
- 运行期查询读取 map 对象中保存的后端参数。编译期构造本身不保证编译器把每次查询都折叠为常量。

## 构建

包含 `<tessera/tessera.hpp>`，并将仓库的 `include` 目录加入编译器搜索路径，或者链接 CMake 接口目标 `tessera::tessera`。库本身不需要外部包或链接二进制库。演示使用 `<print>`，在 GCC 下需要 `stdc++exp`。测试配置会下载 GoogleTest。

可以通过以下命令直接编译演示。

```bash
g++ -std=c++26 -O2 -Iinclude src/main.cpp -o tessera_demo -lstdc++exp
./tessera_demo
```

使用 CMake 3.30 或更高版本构建并运行测试。

```bash
cmake -S . -B build/ci -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/ci --parallel 4
ctest --test-dir build/ci --output-on-failure
./build/ci/tessera_demo
```

可选 benchmark 目标可单独构建。

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_DEMO=OFF -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench --parallel 4 --target tessera_lookup_benchmark
./build/bench/tessera_lookup_benchmark
```

运行时矩阵、编译资源探针、测量边界及前后测量状态见[测量说明](benchmarks/PERFORMANCE.md)。

## 演示

演示使用普通花括号键值对展示 HTTP 方法、RNA 密码子和稠密整数键，打印后端报告，并展示迭代器式 `find`、`at` 和成员检查。

## 许可证

[MITNC-1.0](LICENSE) 是从 MIT 派生的 source-available 许可证。许可证按原条款排除 Anthropic、PBC 及其关联方。完整条款见 [LICENSE](LICENSE)。
