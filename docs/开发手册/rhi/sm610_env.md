# sm610_env

> 模块文件：`include/rhi/sm610_env.h`（纯头文件）
> 职责：T16 SM 6.10 LinAlg 独立能力轴的环境开关（`DSWY_RHI_SM610_LINALG`）、可用性缓存与 `_sm610` 名称标记识别。
> 交叉链接：[rhi 分支总览](README.md)、[fp16_select](../ai/neural_network/gpu/shaders/fp16_select.md)、[dx12_shader](directx12/dx12_shader.md)、[dx12_toolchain](directx12/dx12_toolchain.md)

## 目录

1. [模块定位](#1-模块定位)
2. [开关与缓存](#2-开关与缓存)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [验证](#5-验证)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`sm610_env.h` 为 SM 6.10 LinAlg 能力轴提供与 fp16/native 轴正交的进程级状态，零 Windows 依赖，可被 AI 着色器选择层与 RHI 编译链同时包含。

| 项 | 说明 |
|---|---|
| 开关 | `DSWY_RHI_SM610_LINALG`，缺省关闭（未设 / 0 / 非真值均关闭） |
| 缺省极性 | 关闭；关闭时不进入 SM 6.10 选择与编译路径，既有 cs_5_1 / cs_6_2 路径零变化 |
| 缓存来源 | `rhi::probe_dx12_sm610_linalg()`（dx12_shader.h，DXC 1.10 静态编译 cs_6_10 + dx/linalg 最小着色器） |
| 覆写 | `g_dx12_sm610_linalg_avail_override`：-1 自动 / 0 强制不可用 / 1 强制可用（测试、诊断） |

## 2. 开关与缓存

| 符号 | 类型 | 缺省 | 说明 |
|---|---|---|---|
| `sm610_linalg_enabled` | `bool` | `env_on("DSWY_RHI_SM610_LINALG")` | 静态初始化期读取一次，与 `DSWY_RHI_FP16_LEGACY_FP32` 同口径 |
| `g_dx12_sm610_linalg_avail_override` | `std::atomic<int>` | -1 | 覆写优先 |
| `g_dx12_sm610_linalg_avail_cache` | `std::atomic<int>` | -1 | -1 未探测 / 0 不可用 / 1 可用 |
| `dx12_sm610_linalg_probe_hook()` | `std::atomic<fn>&` | nullptr | 惰性探测钩子（可选，后端/测试安装） |
| `name_is_sm610(name)` | 函数 | - | name 含 `_sm610` 返回 true |

## 3. API 参考

| API | 返回 | 说明 |
|---|---|---|
| `bool dx12_sm610_linalg_available()` | 可用性 | 覆写优先；未探测视为不可用（安全方向） |
| `bool dx12_sm610_linalg_available_lazily()` | 可用性 | 未探测且钩子在场时触发一次探测 |
| `bool name_is_sm610(const std::string&)` | 是否含标记 | 识别 cfg.name 的 `_sm610` 后缀 |

## 4. 行为详解

- 选择层 `pick_shader_sm610`（见 [fp16_select](../ai/neural_network/gpu/shaders/fp16_select.md)）在 `dx12 ∧ 开关开 ∧ sm610 源非空 ∧ 能力可用` 时选 `_sm610` 变体，name 为既有 pick 结果追加 `_sm610`，与 `_fp16` / `_fp16_native` 组合均不共名。
- `dx12_shader` 在 name 含 `_sm610` 且开关开时走 DXC `cs_6_10` + `-enable-16bit-types`；开关关闭时回落既有路径。
- 动态设备能力（D3D12_FEATURE_LINEAR_ALGEBRA_SUPPORT 等）需 NVIDIA 驱动 635.05；本头只缓存 DXC 静态编译能力。

## 5. 验证

- `tests/rhi/test_rhi_dx12_toolchain.cpp`：`toolchain_selection_capability_axis_unique_names`、`toolchain_probe_sm610_static`。
- 运行：`build/tests/Release/rhi/test_rhi_dx12_toolchain.exe`（6/6 通过，2026-12-23 实现轮证据）。

## 6. 常见问题

**为什么开关缺省关闭？** 新路径尚无 LinAlg 内核（T17 条件进入），且动态能力受驱动门限制；关闭保证既有训练与算子的着色器选择逐位不变。

**缓存为什么按不可用处理未探测状态？** 安全方向：未确认可用时不选新变体，避免把 cs_6_10 产物送到不支持编译/运行的环境。
