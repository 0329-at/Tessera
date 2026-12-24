# 设计依据与相关工作

本文记录当前实现（CHD 编译期最小完美哈希）为什么长成这样，以及从其他实现里借了什么、没借什么。

## CHD 是什么

Belazzougui、Botelho、Dietzfelbinger 在 *Hash, displace, and compress*（ESA 2009）中提出，是对 Pagh 1999 年 hash-and-displace 的改造。三个阶段：

1. **hash** —— 用一个 hash 把 n 个键分进 r = ⌈n/λ⌉ 个桶。
2. **displace** —— 桶按大小降序处理；每个桶取一个**位移对** (d0, d1)，使桶内所有键落在互异的空槽上，槽位是 `f1(x) + d0·f2(x) + d1`。取第一个可行的位移对（first-fit）。放不下就整表换 hash 重来。
3. **compress** —— 绝大多数位移下标很小，所以下标序列可以压得很紧；这是论文的主要贡献。

Tessera 的实现是它的编译期版本：三个阶段全部在常量求值里完成，只把结果存进对象。

## 从其他实现学到的

| 实现 | 借了什么 | 没借什么 |
|---|---|---|
| **rust-phf**（默认算法就是 CHD，宿主侧生成） | 公式形态 `d2 + f1·d1 + f2`；λ = 3；固定种子保证可复现；桶按大小降序、同大小按桶下标 | 它的搜索跑在 proc-macro / build script 里，不是常量求值；每桶内联存 8 字节 `(d1,d2)`，**不做 compress** —— 编译期已知全部位移对与 `max(d1)`/`max(d2)`，可以直接选最窄位宽 |
| **kronuz `constexpr-phf`**（C++17 consteval，自称 CHD） | **桶数取 2 的幂**：选桶变成移位而不是 fast-range 乘法（实测差约 8%）；乘移代替取模；单键桶 `mul = 0` + 显式 offset | 它的槽表留约 25% 余量（**非最小**）；乘子用素数表而非伪随机（等间距乘子会一直错过最后的空槽）；自适应 pre-mix —— 我们的奇数种子乘法已经打散了 2 的幂键 |
| **Zig `zmph`** | —— | 它每桶存一个 hash seed、查找时重新哈希，是 FKS/gperf 路线，**不是 CHD** |
| **CMPH**（论文的参考实现） | —— | 它的 compress 是「先建非最小表、再用 compressed rank 压回 `[0,m)`」，查询要多一次 rank（popcount + select），与零解码成本冲突 |

## 几个具体取舍

- **三个分量只用一次乘法。** `mixed = hash * seed`（奇数种子）：高半部既选桶也当加法分量 `f2`，低半部是乘法分量 `f1`。比再算一个独立 hash 便宜，f1/f2 之间也足够独立。
- **offset 放在 reduce 之前。** `slot = reduce(f1·mul + f2 + (offset << shift))`：32 位回绕自动完成取模，查找路径上不需要条件减法（实测 11~13%）。代价是求解器更贵（16384 键单表约 17 s）。
- **短键只做一次 MUM。** ≤16 字节的键原来走两次；现在一次，长度折进第二个操作数的高字节。实测 11~22%。
- **保持 minimal。** 放弃它能换来更便宜的 miss（空槽尾部直接拒绝缺键，不必读 entry），但会破坏「没有空槽、`size() == N`」这个库身份。
- **不加桶级过滤器。** 纯 CHD 只存位移对，缺键靠完整 Key 比较拒掉；每次缺键多一次 entry 访存，这是 miss 落后于 frozen 的直接原因。
- **确定性。** 种子序列固定，不用 `__DATE__`/`__TIME__`；同一 key set 在同一实现下布局可复现（`constexpr_map::digest()` 可以钉住它）。

## 参考文献

- D. Belazzougui, F. C. Botelho, M. Dietzfelbinger. *Hash, displace, and compress*. ESA 2009, LNCS 5757, 682–693.
- R. Pagh. *Hash and displace: efficient evaluation of minimal perfect hash functions*. WADS 1999, LNCS 1663, 49–54.
- F. C. Botelho, R. Pagh, N. Ziviani. *Simple and space-efficient minimal perfect hash functions*. WADS 2007.
- G. E. Pibiri, R. Trani. *PTHash: Revisiting FCH minimal perfect hashing*. SIGIR 2021.
- H. Lehmann, T. Mueller, R. Pagh, G. E. Pibiri, P. Sanders, S. Vigna, S. Walzer. *Modern minimal perfect hashing: a survey*. ACM Computing Surveys, 2026.
- S. Myhal, O. Serang. *static_maps: consteval std::map and std::unordered_map implementations in C++23*. 2026.
