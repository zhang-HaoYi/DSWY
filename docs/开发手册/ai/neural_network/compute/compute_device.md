# compute_device

> 模块文件：声明 `include/AI/neural_network/compute/compute_device.h`（header-only，纯枚举，无对应 `.cpp`）
> 职责：定义算子可执行的计算设备枚举（CPU / RHI）。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[compute_context.md](./compute_context.md)、[../training/trainer.md](../training/trainer.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. 行为详解](#4-行为详解)
- [5. 常见问题](#5-常见问题)

## 1. 模块定位

计算设备只承载于训练/推理结构体（如 `TrainConfig.device`、`InferenceEngine::set_device`），不进 `NetworkConfig`。枚举保持最小化，后端细节（DX12 优先、GL 兜底）留在 [compute_context.md](./compute_context.md)，算子层无感知。

| 与相邻模块的关系 | 说明 |
|---|---|
| [compute_context.md](./compute_context.md) | `RHI` 设备的具体后端由该单例自动选择 |
| [../training/trainer.md](../training/trainer.md)、[../inference/inference_engine.md](../inference/inference_engine.md) | 设备开关的承载处 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/compute/compute_device.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| 无 |  | 头文件无任何 include |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. 类型定义

### 3.1 `enum class compute_device`

命名空间 `AI::neural_network::compute`。

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `compute_device::CPU` | 纯 CPU 执行（SIMD GEMM） | 默认路径、GPU 不可用或超显存预算时的回退 |
| `compute_device::RHI` | 经 RHI 计算着色器执行 | 训练/推理结构体显式指定 GPU 路径 |

## 4. 行为详解

| 约定 | 说明 |
|---|---|
| 后端选择 | `RHI` 内部由 `compute_context` 自动选最优后端（Win 优先 DX12 → GL），调用方不感知 |
| 配置边界 | 该枚举不进 `NetworkConfig`（[../core/config.md](../core/config.md)），网络配置与设备解耦 |
| 回退 | GPU 路径失败时按算子回退 CPU，回退事件由 [gpu_path_telemetry.md](./gpu_path_telemetry.md) 记录 |

## 5. 常见问题

**能指定用 DX12 还是 OpenGL 吗？**
本枚举不区分后端。后端切换由 [compute_context.md](./compute_context.md) 的后端查询与选择逻辑决定，`RHI` 只表示走计算着色器路径。
