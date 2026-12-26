# Tessera

[![CI](https://github.com/0329-at/Tessera/actions/workflows/ci.yml/badge.svg)](https://github.com/0329-at/Tessera/actions/workflows/ci.yml)
[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

[English](README.md) | **简体中文**

Tessera 是一个 C++26 的编译期只读哈希表：当键集合在编译期已经确定时，`make_map` 会在常量求值中构造一张 PHastR 最小完美哈希表。运行期查询只做一次哈希、常数次内存访问和一次完整键校验；表在构造完成后不可变，不分配内存、不扩容，也没有探测循环。

## 快速开始

需要 C++26、GCC 16.2 和 GCC 的 `-freflection` 选项（CMake 与 xmake 目标会自动传递；`<meta>` 中的 `std::define_static_array` 目前仍由该选项控制）。把 `include` 加入包含路径并链接 CMake 目标 `tessera::tessera`，或者使用仓库里的 xmake 构建。示例用到了 `std::print`，在 GCC 16 下需要额外链接 `stdc++exp`。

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

编译运行：

```bash
g++ -std=c++26 -freflection -O2 -Iinclude example.cpp -lstdc++exp -o example
./example
```

API 约定：

- `find(query)` 返回只读迭代器，未命中时等于 `end()`。
- `make_map` 返回 `phastr_map<Key, Value, N, Hash, Equal>`；可以直接传入 `std::array` 或内建数组，空表写成 `make_map<Key, Value>()`。给数组重载传自定义策略时，模板参数按 `Key, Value, N, Hash, Equal` 排列。
- `operator[](query)` 返回值的只读引用，未命中时抛出 `tessera::out_of_range`；它只做查找，不会插入元素。
- `begin()`/`end()` 按声明顺序只读迭代；表是只读的，没有插入和删除。

## 实现结构

### 文件划分

| 文件 | 职责 |
| --- | --- |
| `include/tessera/phastr_map.hpp` | 公共 `phastr_map`、`make_map`、查找与迭代 API；`build()` 把求解结果写入对象 |
| `include/tessera/detail/hash.hpp` | 64 位哈希原语：128 位乘法与 MUM、短串单次 MUM、中串分块折叠、长串 XXH64 |
| `include/tessera/detail/policy.hpp` | `default_hash`、查询约束 `safe_query`、字符串比较快路径与哈希归一化 |
| `include/tessera/detail/layout.hpp` | 层几何、布局参数、运行期布局状态与 `phastr_lookup_source` 查找核心 |
| `include/tessera/detail/placement.hpp` | 单层构造：窗口调度、位并行旋转筛选、代价计算与槽位标记 |
| `include/tessera/detail/solver.hpp` | 常量求值总流程：冲突检查、分层、末层重试、重映射改写与元数据冻结 |
| `include/tessera/exceptions.hpp` | `construction_error` 与 `out_of_range` |

### 编译期构造流程

`make_map` 是 `consteval`，整张表在常量求值中一次构造完成：

1. **签名与冲突检查。** 对每个键调用 `Hash` 得到 64 位签名；未声明 `is_avalanching` 的哈希会再经过一次 SplitMix64 finalizer。随后用开放寻址表检查冲突：重复键报 `duplicate key`，不同键共享同一个 64 位哈希报 `same 64-bit hash`，两者都抛出 `tessera::construction_error`。
2. **第一层划分。** 桶数取 `round(N / 4.25) | 1`（始终为奇数），用 `mulhi(h, buckets)` 定位桶；切片长度是不超过 1024 的 2 的幂，切片起点为 `mulhi(h, num_slices)`。`lo(h * buckets)` 分为四个 16 位字段，分别给出四种 layout 的片内偏移。第一层有 `N` 个槽，后续层的槽数等于该层要处理的键数。
3. **扫描放置（sweep）。** 桶按 256 个桶的滑动窗口进入按大小分组的 FIFO 队列，优先级为大小权重减去 `1024 * 桶下标`。对每个桶，把已占用槽位按步长取模存成行位图，逐键循环移位后按位 OR，得到四种 layout 下的空闲旋转；空闲候选超过 32 个时只保留每个回绕区间的首个空闲旋转。候选代价是各键槽位到桶原点距离的乘积的对数，用 24 位定点 log2 表求和。选择代价最小的可行 8 位 seed（低 2 位选 layout，高 6 位选旋转）；放不下时 seed 为 0，桶内键被下推（bump）到下一层。
4. **后续层与末层。** 被下推的键用第二哈希与层 salt 生成层签名 `mum_pair(h ^ salt, h' ^ c)`，在后续层重新分桶放置；后续层占用的槽位依次映射到第一层留下的空槽，写入 remap。剩余键数不超过 4096 时进入不再下推的末层：期望桶大小为 3，输出范围为 `floor(5k/4) + 16`，失败时更换 salt，每 8 次尝试扩大输出范围，最多尝试 1000 次。
5. **冻结与改写。** 先把每个声明下标映射到它所在的第一层槽位，再把 remap 的每一项改写成声明下标，使运行期下推键查到 remap 后可以直接索引 `entries_`。最后只把实际使用的元数据前缀通过 `std::define_static_array` 固化为精确大小的静态数组；第一层 seed 数组与 `sources` 表内联在 map 对象中。

### 运行期查找

- **第一层命中：** 哈希 → 一次 `mulhi` 得到桶 → 读第一层 seed → 按 seed 选 layout 并计算槽位 → 读 `sources[slot]` → 取 `entries_[source]` → 比较完整键。没有循环和探测，也没有函数调用。
- **下推键命中：** seed 为 0 时计算第二哈希，逐层读取 `extra_seeds`；命中后由 remap 直接得到声明下标。每层只做一次 `mulhi` 和一次 seed 读取。
- **未命中：** 走完所有层仍没有非零 seed，或者取到的条目键不相等，返回 `end()`。

map 对象由 `entries_[N]` 和内联的 `lookup_state` 组成：`lookup_state` 包含第一层 seed 数组、层数、指向静态后续层元数据的三个指针，以及 `sources[N]`。`sources` 的下标类型在 `N <= 256` 时为 8 位，`N <= 65536` 时为 16 位，否则为 32 位。后续层的 seed、层参数和 remap 放在静态存储中，不占内联空间。

### 哈希与查询策略

- `default_hash<Key>` 覆盖 64 位以内的整数、枚举、`std::string_view` 和 `std::string`；更宽的数值键需要特化 `default_hash` 或提供自定义 `Hash`。自定义 `Hash` 必须默认构造并能在常量求值中调用；它可以通过 `static constexpr bool is_avalanching = true` 或嵌套类型 `is_avalanching` 声明结果已经充分混合，此时 64 位结果直接作为签名。
- 字符串哈希：不超过 16 字节用一次 128 位乘法（MUM）覆盖全部字节；17–288 字节用相互独立的 16 字节块折叠后再做一次 MUM；更长的字符串使用 XXH64。`std::string` 与 `std::string_view` 对相同内容得到相同的哈希。
- 键比较：默认 `std::equal_to<>` 对字符串使用按长度分档的内联块比较（33–60 字节内联，更长的串由中部 `memcmp` 处理），但始终覆盖完整字节；自定义 `Equal` 始终按原样调用。
- 查询类型：整数和枚举键只能用与键完全相同的类型查询，自定义策略也不例外。默认字符串策略会把透明查询统一转换成 `std::string_view`，且只转换一次；自定义 `Hash` / `Equal` 时，可接受的查询类型与比较方式由这两个策略决定。
- 所有非空表都使用同一套 PHastR 构造，与键类型无关；空表不进行搜索。

## 编译期预算与限制

键集合已经写在程序里时，不必在每次运行时重建哈希表。代价从运行期转移到编译期：`make_map` 的桶划分、seed 搜索、分层和重映射都在常量求值中完成，运行期查询不初始化、不扩容、不分配内存。

- **`-fconstexpr-ops-limit`：** GCC 16.2 默认限制为 33554432 次常量求值操作。大表可能超出该限制：例如 16384 个随机 64 位键的表在默认限制下会报 `constexpr evaluation operation count exceeds limit of 33554432`，传入 `-fconstexpr-ops-limit=1000000000` 后可以编译通过。仓库的测试目标已经传入该值。
- **固定元数据容量：** 求解器的中间工作区是编译期固定大小的数组，冻结时只保留实际使用的前缀。如果哈希分布严重偏离混合假设，导致后续层超出预留的 seed 或 remap 容量，或者末层在 1000 次尝试内无法完成，构造会抛出 `tessera::construction_error`。
- **与论文的差异：** 论文允许第一层共享同一个 64 位哈希的不同键被下推到后续层，再由第二哈希区分。Tessera 在构造开始时直接拒绝这种冲突（`two keys share the same 64-bit hash`），从而保证第一层签名唯一；重复键同样在构造期拒绝。
- **编译器扩展：** 源码使用 `unsigned __int128` 完成 64×64→128 位乘法，并用 `__extension__` 标注以通过 `-Wpedantic`。`std::define_static_array` 需要 `<meta>` 与 `-freflection`。

## 示例

下面的程序直接使用 [`src/datasets.hpp`](src/datasets.hpp) 里的完整数据。在仓库根目录编译时加上 `-I.`，其余参数与快速开始相同。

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

整数和枚举键只能用与键完全相同的类型查询，自定义策略也不例外。`phastr_map` 的默认字符串策略会把查询统一转成 `std::string_view`（只转一次）：`std::string_view` 键接受任何能转成 `std::string_view` 的类型，`std::string` 键接受字符串字面量、`const char*`、`std::string_view` 和 `std::string`，两种情况都按视图内容比较。自定义 `Hash` / `Equal` 时，接受哪些查询类型、如何比较，由这两个策略决定，转换次数不作保证。默认哈希覆盖 64 位以内的整数和枚举；更宽的数值键要自己提供哈希。

`std::string_view` 键不拥有字符，所引用的缓冲区必须在 map 的整个生命周期内保持有效。`std::string` 键拥有自己的字符，但靠动态分配保存的长字符串通常不能留在持久的 `constexpr` 对象里。

## 构建与测试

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

Windows / MSYS2 下如果 xmake 没找到编译器，先把平台和 SDK 指给它：`xmake f -p mingw -a x86_64 --sdk=<MSYS2 的 ucrt64 前缀> -m release -y`。

测试使用 GoogleTest 1.17.0：CMake 在配置时通过 FetchContent 获取，xmake 使用同版本的 `gtest` 包。演示和测试使用 GCC 16.2、C++26 和 `-freflection` 构建。

## 许可证

[MITNC-1.0](LICENSE) 是从 MIT 派生的 source-available 许可证。Anthropic, PBC 及其关联方不在许可范围内；完整条款见 [LICENSE](LICENSE)。
