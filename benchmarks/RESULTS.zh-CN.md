# 多维性能与编译资源报告

## 结论

当前优先级应放在编译期字符串特征搜索的可控性，其次是超过256项后的后端选择，以及泛型对象查询路径。整数小表和中等字符串在若干运行时负载上表现良好，但结果不能推广为所有场景均优于基线。

本轮保持库实现不变，仅新增测量与分析工具。

## 环境与方法

- Intel Core i7-4700MQ，4核8线程，约16 GiB内存，Windows 10 build 19045，MSYS2 GCC 16.2。
- 运行时编译使用 C++26、-O3、constexpr ops limit 1e9。编译资源探针使用 -O2、-ftime-report。
- 运行矩阵有13种键规模/长度组合、4种命中分布、2种查询依赖方式、6种实现。每组200000次查询、5次测量并轮换顺序，保留3120行原始重复结果及1872行统计结果。
- 键规模8/128/512，整数dense/sparse，字符串长度8/64/256。字符串覆盖首字节与末字节未命中，混合分布约50%。
- 对照包括STL入口、原PHastR、unordered_map、排序vector二分。STL与PHastR各有constexpr对象可见与noinline泛型引用版本。
- 依赖链的下一查询索引由前次查找结果决定，包含索引计算、取模和访问查询数组的开销，因此不是纯查找指令延迟。
- 所有实现的结果校验和必须相等，运行成功表明一致性检查通过。
- 没有设置CPU亲和性、锁定频率或采集硬件性能计数器，部分短字符串组波动明显。opaque组包含函数调用与屏障开销，不能把差值全部归因于元数据。
- unordered_map/vector的sizeof仅为容器对象，不包含动态分配，不能用于总内存比较。没有测量冷缓存、跨NUMA或生产数据。

## 代表运行时结果

下表为独立查询5次中位数，单位ns/query。

| N/键 | 分布 | STL | PHastR | unordered_map |
| --- | --- | ---: | ---: | ---: |
| 128 连续整数 | mixed50 | 2.12 | 7.18 | 9.77 |
| 512 连续整数 | mixed50 | 8.43 | 7.49 | 15.23 |
| 128 字符串64B | hit | 30.48 | 50.78 | 60.73 |
| 128 字符串64B | miss_last | 23.99 | 51.62 | 54.72 |
| 128 字符串64B | mixed50 | 27.58 | 47.00 | 62.40 |
| 128 字符串256B | hit | 66.12 | 95.18 | 120.89 |
| 128 字符串256B | mixed50 | 58.79 | 88.63 | 107.81 |

512项连续整数STL入口已失去direct，使用PHastR并多一层source映射，实测该组比原PHastR慢。不能只看128项结果外推。

依赖链中，128项64B字符串命中STL约226.34ns、PHastR约236.48ns，独立查询的较大吞吐差距收窄。长键与查询工作集的串行访问在该测量中占有较大影响，但没有硬件采样百分比来精确归因。

## 编译时间与内存

18次独立编译均为单次测量，不宣称统计显著。下表峰值为采样时读取的cc1plus PeakWorkingSet64，MiB；不是最终map内存。树驻留采样按同时存活进程求和后取最大，另保留父进程峰值。采样请求睡眠100ms，CIM枚举本身通常约50ms，因此实际间隔更长。

| 探针 | 结果/后端 | 墙钟秒 | cc1plus峰值MiB | 元数据B |
| --- | --- | ---: | ---: | ---: |
| 空头文件解析基线 | success | 约2.14–2.36 | 约182 | — |
| dense128 | direct | 2.38 | 197.7 | 2208 |
| dense255 | direct | 2.50 | 203.4 | 4256 |
| dense256 | direct | 2.52 | 203.6 | 8352 |
| dense257 | phastr | 2.91 | 219.1 | 1376 |
| sparse128 | perfect_hash | 3.73 | 319.2 | 2208 |
| string128/64B，默认ops | failure | 11.19 | 689.6 | — |
| string128/64B，ops=1e9 | selected_bytes | 18.75 | 1187.5 | 2208 |

默认33554432操作限额下，string128/64B在search_budget=0、128、100000时均失败。诊断栈进入select_features的pair扫描，证实seed预算无法限制这段工作。

成功长字符串探针的-ftime-report显示constant expression evaluation约15.72秒，占报告墙钟89%；GGC累计分配约1448M。失败版本约8.95秒，占83%。GGC是累计编译器分配统计，不能当作峰值RSS。

完整运行矩阵单TU编译约166秒，cc1plus累计CPU约159秒，过程中观察到约4GB驻留。此为大TU的一次观察，不是采样得到的准确峰值，更不能作为单map成本。最初被前台120秒限制中止的尝试不计入有效编译矩阵。

## 热点解释与证据

1. 字符串特征搜索在detail/search.hpp中按位置与键对评分，最坏约O(7 L N²)，当前预算只限制之后的seed枚举。默认操作限额的错误栈与-ftime-report共同支持它是本次编译热点。
2. seed搜索每次候选清空整个occupied数组，碰撞后却可提前退出，清空成本可能高于有效插入工作。epoch或touched-slot是后续实验候选，本轮未修改和宣称收益。
3. PHastR后备会重新哈希、检查键并进行放置，末层有最多1000次尝试。降低seed预算可能转移成本而不是单调减少总构建时间，本轮没有完整成功预算扫频证明其曲线。
4. N255到256时source id从1字节变2字节，N257关闭快表并切PHastR。元数据出现4256→8352→1376B断崖，运行算法也改变。PHastR切片几何还在255/256处独立变化。
5. 汇编probe中dense_visible只有偏移、范围检查和条目加载；dense_opaque保留backend/variant检查及其他后端代码。string_visible采用字节位置常量与机器字比较，string_opaque保留运行时元数据与分派。源码中的load_le64字节循环确实在该探针中优化成QWORD加载。
6. 长键精确命中仍需检查完整键。64B到256B的命中耗时增长符合这条必要读取路径，采样特征不能替代任意输入的完整相等校验。

## 资源可控性与建议顺序

当前search_budget只控制seed候选数；max_table_bytes只控制固定类型的持久查找状态，且检查位于昂贵构建之后。二者都不构成编译墙钟或编译器RSS硬上限。

建议按以下顺序实施并重新测量。

1. 为feature搜索增加按实际pair评分计数的预算及报告，预算耗尽后转完整hash搜索；0应真正跳过greedy。
2. 将sizeof(lookup_state)的max_table_bytes检查前移，失败配置无需先执行搜索。
3. 暴露PHastR末层尝试上限，并报告后备尝试/层数，明确耗尽时构造失败。
4. 将direct检测与N<=256单层哈希门槛解耦，避免大连续整数集合无谓哈希。
5. 使用外部每TU超时、进程内存监控及低构建并发控制硬资源；编译器-fconstexpr-ops-limit作为失败保护。先从-j1开始测量，不能把不同TU的constexpr预算当共享内存预算。

## 复现

```powershell
# runtime_matrix编译昂贵，目标显式构建，不进入默认all
cmake -S . -B build/cmake -DTESSERA_BUILD_BENCHMARKS=ON
cmake --build build/cmake --target tessera_runtime_matrix --parallel 1
./build/cmake/tessera_runtime_matrix.exe 200000 5 > build/perf/runtime.csv
pwsh -File benchmarks/measure_compile.ps1 -HardTimeoutSeconds 90
python benchmarks/analyze_results.py
g++ -std=c++26 -O3 -Iinclude -S -masm=intel benchmarks/hotpath_probe.cpp -o build/perf/hotpath_probe.s
```

运行时和编译测量应顺序执行，原始runtime.csv、compile.csv、stderr和汇编保存在build/perf。首批探针源码错误产生的无效结果已排除，报告仅使用修复后的18次编译。