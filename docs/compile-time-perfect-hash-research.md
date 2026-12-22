# 编译期哈希优化调研（2026-12-23）

调研对象：Tessera 当前的单乘子、最小完美哈希布局。重点阅读了用户给出的 `static_maps` 论文，并横向看了 C++、Rust、Zig/C 生成器的相关实现。

> 链接修正：`https://arxiv.org/html/2602.22506v` 返回 404；实际阅读的是 [v1 HTML](https://arxiv.org/html/2602.22506v1)（[abs](https://arxiv.org/abs/2602.22506)）。

> 后续实测（2026-12-23，已落地到 Tessera）：采用了两项直接的 lookup 去冗余——默认整数/枚举 hasher 跳过 MUM 归一化（种子乘法同时负责混合），以及恰好 16 B 字符串只做一次 128 位 MUM。配对 A/B 因此进一步降到：整数命中 N=1024 3.28 ns / N=4096 3.74 ns / N=16384 5.58 ns；16 B 字符串命中 7.20 / 8.53 / 14.66 ns。
> 下文 P0 的 **best-of-K 评分**与 **2-bit Bloom** 已实测淘汰：seed 的 Bloom 分数方差只有约 2%，8 候选没有稳定收益却让测试编译达到 98 秒；2-bit Bloom 在 N=1024 把整数命中从约 3.2 ns 拉回 3.7 ns（多做移位/比较），也淘汰。branchless 16 B 相等比较同样回退。C++26 探测：GCC 16.2 `-std=c++26` 有 `__cpp_constexpr_exceptions`，但仍拒绝持久化的 constexpr `std::vector` 分配；因此没有为 C++26 标签升级标准，保持 C++23。详见 [benchmarks/RESULTS.md](../benchmarks/RESULTS.md)。下面保留最初的调研记录与备选方向。

## 结论先行

最值得先做的不是照搬论文的 FKS 两套哈希，而是它的三个工程思想：

1. **把构造参数也作为编译期搜索变量**：对不同种子/参数计算分数，而不只取“第一个能建成的 seed”。论文的 factory 会按 key set 推断 `SIZE_TYPE`、决定是否加 salt、调整表空间。Tessera 已经有 seed 搜索，下一步可以多找几个成功 seed，按**未命中的预期过滤成本**挑最优。
2. **小集合做参数特化、压缩元数据**：论文选 32/64 位 index、给 singleton 桶直接存值/索引以跳过二次哈希；Frozen 在首级表里直接存 singleton 的 item index；Rust `phf` 只有发生碰撞的桶才花第二次 displacement。Tessera 的 bucket word 已是定宽；可以继续按 N 选择更窄的 word/Bloom 位宽，并检查每个查找步骤能否省一次内存访问。
3. **把 solver 做成可配置的迭代搜索**：PtrHash 用 cuckoo 式 eviction 代替“失败就整张重来”；Rust `phf` 用 random `d1` + 小窗口 `d2`；gperf 用 `-m` 多次尝试、`-s` 调整稀疏度。它们不一定都适合照搬，但都提供了比“扫描 d=0..N-1 后重试 seed”更强的搜索策略。

论文里最快的做法是 **不存 Key、只把值放在槽里**（`DangerousUnorderedMap`）。它的 `at()` 对不存在的 key 可能返回另一个 key 的值。Tessera 当前的“Bloom 过滤 + 完整 Key 校验”不能放弃这项正确性；这类做法只应在调用方明确保证 key 必定存在时作为单独、显式命名的 type 提供，不能做默认。

## 1. static_maps 论文精读

**Title**: *static_maps: consteval std::map and std::unordered_map Implementations in C++23*（Myhal & Serang，2026）。

### 1.1 算法与数据结构

- 有序版就是把 key/value 对在编译期 `std::sort`，查询 `std::lower_bound`；哈希版是 FKS 风格的**两级完美哈希**。
- 主表大小为 r=δn（δ 是用 `DELTA_PRIMARY` 调的常数）。每个主桶 j 有 n_j 个 key；该桶获得二次空间 O(n_j²) 的二级表。所有二级表拼成一个扁平数组，用累计长度 `RaggedArray` 计算偏移，避免 `std::vector` 不能当 constexpr 类成员的 `Ω(n²)` 嵌套数组。
- 主哈希形如 `((k_primary * h_raw) mod P) mod r`，其中 P 是接近该整数类型上限的大素数。搜索 k_primary，直到总碰撞数 C 满足一个由 Markov 不等式保证的上界（τ·E[C]）；然后按桶大小为每个桶搜索 k_secondary，使其 key 在各二级表中不碰撞。查询是 primary → 二级表 → 值。
- 所有搜索结果都写进结构体，因此对象可放在 `.rodata`；运行时没有建表分配，未知 key 走同一条正常查找路径。
- 关键变体（论文 2.1.2）：
  - `DangerousUnorderedMap`：不存 Key，值直接放二级表。快、空间小；**不存在的 key 可能误中一个存在的 key 并返回其值**。
  - `unordered_map_small_values`：保存 Key，值直接放表里，可迭代；值会存两份。
  - `unordered_map`：通用、安全版本：Key/Value 按原顺序放在数组，哈希表只存 `SIZE_T` 下标；`at()` 能对未知 key 报错。
  - `unordered_map_mutable_values`：表只存 key→index，在另一份 std::array 中改值。

### 1.2 可以借鉴的实现细节

- **Singleton 跳过 secondary hash**：主桶只有一个 key 时直接返回该二级表的第 0 项（或直接返回 item index），不计算第二次哈希。主表碰撞少时收益明显。
- **大小类型自适应**：用 key 数量选择能区分 raw hash 的最小 `SIZE_TYPE`（32/64 位）；较小的 index 乘法、桶数组更 cache-friendly，且有利于 SIMD。它们的 factory 会实际计算截断后的哈希碰撞来选类型；若有相差正好为 P 的冲突，就启用 `USE_SALT`。
- **低成本的自定义大素数取模**：不用运行时的 `%`；利用无符号溢出按 $2^{64}$ 取模，再用 `2^64 - P` 做修正（乘法用高低半部/128 位模拟）。这在编译期和运行期都省除法。缺点是实现复杂、只适合其 FKS 公式，且 `USING_UINT128` 才有硬件加速。
- **USE_SALT + 固定 XOR**：对 raw hash 做一次固定 salt XOR 来重排哈希值，代价是一条 XOR；不会改变相等关系。Tessera 的每个 seed 乘子已经在做类似但更强的每表重排。
- **Factory 推断参数**：`make_unordered_map` 先对 keyset 求 raw hash、截断并测试碰撞，再选择 size type / salt / 布局参数；因为返回类型依赖推断结果，它放在构造函数之外。`DELTA_PRIMARY` 仍由人工设；作者明确说没有自动调优 δ，鼓励按 keyset benchmark。
- **桶大小约束的参数化**：`RAGGED` 二级表的大小由碰撞统计得；τ 越小通常编译越久、需要二次哈希的 key 越少。论文强调 τ、δ、表大小的选择是编译时间、内存和查找速度的三方权衡。
- **`cache()` 预热**：在低延迟查询前遍历 Key/Value，并把查询结果累加进 volatile，防止优化掉；目的只是把 codeword/data 带入 cache。这个不影响算法，可做可选 API。
- **可编译性相关**：自写编译期 xorshift PRNG（标准 RNG 不是 constexpr 的）；auto seed 用 `__DATE__`/`__TIME__`（复现性不好，Tessera 应继续用确定性 seed 序列）；大表需要提高 `-fconstexpr-ops-limit`，论文 demo 用到 100,000,000 和 20,000,000,000；Clang 用 `-fconstexpr-steps`，大表还需要 `-fexperimental-new-constant-interpreter`。

### 1.3 论文结果与可信度边界

- 实验机 i5-1240P，GCC 15.2.1，`-std=c++23 -O3 -march=native`；三个 demo：元素符号→原子质量、密码子→氨基酸、S&P500 ticker→价格（后者值可修改）。
- 作者报告在三个 demo 上都优于 `std::unordered_map` 与 Frozen；在一个 demo 上对比 PTHash/gperf 也更快（static_maps 运行时间是 PTHash 的 34%、gperf 的 88%）。
- 编译时间（10 次平均）：元素 demo 7.3 s，codon 2.2 s，stocks 55.2 s；同表 `std::unordered_map` 约 0.9/0.9/1.5 s，Frozen 1.0/0.9/21.1 s。**编译期求解是昂贵代价**，且数据规模、编译器、keyset 都不同，不应直接把这些倍数套到 Tessera 的 N=1024..16384 结果上。
- 作者的安全性取舍很明确：`DangerousUnorderedMap` 的 `at()` 都可能在未知 key 上返回存在的值。Tessera 的语义是 `at()` 必须可靠抛错，因此不能采用“只存值”的通用路径。
- 论文的 FKS 查询需要主表哈希、secondary 哈希（对多 key 桶）以及可能更多计算/查表；Tessera 当前查所有 key（包括多 key 桶）只需 hash → seed 乘 → bucket word → Bloom → entries。**不要因为论文的横比就假定 FKS 比当前单乘子布局快**；值得单独实现小规模原型做 A/B。

## 2. 其他实现与论文

| 名称 | 查找结构（简述） | 编译期/生成期可借鉴点 |
|---|---|---|
| [Frozen](https://github.com/serge-sans-paille/frozen) `unordered_map` | 表长 M=next_pow2(N)（N<32 时 ×2），首级 `G` 存 direct index 或 seed，`H` 存槽位→item；桶按大小倒序，最多 `2√M` 个 key | 首级表 singleton 直接存 item index，只有多 key 桶才二次 hash；power-of-two M 让 `% M` 变位运算；构造时限制桶大小并重试 seed |
| [Rust phf 0.14](https://github.com/rust-phf/rust-phf) | 每 key 得 `g,f1,f2` 三个 u32；桶数≈N/3；查 `d1,d2` 后 `slot=fast_reduct32(d2 + f1*d1 + f2, len)` | 编译期生成器用 d1 随机跳 + d2 小窗口（WINDOW=64，step≈2^32/len）防“整桶平移保留冲突”；桶数组压平、occupied 单字节；失败则换 key 重来。源码：[generator](https://github.com/rust-phf/rust-phf/blob/master/phf_generator/src/lib.rs) |
| [PtrHash](https://github.com/RagnarGrootKoerkamp/PtrHash)（SEA 2025） | 分区；每桶 pilot 固定 8 bit；部分内桶/槽相等，经 remap 表压回 [N]；cacheline Elias-Fano remap | **cuckoo 式 eviction**：放不下时找冲突最少的 pilot，踢掉冲突桶重排，而不是整张重来；固定宽度省解压；**批量查询预取**（流式查询相对逐条可再快很多）；面向 RAM 吞吐，300M 字符串 key 报告 2.1×查询、流式 3.3× |
| [PTHash](https://github.com/jermp/pthash) / [PHOBIC](https://arxiv.org/abs/2404.18497) | n/λ 个桶，每桶只存一个 pilot；`bucket=reduce(h1)`，`p=remap(mix(h2 ^ mix(pilot)), table_size)`；最小化版对 p≥N 查 free-slot remap | 桶数 λ 是编译时间/空间/查询的旋钮；pilot 用位压缩编码（简单编码/D-D/partitioned compact/interleaved）；skew bucketer 故意让 60% key 进 30% 桶。PHOBIC 进一步求最优桶大小分布、对 seeds 交错编码；**pilot 先 mix 再异或**避免相关性 |
| [gperf](https://www.gnu.org/software/gperf/manual/gperf.html) | 生成器选若干字符位置，用每个字符的 association value 构造 hash，再生成稀疏查表/switch | `-k` 选择 key 字符位置，`-m` 多轮尝试并选最小表，`-s` 调表稀疏度，`-S` 生成 switch。**非最小表往往 miss 更快**（更多空槽能提前判定）。对固定长度 ASCII 字符串可做一个“按字符位置/系数”的专用 hash 特化 |
| [Zig StaticStringMap](https://github.com/ziglang/zig/blob/master/lib/std/static_string_map.zig) | 不是哈希：comptime 按 key 长度排序，`len_indexes[len]` 给出起点；运行时先 length range check，再只比较同长度 key | 小集合且长度差异大时，跳过 hash 直接 length 索引 + 线性比较可能更快；启发是做“长度/前缀预过滤”避免为小表运行完整哈希。固定长度大表会退化成 O(N) 比较，不能泛用 |
| [BBHash](https://arxiv.org/abs/1702.03154) | 多层 bit array：每层 hash 到 bit，置位；rank 映射到稠密编号；未解决的 key 进入下一层 | 构建线性、并行友好、空间非常紧（3.7 bit/key 级别）；但查询要多次 hash/rank。适合超大 N / 编译期构建压力场景，不适合替代当前单次访问目标 |
| [RecSplit](https://arxiv.org/abs/1910.06416) / [ShockHash](https://arxiv.org/abs/2308.09561) | RecSplit 递归分裂；ShockHash 为极小 cuckoo 超载表 + 1-bit retrieval | 可在 1.5–2 bits/key 级别极端压缩；构造/解码负担很大。若“低延迟单次查询”优先，不是当前方向；若内存受限项目可考虑 fallback 设计 |

另可参考 [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536) 做算法家族索引；Runtime SwissTable（[Abseil design](https://abseil.io/about/design/swisstables)）和 [unordered_dense](https://github.com/martinus/unordered_dense) 的 group/fingerprint 思路已经被当前 Tessera 的“每桶 Bloom OR”吸收了其过滤目的，不必回到旧的 16-lane 探测后端。

## 3. 对 Tessera 的 next experiments（按建议顺序）

### P0：只改编译期，先不增加运行时开销

1. **Best-of-K seed selection（最贴近“编译期优化”）**。当前找到第一个有效 seed 就停。可以继续找 K 个（例如 8–32 个），用确定的代价函数评分后取最优：
   - 对随机未知 key 的期望 Bloom 放行率：bucket 均匀时近似 `(1/N) * Σ_b popcount(mask_b)/mask_bits`；还可对 multi-key 桶按 full-key 比较成本加权。
   - 统计 multi-key bucket 比例、空桶比例、放行后落到 entries 的概率。
   - 该评分不改运行时指令；只是多花 compile time。论文的 factory 选择 size/salt、PHOBIC 调 bucket 分布、gperf `-m` 都说明“构造期 best-of-K”是高价值方向。
2. **把 1-bit Bloom 升为 2-bit Bloom**（独立小试验，借用的是 Bloom/分层过滤思想而非论文原算法）。当前 16 位 mask 每 key 只置 1 位，随机 miss 通过概率约 1/16；若从 hash 取两个 4-bit 位置各置一位，通过率约 1/256。代价是查询多一次 shift/and 和一次位测试（要测命中是否受伤、分支是否仍然可预测）。可先用 best-of-K 评分快速模拟估计收益，再改代码 A/B。
3. **按 N 继续特化元数据宽度**：学论文的 `SIZE_TYPE` 和 Frozen 的 power-of-two 表长。对很小的 N 用 16-bit bucket word；给 N 选取更合适 Bloom 位数/桶数系数（当前 N 个 32-bit word 是稳妥选择，但不必是唯一）。任何改动都保持对象 structural、编译期确定。
4. **可选 `warm()` / `cache()`**：在低延迟循环前触碰全部 entries 与 bucket words，避免第一次随机访问的 cache miss；论文特意提供了 `cache()`，这是零数据结构变化的可选 API。

### P1：需要改 solver，仍以编译时间换运行时间/更紧布局

5. **Evicting displacement search（PtrHash 思想）**：桶放不下时，不是放弃整个 seed 重来，而是找冲突最少的 displacement，把冲突桶加入队列重新安置（cuckoo 风格）。可以试更低 bucket 数量（N/2、N/3）来缩元数据，而不必接受 seed 成功率下降；或者降低大 N 的 compile-time 方差。注意：**只有 solver 换策略，最终依然编码为一个简单 cyclic displacement** 时才不影响当前 lookup。
6. **更长远的 batch API**：PtrHash 的 streaming 查询靠预取隐藏随机内存延迟；可以提供 `find_many` / prefetch hook，对同一批 query 先算 bucket/word，再预取 entries。它会改变 API 和 benchmark 形态，但很符合“查找接近理论上限”的目标。
7. **字符串 key 的 key-specific hash**：gperf 式地针对固定长度 ASCII keyset 搜索少量字符位置/系数，避免每次都做完整 hash_bytes。仅作为专用策略/类型，不破坏透明查询和通用 hash。

### 暂不建议

- 不采用 `static_maps` 的 `DangerousUnorderedMap` 或任何“省掉 Key”的默认路径：未知 key 可能静默返回错误值，违反 Tessera 的 `at()` 语义。
- 不把 `__DATE__`/`__TIME__` 作为 seed（不可复现、不同 TU 不一致）；继续当前确定性 attempt 序列。
- 不急着上 RecSplit/ShockHash 式的极紧编码：它们为 bit 级空间优化牺牲构造/解码复杂度，不符合当前“单次 lookup 接近极限”的优先序。
- 不照搬 static_maps 的大素数 FKS 公式；它需要二次哈希/取模且论文编译时间很高。先做 prototype 的 A/B，不要因为论文相对 Frozen 更快就默认优于当前单乘子布局。

## 4. 资料索引

- [static_maps v1 HTML](https://arxiv.org/html/2602.22506v1) · [arXiv abs](https://arxiv.org/abs/2602.22506)
- [PTHash](https://github.com/jermp/pthash) · [PTHash SIGIR 2021](https://doi.org/10.1145/3404835.3462849) · [PHOBIC (arXiv:2404.18497)](https://arxiv.org/abs/2404.18497)
- [PtrHash (arXiv:2502.15539)](https://arxiv.org/abs/2502.15539) · [PtrHash crate docs](https://docs.rs/ptr_hash/1.0.0)
- [Rust phf](https://github.com/rust-phf/rust-phf) — [phf_generator/src/lib.rs](https://github.com/rust-phf/rust-phf/blob/master/phf_generator/src/lib.rs)、[phf_shared/src/lib.rs](https://github.com/rust-phf/rust-phf/blob/master/phf_shared/src/lib.rs)
- [Frozen](https://github.com/serge-sans-paille/frozen) — [pmh.h](https://github.com/serge-sans-paille/frozen/blob/master/include/frozen/bits/pmh.h)
- [GNU gperf manual](https://www.gnu.org/software/gperf/manual/gperf.html)
- [Zig std.StaticStringMap](https://github.com/ziglang/zig/blob/master/lib/std/static_string_map.zig)
- [BBHash (arXiv:1702.03154)](https://arxiv.org/abs/1702.03154) · [RecSplit (arXiv:1910.06416)](https://arxiv.org/abs/1910.06416) · [ShockHash (arXiv:2308.09561)](https://arxiv.org/abs/2308.09561)
- [Modern Minimal Perfect Hashing: A Survey](https://arxiv.org/abs/2506.06536)
