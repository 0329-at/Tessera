# 基准结果

当前实现是 **CHD（compress, hash, displace）编译期最小完美哈希**：`make_map` 在常量求值里完成分桶、位移搜索与打包，运行期只做一次 hash、一次种子乘法、一次 bucket word 读取、一次乘法加法算出槽位，再加完整 Key 校验。本文只记录当前实现的数据。

**环境**：Intel Core i7-4700MQ（4 核 8 线程，2.40 GHz，L1 32 KiB / L2 256 KiB / L3 6 MiB），Windows x64；GCC 16.2.0 MinGW-w64，`-O2`。共享移动 CPU，绝对时间随频率与后台负载漂移；因此只比较同进程、交替顺序的差异，跨机器不可直接比。

## 1. 真实数据集

`benchmarks/tessera_datasets.cpp`：元素（92 个 1~2 字符键，符号 → 标准原子量）、密码子（64 个 3 字符键 → 氨基酸）、股票代码（135 个 1~5 字符键 → 股价，价格为示意样本值）。Google Benchmark，三轮取最小，ns/query：

| 数据集 | | tessera | frozen | unordered_dense | std::unordered_map | std::map |
|---|---|---:|---:|---:|---:|---:|
| elements | hit | 10.10 | **9.01** | 12.45 | 25.26 | 34.70 |
| elements | miss | 7.07 | **4.61** | 7.20 | 19.71 | 22.72 |
| codons | hit | **8.59** | 12.02 | 12.89 | 27.59 | 36.38 |
| codons | miss | 6.83 | **6.55** | 7.38 | 23.34 | 29.69 |
| tickers | hit | **8.86** | 11.70 | 13.31 | 27.07 | 42.04 |
| tickers | miss | 5.70 | **4.76** | 6.96 | 21.90 | 26.06 |

hit 路径上 Tessera 在两个较大的词汇表上领先 24~29%，92 个元素的表上比 frozen 慢 12%。miss 路径上全面落后于 frozen，而且这是**结构性的**：frozen 的表是 2 的幂、带空槽（`storage_size = next_highest_power_of_two(N)`），它的 `find` 里 `if (it != items_.end() && equal(...))` —— 缺键算出的位置落在未用尾部时连 Key 都不比。minimal 表没有这个尾部，每次缺键都必须读一次 entry 再用完整 Key 比较拒掉。frozen 付出的代价是体积（见第 3 节）。

## 2. 合成基准

`benchmarks/tessera_benchmarks.cpp`，N=1024，均匀 hit/miss 流量，ns/query：

| 键 | hit | miss |
|---|---:|---:|
| `uint32_t` | 2.54 | 2.33 |
| 16 字节 `string_view` | 8.73 | 7.15 |

字符串键的额外成本在 hash：≤16 字节的键走一次 MUM，17~144 字节走独立 16 字节块 + 一次 MUM，更长走流式 XXH64。

## 3. 对象大小

N=1024，完整 `sizeof(map)`：

| 键 | tessera | frozen | unordered_dense（对象 + 索引） |
|---|---:|---:|---:|
| `int` → `int` | 9224 | 24584 | 19520 |
| 16 字节 `string_view` → `int` | 25608 | 40968 | 35904 |

Tessera 的元数据是 `Buckets * sizeof(bucket word) + 8`，默认 `Buckets` 取最接近 N/3 的 2 的幂（这里 256），bucket word 装 `bit_width(N-1)` 位 offset 与 8 位 multiplier，元素类型取装得下的最小者。

## 4. 编译期成本

建表是常量求值，它就是编译时间的主体：大表在 `-O0` 与 `-O2` 下耗时几乎相同。单张 16384 键整数表实测 **17 s**，其中 16384 次 `table_hash` 只占 1.6 s，其余是求解器的数据搬运 —— 这也是为什么 scratch 缓冲用定长数组而不是 `std::vector`（常量求值里快约 1.6 倍）。

大表需要放宽常量求值额度：GCC `-fconstexpr-ops-limit`、Clang `-fconstexpr-steps`、MSVC `/constexpr:steps`。不可行的配置（桶数过少）会在数秒内以 work budget 耗尽报错，而不是把额度烧光。

## 5. 复现

```bash
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DTESSERA_BUILD_TESTS=OFF -DTESSERA_BUILD_DEMO=OFF -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/bench --target tessera_datasets tessera_bench_1024 --parallel 4
./build/bench/tessera_datasets
./build/bench/tessera_bench_1024 --benchmark_filter='^tessera/'
```

两个套件启动时都会打印对象大小，并校验所有 hit/miss 答案（`all hit/miss answers validated: yes`）。`TESSERA_BENCHMARK_SIZES` / `TESSERA_SCENARIO_SIZES` 可以改合成套件与场景套件的规模。
