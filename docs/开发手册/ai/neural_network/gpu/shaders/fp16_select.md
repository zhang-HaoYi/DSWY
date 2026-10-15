# fp16_select

> 模块文件：声明 `include/AI/neural_network/gpu/shaders/fp16_select.h`（header-only，纯字符串选择函数，无对应 `.cpp`）
> 职责：fp16/fp32 着色器变体的三轴选择（backend × 存储精度），收口 `ShaderPick` 结果供 `compute_shader_config` 使用。
> 交叉链接：[README.md](../../README.md) ｜ 相邻模块：[../gpu_tensor.md](../gpu_tensor.md)、[conv2d_gemm_shader.md](./conv2d_gemm_shader.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

同一算子核在 GLSL/HLSL、fp32/fp16 两轴上有四份源码。手写三元嵌套容易漏项，本模块把选择逻辑收敛为纯函数 `pick_shader`，与四象限机械对应。

| 与相邻模块的关系 | 说明 |
|---|---|
| 各 shader 头（如 [conv2d_gemm_shader.md](./conv2d_gemm_shader.md)） | 提供四份源码字面量 |
| [../gpu_tensor.md](../gpu_tensor.md) | `GpuDType` 决定 fp16 轴 |
| `rhi/compute_shader.h` | `set_shader` 缓存键以 `cfg.name` 优先，name 必须区分变体 |

设计要点：

1. `fp16=false` 时 name 与源码与旧调用点逐字一致，缺省路径零变化（C1 铁律）。
2. `fp16=true` 时 name 追加 `_fp16` 后缀，避免 fp32/fp16 共名导致 shader 缓存错命中。
3. 纯字符串选择、零 GPU 依赖，可被 CPU 单测直接断言。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/gpu/shaders/fp16_select.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | name 拼接 |
| [../gpu_tensor.md](../gpu_tensor.md) | 本分支模块 | `gpu::GpuDType` |
| 12 个 shader 头 | 本分支模块 | 头内集中 include 各核源码，方便调用点一次拿全 |

## 3. 类型定义

### 3.1 `struct ShaderPick`

命名空间 `AI::neural_network::gpu::shaders`。

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `source` | `const char*` | `nullptr` | 选中的着色器源码字面量 |
| `name` | `std::string` | 空 | 完整 shader name，直接赋给 `rhi::compute_shader_config` |

## 4. API 参考

### 4.1 `pick_shader`（双布尔轴）

```cpp
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, bool fp16);
```

| 参数 | 说明 |
|---|---|
| `glsl` / `fp16_glsl` | GLSL 的 fp32 / fp16 源码 |
| `hlsl` / `fp16_hlsl` | HLSL 的 fp32 / fp16 源码 |
| `base_name` | 基础 shader name |
| `dx12` | 后端轴：true 选 HLSL，false 选 GLSL |
| `fp16` | 存储精度轴 |

选择矩阵：

| `fp16` | `dx12` | `source` | `name` |
|---|---|---|---|
| false | false | `glsl` | `base_name` |
| false | true | `hlsl` | `base_name` |
| true | false | `fp16_glsl` | `base_name + "_fp16"` |
| true | true | `fp16_hlsl` | `base_name + "_fp16"` |

### 4.2 `pick_shader`（dtype 便捷重载）

```cpp
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, gpu::GpuDType dtype);
```

等价于双布尔版传 `fp16 = (dtype == gpu::GpuDType::fp16)`。

## 5. 行为详解

| 约定 | 说明 |
|---|---|
| name 唯一性 | fp16 变体 name 恒带 `_fp16` 后缀；双变体的 name 与 source 必不相同 |
| 空指针 | 函数不校验四个源码指针，传空会把空指针写进 `ShaderPick`，由调用方保证非空 |
| 分支隔离 | autocast 关闭时调用点 `fp16` 恒 false，返回与改前逐字相同的 name/source |

> ⚠️ 不要绕过本函数手写 `fp16 ? ... : ...` 直接拼 `compute_shader_config`。缓存键 name 与源码不一致时（如 fp16 源配 fp32 name）会命中错误的缓存条目。

## 6. 完整示例

```cpp
#include <iostream>
#include <cstring>
#include "AI/neural_network/gpu/shaders/fp16_select.h"

int main() {
    using namespace AI::neural_network::gpu::shaders;

    const char* g32  = "glsl32";
    const char* g16  = "glsl16";
    const char* h32  = "hlsl32";
    const char* h16  = "hlsl16";

    // ① 缺省 fp32 + GLSL：name 不带后缀
    auto p0 = pick_shader(g32, g16, h32, h16, "conv_fwd", false, false);
    std::cout << p0.name << ":" << p0.source << "\n";   // conv_fwd:glsl32

    // ② DX12 + fp16：HLSL 源 + _fp16 后缀
    auto p1 = pick_shader(g32, g16, h32, h16, "conv_fwd", true, true);
    std::cout << p1.name << ":" << p1.source << "\n";   // conv_fwd_fp16:hlsl16

    // ③ dtype 重载
    using AI::neural_network::gpu::GpuDType;
    auto p2 = pick_shader(g32, g16, h32, h16, "conv_fwd", false, GpuDType::fp16);
    std::cout << p2.source << "\n";                     // glsl16
    return 0;
}
```

预期输出：

```text
conv_fwd:glsl32
conv_fwd_fp16:hlsl16
glsl16
```

> 示例未在本环境编译，属源码推导。

## 7. 常见问题

**为什么 fp16 变体不能沿用同一个 name？**
`rhi::compute_shader` 的 `set_shader` 缓存按 name 优先查找，同名会让 fp32/fp16 互相错命中。后缀是硬约定。

**测试要断言什么？**
P2-E 层②的断言落点：`name` 含 `_fp16`，且双变体的 name/source 必不相同。选择函数无 GPU 依赖，纯 CPU 单测即可。
