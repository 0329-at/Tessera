# Tessera 多维度、真实负载形态基准

测试日期：2026-12-22。**本报告记录第 8 轮数据布局优化后的最终代码与最终扫描**。第 8 轮把 N≥4096 的每组 rank 从 16 个宽索引改成 base+局部字节 rank，N<4096 保留直接索引；原因、旧/新配对和淘汰的 AVX2/packed 实验见 [OPTIMIZATION_ROUND8.md](OPTIMIZATION_ROUND8.md)。[合成键报告](RESULTS.md) 是第 6 轮归档，保留作消融历史，不与本表直接比较；[第 7 轮哈希报告](OPTIMIZATION_ROUND7.md) 也保留其当时数据。不同扫描的绝对时间会被机器负载影响，改动收益应以配对数据为准。

## 数据集

每个数据集独立建表，`Value` 都是 `uint32_t(i + 1)`，共验证 N 个正例和 N 个反例。键由固定种子的生成器得到，**是形态建模，不是抓取的生产流量**。

| 名称 | 模拟的键形态 | 生成方式 | 字节长度 min–max（均值）：N=256 / 4096 / 16384 |
|---|---|---|---|
| `id64` | 不透明 64 位整数 ID | `splitmix64(i)`；反例是 `splitmix64(N+i)`，与正例不相交 | 固定 8 |
| `uuid36` | 带连字符的 UUID 样式文本 | 小写十六进制，版本位 `4`、变体位 `8..b`；首 8 位由序号唯一确定。反例改版本位为 `5` | 固定 36 |
| `rest_url` | REST 路径加查询串 | `/api/v1/{tenant}/{domain}/{resource}/{id}?region={region}&view={view}`；词表 12×8×6×4×4，id 唯一。反例把版本段 `1` 改成 `9` | 57–72（65.20）/ 57–81（68.17）/ 57–82（69.04） |
| `dotted_key` | 配置或服务命名空间中的点分键 | `{team}.{service}.{component}.{setting}`，16×16×8×8 个不同组合，按奇乘置换取样。反例把首字母改为大写 | 26–52（37.17）/ 24–54（37.17）/ 23–57（37.19） |

字符串键是 `std::string_view`，指向静态 `constexpr` 字符存储；任何实现都不计键文本的堆所有权。`id64` 是 `uint64_t → uint32_t`，其余是 `std::string_view → uint32_t`。

## 查询形态

- `hit`：一次迭代查询全部 N 个存在的键，遍历顺序用固定种子洗牌。
- `miss`：查询 N 个保证不存在、但形态和长度分布对应的键，顺序洗牌。
- `mixed90_zipf`：每次迭代约 90% 命中、10% 未命中；命中键按 Zipf(s=1.1) 权重采样，未命中键在所有反例中均匀采样，再把这些查询混洗。

| N | hit / miss 查询数 | Zipf 命中的前 10% 排名所占命中质量 |
|---:|---:|---:|
| 256 | 231 / 25 | 69.2% |
| 4096 | 3687 / 409 | 81.9% |
| 16384 | 14746 / 1638 | 85.6% |

每次基准迭代固定执行 N 次查询；累加查到的值或错判数后用 `benchmark::DoNotOptimize` 防止优化掉查询。程序对四张表逐项验证所有正例的值、所有反例的 `end()` 以及混合查询的预期结果；任何不匹配立即终止。本轮最终六份完整日志均打印 `validated all tables: yes`。

## 对照与采样

对照：Tessera 最终版、`ankerl::unordered_dense` 5.4.0、`frozen::unordered_map` 1.2.0、`std::unordered_map`；Google Benchmark 1.10.0。Tessera 与 frozen 在编译期构造（frozen 用 `elsa_std` 字符串支持）；dense 与 std 在运行时 `reserve` 后插入。计时不包括建表、分配或析构，也不包括 dense/std 的插入。

环境：Intel Core i7-4700MQ（报告频率约 2.394 GHz），4 核 / 8 线程，17 GB 内存，Windows x64；GCC 16.2.0 MinGW-w64 x86-64，CMake Release + Ninja，`-O2 -DNDEBUG`，单线程。每个 N 运行两个独立进程，Google Benchmark `real_time`：A=`--benchmark_min_time=0.15s --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true`，B=`0.2s / 5 次`、同样随机交错。对每个「N × 数据集 × 形态 × 实现」合并 A+B 的 10 个 `real_time / N` 样本取中位数；单位 **ns / 查询，越低越好**。这是重复查询的稳态热循环，不是冷缓存或阻塞 I/O 延迟；也没有测并发。

**测量噪声必须一起读。** 本轮 10 个样本的变异系数（标准差/均值），在 N=256 / 4096 / 16384 的 48/48/36 格中位数分别为 **5.76% / 2.98% / 3.99%**（各格范围分别为 2.76–20.23%、0.91–13.17%、0.79–15.51%）。它比第 7 轮那次 N=4096 扫描稳定；但表中小于约 5% 的排序差距仍视为噪声，不做强结论。原始中位数明细在 [scenario_results.csv](scenario_results.csv)。

## 结果

列顺序固定为「Tessera / unordered_dense / frozen / std」。N=16384 未编译本轮场景的 frozen 表：沿用前几轮发现的 GCC 常量求值预算/内存限制，CMake 对该规模设 `TESSERA_SCENARIO_WITH_FROZEN=0`。没有用运行时构造冒充它。

### N = 256（直接索引布局；ns / 查询）

| 数据集 | 形态 | Tessera | unordered_dense | frozen | std::unordered_map |
|---|---|---:|---:|---:|---:|
| id64 | hit | 5.68 | 4.58 | 5.68 | 16.57 |
| id64 | miss | 3.69 | 3.72 | 4.30 | 19.56 |
| id64 | mixed90_zipf | 5.66 | 4.18 | 5.80 | 17.87 |
| uuid36 | hit | 29.96 | 21.15 | 91.96 | 46.40 |
| uuid36 | miss | 10.58 | 10.40 | 61.82 | 40.13 |
| uuid36 | mixed90_zipf | 27.19 | 20.93 | 90.44 | 47.41 |
| rest_url | hit | 30.90 | 23.87 | 153.63 | 51.22 |
| rest_url | miss | 13.50 | 12.93 | 103.01 | 42.39 |
| rest_url | mixed90_zipf | 25.97 | 20.61 | 152.23 | 51.07 |
| dotted_key | hit | 24.25 | 19.25 | 85.26 | 44.10 |
| dotted_key | miss | 10.23 | 9.57 | 54.28 | 34.30 |
| dotted_key | mixed90_zipf | 21.38 | 16.89 | 80.98 | 45.24 |

### N = 4096（紧凑局部 rank 布局；ns / 查询）

| 数据集 | 形态 | Tessera | unordered_dense | frozen | std::unordered_map |
|---|---|---:|---:|---:|---:|
| id64 | hit | 5.30 | 4.86 | 7.89 | 19.79 |
| id64 | miss | 2.94 | 3.54 | 12.83 | 25.00 |
| id64 | mixed90_zipf | 5.07 | 4.93 | 6.85 | 29.45 |
| uuid36 | hit | 37.84 | 27.10 | 102.82 | 67.48 |
| uuid36 | miss | 12.65 | 11.41 | 74.80 | 61.70 |
| uuid36 | mixed90_zipf | 32.52 | 24.24 | 93.37 | 62.73 |
| rest_url | hit | 50.79 | 37.26 | 181.16 | 84.40 |
| rest_url | miss | 18.64 | 18.19 | 119.81 | 75.22 |
| rest_url | mixed90_zipf | 36.63 | 30.27 | 157.66 | 75.65 |
| dotted_key | hit | 39.24 | 33.43 | 106.60 | 77.92 |
| dotted_key | miss | 14.71 | 14.52 | 69.03 | 67.28 |
| dotted_key | mixed90_zipf | 31.70 | 28.32 | 94.67 | 65.37 |

### N = 16384（紧凑局部 rank 布局；ns / 查询）

| 数据集 | 形态 | Tessera | unordered_dense | frozen | std::unordered_map |
|---|---|---:|---:|---:|---:|
| id64 | hit | 6.29 | 7.16 | — | 31.62 |
| id64 | miss | 3.30 | 3.82 | — | 41.93 |
| id64 | mixed90_zipf | 6.00 | 6.14 | — | 36.27 |
| uuid36 | hit | 49.89 | 37.38 | — | 94.19 |
| uuid36 | miss | 16.64 | 17.33 | — | 97.72 |
| uuid36 | mixed90_zipf | 42.06 | 29.32 | — | 87.58 |
| rest_url | hit | 67.96 | 51.00 | — | 118.17 |
| rest_url | miss | 26.06 | 25.22 | — | 111.61 |
| rest_url | mixed90_zipf | 49.63 | 38.13 | — | 93.60 |
| dotted_key | hit | 51.42 | 43.60 | — | 108.36 |
| dotted_key | miss | 19.44 | 19.71 | — | 103.00 |
| dotted_key | mixed90_zipf | 38.65 | 33.33 | — | 83.44 |

## 怎样读这些结果

- **unordered_dense 在这些真实形态负载的多数点仍领先。** 36 个（N × 数据集 × 形态）点中，它有 29 点低于 Tessera。dense 获胜 12 个 hit 中的 11 个（仅 N=16384 id64 例外）和 12 个 mixed 中的 11 个（同一例外）。
- **Tessera 的 7 个胜点：** N=256 id64 miss 3.69 对 3.72 ns（差异很小）；N=4096 id64 miss 2.94 对 3.54；N=16384 id64 hit/miss/mixed 6.29/3.30/6.00 对 7.16/3.82/6.14；N=16384 uuid36 miss 16.64 对 17.33；N=16384 dotted_key miss 19.44 对 19.71 ns。上一轮只有 4 个 miss 胜点。除 id64 外，大表长字符串 miss 有小的领先；Tessera/dense 的 hit 用时比约 0.88–1.42 倍，miss 0.83–1.11 倍，mixed 0.98–1.44 倍。小差距不能当稳定排名。
- **长字符串 hit/mixed 主要仍落后。** N=16384 hit：uuid36 49.89 对 dense 37.38，rest_url 67.96 对 51.00，dotted_key 51.42 对 43.60 ns。小 N 也只赢个别点。第 8 轮优化的是 metadata 布局，没有改第 7 轮已优化的字符串哈希；不能把局部胜点外推成总体领先。
- **热点分布会改变绝对成本。** 命中集中在少量键时，mixed 常比均匀 hit 便宜；它含有 10% miss 和偏斜命中，不能把差值解读成纯 hit 加速。例如 N=16384 rest_url：dense mixed 38.13 对 hit 51.00 ns，Tessera mixed 49.63 对 hit 67.96 ns。
- **相对 frozen：** 在可比的 N=256、4096 共 24 点中，Tessera 23 点更低；只有 N=256 id64 hit 为 5.680 对 5.678 ns（约 0.03%，完全在噪声内）。frozen 对长字符串明显更慢，例如 N=4096 rest_url hit 181.16 对 Tessera 50.79 ns。N=16384 没有 frozen 数据。
- **相对 std::unordered_map：** Tessera 在全部 36 个可比点更低；std 是可修改的节点容器，功能和内存模型不同，不能据此说 Tessera 比所有运行时哈希表快。

## 本轮改了什么，收益怎样看

第 8 轮**没有改哈希、探测或等值验证**。N≥4096 时每组从 16 个宽 `entry_indices`（48 B）改成 16 个 1 B `local_ranks` 再加组 `base`，组为 34 B；rank=`base+local_ranks[lane]`。N<4096 保留直接索引。配对测试的细节在 [OPTIMIZATION_ROUND8.md](OPTIMIZATION_ROUND8.md)：N=16384 全 12 个 Tessera 点改善 6.0–21.1%（real_time 中位数 12.55%，CPU time 中位数 10.76%）；N=4096 只有 id64 稳健改善（hit/miss/mixed +17.2/+25.4/+19.9%），长字符串变动在噪声附近。最初全尺寸紧凑布局导致合成整数路径回退，所以阈值化保留了小表直接索引。这些是同一实现内部的新旧消融，不能加到 dense 对照的成绩上。

## 表大小与内存

以下字节数来自最终基准启动报告。Tessera 的 `object` 是 `sizeof(map)`，`metadata` 是 `sizeof(map)-sizeof(entries_)`（指纹组部分；叶子键值数组另列）。dense `total` = 对象 + `index_bytes()` 堆索引 + value vector 容量×元素大小；frozen 是 `sizeof`；std 只列对象和 bucket 数，节点与桶数组的堆内存未计，不能与其它库总计排序。

| N | Tessera 对象 id64 / string_view | Tessera metadata | 组大小×数量 | dense total id64 / string_view | frozen id64 / string_view | std bucket 数 |
|---:|---:|---:|---:|---:|---:|---:|
| 256 | 5632 / 7680 | 1536 | 48 B×32（直接） | 6976 / 9024 | 8200 / 10248 | 257 |
| 4096 | 82944 / 115712 | 17408 | 34 B×512（紧凑） | 110656 / 143424 | 131080 / 163848 | 4349 |
| 16384 | 331776 / 462848 | 69632 | 34 B×2048（紧凑） | 442432 / 573504 | — | 16411 |

N≥4096 紧凑 metadata 较第 7 轮下降 29.17%；N=256 不改布局。N>65535 的紧凑 `base` 使用 32 位、组 36 B，未测大规模运行性能。Tessera 对象比同规模 dense 总计小约 15–25%，但速度是另一维度；没有硬件缓存计数器，不能仅凭字节数断言所有加速原因。

## 复现

```bash
cmake -S . -B build/scenario-bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DTESSERA_BUILD_TESTS=OFF \
  -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/scenario-bench --target tessera_scenarios_256 -j 4
# 4096/16384 单独编译请留时间与内存；GCC 大目标需要 -fconstexpr-ops-limit（CMake 已设置）。
for n in 256 4096 16384; do
  ./build/scenario-bench/tessera_scenarios_${n}.exe --benchmark_min_time=0.15s \
    --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
done
```

默认 `TESSERA_SCENARIO_SIZES="256;4096;16384"`，只构建部分规模时可覆盖。xmake 还提供 N=1024 烟测目标 `tessera_scenarios`。离线构建可用现有 `FETCHCONTENT_SOURCE_DIR_*` cache 变量指向解压依赖；版本/SHA256 见 [CMakeLists.txt](../CMakeLists.txt)。布局与 AVX2 消融见 [OPTIMIZATION_ROUND8.md](OPTIMIZATION_ROUND8.md)。
