# cpu_dispatch

> 模块文件：声明 `include/AI/neural_network/core/cpu_dispatch.h` ＋ 实现 `src/AI/neural_network/core/cpu_dispatch.cpp`
> 职责：CPU 指令集能力检测、GEMM 实现路由（单例缓存），以及 `exp_neg_clamp`、`bn_normalize_affine` 两个运行时自动分派的向量化内核。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[gemm.md](./gemm.md)、[aligned_allocator.md](./aligned_allocator.md)、[../operators/batch_norm_operator.md](../operators/batch_norm_operator.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

CPU 能力检测只在初始化时执行一次，结果缓存在单例内，GEMM 调用路径不重复探测。检测结果同时决定 SIMD 对齐值（[aligned_allocator.md](./aligned_allocator.md)）与 GEMM 实现（[gemm.md](./gemm.md)）。

| 与相邻模块的关系 | 说明 |
|---|---|
| [gemm.md](./gemm.md) | `GemmImpl` 路由结果决定矩阵乘实现路径 |
| [aligned_allocator.md](./aligned_allocator.md) | `init()` 内按能力设置 64/32/16 字节对齐 |
| [../training/cqglw_taa_assigner.md](../training/cqglw_taa_assigner.md) | `exp_neg_clamp` 是 TAA 中心距离权重的计算内核 |

设计要点：

1. 单例模式，全局唯一实例，`init()` 幂等（已初始化直接返回）。
2. 路由优先级固定：AVX-512 → AVX2+FMA → SSE → 朴素。
3. `exp_neg_clamp` 为纯运行时路由，无条件编译依赖；SIMD 路径用 2^r 多项式近似 `exp`，与 `std::exp` 存在约 1e-7 相对差异。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/cpu_dispatch.h"
```

实现文件额外依赖：

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` `<cstddef>` | 标准库 | 头文件签名 |
| `<thread>` | 标准库 | 实现文件引入 |
| `runtime/device/cpu_info.hpp` | 库内模块 | `runtime::device::CpuProbe::query()` 能力检测 |
| `message/message.h` | 库内模块 | `print(MES::_inf, ...)` 检测结果日志 |
| [aligned_allocator.md](./aligned_allocator.md) | 本分支模块 | `set_current_alignment` |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. 类型定义

### 3.1 `enum class GemmImpl`

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `GemmImpl::AUTO` | 自动选择（默认） | `init()` 前的初始值语义，由 `select_best_impl` 落定 |
| `GemmImpl::AVX512` | AVX-512 实现，512 位、16 个 float 并行 | CPU 具备 avx512f+vl+bw+dq |
| `GemmImpl::AVX2` | AVX2+FMA 实现，256 位、8 个 float 并行 | CPU 具备 avx2 与 fma |
| `GemmImpl::SSE` | SSE 实现，128 位、4 个 float 并行 | 仅 sse2（x64 baseline） |
| `GemmImpl::NAIVE` | 朴素标量实现，fallback | 无 SIMD 能力（x64 平台不会到达） |

### 3.2 `enum class BnNormImpl`（T8-6）

BN 归一化 + 仿射内核的实现档位。它与 `GemmImpl` 分开命名：BN 内核只有三种实现（无 SSE 档），
且 `AUTO` 只按 `has_avx512()` / `has_avx2()` 路由，不要求 FMA 位。

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `BnNormImpl::AUTO` | 按 `CPUDispatch` 能力自动选择（缺省入口） | BN 算子 CPU 前向 |
| `BnNormImpl::AVX512` | AVX-512F，16 个 float 并行 | 运行期 `has_avx512()` 为真 |
| `BnNormImpl::AVX2` | AVX2，8 个 float 并行 | 有 AVX2 无 AVX-512 |
| `BnNormImpl::SCALAR` | 标量（fallback，未初始化/能力不足时） | `CPUDispatch` 未初始化或无 SIMD |

## 4. API 参考

命名空间 `AI::neural_network::core`。

### 4.1 `gemm_impl_to_string`

```cpp
const char* gemm_impl_to_string(GemmImpl impl);
```

| 参数 | 返回值 |
|---|---|
| `AUTO` | `"AUTO"` |
| `AVX512` | `"AVX-512"` |
| `AVX2` | `"AVX2+FMA"` |
| `SSE` | `"SSE"` |
| `NAIVE` | `"NAIVE"` |
| 其他取值 | `"UNKNOWN"`（switch 兜底） |

### 4.2 `exp_neg_clamp`

```cpp
void exp_neg_clamp(const float* x, float* w, std::size_t n, float w_min);
```

批量计算 `w[i] = clamp(exp(-x[i]), w_min, 1.0f)`。

| 参数 | 类型 | 说明 |
|---|---|---|
| `x` | `const float*` | 输入数组，语义上恒非负（`x = d²/2σ²`） |
| `w` | `float*` | 输出数组，与 `x` 同长 |
| `n` | `std::size_t` | 元素个数 |
| `w_min` | `float` | 下限，调用方保证 `w_min >= 0` |

处理流程（与实现一致）：

1. `n == 0` 或 `x`/`w` 为空指针时直接返回，不写输出。
2. `CPUDispatch` 未初始化时走标量路径并返回。
3. AVX-512 路径（编译期启用且 `has_avx512()`）：每次 16 个元素，`t = x * (-log2e)`，下限截断到 `-87`，`k = floor(t+0.5)`、`r = t-k`，6 阶多项式求 `2^r`，`_mm512_scalef_ps` 乘 `2^k`，最后 clamp 到 `[w_min, 1]`；余数走标量。
4. AVX2 路径（编译期启用且 `has_avx2()`）：每次 8 个元素，同样的多项式流程，`2^k` 用 `(k+127)<<23` 位模式构造（AVX2 无 scalef），`k` 截断到 `[-126, 127]`；余数走标量。
5. 其余情况走标量：`x[i] < 87` 时 `v = exp(-x[i])`，否则 `v = 0`，`w[i] = max(w_min, min(1, v))`。

| 返回值 | 说明 |
|---|---|
| void | 结果写入 `w`，无失败通道 |

### 4.3 `CPUDispatch`

```cpp
class CPUDispatch {
public:
    static CPUDispatch& instance();
    void init();
    GemmImpl best_gemm_impl() const;
    void set_gemm_impl(GemmImpl impl);
    bool has_avx512() const;
    bool has_avx2() const;
    bool has_avx() const;
    bool has_sse42() const;
    bool has_sse2() const;
    bool has_fma() const;
    std::string cpu_brand() const;
    size_t hw_thread_count() const;
    size_t physical_core_count() const;
    bool is_initialized() const;
};
```

构造与析构私有，拷贝构造与拷贝赋值被 `delete`。

#### `instance`

| 返回值 | 说明 |
|---|---|
| `CPUDispatch&` | 函数内静态单例引用，线程安全初始化（C++11 起） |

#### `init`

处理流程（与实现一致）：

1. `initialized_` 为真直接返回，保证只执行一次。
2. `runtime::device::CpuProbe::query()` 取 CPU 信息。
3. 缓存品牌（`brand` 为空时回退 `vendor`）、硬件线程数、物理核心数。
4. 缓存指令集位：`sse2`、`sse4_2`、`avx`、`fma`、`avx2`；`avx512` 需同时具备 `avx512f`、`avx512vl`、`avx512bw`、`avx512dq`。
5. `select_best_impl()` 写入 `best_impl_`。
6. 设置对齐值：AVX-512 为 64，AVX2 为 32，否则 16。
7. 置 `initialized_ = true`。
8. 打印 `<CPUDispatch>` 系列信息日志（CPU 信息、指令集、最佳 GEMM 实现、对齐字节数、初始化成功）。

#### `set_gemm_impl`

| 参数 | 说明 |
|---|---|
| `impl` | 直接写入 `best_impl_`，覆盖自动路由，不校验 |

#### 查询接口

| API | 返回值 | 说明 |
|---|---|---|
| `has_avx512()` | `bool` | avx512f+vl+bw+dq 全具备 |
| `has_avx2()` / `has_avx()` / `has_sse42()` / `has_sse2()` / `has_fma()` | `bool` | 对应指令集 |
| `cpu_brand()` | `std::string` | CPU 品牌字符串 |
| `hw_thread_count()` | `size_t` | 硬件线程数 |
| `physical_core_count()` | `size_t` | 物理核心数 |
| `is_initialized()` | `bool` | `init()` 是否已执行 |
| `best_gemm_impl()` | `GemmImpl` | 当前路由结果，`init()` 前为 `NAIVE` |

### 4.4 `bn_norm_impl_to_string`（T8-6）

```cpp
const char* bn_norm_impl_to_string(BnNormImpl impl);
```

| 参数 | 返回值 |
|---|---|
| `AUTO` | `"AUTO"` |
| `AVX512` | `"AVX-512"` |
| `AVX2` | `"AVX2"` |
| `SCALAR` | `"SCALAR"` |
| 其他取值 | `"UNKNOWN"`（switch 兜底） |

### 4.5 `bn_normalize_affine_resolve_impl`（T8-6）

```cpp
BnNormImpl bn_normalize_affine_resolve_impl();
```

返回 `AUTO` 在当前进程状态下解析出的实现档位，供诊断与测试核对选路：

1. `CPUDispatch` 未初始化 → `SCALAR`。
2. 编译期启用了 AVX-512 路径（`_MSC_VER` 或 `__AVX512F__`）且 `has_avx512()` → `AVX512`。
3. 编译期启用了 AVX2 路径（`__AVX2__` 或 MSVC `__AVX__`）且 `has_avx2()` → `AVX2`。
4. 其他 → `SCALAR`。

### 4.6 `bn_normalize_affine`（T8-6）

```cpp
void bn_normalize_affine(const float* x, float* xhat, float* y,
                         std::size_t N, std::size_t C, std::size_t spatial,
                         const float* mean, const float* var,
                         const float* gamma, const float* beta,
                         float eps, float* inv_std_out);
```

对 `[N, C, spatial]` 连续张量逐通道做训练/推理归一化与仿射（布局 `base = (n * C + c) * spatial`）：

```text
inv_std_out[c] = 1 / sqrt(var[c] + eps)
xhat[base + s] = (x[base + s] - mean[c]) * inv_std_out[c]
y[base + s]    = gamma[c] * xhat[base + s] + beta[c]
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `x` | `const float*` | 输入，`N * C * spatial` 个元素，连续布局 |
| `xhat` | `float*` | 归一化结果输出，与 `x` 同长（BN 训练反向缓存） |
| `y` | `float*` | 仿射结果输出，与 `x` 同长 |
| `N` / `C` / `spatial` | `std::size_t` | 批内样本数 / 通道数 / 每样本每通道空间元素数 |
| `mean` / `var` | `const float*` | 长度 `C` 的逐通道统计量 |
| `gamma` / `beta` | `const float*` | 长度 `C` 的逐通道仿射参数 |
| `eps` | `float` | 方差稳定项 |
| `inv_std_out` | `float*` | 长度 `C` 的逐通道 `1/sqrt(var+eps)` 输出 |

行为：与 `bn_normalize_affine_with_impl(BnNormImpl::AUTO, ...)` 等价；任何指针为空或
`N/C/spatial` 为 0 时静默返回，不写输出（与 `exp_neg_clamp` 的防御口径一致）。

### 4.7 `bn_normalize_affine_with_impl`（T8-6）

```cpp
void bn_normalize_affine_with_impl(BnNormImpl impl,
                                   const float* x, float* xhat, float* y,
                                   std::size_t N, std::size_t C, std::size_t spatial,
                                   const float* mean, const float* var,
                                   const float* gamma, const float* beta,
                                   float eps, float* inv_std_out);
```

显式指定实现的入口（测试对拍/诊断用）。`impl == AUTO` 按 4.5 解析；显式
`AVX512`/`AVX2` 在 `CPUDispatch` 未初始化、当前 CPU 不支持或编译期未启用时回退标量，
不会在不支持的 CPU 上执行对应指令。测试可借此在同一台机器上强制三条路径做位级对拍。

## 5. 行为详解

### 5.1 路由优先级

| 条件（按序判断） | `best_impl_` |
|---|---|
| `has_avx512_` | `AVX512` |
| `has_avx2_ && has_fma_` | `AVX2` |
| `has_sse2_` | `SSE` |
| 其他 | `NAIVE` |

`exp_neg_clamp` 的运行时路由只看 `has_avx512()`/`has_avx2()`，并叠加编译期宏（`_MSC_VER` 或 `__AVX512F__`/`__AVX2__`）。

### 5.2 数值行为

| 场景 | 行为 |
|---|---|
| `x[i] >= 87` | 标量路径直接置 0，随后 clamp 收敛到 `w_min` |
| SIMD 路径与 `std::exp` | 相对差异约 1e-7（2^r 多项式在 [-0.5,0.5] 误差约 1e-8），对损失加权无影响 |
| `w_min > 1` | clamp 下限高于上限，`max(w_min, min(1, v))` 结果恒为 `w_min` |
| 输入含负值 | 数学上 `exp(-x) > 1`，clamp 到 1 |

### 5.3 并发行为

`init()` 幂等但不是线程安全的写入（无锁）。多线程环境应在启动阶段单线程调用一次 `init()`；之后的查询、`exp_neg_clamp` 与 `bn_normalize_affine` 为只读，可并发。

### 5.4 BN 归一化 + 仿射内核（T8-6）的路由与位级契约

- 路由与 `exp_neg_clamp` 同形：`CPUDispatch` 未初始化或无能力 → 标量；否则
  AVX-512F 16 宽 → AVX2 8 宽 → 标量；`spatial` 不足整块与尾部走标量。
- 三条实现同算式同阶：先 `sub` 再 `mul` 求 `xhat`，再 `mul` 后 `add` 求 `y`；
  向量路径显式调用 `_mm512_mul_ps`/`_mm512_add_ps`、`_mm256_mul_ps`/`_mm256_add_ps`，
  不使用 FMA。实现段在文件作用域以 MSVC `#pragma float_control(precise, on)` 关闭
  FMA 收缩（`float_control` 写在函数体或命名空间内会被忽略并报 C4177）。
- 逐通道 `inv_std = 1 / sqrt(var[c] + eps)` 在三条路径都用同一标量算式、在进入
  元素循环前算一次，写入 `inv_std_out[c]`；对同一输入、同一参数，三条路径的
  `xhat`、`y` 与 `inv_std_out` 逐元素位级一致（memcmp==0，由 `test_bn_op` 钉死）。
- 内存访问：向量内核使用非对齐 load/store（`_mm*_loadu_ps`/`_mm*_storeu_ps`），
  不假设输入/输出按 16/32/64 字节对齐；`xhat`/`y` 每个下标恰写一次，无重叠无归约。
- 调用方不必传实现档位：`bn_normalize_affine` 每次调用按当前 `CPUDispatch` 状态
  解析（未初始化即标量），多线程只读安全。

### 5.5 T8-6 CPU 侧 SIMD 自动分派审计（2026-12-17）

审计范围：`include/AI/neural_network/v3` 与 `src/AI/neural_network/v3` 全量源码、
`include|src/AI/neural_network/core`、`src/AI/neural_network/operators` 的 CPU 侧。

| 位置 | 形态 | 判定 | 处置 |
|---|---|---|---|
| `v3/`（88 个 cpp/h，含 train/run/compile/frontend） | `_mm*`/`__m*`/`immintrin`/`CPUDispatch`/`exp_neg_clamp` 直接命中 0（仅 `u_mm_at_anchors` 字符串误命中） | 无直接 SIMD，计算全部经算子/core | 无需改动 |
| `core/gemm.h` + `core/gemm.cpp` | SSE/AVX2/AVX-512 微核无条件编译；`gemm()`、`gemm_mt()`、`gemm_f16_fallback()` 经 `CPUDispatch::best_gemm_impl()` 运行期路由；`gemm_f16_native_available()` 用 `has_avx512()` | 合规：编译期指令集覆盖 + 运行期能力路由 | 保持 |
| `core/cpu_dispatch.cpp` 的 `exp_neg_clamp` | AVX-512 16 宽 / AVX2 8 宽 / 标量，运行期按 `CPUDispatch` | 合规 | 保持 |
| `core/cpu_dispatch.cpp` 的 `bn_normalize_affine` | T8-6 新增；AVX-512 16 宽 / AVX2 8 宽 / 标量，运行期路由 | 合规 | 新增 |
| `operators/batch_norm_operator.cpp` | T8-4 的 `_mm256_*` 8 宽内联（编译期门控、无运行期能力检查） | 错误形态（用户 2026-12-16 纠正） | 已删除，改调 `core::bn_normalize_affine` |
| `operators/batch_norm_operator.cpp` 训练统计循环 | 通道 → 样本 → 空间标量累加 | 刻意标量：逐通道求和顺序位级不变 | 保持 |
| `core/fp16.h` 的 F16C 快路径 | `#if defined(_MSC_VER) && defined(__AVX2__)` 编译期门控；直接调用 `_mm256_cvtps_ph`/`_mm256_cvtph_ps` | 编译期门控、无运行期能力检查（头注称 CPUID leaf1 ECX bit29 校验，代码中未实现；`CpuProbe` 无 f16c 能力位） | 登记不改（见下） |
| `../AI/network/core/gemm.h`、`im2col.h`、`stb_image.h`、`runtime/device/cpu_info.cpp` | 旧 AI/network 栈、第三方图像库、CPU 能力探测自身 | 不在 neural_network CPU 算子栈 | 不处理 |

`core/fp16.h` 登记不改理由：F16C 是半精度转换指令集，不属于 AVX2/AVX-512 自动分派
的向量化范畴；该头不在 T8-6 指定改动文件集；转换语义已由 `test_conv2d_half_cache`
与标量单源位级对拍钉死，改动其入口门控需单独评审（建议后续给 `CPUDispatch` 增
`has_f16c()` 并在 `pack_half2x16_fast`/`unpack_half2x16_fast` 入口按运行期能力选择）。
目标机器（AMD Ryzen 9 9955HX，AVX2/AVX-512 均 true）不存在该风险。

审计附加发现（重要，未在本轮修复）：`CPUDispatch::init()` 的调用点只有
`runtime/runtime_scheduler.cpp:77`（`RuntimeScheduler::init`），而调用它的只有 v1 的
`runtime/dag_builder.cpp`。v3 的 `Trainer`/`TrainSession`/bench/探针/推理执行器都不调用
`RuntimeScheduler::init`，因此在 v3 独立进程里 `CPUDispatch` 保持未初始化：

- `gemm()` 的 `AUTO` 落到 `gemm_with_impl` 的 default 分支 → `NAIVE` 标量 GEMM；
- 运行时路由内核（`exp_neg_clamp`、`bn_normalize_affine`）回退标量（v3 CPU 训练里
  BN 归一化在本轮 T8-4 之前走硬编码 AVX2，之后走标量；v1 仍经 DagBuilder 初始化，
  BN 走 AVX-512）。

该缺口会影响 v3 的 GEMM 数值（NAIVE 与 AVX-512 求和序不同），修复会让 v3 loss 与
profile 指纹（13099571715898345582）变化，超出 T8-6「指纹不变」门与指定文件集，
需由父会话/后续任务单独决策（建议：在 v3 训练入口显式 `CPUDispatch::instance().init()`，
并重新标定 v3 loss 基线）。

### 5.6 T8-7 v3 训练入口初始化 CPUDispatch（2026-12-17）

用户 2026-12-17 对 T8-6 审计缺口回复「继续」，故新增 T8-7：把 §5.5 的缺口补上。

- **调用点**：`v3::train::Trainer::init`（trainer.cpp，构造期、任何张量分配之前）与
  `v3::run::TrainSession::init`（train_session.cpp，构造期、槽分配之前）调用
  `core::CPUDispatch::instance().init()`。init 幂等；同时把 `aligned_allocator` 的全局
  对齐值由缺省 32 设为本机能力对应值（AVX-512=64）。覆盖 `Trainer::create`、bench、
  `train_profile_probe` 以及直连 `TrainSession` 的训练测试。
- **仍不初始化**：v3 推理 `run::Session`/`Interpreter`（C8 不改 v3 推理行为与 infer
  plan_hash 台账），仅登记；v1 保持经 `runtime::RuntimeScheduler::init` 初始化。
- **实测（本机 AMD Ryzen 9 9955HX，AVX2/AVX-512 均 true）**：`test_v3_train_profile`、
  `test_v3_train_profile_off` 日志均出现 `<CPUDispatch> 最佳 GEMM 实现: AVX-512, 对齐: 64 字节`；
  `test_train_session` 新增用例 `initializes_cpu_dispatch_for_v3_training` 断言构造
  `TrainSession` 后 `CPUDispatch::is_initialized()==true` 且 `best_gemm_impl()` 与能力
  一致（日志 `initialized=0->1 impl=AVX-512`）。
- **指纹重标定**：合成小网 `outputs fnv1a64` 由 13099571715898345582 变为
  11893204974600576721（on/off 两值一致，旧值归档）；`train_loss` 仍 23.6758。
  真网 128 协议 loss 与前后读数见 train.md §13.15.14。
- **影响**：GEMM AUTO 不再落 NAIVE；`exp_neg_clamp`、`bn_normalize_affine` 不再回退
  标量（本机走 AVX-512 16 宽）。这会使 v3 训练数值路径与 T7 时不同，属 T8-7 显式
  登记的重新标定（T7 §13.12.4 的「v3 不初始化」配方作废）。

## 6. 完整示例

```cpp
#include <iostream>
#include <vector>
#include "AI/neural_network/core/cpu_dispatch.h"

int main() {
    using AI::neural_network::core::CPUDispatch;
    using AI::neural_network::core::exp_neg_clamp;

    // ① 单例初始化（幂等，重复调用无副作用）
    CPUDispatch& cpu = CPUDispatch::instance();
    cpu.init();
    cpu.init();

    // ② 查看路由结果
    std::cout << cpu.physical_core_count() << " cores, "
              << AI::neural_network::core::gemm_impl_to_string(cpu.best_gemm_impl())
              << "\n";

    // ③ 计算 w = clamp(exp(-x), 0.1, 1)
    std::vector<float> x = {0.0f, 1.0f, 100.0f};
    std::vector<float> w(x.size());
    exp_neg_clamp(x.data(), w.data(), x.size(), 0.1f);
    for (float v : w) std::cout << v << "\n";
    return 0;
}
```

预期输出形态（数值随 CPU 而定）：

```text
8 cores, AVX2+FMA
1
0.367879
0.1
```

> 示例未在本环境编译，属源码推导。`exp(0)=1`、`exp(-1)≈0.367879`、`x=100` 被 clamp 到 `w_min=0.1`。

## 7. 常见问题

**`set_gemm_impl(GemmImpl::AUTO)` 会重新自动路由吗**
不会。它把 `best_impl_` 直接写成 `AUTO`，此时 `gemm_impl_to_string` 返回 `"AUTO"`，但路由值本身不重算。要恢复自动结果只能重新走 `init()` 逻辑（当前 `init()` 幂等会直接返回），测试中应显式写回目标实现。

**`exp_neg_clamp` 未调用 `init()` 能用吗**
能。未初始化时走标量 `std::exp` 路径，数值与 `exp(-x)` 完全一致。

**为什么 AVX-512 路径在 MSVC `/arch:AVX2` 下也能编译？**
实现文件注释说明 MSVC 可编译 AVX512F 基础内联，GCC/Clang 需要 `-mavx512f` 且由 `__AVX512F__` 宏守卫。运行期仍以 `has_avx512()` 决定是否走该路径。

**`bn_normalize_affine` 没有调用 `init()` 时为什么是标量？**
与 `exp_neg_clamp` 同口径：未初始化时无法确认 CPU 能力，回退标量是唯一不假设指令集的选择。
BN 算子（`v1` 路径经 `DagBuilder` → `RuntimeScheduler::init`）会初始化；v3 独立进程
目前未初始化 `CPUDispatch`，此时 BN 走标量（见 5.5 审计附加发现，待单独决策修复）。

**BN 归一化的三条路径为什么要求位级一致而不是登记容差？**
元素级只有 sub/mul/add 三步固定运算、无归约，三条路径用同一算式同阶（不使用 FMA）
即可做到逐位一致；`test_bn_op` 用 memcmp 对拍标量 / AVX2 / AVX-512 三路。
