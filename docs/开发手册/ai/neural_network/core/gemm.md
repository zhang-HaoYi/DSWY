# gemm

> 模块文件：声明 `include/AI/neural_network/core/gemm.h` ＋ 实现 `src/AI/neural_network/core/gemm.cpp`（SIMD 微核内联在头文件，入口包装与辅助运算在 cpp）
> 职责：单线程手写通用矩阵乘法（GEMM）与辅助矩阵运算，按 [cpu_dispatch.md](./cpu_dispatch.md) 的路由结果自动选择 AVX-512 / AVX2 / SSE / 朴素实现。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[cpu_dispatch.md](./cpu_dispatch.md)、[../operators/conv2d_operator.md](../operators/conv2d_operator.md)、[../operators/dense_operator.md](../operators/dense_operator.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GEMM 是卷积 im2col 路径与全连接层的矩阵乘内核。实现无第三方库依赖，优化手段为 SIMD 向量化、循环展开、缓存分块、数据预取与运行时对齐检测。

| 与相邻模块的关系 | 说明 |
|---|---|
| [cpu_dispatch.md](./cpu_dispatch.md) | `gemm()` 读取 `CPUDispatch::instance().best_gemm_impl()` 决定实现 |
| [../operators/conv2d_operator.md](../operators/conv2d_operator.md) | im2col 后的矩阵乘调用本模块 |
| [../operators/dense_operator.md](../operators/dense_operator.md) | 全连接前向/反向的矩阵乘调用本模块 |

设计要点：

1. 微核尺寸固定：AVX-512 为 8x16、AVX2 为 4x8、SSE 为 2x4，K 方向展开 4。
2. 微核内联在头文件，编译器需在调用点生成对应 SIMD 指令；cpp 只承载参数校验与分发。
3. 存储指令按运行时地址对齐检测选择对齐/非对齐版本，与分配器（[aligned_allocator.md](./aligned_allocator.md)）配合。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/gemm.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<cstdint>` `<cstring>` `<cassert>` `<algorithm>` `<cmath>` | 标准库 | 结果结构、断言、数值 |
| `<emmintrin.h>` `<pmmintrin.h>` `<smmintrin.h>` `<immintrin.h>` | SIMD 头 | SSE2/SSE3/SSE4/AVX/AVX2/FMA/AVX-512 内联函数 |
| [cpu_dispatch.md](./cpu_dispatch.md) | 本分支模块 | 路由查询（cpp 使用） |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

构建选项（CMakeLists）：`MYLIB_ENABLE_AVX` 开启时 MSVC 加 `/arch:AVX2` 并定义 `MYLIB_HAS_AVX`，GCC/Clang 加 `-mavx2 -mfma`。未开启时 GEMM 走标量加缓存分块路径。

## 3. 类型定义

### 3.1 分块与微核常量

| 常量 | 取值 | 说明 |
|---|---|---|
| `GEMM_BLOCK_L1` | `32` | L1 缓存分块（32KB 假设） |
| `GEMM_BLOCK_L2` | `128` | L2 缓存分块（256KB 假设，注释标注沿 M/N 的大分块） |
| `GEMM_MICRO_M_AVX512` / `GEMM_MICRO_N_AVX512` | `8` / `16` | AVX-512 微核，16 float = 512 位 |
| `GEMM_MICRO_M_AVX2` / `GEMM_MICRO_N_AVX2` | `4` / `8` | AVX2 微核，8 float = 256 位 |
| `GEMM_MICRO_M_SSE` / `GEMM_MICRO_N_SSE` | `2` / `4` | SSE 微核，4 float = 128 位 |

### 3.2 `struct gemm_result`

| 字段/接口 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `false` | 是否成功 |
| `error_msg` | `std::string` | 空 | 失败原因文本 |
| `gemm_result::ok()` | 静态工厂 |  | `{true, ""}` |
| `gemm_result::error(msg)` | 静态工厂 |  | `{false, msg}` |
| `is_ok()` | `bool` |  | 返回 `success` |
| `operator bool()` | 隐式转换 |  | 返回 `success` |

## 4. API 参考

命名空间 `AI::neural_network::core`。所有 GEMM 入口共享同一签名（`gemm` 多一个 `phase` 尾参）：

```cpp
gemm_result gemm(
    int M, int N, int K,
    const float* A, int lda,
    const float* B, int ldb,
    float* C, int ldc,
    float alpha = 1.0f,
    float beta = 0.0f,
    const char* phase = "");
```

矩阵按行主序寻址：`A[i*lda+k]`、`B[k*ldb+j]`、`C[i*ldc+j]`。

| 参数 | 类型 | 约束 | 说明 |
|---|---|---|---|
| `M` `N` `K` | `int` | 均 > 0 | `A` 为 MxK，`B` 为 KxN，`C` 为 MxN |
| `A` `B` `C` | `const float*` / `float*` | 非空 | C 可与 A/B 别名？实现按独立缓冲写，别名不受支持 |
| `lda` | `int` | `>= K` | A 行距 |
| `ldb` | `int` | `>= N` | B 行距 |
| `ldc` | `int` | `>= N` | C 行距 |
| `alpha` | `float` | 默认 `1.0f` | 乘积项系数 |
| `beta` | `float` | 默认 `0.0f` | 旧 C 系数 |
| `phase` | `const char*` | 默认 `""` | 仅 `gemm` 有，当前实现忽略（`(void)phase`） |

### 4.1 `gemm`（主入口）

处理流程（与实现一致）：

1. `CPUDispatch::instance().is_initialized()` 为真时取 `best_gemm_impl()`，否则 `impl = GemmImpl::AUTO`。
2. 转调 `gemm_with_impl(impl, ...)`。

### 4.2 `gemm_with_impl`

```cpp
gemm_result gemm_with_impl(GemmImpl impl, int M, int N, int K,
    const float* A, int lda, const float* B, int ldb,
    float* C, int ldc, float alpha = 1.0f, float beta = 0.0f);
```

| `impl` | 转调 |
|---|---|
| `GemmImpl::AVX512` | `gemm_avx512` |
| `GemmImpl::AVX2` | `gemm_avx2` |
| `GemmImpl::SSE` | `gemm_sse` |
| `GemmImpl::NAIVE` 或其他（含 `AUTO`） | `gemm_naive` |

> ⚠️ `GemmImpl::AUTO` 落入 default 分支走朴素实现。`CPUDispatch` 未初始化时 `gemm()` 就是这条路径，不会有 SIMD 加速。先调 `CPUDispatch::init()` 才能拿到 SIMD 路由。

### 4.3 各实现独立入口

```cpp
gemm_result gemm_naive(int M, int N, int K, const float* A, int lda,
    const float* B, int ldb, float* C, int ldc, float alpha = 1.0f, float beta = 0.0f);
gemm_result gemm_sse(/* 同签名 */);
gemm_result gemm_avx2(/* 同签名 */);
gemm_result gemm_avx512(/* 同签名 */);
```

四个入口均先做参数校验（§5.1），通过后转调 `detail` 同名实现并返回 `gemm_result::ok()`。

### 4.4 辅助矩阵运算

```cpp
void transpose_matrix(int rows, int cols,
    const float* src, int src_stride, float* dst, int dst_stride);
void matrix_add(int M, int N,
    const float* A, int lda, const float* B, int ldb, float* C, int ldc);
void add_bias_to_matrix(int M, int N,
    float* matrix, int ldc, const float* bias);
void matrix_scale(int M, int N,
    const float* A, int lda, float alpha, float* C, int ldc);
```

| API | 语义 | 失败通道 |
|---|---|---|
| `transpose_matrix` | `dst[j*dst_stride+i] = src[i*src_stride+j]` | 无，纯循环 |
| `matrix_add` | `C = A + B` 逐元素 | 无 |
| `add_bias_to_matrix` | `matrix[i][j] += bias[i]`，偏置按行广播到该行所有列 | 无 |
| `matrix_scale` | `C = alpha * A` | 无 |

### 4.5 `detail` 内联实现（头文件）

| 函数 | 说明 |
|---|---|
| `detail::gemm_naive` | 参考基准：`C = beta*C`（0 清零）后 `C += alpha*A*B`（alpha 乘入 A 元素） |
| `detail::gemm_blocked` | 缓存分块标量版，L1 分块 32，alpha 语义同 naive。当前无公开入口 |
| `detail::gemm_micro_kernel_sse/avx2/avx512` | 微核：K 展开 4，B 行加载按对齐检测选 load/loadu，累加后 store 回 C |
| `detail::gemm_sse/avx2/avx512` | 微核铺 MxN 块，N/M 余数走标量累加，见 §5.2 |

### 4.6 `gemm_mt`（行块并行入口，Phase 2-P2-A）

```cpp
gemm_result gemm_mt(int M, int N, int K,
    const float* A, int lda, const float* B, int ldb,
    float* C, int ldc, float alpha = 1.0f, float beta = 0.0f,
    int* out_blocks = nullptr);
```

按 **M 行块**切分到 `runtime::thread_pool` 并行执行；路由实现与 `gemm()` 同源
（同一 `best_gemm_impl()` 快照）。**位级等价于单线程版**（见 §5.5）。

| 参数 | 说明 |
|---|---|
| 其余参数 | 与 `gemm()` 完全一致（同一校验 `validate_gemm_params`） |
| `out_blocks` | 观测面（测试/诊断）：计划并行块数；`1` = 回退单线程，`0` = 校验失败；提交中途失败走内联兜底时仍记计划 `blocks`（异常路径，无生产消费）；不关心可传空 |

**三层回退（任一命中即单线程同序执行，`out_blocks=1`）**：

1. `runtime::in_pool_task()` 为真——当前线程已在池任务上下文（detect_head 链任务 /
   调度器子任务 / 本函数自己的块任务）⇒ 嵌套提交并等待会过载甚至死锁，强制单线程；
2. 线程池未初始化；
3. `M*N*K < 64³`（内部常量 `kGemmMtMinWork`，不进配置面）——小矩阵不值得池开销。

另有故障回退 env：`MYLIB_GEMM_MT=0` 关闭并行（`RHI_*` 同款进程级开关，首次调用缓存）。

**块划分**：块大小 = `round_up(ceil(M / core_threads), micro_M)`（`micro_M` 取自
实现微核常量：AVX-512=8 / AVX2=4 / SSE=2 / NAIVE=1），末块可余；块数 < 2 时回退单线程。

**路由现状**（显式接入，不改 `gemm()` 缺省）：

- `Conv2dOperator::backward` 的 dW/dX 两个 GEMM 走 `gemm_mt`（CPU 反向热路径）；
- detect_head 6 链并行任务体内的 conv 反向经 `in_pool_task` 守卫自动回退单线程
  （粗粒度算子并行 + 细粒度 GEMM 串行，方案 §5.1 R2 裁定）；
- 其余调用方（前向、attention 等）仍走 `gemm()` 单线程缺省。

不新增 `TrainConfig` 字段（C1b 同口径：并行启发式用内部阈值 + env 故障回退）。

## 5. 行为详解

### 5.1 参数校验与错误消息

校验顺序（`validate_gemm_params`，全部入口共用）：

| 失败点 | `error_msg` |
|---|---|
| `M <= 0 \|\| N <= 0 \|\| K <= 0` | `矩阵维度必须为正数: M=.., N=.., K=..` |
| `A`/`B`/`C` 为空指针 | `矩阵指针不能为空` |
| `lda < K` | `A的前导维度lda必须 >= K: lda=.., K=..` |
| `ldb < N` | `B的前导维度ldb必须 >= N: ldb=.., N=..` |
| `ldc < N` | `C的前导维度ldc必须 >= N: ldc=.., N=..` |

失败返回 `gemm_result::error(msg)`，即 `success=false` 并携带消息；成功返回 `gemm_result::ok()`。

### 5.2 alpha / beta 语义差异

公开契约是 `C = alpha * A * B + beta * C`。两条实现路径的落地方式不同：

| 场景 | `gemm_naive`（含 `detail::gemm_naive`） | `gemm_sse/avx2/avx512`（SIMD 路径） |
|---|---|---|
| `alpha=1, beta=0` | `C = A*B` | `C = A*B`，一致 |
| `beta != 0` | `C = beta*C_old + A*B`（beta 保留） | 先 `C = beta*C_old`，但微核块用 store 覆写成 `A*B`，`beta*C_old` 丢失；仅 M/N 余数区域用 `+=` 保留 |
| `alpha != 1, beta != 0` | `C = beta*C_old + alpha*A*B` | 最后整体 `C *= alpha`，得 `alpha*(beta*C_old + A*B)`，与 naive 不一致 |
| `alpha != 1, beta = 0` | `C = alpha*A*B` | `C = alpha*A*B`，一致 |

> ⚠️ SIMD 路径只在 `beta = 0` 时与公开语义一致。需要累加旧 C（如分块累加梯度）时用 `gemm_naive`，或自行在外层累加后调用 `beta=0` 的 SIMD 入口。本表按实现如实记录，是否属缺陷未在本环境验证。

### 5.3 微核与余数行为

| 环节 | 行为 |
|---|---|
| 微核 K 循环 | 每次 4 个 k，B 加载 4 行；剩余 k 标量 FMA/加乘 |
| 对齐检测 | 每次微核调用按 `&B[0]`、`&C[0]` 地址模 16/32/64 判断，选 load/store 或 loadu/storeu |
| N 余数 | 微核行宽内的剩余列走标量三重循环，`+=` 累加 |
| M 余数 | 微核行块外的剩余行走标量三重循环，`+=` 累加 |
| alpha 尾处理 | SIMD 路径在全部累加后统一 `C *= alpha`（仅 `alpha != 1` 时） |

### 5.4 并发与内存

全部函数无内部状态、无线程安全保护。同一 `C` 缓冲不能被并发写；不同输出缓冲可并行调用。微核不分配内存。

`gemm_mt` 例外：块间对 `C` 的行区间互不相交（只按 M 切），`A`/`B` 只读共享；
提交与收割由本函数完成，调用方阻塞至全部块结束（池任务内调用则整体回退单线程，见 §4.6）。

### 5.5 `gemm_mt` 位级等价论证（mt vs 同实现 st 逐 token 相同）

行块并行**只改「何时算」，不改任何一行的计算指令序**：

| 环节 | 单线程 | 行块并行 | 为何逐位一致 |
|---|---|---|---|
| 执行代码体 | `gemm_with_impl(impl, 全矩阵)` | 每块 `gemm_with_impl(impl, 子行区间)` | 同一 TU 单实例化函数体，非复制代码 |
| K 循环顺序 | 每行 k=0..K-1 | 同左（块只切 M，K 全长） | 行点积累加序不变 |
| 微核对齐判定 | `&B[j]`、`&C[i*ldc+j]` 绝对地址 | 同一绝对地址 | load/loadu 分支选择相同 |
| 微核铺放集合 | i = 0,8,16,… ≤ M-8（整微核） | 块起点为微核整倍 ⇒ 各块微核铺放并集 = 单线程集合 | 末块余行与单线程 M 余数走同一标量序 |
| N 余数标量 | 逐行 `sum += a*b`（k 升序） | 同左，与行所在块无关 | 行局部 |
| alpha/beta | 全矩阵先 beta 后算后 alpha | 每块对其行区间先 beta 后算后 alpha | beta/alpha 均为**行局部**运算，行间无序依赖（含 §5.2 记录的 SIMD beta 行为差异——两路径同源复现，对拍仍逐位一致） |

> 即 `mt vs 同实现 st` 满足 `max_diff=0`（逐位）；`mt vs naive` 只保证与
> `st vs naive` 相同的容差（SIMD FMA 与标量累加舍入路径本就不同，不追求位级）。
> 与 detect_head T4-R1 的链并行论证同款：并行只改调度，计算代码逐 token 不动。
> 单测锚：`tests/ai/neural_network/test_gemm_mt.cpp`（四实现 × 多形状 × alpha/beta 变体）。

## 6. 完整示例

```cpp
#include <iostream>
#include <vector>
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"

int main() {
    using namespace AI::neural_network::core;

    // ① 初始化路由（决定 gemm() 走哪条 SIMD 路径）
    CPUDispatch::instance().init();

    // ② C(2x2) = A(2x3) * B(3x2)
    float A[6] = {1, 2, 3,
                  4, 5, 6};
    float B[6] = {7,  8,
                  9,  10,
                  11, 12};
    float C[4] = {0, 0, 0, 0};
    auto r = gemm(2, 2, 3, A, 3, B, 2, C, 2);

    // ③ 打印结果与状态
    if (r.is_ok()) {
        std::cout << C[0] << " " << C[1] << "\n";   // 58 64
        std::cout << C[2] << " " << C[3] << "\n";   // 139 154
    } else {
        std::cout << r.error_msg << "\n";
    }

    // ④ 非法参数示例
    auto bad = gemm(0, 2, 3, A, 3, B, 2, C, 2);
    std::cout << bad.error_msg << "\n";
    return 0;
}
```

预期输出：

```text
58 64
139 154
矩阵维度必须为正数: M=0, N=2, K=3
```

> 示例未在本环境编译，属源码推导。

## 7. 常见问题

**`gemm()` 为什么很慢？**
多半是 `CPUDispatch` 没初始化，`GemmImpl::AUTO` 落到朴素实现。先 `CPUDispatch::instance().init()`，或显式用 `gemm_with_impl(GemmImpl::AVX2, ...)`。

**可以直接传 `beta=1` 做分块累加吗**
`gemm_naive` 可以。SIMD 路径的微核块会覆写 C，`beta*C_old` 丢失（§5.2），不要在 SIMD 入口上依赖 `beta`。稳妥做法是每块用 `beta=0` 算完后自己相加。

**`add_bias_to_matrix` 的偏置是按行还是按列？**
按行：`bias[i]` 加到第 i 行所有列。这与全连接常见的按列偏置不同，调用前确认偏置向量长度是 M。

**`phase` 参数有什么用？**
当前实现忽略它（`(void)phase`），保留签名兼容调用方的阶段标注习惯。
