# Tessera 基准测试报告

> **归档：第 6 轮合成键基准，测量早于第 7 轮哈希优化与第 8 轮布局优化。** 保留它用于回看 16 字节短键和整数路径的消融，不应作为当前头文件的最终复现表，也不能把短键排名外推到长字符串。第 7 轮原因、正确性与配对收益见 [OPTIMIZATION_ROUND7.md](OPTIMIZATION_ROUND7.md)；第 8 轮的紧凑局部 rank、自适应阈值与 AVX2 淘汰实验见 [OPTIMIZATION_ROUND8.md](OPTIMIZATION_ROUND8.md)；最新 UUID、REST URL、点分键与混合热点流量全量表见 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)。

测试日期：2026-12-21。版本：删除 `index` / `fixed_string` / `map_config` 后、固定 16-lane 分组指纹实现，加上本轮**默认字符串等值的精确快速路径**。计时只比较查询；`N` 是表中不同键的数量。

## 环境与工作负载

- CPU：Intel Core i7-4700MQ，报告频率 2.394 GHz，4 核 / 8 线程；17 GB 内存；Windows x64。L1D 32 KiB ×4、L1I 32 KiB ×4、L2 256 KiB ×4、L3 6 MiB（Google Benchmark 报告值）。
- GCC 16.2.0，MinGW-w64 x86-64；CMake Release + Ninja，`-O2 -DNDEBUG`，单线程。
- Google Benchmark 1.10.0；ankerl::unordered_dense 5.4.0；frozen 1.2.0；标准库 `std::unordered_map`。
- 基准源：[`benchmarks/tessera_benchmarks.cpp`](tessera_benchmarks.cpp)。每个 N 是单独目标 `tessera_bench_N`；默认 `64;256;1024;4096;16384`。
- `uint32_t → uint32_t`：键是奇数乘法加常量的仿射序列，互不相同。`std::string_view → uint32_t`：指向静态存储的 16 字节随机大写字符串，最后 3 个字符编码索引以保证唯一。
- 每次迭代查询 N 次；hit 查询存在的键，miss 查询保证不存在的键；顺序固定种子洗牌。`SetItemsProcessed` 按 N 乘迭代次数上报。
- Tessera 与 frozen 使用 `constexpr` 表；unordered_dense 与 std 在运行时预留并插入。计时范围不含建表、分配或析构。
- 每次运行先验证全部命中值和全部未命中答案；本轮十份完整日志（5 个 N × 2 轮）都打印 `all hit/miss answers validated: yes`。

## 本轮改了什么

上轮热点分析把 **string16 hit 仍比 dense 慢 15–29%** 列为第一优先项。哈希部分已经是短键首尾重叠读取 + 两次 MUM，所以这轮检查指纹命中后的键比较。libstdc++ 的 `std::equal_to<>` 经 `string_view::compare` 产生三路比较结果，除 `memcmp` 外还要做范围归一化；Tessera 每个候选都要走它。

在 `detail::equal_to_query` 中，只在 `Equal` 恰为 `std::equal_to<>`、Key 是 `std::string` 或 `std::string_view`、且 Query 可转换为 `std::string_view` 时走精确长度 + 字节比较：
- `size > 16`：`memcmp` 整个键；
- `8 ≤ size ≤ 16`：比较首、尾两个互相重叠的 64 位小端字；
- `4 ≤ size < 8`：比较首、尾两个互相重叠的 32 位小端字；
- `1 ≤ size < 4`：比较第 0、中间 `size/2`、最后 `size-1` 三个字节；空串只比较长度。

这些区间覆盖每一个字节，不是抽样相等。哈希和布局完全未改为这个实验；自定义 `Equal`、其它 Key 或不可转换的 Query 仍调用原 `Equal`。transparent 的字面量、`const char*`、`std::string` 查询也受益于该分支。

**正确性经过反例修正**：第一版 helper 没有 `size > 16` 的完整比较分支，原有长键测试因修改字节往往也改变指纹而没有触发它。新增 `FastStringEqualityCoversEveryByte` 对长度 0–95，逐个翻转每个字节并覆盖四种 string/view 组合，发现失败后补上完整 `memcmp`，再逐字节通过。它也检查 owning `std::string` 的 map 和字面量查询。

还试过取消组数「向上取到 2 的幂」：N=1024 时 128 组变 80 组（实际负载约 0.5→0.8），组内存 6144→3840 B，对象 14336→12032 B；但同一 A/B 的整数 hit/miss 慢约 31%/36%，string hit/miss 慢约 7%/39%，已回退。空间换到更低探测次数在这组负载上更划算。

**实验披露**：更早的一轮小样本快速 A/B 曾得到 string hit −39%、miss −20%；下面是扩展后的 40 样本配对结果，数字以它为准。string miss 的收益较小，因为大量 miss 在读到键内容前已经由指纹/空 lane 结束，不执行相等。

### 优化前后直接配对（N=1024，ns / 查询）

原二进制是改 helper 前的 Tessera，最终二进制是新版；交替运行 8 对、每轮 5 次重复、`--benchmark_min_time=0.15s`、随机交错，只筛 Tessera 的四种负载。每侧合并 40 个 `real_time / N` 样本取中位数。

| 负载 | 优化前 | 优化后 | 用时变化 |
|---|---:|---:|---:|
| int hit | 4.379 | 4.348 | −0.7%（整数不走新分支，在噪声内） |
| int miss | 3.234 | 3.315 | +2.5%（噪声内） |
| string16 hit | 18.674 | 12.990 | **−30.4%** |
| string16 miss | 8.695 | 7.972 | **−8.3%** |

配对只衡量这一个 helper 的变化。整数不变说明后面的表布局与 SIMD 路径没有被替换；string16 hit 的下降与每次命中少做一次三段式范围比较一致。

## 采样、边界与限制

最终全库对照是优化后的程序重新编译采样。每个 N 跑两轮独立进程：`--benchmark_min_time=0.15s --benchmark_repetitions=5` 和 `--benchmark_min_time=0.2s --benchmark_repetitions=7`，都启用 `--benchmark_enable_random_interleaving=true`。把同一「实现 × 负载」的 12 个 per-iteration `real_time` 合并取中位数，再除以 N，单位 **ns / 查询**；是 `real_time`，不是 CPU time。

这是共享、可变频的移动 CPU，存在后台活动；绝对时间和早先报告不能直接拼接。本轮两套采样整体比上一版报告快，是整机状态变化，不能归功于只影响字符串键的 helper；量化本轮收益应看上面的优化前后配对。N=16384 的工作集更大，尤其不应把小数位差异当普遍排名。没有测冷缓存、并发、NUMA、其它编译器或所有哈希分布。

**frozen 在 N=16384 被省略。** 该规模超出本机 frozen 常量求值预算（提高上限后它仍失败并使编译器内存不足）；`TESSERA_BENCH_WITH_FROZEN=0` 让程序只验证/计时 Tessera、dense、std。没有用运行时构造冒充 frozen 的编译期数据。

## 结果：ns / lookup（越低越好）

### N = 64
| 实现 | int hit | int miss | string16 hit | string16 miss |
|---|---:|---:|---:|---:|
| `tessera::map` | 4.173 | 3.128 | 9.274 | 6.187 |
| `ankerl::unordered_dense::map` | 4.463 | 3.857 | 12.267 | 7.430 |
| `frozen::unordered_map` | 5.585 | 4.325 | 37.265 | 25.492 |
| `std::unordered_map` | 11.141 | 17.541 | 33.254 | 27.678 |

### N = 256
| 实现 | int hit | int miss | string16 hit | string16 miss |
|---|---:|---:|---:|---:|
| `tessera::map` | 4.180 | 3.054 | 9.698 | 6.622 |
| `ankerl::unordered_dense::map` | 4.465 | 3.733 | 12.870 | 7.689 |
| `frozen::unordered_map` | 5.847 | 4.424 | 37.070 | 27.889 |
| `std::unordered_map` | 12.858 | 17.966 | 36.272 | 28.854 |

### N = 1024
| 实现 | int hit | int miss | string16 hit | string16 miss |
|---|---:|---:|---:|---:|
| `tessera::map` | 4.247 | 3.243 | 12.640 | 7.821 |
| `ankerl::unordered_dense::map` | 4.558 | 3.836 | 16.772 | 9.386 |
| `frozen::unordered_map` | 5.844 | 4.486 | 42.506 | 34.347 |
| `std::unordered_map` | 11.147 | 18.322 | 41.540 | 38.215 |

### N = 4096
| 实现 | int hit | int miss | string16 hit | string16 miss |
|---|---:|---:|---:|---:|
| `tessera::map` | 5.316 | 3.512 | 15.215 | 8.939 |
| `ankerl::unordered_dense::map` | 5.775 | 4.334 | 19.972 | 10.625 |
| `frozen::unordered_map` | 8.887 | 7.755 | 50.370 | 39.601 |
| `std::unordered_map` | 12.783 | 18.728 | 51.359 | 53.760 |

### N = 16384
| 实现 | int hit | int miss | string16 hit | string16 miss |
|---|---:|---:|---:|---:|
| `tessera::map` | 7.036 | 4.028 | 25.819 | 15.145 |
| `ankerl::unordered_dense::map` | 8.397 | 5.112 | 30.235 | 18.596 |
| `frozen::unordered_map` | — | — | — | — |
| `std::unordered_map` | 28.380 | 43.952 | 72.549 | 80.848 |

## 怎样读这些数

- **对 ankerl::unordered_dense**：在同一优化后程序里，Tessera 的 20 个「N × 负载」点全部更低。整数 hit 在 N≤4096 时用时少约 6.4–8.0%，N=16384 的本轮样本少 16.2%；整数 miss 少 18.2–21.2%。16 字节字符串 hit 少 14.6–24.6%，miss 少 13.9–18.6%。这些是本组数据和这台机器的结论，不是跨平台保证。
- **对 frozen（N≤4096）**：Tessera 的 16 个对应点全部更低；例如 N=4096 为 5.316/3.512/15.215/8.939 ns，对 frozen 的 8.887/7.755/50.370/39.601 ns。它也是编译期只读表，但空间、哈希和布局取舍不同。
- **对 std::unordered_map**：20 个点全部更低；它是可修改的节点容器，功能范围不同。std 的节点与桶堆内存没有计入其对象 sizeof。

完整的数据里，dense 仍是成熟且强大的运行时实现；这轮只改变了默认字符串键的等值验证，不能外推到长字符串、自定义 Equal、写负载或其它硬件。

## 数据量与内存

以下是该基准启动时的 `sizeof`/报告值，不是 malloc 统计。Tessera 本轮无布局改动；这里 int 和 string_view 键都不拥有堆内存，`sizeof(map) = entries_ + groups_`。

| N | Tessera 对象 int / string16 | Tessera 共用 groups_ | dense 总计 int / string16 | frozen 对象 int / string16 | std 对象 / 桶数 |
|---:|---:|---:|---:|---:|---:|
| 64 | 896 / 1920 | 384 | 1280 / 2304 | 1544 / 2568 | 56 / 67 |
| 256 | 3584 / 7680 | 1536 | 4928 / 9024 | 6152 / 10248 | 56 / 257 |
| 1024 | 14336 / 30720 | 6144 | 19520 / 35904 | 24584 / 40968 | 56 / 1031 |
| 4096 | 57344 / 122880 | 24576 | 77888 / 143424 | 98312 / 163848 | 56 / 4349 |
| 16384 | 229376 / 491520 | 98304 | 311360 / 573504 | — | 56 / 16411 |

- 每组 16 个 1 字节指纹 + 16 个索引；N≤65535 时索引 uint16，48 B/组。N=64…16384 的组数为 8、32、128、512、2048；槽数是 N 的 2–4 倍，实际负载约 0.44–0.50。N>65535 时索引为 uint32，80 B/组；没测该边界的运行时性能。
- dense「总计」= 对象 + 索引堆字节 + value vector 容量×sizeof(value_type)，为基准实测字段。frozen 为整对象 sizeof。std 只给对象大小与 bucket_count，桶数组及节点堆未计，不能与其它库的总内存排序。
- Tessera 对象小于 dense 总计和 frozen 对象；这是空间优势，与查询速度是不同指标。

## 编译期预算与复现

固定实现把逐 lane 匹配的常量子路径写成精确 SWAR（运行时仍 SSE2）。上一轮独立仿射 uint32 键探针在 GCC 16.2.0 MinGW x64、`-O1 -fsyntax-only`、默认 `-fconstexpr-ops-limit=33554432` 下 N=4096 约 3.86 秒、N=16384 约 49.76 秒成功；更大基准目标设 `-fconstexpr-ops-limit=1000000000`（CMake 对 Clang 用 `-fconstexpr-steps`，本机未验证 Clang）。这只代表那套探针；编译成本随键、哈希、模板实例化、优化级别和构建负载变化。

CMake 复现（依赖版本与 SHA256 见 CMakeLists）：

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
  -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench -j 4
for n in 64 256 1024 4096 16384; do
  ./build/bench/tessera_bench_${n}.exe --benchmark_min_time=0.15s \
    --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
done
```

离线时可用 `FETCHCONTENT_SOURCE_DIR_GOOGLE_BENCHMARK`、`FETCHCONTENT_SOURCE_DIR_FROZEN`、`FETCHCONTENT_SOURCE_DIR_UNORDERED_DENSE`（测试另需 `FETCHCONTENT_SOURCE_DIR_GOOGLETEST`）。同机 xmake 包（Google Benchmark 1.9.5）也成功构建并运行了 N=1024 过滤烟测；上面的最终表只来自 CMake 的 Google Benchmark 1.10.0 完整两轮。xmake 基准参数直接跟 target，不需要 `--`。
