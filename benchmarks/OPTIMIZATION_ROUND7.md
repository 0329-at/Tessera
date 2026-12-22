# 第 7 轮优化：变长键默认哈希与热路径布局

> 历史记录：本文的配对数据衡量第 7 轮的字符串哈希优化。当前头文件还包含第 8 轮的自适应紧凑 rank 布局，最新全量结果在 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)，布局改动见 [OPTIMIZATION_ROUND8.md](OPTIMIZATION_ROUND8.md)。

日期：2026-12-22。目标：沿用上一轮真实场景基准的发现（26–82 字节文本键上 Tessera 约慢于 ankerl::unordered_dense 1.55–2.47 倍），先定位热点，再优化默认字符串哈希。本文只记录本轮；完整四库场景的最终表在 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)，合成短键报告在 [RESULTS.md](RESULTS.md)。

## 1. 数据分析给出的方向

上一版场景结果（优化前）不是单个字符串太长，而是跨 N、数据集和流量一致：

- 命中带偏斜的 mixed 也慢，且通常比均匀 hit 便宜，说明成本随实际查到的键变化，而不只是建表残留。
- **miss 同样慢**：miss 根本不会做命中后的键比较，但仍必须先对整个键求哈希，才能知道起始组。N=16384 `dotted_key` miss 为 57.13 ns 对 dense 23.13 ns，是直接线索。
- 当时的默认 `hash_bytes` 按长度分两支：≤16 B 用两次 MUM；>16 B 全部走完整 XXH64 流式结构。后者对长键每字节便宜，但 17–144 B 只跑少数 stripe：初始化四个 lane、stripe 循环、merge、8 B/4 B/尾字节、avalanche 串成较长依赖链。查表的组号要等哈希结束才能取，延迟不能与后面的组载入重叠。
- 短键 16 B 合成基准上 Tessera 曾好于 dense；真实键把这层短键特化绕开，所以旧领先不外推。

## 2. 剖析工具的实际情况

没有伪造硬件火焰图或 gperftools 输出：

- 下载并检查了官方 **gperftools 2.19.3** 源码的 `README_windows.txt`。其 CPU profiler 明确没有移植到 Windows；tcmalloc/heap profiler 的 Windows 支持是另一条实验性功能，不能替代 CPU 热点归因。
- 试了 Windows 原生采样器 **samply 0.13.1** 录制，但它报 `Could not start xperf: ... Please install the Windows Performance Toolkit`；本机没有 xperf，没有取得采样。
- 因此最终证据是可复现的 **前后二进制交替配对运行**，以及隔离的诊断探针。探针对 N=1024 的 `rest_url` 键测得分阶段时间：旧哈希约 19.4 ns、新哈希约 7.5 ns；同一诊断探针完整 lookup 46.4→31.5 ns。后两个数是定位用的、非最终正式结果，不与下表混算。

这也说明：剖析不可用时，“构造是编译期完成的”并不能告诉你查询热点；设计数据、对照二进制和分阶段消融仍能把热点限定到默认哈希。

## 3. 最终实现

默认字符串哈希现在按长度分三路，**只在默认哈希内部**，修改的是实现细节；两个容器模板、Hash 策略协议、指纹/组结构、种子、探测、rank 和 Equal 都未改。

### ≤16 B：保持原短键路径

取首、尾重叠的 64 位小端字，用两次 MUM（128 位乘积高低异或）混合，并把长度计入。短路径始终 force-inline；典型标识符不增加调用。

### 17–144 B：独立块 + 有界级联

这是本轮主要替换。不再初始化四个流式 lane，也不顺序消费每个 8 B。

- 首 16 B 和尾 16 B 永远参与（允许重叠，保证短于 32 B 的键也覆盖所有字节）。
- 长度继续增加时，按 `size > 32, 48, 64, 80, 96, 112, 128` 逐级纳入从偏移 16、32、…、112 开始的 16 B 块。它是有界嵌套判定，没有按字节循环；每个键最多 8 个独立 MUM 块，全在边界内。
- 每块：`mum_pair(load_le64(offset) ^ secretA, load_le64(offset+8) ^ secretB)`。各块使用不同的 64 位 secret，结果 XOR 到 `folded`，最后再把 `folded ^ (secret ^ size)` 经一次 MUM 收束。整个结构表达的是多路独立乘法深度，最后合成；不是把块结果逐个链式乘。
- 18 个 medium secret 由固定 SplitMix64 输出生成/筛选：低 bit 为奇、每个字节至少有四位为 1；常数写在 header 中，结果跨运行及常量求值一致。思路参考了 [ankerl::unordered_dense](https://github.com/martinus/unordered_dense) 使用的 wyhash 系独立块设计（其注释与代码说明对中长键分块混合）；这里是独立实现与自己的常数，不是复制其函数。
- 交换两块会改变不同 secret 的乘积结果；最后一个秘密常数与长度绑定，也区分不同长度但块相同的键。

### >144 B：保留原流式 XXH64 路径

很长的键每多 32 B 能摊销初始化与收尾成本，继续用原四 lane XXH64 风格实现。本轮没有对它的设计下性能结论。

### 冷热代码位置：避免短键被“从未执行”的长代码拖慢

初版直接把 medium 函数 `always_inline` 进 `hash_bytes`，再进入所有 `find` 内联体。N=1024 合成基准的旧/新交替配对显示：string16 hit 13.687→14.530 ns（慢约 6.2%），miss 8.234→9.345 ns（慢约 13.5%）；int 路径基本不变。短键根本没进入 medium 分支，却付出了代码膨胀/寄存器压力代价。

最终把 `hash_bytes_over16(std::string_view)` 单独标为 `noinline`：它分派 `<=144` 与更长路径，medium 仅内联到这个离热门函数。`hash_bytes` 的短键 inline 形状恢复为“≤16 直走，>16 一次冷调用”。最终版对旧短路径的配对 CPU 时间在噪声内（string16 hit 约 +2.3%、miss −2.3%，int hit 持平）；实时时间受机器频率波动更大，不能逐样本比较。中间还试过仅把 medium 单独 noinline，能减小回退但仍有 miss 5–10% 级别下降，且 medium 性能不如最终 wrapper，未保留。

## 4. 正确性与性能验证

新增 GoogleTest `TesseraMap.StringHashCoversEveryByteThroughEveryBlock`：对长度 0–320 的每个位置逐字节翻转一位，检查默认哈希确实改变；同时验证 `std::string_view` 与 `std::string` 对同一文本给出相同哈希，并检查常量求值样例。它覆盖 ≤16、17–144 各块阈值以及 >144 尾字节；默认 Equal 快速路径的旧逐字节测试也保留。GoogleTest 5/5 通过，demo 与 CTest 1/1 通过；本轮没有改 API。

最终二进制用同一份 `benchmarks/tessera_scenarios.cpp` 重编：N=256、4096、16384 全量 A/B，每格 10 个样本。六份日志都打印每个库每张表 `validated all tables: yes`，CSV 133 行（含 header）与 JSON 重算中位数一致。

### 优化前后配对（最终版）

为避免只比较“当时热机 vs 后来冷机”，每个 N 用优化前/最终二进制交替 4 对；每进程 `--benchmark_filter=^tessera/`，`--benchmark_min_time=0.1s --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true`。每格 20 个 `real_time/N` 和 20 个 `cpu_time/N` 样本，取中位数；下表只列 3 个变长文本数据集 × hit/miss/mixed 共 27 点，不把整数路径的噪声算收益。正百分比＝变快。

| N | hit 实时中位（范围） | miss 实时中位（范围） | mixed 实时中位（范围） | 全部点 CPU 范围 |
|---:|---:|---:|---:|---:|
| 256 | 32.9%（29.2–35.9） | 45.8%（44.3–48.4） | 37.2%（29.7–39.5） | 28.5–48.1% |
| 4096 | 23.4%（21.0–25.0） | 47.8%（42.1–52.8） | 28.5%（26.6–29.6） | 17.0–50.4% |
| 16384 | 22.1%（20.2–27.2） | 48.0%（44.0–55.7） | 26.8%（25.2–26.9） | 20.1–55.5% |

全部 27 点：实时时间改善 **20.2–55.7%**（中位数 **29.7%**）；CPU 时间改善 **17.0–55.5%**（中位数 **33.3%**）。分类 CPU 中位：hit 25.0%、miss 46.2%、mixed 31.3%。例如 N=16384 `rest_url` hit 83.34→66.49 ns、miss 46.42→24.13 ns、mixed 63.06→46.12 ns；N=4096 `dotted_key` miss 31.39→14.81 ns。

整数 `id64` 是未改哈希分支的阴性对照：9 个点实时收益 −0.9%～+1.6%（约噪声）；除个别量化异常外 CPU 在 0 ±2% 左右。这支持“收益来自文本哈希路径”，而不是普遍提高时钟或频点；不报告整数加速。

### 最终四库结果仍要客观

最终完整表在 [SCENARIO_RESULTS.md](SCENARIO_RESULTS.md)。在这组负载上，dense 仍在 36 点中的 32 点领先；Tessera 只在 4 个 miss 点小胜 1.5–4.0%，在本机波动下不宜当稳定胜负。Tessera 比 `std::unordered_map` 全部 36 点快，比 frozen 的 24 个可比点中 23 个快；16384 未构建 frozen。主要剩余事实是：本轮让 Tessera 自己快了很多，但 dense 的中长字符串 hash、组探测和缓存行为仍是更强组合，不能声称已经追平。

最终全量测量的中位 CV：N=256 3.4%、N=4096 27.3%、N=16384 8.3%，所以绝对值跨报告不可拼接，小差距不作强结论；配对实验是本轮改善的主证据。

## 5. 复现入口

```bash
# 重新编译测试和五个 GoogleTest 用例（构建配置固定依赖版本）
cmake --build build/round5-cmake -j 4
ctest --test-dir build/round5-cmake --output-on-failure
# 场景基准构建（示例名称；自己的 clean build 可用 README 中完整配置）
cmake --build build/round5-bench --target tessera_scenarios_256 -j 4
./build/round5-bench/tessera_scenarios_256.exe --benchmark_min_time=0.2s \
  --benchmark_repetitions=5 --benchmark_enable_random_interleaving=true
```

`build/round5-*` 是本机构建目录、被 `.gitignore` 忽略；源码文件、Makefile 选项、原始 CSV 与 Markdown 报告是仓库内容。配对用旧的二进制与最终版的原始 JSON 没有作为固定输入提交。
