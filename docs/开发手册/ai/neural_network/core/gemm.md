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

另有故障回退 env：`MYLIB_GEMM_MT=0` 关闭并行（`RHI_*` 同款进程级开关，首调读取一次并缓存——判关语义为**首字符 `'0'`**，非精确匹配；进程内无 reset 途径，改 env 只对「尚未发生首次 `gemm_mt` 调用」的进程生效。测试锚：test_gemm_mt 的 env 子进程臂——父用例注入 env=0 后拉起自身 exe 只跑探针用例）。

**块划分**：块大小 = `round_up(ceil(M / core_threads), micro_M)`（`micro_M` 取自
实现微核常量：AVX-512=8 / AVX2=4 / SSE=2 / NAIVE=1），末块可余；块数 < 2 时回退单线程。

**路由现状**（显式接入，不改 `gemm()` 缺省）：

- `Conv2dOperator::backward` 的 dW/dX 两个 GEMM 走 `gemm_mt`（CPU 反向热路径）；
- detect_head 6 链并行任务体内的 conv 反向经 `in_pool_task` 守卫自动回退单线程
  （粗粒度算子并行 + 细粒度 GEMM 串行，方案 §5.1 R2 裁定）；
- **T4a（2026-11-02）：推理 V2 路径经 intra-op 提示让 `gemm()` 前向也走 `gemm_mt`**（见 §4.6.1）；
- 其余调用方（前向、attention 等）仍走 `gemm()` 单线程缺省。

不新增 `TrainConfig` 字段（C1b 同口径：并行启发式用内部阈值 + env 故障回退）。

### 4.6.1 intra-op 提示（T4a：推理路径算子内并行接线）

```cpp
void set_intraop_subtasks(int n);        // n<=1 关闭；仅当前线程生效（缺省 0）
int  intraop_subtasks();                 // 当前线程提示值
class intraop_subtask_scope { ... };     // RAII：保存/恢复上一值（支持嵌套）
struct intraop_gemm_stats { uint64_t parallel_calls, fallback_calls, peak_blocks; };
intraop_gemm_stats get_intraop_gemm_stats();
void reset_intraop_gemm_stats();
```

- **语义**：把「本线程接下来执行的算子内 GEMM 最多并行到多少个子任务」做成**线程局部**提示。
  `gemm()` 在提示 > 1 时改走 `gemm_mt`（`src/AI/neural_network/core/gemm.cpp:229-233`）；
  `gemm_mt` 同时把提示作为**并行宽度上限**（`nt = min(pool.core_threads(), hint)`，`:332-335`），
  避免多帧重叠时每帧各占满全核而互相拖慢。
- **谁置位**：只有 `ParallelInferenceEngine` 的帧执行器（`parallel_inference_engine.cpp:383`），
  包住一次算子的整个 `forward`；作用域由 `DAGNode::num_subtasks` 的声明值决定。
  训练链 / V1 推理链 / 任何未接线的调用点提示恒 0 ⇒ 与改前逐位一致（C1）。
- **算术一致性**：mt 与 st **逐位一致**（§5.5 的论证），因此 intra-op 开启前后结果位级相同，
  不是「误差在容差内」。`test_parallel_inference.t5_gemm_intraop_hint_bit_exact` 直接断言这一点。
- **回退不变**：三层回退（env / `in_pool_task` / 池未初始化 / 64³ 阈值）仍由 `gemm_mt` 自身判定；
  池任务上下文内本提示不生效，`ParallelInferenceEngine` 计入 `intraop_degraded_nodes` 如实上报。
- **观测**：`parallel_calls` = 提示生效且实际并行块数 >1 的次数；`fallback_calls` = 提示生效但被
  回退的次数；`peak_blocks` = 观测到的并行块数峰值（1 表示从未真正并行）。

### 4.7 `gemm_f16` / `gemm_mt_f16`（half 操作数入口，Phase 2-P2-E）

```cpp
bool gemm_f16_native_available();
void gemm_f16_set_force_fallback(bool force);   // 测试/诊断钩子（CPUDispatch::set_gemm_impl 同款先例）

gemm_result gemm_f16(int M, int N, int K,
    const float* A, int lda, const uint16_t* Bh, int ldb,
    float* C, int ldc, float alpha = 1.0f, float beta = 0.0f);

gemm_result gemm_mt_f16(int M, int N, int K,
    const float* A, int lda, const uint16_t* Bh, int ldb,
    float* C, int ldc, float alpha = 1.0f, float beta = 0.0f,
    int* out_blocks = nullptr);
```

语义：`C = alpha * A * B_h + beta * C`，A/C 恒 fp32，**B_h 为 IEEE binary16 行主序**。

| 参数 | 约束 | 说明 |
|---|---|---|
| `A` | `lda >= K`，元素计 | fp32（conv2d backward 的 dY 保持 fp32 零量化） |
| `B_h` | `ldb >= N`，**half 元素计** | packed uint32 字流（[fp16.md](./fp16.md) 布局：偶→低半字、奇→高半字）在行距为偶数时可 `reinterpret_cast<const uint16_t*>` 直喂；**奇数 ldb 合法**（生产 dW 传 `ldb=K` 可奇） |
| `C` | `ldc >= N`，元素计 | fp32 输出；**累加器恒 fp32**（C3/C4） |
| `out_blocks` | 观测面 | 同 `gemm_mt`（1=单线程，0=校验失败） |

`gemm_mt_f16` 的三层回退（env `MYLIB_GEMM_MT=0` / `in_pool_task` 嵌套守卫 / 池未初始化 / `64³` 阈值）、块划分与位级等价论证与 `gemm_mt` 完全同源（块体调用同一份 `gemm_f16`，见 §5.5）。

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

> **登记（2026-10-22 收尾修复轮，P2-A 关联、非本模块代码）**：`runtime/thread_pool`
> `worker_loop` 的任务异常 catch 块内（`src/runtime/thread_pool.cpp` 约 :271-281）调用
> `print(MES::_err, …)` 上报异常——`print` 并非 noexcept：消息字符串拼接可抛
> `bad_alloc`，控制台互斥 `lock_guard` 可抛 `system_error`，日志文件路径亦有异常面。
> 若 catch 内 print 再抛，异常从 `worker_loop` 逃逸 ⇒ std::thread 顶层无 catch ⇒
> **std::terminate 进程级崩溃**（`t_in_pool_task` 复位语句 :283 亦被跳过）。
> **本轮判定：登记不改**，依据：①触发条件为双重故障（任务先抛异常 ∧ 异常上报再抛），
> 纯防御缝，无观测性回归可钉；②gemm_mt 侧已有第二道防线——块任务体不抛（校验已过，
> 内核仅 assert），提交/收割异常均被 `gemm_mt` 自身 try/catch 收敛为 `gemm_result`
> 错误返回（见 §4.6 提交中途失败兜底），该缝影响面止于「块任务体未来若引入可抛代码」
> 的假设变化；③最小修法（catch 内两处 print 各包 `try{…}catch(…){}` noexcept 化）
> 属 runtime 共享面改动，爆炸半径覆盖全部池消费方（detect_head/调度器/prefetch 等），
> 按 R2 §3.3「登记即可类」口径留待 runtime 面统一收口，不在 P2-A 刀内单独打补丁。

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

### 5.6 P2-E：half 操作数 GEMM 的分派、回退与位级契约

**入口形态**：`gemm_f16` / `gemm_mt_f16`（§4.7）——B 为 IEEE binary16 行主序（半字元素计
`ldb`），A/C 恒 fp32。生产消费点 = [conv2d_operator.md](../operators/conv2d_operator.md)
§5.6 的 ON 轨 dW（直接吃 P2-D 的 `cached_col_words_` half 字，省 unpack 瞬态）。

**分派**（`gemm_f16_native_available()` = env `MYLIB_GEMM_F16≠0` ∧ 非强制回退 ∧
`CPUDispatch::has_avx512()`）：

| 档位 | 路径 | 说明 |
|---|---|---|
| native | `detail::gemm_f16_avx512` | B_h 行经 AVX-512F `_mm512_cvtph_ps` **流式转换**为 `__m512` 后走 fp32 FMA 累加；不物化 fp32 B 大缓冲 |
| 回退（无 AVX-512 / env `MYLIB_GEMM_F16=0` / 钩子强制） | B_h 解包 fp32（行距 N 紧排）→ `gemm_with_impl(best)` | 任何机器正确；仅多一次瞬态转换 |

**位级契约（构造性，非容差妥协）**：native 内核逐指令镜像 `gemm_avx512`——K 循环序、
UNROLL=4 展开、逐行 FMA 链、N/M 余数标量序、alpha/beta 后处理全部同构；唯一差异是
B 行由「fp32 直载」变「half 载入 + 精确转换」（binary16 ⊂ binary32，转换零误差）⇒
`gemm_f16 == unpack + gemm_with_impl(best)` **逐位一致**（含奇 ldb、全奇形状、
K<4 尾、alpha/beta 变体）；`gemm_mt_f16` 的块划分/回退论证与 §5.5 同源，mt vs st
亦逐位一致。单测锚：`tests/ai/neural_network/test_gemm_f16.cpp`（5 用例，另含
double 金标 γ_K 紧包络硬断言，γ_K = K·u/(1−K·u)，u=2^-24）。

**为何不是原生 `_mm512_madd_ph`（如实登记；2026-10-21 修复轮更正口径）**：本机硬件
**无** AVX512-FP16——独立 CPUID 探针 `CPUID.7.0 EDX=0x00000110 ⇒ AVX512_FP16(EDX.23)=0`，
且 `_mm512_fmadd_ph`（VFMADD231PH）执行实测 **0xC000001D 非法指令**；同时 MSVC 工具链
14.44 与 14.51 的 `zmmintrin.h` **均未声明** `_mm512_madd_ph`（实测 `/arch:AVX2` 与
`/arch:AVX512` 下均 C3861；头文件仅有累加器为 fp16 的 `_mm512_fmadd_ph`，累加器 fp16
违反 C3/C4 不可用）⇒ **硬件+工具链双阻断**，原生路线不可达，按方案 §5.5 明示降级为
「F16C/AVX512F 转换 + fp32 AVX-512 乘加」——该分支是本机**唯一合法分支**。未来挂回需
硬件（真 FP16 机器）与工具链双具备，届时 native 路线可作为本内核「B 加载+乘加」原语的
局部替换挂回同一分派点（入口/回退/测试契约均不用动）。

> **探针根因说明（2026-10-21 修复轮补）**：早期「本机硬件 AVX512-FP16=1（P0 CPUID 探针
> 已证）」为**位误读假阳性**——P0 探针 `tests/ai/neural_network/cpu_fp16_probe.cpp` 原读
> `bit(r7.ebx, 23)`，而 EBX.23 是 **OSPKE**（本机=1）；AVX512_FP16 实际在 leaf7
> **EDX.23**（本机=0）。该假阳性经 rebaseline §6 → 方案 §0/§8 → handoff §2.2 逐级传播，
> 各处已在 2026-10-21 修复轮更正；探针源已修（读 EDX.23）并重跑验证 `avx512_fp16=0`。
> 对工程结论零影响：native 判据只用 AVX512F 级 `has_avx512()`（不含 FP16 位）。

**收益边界（如实）**：

- ON 轨 dW 消费 half 字：消掉 P2-D 遗留的 backward 瞬态 `col_fp32`（4·E_col）与 fp32
  `colT`（4·E_col），换成 half 域转置缓冲 `colT_words`（2·E_col）——backward 窗口
  瞬态净减 6·E_col 字节；B 操作数内存流量减半。
- A 侧（dY）**保持 fp32 零量化**：native 内核只有 B 侧 half，C2 与 P2-D「dy 不进
  half」裁决均不破，dW 数值与 P2-D unpack+fp32 路径位级一致（P2-D 包络零风险）。
- 生产 GPU 全命中时 CPU 反向路径可能零执行（P0 实证）——P2-E 收益在 CPU 回退/混合
  场景；本机无 GPU 环境未做 e2e 吞吐验证（检查点登记）。
- OFF 轨（`autocast=0`）：`f16_route` 恒 false，整段零执行（C1）。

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
