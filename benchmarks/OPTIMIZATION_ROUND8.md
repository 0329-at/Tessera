# 第 8 轮：布局审查、紧凑 rank 与 AVX2 实验

测试日期：2026-12-22。环境仍是 Intel Core i7-4700MQ、Windows x64、GCC 16.2.0 MinGW-w64、`-O2 -DNDEBUG`；对照为 ankerl::unordered_dense 5.4.0、frozen 1.2.0、`std::unordered_map`、Google Benchmark 1.10.0。绝对时间只能与同次扫描比较，受载笔记本的波动大；改动收益以交替配对的旧/新进程为准。

## 先回答：编译期算好了，为什么运行期还不够快

编译期构建消除了运行时的分配、插入顺序、重算完美哈希参数和重试；它没有替未知查询执行任何步骤。一次含字符串键的查询仍要串行完成：哈希全部查询字节 → 用哈希位选指纹和起始组 → 读取整组指纹并用 SIMD 比较 → 找到候选 lane 后取得 rank → 读取对应的 Key 并与查询逐字节核对 → 返回 Value（miss 还可能要探测下一组）。这条数据依赖链、长键哈希的工作量、对 `entries_` 和 `groups_` 的随机访问，以及指令代码大小，都是运行期成本；编译期只能预先决定表和常量，不能预先算未知键的哈希，也不能跳过必要的键验证。

因此“完美哈希”保证的是无冲突地定位候选，不是 O(1) 的小常数或自动胜过精心优化过的运行时哈希表。真实负载里 36–82 B 键的哈希与验证占重要部分；第 7 轮只优化了默认中长键哈希，本轮检查表本身的数据布局。本轮没有取得硬件采样器数据：gperftools 的 CPU profiler 未移植到 Windows（详见 [第 7 轮报告](OPTIMIZATION_ROUND7.md)），不能用它声称某个指令百分比。这里的判断来自源代码中的访问路径、旧/新配对测试及淘汰实验；没有测硬件缓存 miss 计数。

## 布局审查：有没有多余的中间层

实际查找只有两层被读取的结构：

- `entries_` 是 `std::array<std::pair<Key, Value>, N>`，已按 dense rank 连续排列；构建后还在同一组内按 lane 顺序排，所以 rank 连续的一组键值在 `entries_` 里也连续。
- `groups_` 是 16 lane 的指纹组，包含匹配所需指纹、定位 `entries_` 的 rank 信息以及探测用的空 lane 信息。它不是另一张指向「第二张哈希表」的指针表：没有全局 rank 数组，也没有额外哈希次数。

仍有必要的两层访问：先在紧凑的 metadata 组里过滤指纹，再按 rank 访问键值核对。直接丢掉键比较、只信指纹或 8 位 tag 会改变正确性（不同键可共享指纹）；把完整 Key/Value 复制进每个组只会增大工作集；这些没有作为“优化”采用。旧布局把每个 lane 的 rank 存成 16 个宽索引（N≤65535 时 `uint16_t`）；本轮讨论的正是把这块重复存储压掉。

## 采用的改动：紧凑的局部 rank（仅 N ≥ 4096）

原本每组是 `fingerprints[16]` + `entry_indices[16]`（16 位或 32 位 dense rank），48 B / 80 B。紧凑布局是：

```cpp
// N >= 4096
struct compact_group_storage {
    std::array<std::uint8_t, 16> fingerprints;
    std::array<std::uint8_t, 16> local_ranks;
    Index base; // 本组第一个 dense rank
};
```

组内 rank = `base + local_ranks[lane]`。组内被占用的 rank 最多 16 个、必然连续；构建器最后扫描组并把 `local_ranks` 写成 `next_rank - base`，查询只做一次字节零扩展加法和加上 `base`。构建时的原始条目编号仍放在临时 `source_by_lane` 中用于重排 `entries_`，不会留存到最终对象。

实际头文件用 `layout_types<N>::compact_ranks = (N >= 4096)` 选择表示，`compact_rank_min_entries = 4096` 是经验阈值而非理论界限：4096 以下保留直接宽索引，4096 以上使用紧凑组。N ≤ 65535 时紧凑组为 **34 B**；N > 65535 时 `Index` 为 32 位、组为 **36 B**。这是内部表示，不增加模板参数或公开配置。

| N | 路径 | 组类型大小 | 组数 | Tessera `map<uint64_t,uint32_t>` 对象 / metadata | `map<string_view,uint32_t>` 对象 | 旧第 7 轮对象（id64 / string） |
|---:|---|---:|---:|---:|---:|---:|
| 256 | 直接索引 | 48 B | 32 | 5632 / 1536 B | 7680 B | 5632 / 7680 B |
| 4096 | 紧凑局部 rank | 34 B | 512 | 82944 / 17408 B | 115712 B | 90112 / 122880 B |
| 16384 | 紧凑局部 rank | 34 B | 2048 | 331776 / 69632 B | 462848 B | 360448 / 491520 B |

metadata 均为 `sizeof(map) - sizeof(entries_)`。N≥4096 时 metadata 从 24576/98304 B 降到 17408/69632 B（−29.17%），id64 对象 −7.95%，string_view 对象 −5.83%。N=256 不走紧凑路径，保持 1536 B metadata。省的是元数据带宽/占用，并没有省掉命中的键比较或 miss 的探查。最终全量中位数与对照见 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)；CSV 已按本轮最终表重写。

## 成对消融：旧第 7 轮代码 → 紧凑布局

先做候选原型，再用阈值版固定下来。N≥4096 的阈值版在选择紧凑布局后与原型走完全相同的分支；下表是候选二进制与第 7 轮最终二进制的交替配对（每侧 20 个 `real_time/N` 样本，5 次重复、`min_time=0.1s`、Google Benchmark 随机交错，只筛 Tessera）。正数为节省的运行时间。

### N=16384（全部 12 个点改善）

| 数据集 | hit 旧→新（改善） | miss 旧→新（改善） | mixed90_zipf 旧→新（改善） |
|---|---:|---:|---:|
| id64 | 8.12→6.55 ns（+19.3%） | 4.29→3.38（+21.1%） | 7.48→6.34（+15.2%） |
| uuid36 | 59.35→53.47（+9.9%） | 19.35→17.82（+7.9%） | 47.25→44.43（+6.0%） |
| rest_url | 99.23→79.61（+19.8%） | 33.32→29.97（+10.0%） | 55.97→52.06（+7.0%） |
| dotted_key | 69.15→60.06（+13.1%） | 23.57→20.73（+12.0%） | 49.30→41.42（+16.0%） |

real_time 改善 6.0–21.1%，中位数 12.55%；CPU time 改善 7.7–24.7%，中位数 10.76%。

### N=4096（只有整数路径稳健改善）

| 数据集 | hit 旧→新（改善） | miss 旧→新（改善） | mixed90_zipf 旧→新（改善） |
|---|---:|---:|---:|
| id64 | 6.36→5.42 ns（+17.2%） | 3.77→3.01（+25.4%） | 6.00→5.00（+19.9%） |
| uuid36 | 38.67→38.81（−0.4%） | 13.05→13.09（−0.3%） | 33.84→33.87（−0.1%） |
| rest_url | 51.99→50.55（+2.8%） | 20.01→19.32（+3.6%） | 37.70→37.26（+1.2%） |
| dotted_key | 40.77→40.11（+1.7%） | 15.45→15.26（+1.2%） | 31.98→32.54（−1.7%） |

12 点 real_time 中位数仅 +1.45%，字符串的变动在噪声附近，不报告稳定改善。id64 的 CPU time 改善为 +14.0% / +28.6% / +16.7%。一种合理解释是较小组把工作集压得更小、整数路径没有字符串哈希掩盖收益；本轮没有缓存计数器证明这个机制。

### 为什么不在所有 N 用紧凑组

最初把紧凑表示用于所有 N。N=256 的配对里整数确实变快（约 +18–23%），但字符串没有一致收益，且合成 16 B 键基准（N=1024）出现回退：旧版整数 hit 中位数约 4.45 ns、全紧凑版约 5.16 ns（慢约 16%），旧版样本也更稳定；将阈值改为 4096 后 N=1024 又走直接索引，重测不再复现该回退。不过阈值版重测时机器波动很大且旧/新与先前几乎同路径，不把这次“恢复”报成加速。小表在 L1 中直接读取宽索引的延迟低于多一次 offset 解码/加法的假设与观察一致，但阈值 4096 只是当前机器的工程选择，不保证在别的缓存大小上最优。最终 N=256 表使用直接索引，N=4096、16384 表使用紧凑索引。

## 淘汰的布局与 AVX2 实验

- **32 B 的 nibble 打包 rank**：用 `uint64_t packed_ranks` 每 4 bit 存局部 rank，并把组 `alignas(32)`，配合 uint16 `base`，组从 48 B 降到 32 B（metadata −33%）。N=256 配对中 id64 hit 改善约 +9.7%，但同组 id64 miss/mixed 分别慢约 7.2%/4.2%，其它字符串有升有降；N=256 配对结果不足以证明总体稳定更好，且变长 shift 解码增加依赖，未进入最终代码。
- **直接加 `-mavx2`、仍用 16 lane**：本机 CPU 的确支持 AVX2（编译器预定义 `__AVX2__`），默认 CMake flags 没有 `-mavx2`，使用基线 SSE2 路径。VEX 128 位的初步筛选没有一致收益，未采用。
- **AVX2 32 lane 宽组**：只在 scratch 头文件中把组宽改为 32，用 `_mm256_cmpeq_epi8` 加 `_mm256_movemask_epi8`，每 256 位比较一半组数；但宽扫描不降低一次典型查询的哈希、rank 解码和键比较，而且更多同指纹候选可能进入验证。筛选中部分 hit 改变 3–6%，id64 miss 却回退约 8.6%，没有稳定的配对胜势，未采用。
- **AVX2 32 lane + 紧凑局部 rank**：N=256 成对测过；整数 hit/miss/mixed 改善约 +15.1/+17.9/+21.5%（小于紧凑 16 lane 的约 +19.7/+23.0/+18.4%），字符串若干点回退约 3–9%，比紧凑 16 lane 更差。未采用，也没有新增 `-mavx2` 开关或运行时 dispatch。

因此本机支持 AVX2 并不表示加一条编译选项就能更快。这里没有把 32 lane 代码留在库中：不支持的机器需回退路径，还需重新验证构建期常量 SWAR 与运行期 ARM/Scalar 路径；测量显示它不像当前第一瓶颈。

## 最终全量结果怎样读

最终阈值版重新构建四个库场景程序，对 N=256、4096、16384 各跑两轮独立 Google Benchmark 进程（A：0.15 秒、5 次重复；B：0.20 秒、5 次重复；均 `real_time`、随机交错），每个格取 10 个 `real_time/N` 样本的中位数。六份日志对所有表逐键验证，均通过。完整表在 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)，原始数值在 [scenario_results.csv](scenario_results.csv)。

- 36 个可比点中 Tessera 领先 unordered_dense **7 点**（上一版 4 点）：N=256 id64 miss 3.69 对 3.72 ns 的极小差异，加上大表的整数结果与数个 miss。N=16384 id64 的 hit/miss/mixed 为 6.29/3.30/6.00 ns，对 dense 的 7.16/3.82/6.14 ns。N=4096 id64 miss 2.94 对 3.54 ns。其余大表 miss 还有 N=16384 uuid36 16.64 对 17.33、dotted_key 19.44 对 19.71 ns。
- dense 在 36 点中仍领先 29 点，所有 hit 中只有 N=16384 id64 是 Tessera 更快；长字符串的多数 hit/mixed 仍落后约 1.1–1.4 倍。N=16384 hit：uuid36 49.89 对 dense 37.38，rest_url 67.96 对 51.00，dotted_key 51.42 对 43.60 ns。这是布局改进，不是全面超越。
- Tessera 对 `std::unordered_map` 36/36 点更低；对 frozen 的可比 24 点中 23 点更低（N=256 id64 hit 5.680 对 5.678 ns 基本持平、略慢；N=16384 没有 frozen，因 constexpr 预算沿用前几轮设置省略）。std 堆节点、桶数组未计入其对象大小，不能把字节数当完整内存结论。
- 全量扫描本轮 10 个样本的 CV 中位数：N=256 / 4096 / 16384 为 5.76% / 2.98% / 3.99%，明显小于第 7 轮那次 27.3% 的 N=4096 扫描；但小差值仍应视为噪声。不同次扫描的绝对时间也受机器状态影响，不能把跨扫描的总体下降归功于改动；采用配对消融的数字。

## 正确性与边界

- 随机 rank 双射测试扩展为对两种布局分别检查；`static_assert` 覆盖 N=1024 直接组 48 B、N=4096 紧凑组 34 B、N=65536 紧凑组 36 B。新 `SizeAdaptiveRankRepresentation` 用 4096 个随机 uint64 键检查构建后的每组 rank 合法、覆盖所有 rank、全部查询值正确、额外的不存在键返回 `end()`。
- 现有 6 个 GoogleTest 通过，含逐字节哈希翻位（0–320 B）与默认字符串精确比较（0–95 B 的全部位置、多种 Key/Query 组合）；CMake Release、CTest 和 demo 均通过。最终改动只触及内部 rank 表示和构建时的重排，未改哈希、探测、比较或公共 API。
- N>65535 的紧凑 32 位 `base` 组只做了编译期大小断言，没有测该规模的运行期性能。没有其它编译器或硬件上验证；AVX2 试验是 GCC x64 scratch 构建，不是生产支持。

## 复现

```bash
cmake -S . -B build/scenario-bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_TESTS=OFF \
  -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/scenario-bench --target tessera_scenarios_256 -j 4
./build/scenario-bench/tessera_scenarios_256.exe --benchmark_min_time=0.15s \
  --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

更大 target 的 GCC 常量求值预算由 CMake 添加；frozen 在 N=16384 按既有设置关闭。配对旧版可用修订前的头文件重建；本机保留的二进制只是 build 目录中的临时工件，不应作为库的一部分。
