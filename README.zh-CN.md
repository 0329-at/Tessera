# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26 的编译期只读哈希表

## 快速开始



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
static_assert(methods["POST"] == "create");
static_assert(!methods.contains("DELETE"));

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

### CMake

将 Tessera 作为子目录或 git submodule 放入项目（例如 `third_party/Tessera`）：

```cmake
add_subdirectory(third_party/Tessera)
target_link_libraries(my_app PRIVATE tessera::tessera)
```

使用 FetchContent 时：

```cmake
include(FetchContent)
FetchContent_Declare(tessera
    GIT_REPOSITORY https://github.com/0329-at/Tessera.git
    GIT_TAG main)  
FetchContent_MakeAvailable(tessera)

target_link_libraries(my_app PRIVATE tessera::tessera)
```

嵌入构建时 `TESSERA_BUILD_DEMO` 与 `TESSERA_BUILD_TESTS` 默认关闭，因此不会拉取 GoogleTest 或构建示例；

### xmake

Tessera 的 `xmake.lua` 提供仅头文件目标 `tessera`，会自动传递 include 目录、C++26 和 `-freflection`：

```lua
includes("third_party/Tessera")

target("my_app")
    set_kind("binary")
    set_languages("c++26")
    add_files("src/main.cpp")
    add_deps("tessera")
```

## 示例

程序使用 [`src/datasets.hpp`](src/datasets.hpp) 里的完整数据，对应三个演示场景（元素原子量、RNA 密码子、股票代码）。

### 元素原子量

92 个元素符号到原子量的映射。程序查询了 Fe、Au 和不存在的 Xx。

```cpp
#include <tessera/tessera.hpp>

#include "src/datasets.hpp"

#include <print>
#include <string_view>

constexpr auto atomic_mass = tessera::make_map(tessera_datasets::elements);
static_assert(atomic_mass.size() == tessera_datasets::element_count);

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

64 个密码子到氨基酸的映射，`*` 表示终止密码子。`AUGUUUUGGUAA` 翻译后得到 `MFW`。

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

### 股票代码

135 个股票代码，包含带点的 `BRK.B`。这里的报价只是数据集里的示例值，不是实时行情。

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

## API 速览

| 调用 | 结果 |
| --- | --- |
| `find(query)` | 返回 `const_iterator`；不在表里就返回 `end()` |
| `contains(query)` / `count(query)` | 判断键是否存在；存在时 `count` 返回 `1` |
| `operator[](query)` | 返回值的只读引用；找不到时抛出 `tessera::out_of_range`，不会插入 |
| `operator==(other)` | 通过策略与 `Value ==` 比较映射，与声明顺序无关 |
| `size()` / `empty()` / `begin()` / `end()` / `cbegin()` / `cend()` | 元素个数、判空，以及按声明顺序的只读迭代 |


## 构建与测试

Tessera 仓库根目录构建仓库自带的演示与测试：

CMake：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/tessera_demo
```

xmake：

```bash
xmake f -m release -y
xmake build tessera_demo tessera_tests
xmake run tessera_demo
xmake run tessera_tests
```

测试使用 GoogleTest 1.17.0：CMake 在配置时通过 FetchContent 获取，xmake 使用同版本的 `gtest` 包。
测试目标传入 `-fconstexpr-ops-limit=1000000000`。

## 参考资料

1. **PHastR：** Sebastiano Vigna, *PHastR: Faster Minimal Perfect Hashing with Rotated Layouts*, arXiv:2610.17833. <https://arxiv.org/abs/2610.17833>

2. **static_maps：** Isaac D. Myhal, Oliver Serang, *`static_maps`: consteval std::map and std::unordered_map Implementations in C++23*, arXiv:2602.22506. <https://arxiv.org/abs/2602.22506>

## 许可证

[MITNC-1.0](LICENSE) 是从 MIT 派生的 source-available 许可证。Anthropic, PBC 及其关联方不在许可范围内；完整条款见 [LICENSE](LICENSE)。
