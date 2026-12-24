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

同一算子核在 GLSL/HLSL、fp32/fp16 两轴上有四份源码；P6 阶段 B 起热路径算子另有 `_fp16_native` 原生 half 乘变体（第五轴：计算形态）。手写三元嵌套容易漏项，本模块把选择逻辑收敛为纯函数 `pick_shader`，与象限机械对应。

| 与相邻模块的关系 | 说明 |
|---|---|
| 各 shader 头（如 [conv2d_gemm_shader.md](./conv2d_gemm_shader.md)） | 提供四份源码字面量 +（部分）native 源 |
| [../gpu_tensor.md](../gpu_tensor.md) | `GpuDType` 决定 fp16 轴 |
| `rhi/fp16_env.h` | `RHI_FP16_LEGACY_FP32` 开关与后端 native 可用性惰性查询 |
| `rhi/compute_shader.h` | `set_shader` 缓存键以 `cfg.name` 优先，name 必须区分变体 |

设计要点：

1. `fp16=false` 时 name 与源码与旧调用点逐字一致，缺省路径零变化（C1 铁律）；短路位于一切 native/可用性求值之前（OFF 轨零探测）。
2. `fp16=true` 且未选 native 时 name 追加 `_fp16` 后缀（路线 A：fp16 存储 + fp32 计算）。
3. `fp16=true` 且 native 源非空 ∧ 非 LEGACY ∧ 后端可用时 name 追加 `_fp16_native`（路线 B：fp16 存储 + half 乘 + float 累加）；否则自动回退路线 A `_fp16`。
4. 纯字符串选择、零 GPU 依赖（可用性查询仅在 native 分支内触发），可被 CPU 单测直接断言。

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

### 4.1 `pick_shader`（存储精度 + 可选 native 轴）

```cpp
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, bool fp16,
                              const char* native_glsl = nullptr,
                              const char* native_hlsl = nullptr);
```

| 参数 | 说明 |
|---|---|
| `glsl` / `fp16_glsl` | GLSL 的 fp32 / 路线 A fp16 源码 |
| `hlsl` / `fp16_hlsl` | HLSL 的 fp32 / 路线 A fp16 源码 |
| `base_name` | 基础 shader name |
| `dx12` | 后端轴：true 选 HLSL，false 选 GLSL |
| `fp16` | 存储精度轴 |
| `native_glsl` / `native_hlsl` | 路线 B 原生 half 乘变体源码（缺省 nullptr=不启用 native） |

选择矩阵（native 源为空时退化为原四象限）：

| `fp16` | 条件 | `source` | `name` |
|---|---|---|---|
| false | — | `glsl`/`hlsl` | `base_name` |
| true | native 空 / LEGACY=1 / 后端不可用 | `fp16_glsl`/`fp16_hlsl` | `base_name + "_fp16"` |
| true | native 非空 ∧ 非 LEGACY ∧ 可用 | `native_glsl`/`native_hlsl` | `base_name + "_fp16_native"` |

### 4.2 `pick_shader`（dtype 便捷重载）

```cpp
inline ShaderPick pick_shader(const char* glsl, const char* fp16_glsl,
                              const char* hlsl, const char* fp16_hlsl,
                              const std::string& base_name,
                              bool dx12, gpu::GpuDType dtype,
                              const char* native_glsl = nullptr,
                              const char* native_hlsl = nullptr);
```

等价于双布尔版传 `fp16 = (dtype == gpu::GpuDType::fp16)`。

> ⚠️ `dx12` 布尔**同时**决定源轴与可用性轴：凡「恒传 dx12=false 靠 GLSL→HLSL 翻译兜底」的调用点（如 dense），native 源应按真实 backend 条件传参，勿依赖 nullptr 的 native_hlsl 构成门。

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

## T14：`fp16_native_route(dx12)` 辅助门控

```cpp
inline bool fp16_native_route(bool dx12) {
    if (rhi::fp16_legacy_fp32) return false;
    return dx12 ? rhi::dx12_native_fp16_available_lazily()
                : rhi::gl_native_fp16_available_lazily();
}
```

语义与 `pick_shader` 选 `_fp16_native` 的路线 B 门完全一致（非 LEGACY ∧ 后端 native 可用），
用于 **native-only 快路**的门控：T14 新增的 native 反向 GEMM、native 32×32 前向 GEMM、BN fp16 空间
并行等快路没有路线 A 等价变体，调用点必须先问 `fp16_native_route`，只有它会为真（即 `pick_shader`
本会选 native）时才进入，否则回退既有内核（路线 A / LEGACY / native 不可用）。这样：
**T14 修复轮口径**：conv2d 前向 32×32 与反向 dX/1×1 dX/dW GEMM 已是真实 half 乘（half2 源码 + fp32
累加，反向带 tile 级溢出保护）；而 BN / c2f 融合拆分 / detect_head 融合加的 fp16 变体是
**fp16 存储 + fp32 计算/纯搬运**，没有 half 算术快路，name 都不带 `_fp16_native`，`fp16_native_route`
只表示「DXC native 可用且非 LEGACY」的后端门，并不把这些变体变成 half 计算。
这样：
① 路线 A（`RHI_FP16_LEGACY_FP32=1` 或 `MYLIB_V3_FP16_NATIVE=0` 由 Trainer 钉住）行为不被改变；
② native 不可用时自动安全回退；③ OFF 轨（fp16=false）不触达（调用点仍按 dtype 分支）。
惰性探测只在首次 ON 轨询问时触发，OFF 轨零开销。

## T16：SM 6.10 LinAlg 独立能力轴

- 新增 `pick_shader_sm610(glsl, fp16_glsl, hlsl, fp16_hlsl, sm610_hlsl, base_name, dx12, fp16, native_glsl, native_hlsl)`；状态与开关见 [sm610_env](../../../../rhi/sm610_env.md)。
- 命中条件：`dx12 ∧ RHI_SM610_LINALG 开 ∧ sm610_hlsl 非空 ∧ 后端静态编译能力可用`；命中时 `source = sm610_hlsl`、`name = 既有 pick 结果 name + "_sm610"`。与 fp32 / `_fp16` / `_fp16_native` 组合 name 均唯一（`base_sm610`、`base_fp16_sm610`、`base_fp16_native_sm610`）。
- 未命中（开关关、非 DX12、sm610 源空、能力不可用）逐位返回既有 `pick_shader` 结果；既有 `pick_shader` 二/三轴语义不变。
- 测试：`tests/rhi/test_rhi_dx12_toolchain.cpp` 的 `rhi_toolchain.toolchain_selection_capability_axis_unique_names`。
