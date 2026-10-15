# cpu_dispatch

> 模块文件：声明 `include/AI/neural_network/core/cpu_dispatch.h` ＋ 实现 `src/AI/neural_network/core/cpu_dispatch.cpp`
> 职责：CPU 指令集能力检测、GEMM 实现路由（单例缓存），以及 `exp_neg_clamp` 向量化数学内核。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[gemm.md](./gemm.md)、[aligned_allocator.md](./aligned_allocator.md)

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

`init()` 幂等但不是线程安全的写入（无锁）。多线程环境应在启动阶段单线程调用一次 `init()`；之后的查询与 `exp_neg_clamp` 为只读，可并发。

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
