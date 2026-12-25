# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个仅头文件、零运行期依赖的 C++26 **编译期只读 map**。给定固定键集合，`make_map` 在常量求值期间选择后端与布局，运行期只执行查询。

## 理念

键集合已知时，很多工作无需留到运行期。`make_map` 是 `consteval` 函数：编译器检查重复键，选择 `direct`、字符串特征搜索、seed 搜索或 PHastR 等路径，并求出槽位布局。运行期只做定位与校验，用编译时间和编译器内存换取更短的查询路径。`build_options` 可以限制构建搜索的工作量；这些预算不是编译资源硬上限，详见[预算说明](#调整编译期预算)。

## 编译期算法

构建器先检查重复键。默认策略下，它根据键类型和编译期预算选择专用路径；自定义策略或其他多键配置使用 `phastr` 后备。

| 路径 | 编译期计算 |
| --- | --- |
| `direct` | 求整数或枚举的范围与跨度。范围足够紧凑时按偏移定位；有序连续范围可直接用声明序号，无需槽位表。 |
| `selected_bytes` | 对默认策略字符串且 `N <= 256`：按当前特征排序分组，用计数直方图评分字节位置，最多选择七个；再与长度组成签名搜索槽位。 |
| `perfect_hash` | 对键签名尝试 seed，混合后映射到 2 的幂槽数；找到无冲突的候选映射即采用。 |
| `phastr` | 后备路径：用 8 位 seed、旋转布局和分桶放置，把未能放置的键 bump 到后续层并 remap。 |

这些搜索由 `consteval` 驱动，运行期不执行候选枚举。`report()` 返回实际选中的后端、逻辑槽数、元数据大小，以及 seed 搜索、特征评分和后备放置的计数。可用[构建预算](#调整编译期预算)限制部分工作量。

## 快速开始

需要 C++26 和 GCC 16.2。将 `include` 目录加入编译器搜索路径。示例使用 `std::print`，在 GCC 16 下需要链接 `stdc++exp`。

```cpp
#include <tessera/tessera.hpp>

#include <print>
#include <string_view>

constexpr auto methods = tessera::make_map<std::string_view, std::string_view>({
    {"GET", "read"},
    {"POST", "create"},
    {"PATCH", "partial update"},
});

static_assert(methods.size() == 3);
static_assert(methods.at("POST") == "create");
static_assert(!methods.contains("DELETE"));
static_assert(methods.verify());

int main() {
  for (const auto& [method, action] : methods) {
    std::println("{} -> {}", method, action);
  }

  if (const auto it = methods.find("POST"); it != methods.end()) {
    const auto& [method, action] = *it;
    std::println("runtime lookup: {} -> {}", method, action);
  }
}
```

```bash
g++ -std=c++26 -O2 -Iinclude example.cpp -lstdc++exp -o example
./example
```

`find` 返回只读迭代器，未命中时等于 `end()`。`static_assert(methods.verify())` 在编译期检查每个成员键都能定位回自己的条目。structured bindings 把条目解包为命名的键和值。

## 从数组构建

`std::array<std::pair<Key, Value>, N>` 可以直接传给工厂；空 map 使用 `make_map<Key, Value>()`。

```cpp
#include <tessera/tessera.hpp>

#include <array>
#include <print>
#include <string_view>
#include <utility>

constexpr auto responses = std::to_array<std::pair<int, std::string_view>>({
    {200, "OK"},
    {404, "Not Found"},
    {500, "Internal Error"},
});
constexpr auto status_text = tessera::make_map(responses);

int main() {
  constexpr auto status = 404;
  if (const auto it = status_text.find(status); it != status_text.end()) {
    const auto& [code, text] = *it;
    std::println("{} {}", code, text);
  }
}
```

## 真实场景

下面的完整表直接使用仓库的 `src/datasets.hpp`；从仓库根目录编译时加上 `-I.`，并按快速开始的命令链接 `stdc++exp`。数据都在编译期求值，运行时只做查询。

### 元素原子量

元素符号到标准原子量的映射，共 92 项；未知符号返回未命中。

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

constexpr auto atomic_mass = tessera::make_map(tessera_datasets::elements);
static_assert(atomic_mass.size() == tessera_datasets::element_count);
static_assert(atomic_mass.verify());

int main() {
  for (const std::string_view symbol : {"Fe", "Au", "Xx"}) {
    if (const auto it = atomic_mass.find(symbol); it != atomic_mass.end()) {
      const auto& [name, mass] = *it;
      std::println("{}: {:.3f} u", name, mass);
    } else {
      std::println("{}: unknown element", symbol);
    }
  }
}
```

### RNA 密码子翻译

64 个密码子的完整映射；`*` 表示终止密码子。程序把 `AUGUUUUGGUAA` 翻译为 `MFW`。

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <cstddef>
#include <print>
#include <string>
#include <string_view>

constexpr auto codon_table = tessera::make_map(tessera_datasets::codons);
static_assert(codon_table.size() == tessera_datasets::codon_count);

std::string translate(std::string_view rna) {
  std::string protein;
  for (std::size_t offset = 0; offset + 3 <= rna.size(); offset += 3) {
    const auto it = codon_table.find(rna.substr(offset, 3));
    if (it == codon_table.end()) {
      protein += '?';
      continue;
    }
    if (it->second == '*')
      break;
    protein += it->second;
  }
  return protein;
}

int main() {
  if (const auto it = codon_table.find("AUG"); it != codon_table.end()) {
    const auto& [codon, amino] = *it;
    std::println("{} -> {}", codon, amino);
  }
  std::println("AUGUUUUGGUAA -> {}", translate("AUGUUUUGGUAA"));
}
```

### 股票代码查询

135 个股票代码的示例报价表，包含不同长度的代码和带点的 `BRK.B`。价格为 `src/datasets.hpp` 中的示例值，不是实时行情。

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

using namespace std::literals;

constexpr auto quotes = tessera::make_map(tessera_datasets::tickers);

int main() {
  for (const auto symbol : {"NVDA"sv, "BRK.B"sv, "NOPE"sv}) {
    if (const auto it = quotes.find(symbol); it != quotes.end()) {
      const auto& [ticker, price] = *it;
      std::println("{}: {:.2f}", ticker, price);
    } else {
      std::println("{}: not listed", symbol);
    }
  }
}
```

## 调整编译期预算

`adaptive_map` 的模板参数依次为 `Key, Value, N, Hash, Equal, Options`。传入自定义 `build_options` 时，使用数组重载的完整模板参数。

```cpp
#include <tessera/tessera.hpp>

#include <array>
#include <functional>
#include <print>
#include <string_view>
#include <utility>

constexpr auto responses = std::to_array<std::pair<int, std::string_view>>({
    {404, "Not Found"},
    {429, "Too Many Requests"},
    {500, "Internal Error"},
});
constexpr tessera::build_options options{
    .search_budget = 4096,
    .max_table_bytes = 16 * 1024,
    .feature_search_budget = 100'000,
    .phastr_attempt_budget = 256,
};
constexpr auto errors =
    tessera::make_map<int, std::string_view, responses.size(), tessera::default_hash<int>,
                      std::equal_to<>, options>(responses);

static_assert(errors.verify());

int main() {
  const auto report = errors.report();
  std::println("backend={} metadata={} feature_work={}", tessera::backend_name(report.algorithm),
               report.metadata_bytes, report.feature_work);
  for (const auto& [code, message] : errors) {
    std::println("{} {}", code, message);
  }
}
```

| 选项 | 默认值 | 限制的内容 |
| --- | --- | --- |
| `optimize` | `objective::lookup_latency` | 构建偏好，也可选 `table_size` |
| `search_budget` | `100'000` | 种子搜索尝试的候选次数 |
| `feature_search_budget` | `1'000'000` | 字符串特征评分扫描的键数，每个候选位置计 `N` |
| `phastr_attempt_budget` | `1000` | PHastR 末层放置尝试次数 |
| `max_table_bytes` | `65'536` | 持久查找状态大小，包含预留容量；搜索前检查 |

将 `feature_search_budget` 或 `search_budget` 设为 `0` 会跳过对应搜索，`direct` 仍可成功，其他配置可能转入 PHastR。PHastR 预算只统计末层尝试。预算不是总编译时间或编译器内存的保证；同时应配置编译器常量求值操作限额和外部超时。

## API 速览

| 操作 | 行为 |
| --- | --- |
| `find(query)` | 返回 `const_iterator`；未命中为 `end()` |
| `contains(query)` / `count(query)` | 成员检查；命中计数为 `1` |
| `at(query)` | 返回 `const Value&`，未命中抛出 `out_of_range` |
| `value_assume_present(query)` | 返回值的只读引用，调用方保证键存在，省略完整相等校验 |
| `begin()` / `end()` | 按声明顺序只读迭代；`size()`、`empty()` 查询规模 |
| `verify()` | `consteval` 验证 |
| `report()` | 返回所选后端、槽数、元数据大小与搜索计数 |

默认策略下，整数和枚举查询必须使用与键完全相同的类型；`std::string_view` 和 `std::string` 键接受字符串字面量、`const char*`、`std::string_view` 和 `std::string`。`std::string_view` 不拥有字符，引用的存储必须比 map 活得久。`std::string` 的动态分配通常无法成为持久的 `constexpr` 对象。

## 构建与测试

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/tessera_demo
```

测试依赖 GoogleTest 1.17.0，由 CMake 获取。代码格式采用仓库的 `.clang-format`，可直接通过 `clice format --workspace . <file>` 应用。

## 许可证

[MITNC-1.0](LICENSE) 是从 MIT 派生的 source-available 许可证。Anthropic, PBC 及其关联方被排除在许可范围之外；完整条款见 [LICENSE](LICENSE)。