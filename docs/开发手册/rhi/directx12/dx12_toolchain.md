# dx12_toolchain

> 适用范围：T16 引入的 Agility SDK 1.621 + DXC 1.10 工具链、运行时分发、SM 6.10 静态准备与能力查询。
> 相关文件：`CMakeLists.txt`、`cmake/Platform.cmake`、`src/rhi/CMakeLists.txt`、`src/rhi/dx12_agility_exports.cpp`、`include/rhi/sm610_env.h`、`include/rhi/directx12/{dx12_shader,dx12_device,dx12_pipeline}.h`、`include/AI/neural_network/gpu/shaders/fp16_select.h`、`third_party/agility-1.621/`、`third_party/dxc-1.10.2611.19/`、`tests/rhi/test_rhi_dx12_toolchain.cpp`。
> 交叉链接：[rhi 分支总览](../README.md)、[dx12_shader](dx12_shader.md)、[dx12_device](dx12_device.md)、[dx12_pipeline](dx12_pipeline.md)、[sm610_env](../sm610_env.md)、[fp16_select](../../ai/neural_network/gpu/shaders/fp16_select.md)

## 目录

1. [来源与版本](#1-来源与版本)
2. [运行时分发](#2-运行时分发)
3. [profile 参数化与 SM 6.10 路径](#3-profile-参数化与-sm-610-路径)
4. [能力查询](#4-能力查询)
5. [驱动门与边界](#5-驱动门与边界)
6. [回退开关与测试](#6-回退开关与测试)
7. [验证记录与证据](#7-验证记录与证据)

## 1. 来源与版本

| 组件 | 版本 | 来源 | 仓库位置 |
|---|---|---|---|
| Agility SDK 头/runtime | Microsoft.Direct3D.D3D12 1.621.0 | NuGet 官方包 `microsoft.direct3d.d3d12.1.621.0.nupkg` | `third_party/agility-1.621/{include,bin/x64}` |
| DXC 头/runtime | Microsoft.Direct3D.DXC 1.10.2611.19（实现轮用从该 NuGet 包临时提取的 `dxc.exe --version` 核对；仓库只收存 dxcapi.h / dxcompiler.dll / dxil.dll，**不含 dxc.exe**） | NuGet 官方包 `microsoft.direct3d.dxc.1.10.2611.19.nupkg`（dxcapi.h、dxcompiler.dll、dxil.dll） | `third_party/dxc-1.10.2611.19/{include,bin/x64}` |
| `dx/linalg.h` | DXC 1.10 仓库 tag `v1.10.2611` 的 `tools/clang/lib/Headers/hlsl/dx/linalg.h` | GitHub 仓库文件（NuGet 包未含） | `third_party/dxc-1.10.2611.19/include/dx/linalg.h` |

## 2. 运行时分发

| 文件 | 复制目标 | 用途 |
|---|---|---|
| `D3D12Core.dll`、`d3d12SDKLayers.dll` | `<exe_dir>/D3D12/` | `D3D12SDKPath=".\D3D12\"` 指向 |
| `dxcompiler.dll`、`dxil.dll` | `<exe_dir>/` | `rhi::dxc::load()` 首查 exe 目录（DXC 1.10） |
| `dx/linalg.h` | `<exe_dir>/DXC/include/dx/` | `rhi::dxc::include_dir()` 附加 `-I` 给 DXC |

- 导出符号：`src/rhi/dx12_agility_exports.cpp` 定义 `extern "C" __declspec(dllexport) D3D12SDKVersion = 621` 与 `D3D12SDKPath = ".\D3D12\"`；经 `mylib_rhi_agility_exports` 静态库 + `mylib_rhi` 的 INTERFACE `/INCLUDE:D3D12SDKVersion` / `/INCLUDE:D3D12SDKPath` 拉入最终可执行文件（BUILD_INTERFACE 限定，安装树不引用该库）。
- 部署钩子：`cmake/Platform.cmake` 的 `mylib_deploy_dx12_runtime(target)` 为可执行目标追加幂等 POST_BUILD；接入点为根 `CMakeLists.txt` 覆盖 `target_link_libraries`（不覆盖内建 `add_executable`，因 vcpkg toolchain 已覆盖该命令，二次覆盖会触发覆盖链递归）以及 `mylib_set_platform_definitions` / `mylib_set_platform_compile_options`。
- 覆盖核对：2026-12-23 配置后 455 个含 `D3D12SDKVersion` 引用的 vcxproj 中 454 个带部署命令；未覆盖的 `tests/ai/tool/test_tool_exe_fixture` 是自包含 exe 格式 fixture，不调用 D3D12 API，缺失部署无运行时影响（已在检查点登记）。
- 运行环境边界：本机驱动 621.40 实测 DX12 设备创建与既有测试正常；**驱动低于 621 时的运行时加载/回退行为未在本仓库验证，不作承诺**（Agility 1.621 加载失败风险，后续如需支持低版本驱动应先实测）。

## 3. profile 参数化与 SM 6.10 路径

| API | profile | 说明 |
|---|---|---|
| `rhi::dxc::compile(source, extra_args, out, error)` | 固定 `cs_6_2` | 既有入口，行为不变 |
| `rhi::dxc::compile_with_profile(source, profile, extra_args, out, error)` | 调用方指定 | 新入口；`cs_6_10` 路径附加 `-enable-16bit-types` 与 `-I <exe_dir>/DXC/include` |

- `include/rhi/directx12/dx12_shader.h` 的 `dx12_shader`：cfg.name 含 `_sm610` 且 `RHI_SM610_LINALG` 开启 ⇒ compute 阶段走 DXC `cs_6_10`；name 含 `_fp16_native` ⇒ 仍走 DXC `cs_6_2`；其余照旧 D3DCompile/fxc `cs_5_1`。
- 开关关闭时 `_sm610` 标记不生效（回退既有路径）；`probe_dx12_sm610_linalg()` 用 DXC 1.10 编译最小 `dx/linalg` 着色器（F16 Matrix Splat + Multiply）验证静态编译能力并写缓存。
- 不做 LinAlg 内核实现；不使用已弃用的 SM 6.9 Cooperative Vector 路线。

## 4. 能力查询

`include/rhi/directx12/dx12_device.h` 的 `dx12_device::query_shader_capabilities()` 返回 `dx12_device_detail::shader_capability_report`：

| 字段 | 来源 | 说明 |
|---|---|---|
| `highest_shader_model` / `shader_model_6_10_supported` | `D3D12_FEATURE_SHADER_MODEL`（6_10 起逐级向下） | 记录驱动支持的最高 shader model |
| `linear_algebra_tier` / `linear_algebra_supported` | `D3D12_FEATURE_LINEAR_ALGEBRA_SUPPORT` | tier 1_0 = 0x10 |
| `wave_f16_f16_f32`、`wave_f32_f32_f32` | `D3D12_FEATURE_LINEAR_ALGEBRA_MATRIX_OPERATION_SUPPORT`（Wave matrix multiply，wave32，16x16x16） | 记录 SUPPORTED / EMULATED_INPUTS / EMULATED_OUTPUTS 标志 |
| `matrix_op_queried` | 上述查询是否成功 | 失败保持缺省不虚报 |

- `supports_capability` 扩展键：`shader_model_6_10`、`linear_algebra`、`linear_algebra_tier_1_0`、`linear_algebra_matrix_wave_f16_f16_f32`、`linear_algebra_matrix_wave_f32_f32_f32`、`linear_algebra_matrix_emulated_inputs`、`linear_algebra_matrix_emulated_outputs`；未知键仍走父类默认，`supports_feature` 固定 10 项表不变。当前无生产调用点：每次调用会重新查询（未缓存）；`linear_algebra_tier_1_0` 以 `tier >= 0x10` 判定（更高 tier 视为满足 1.0）。
- 纯函数 `classify_linear_algebra_matrix_support(flags)` 供单测核对 EMULATED 标志分类。

## 5. 驱动门与边界

- SM 6.10 LinAlg 动态能力验证/运行需 NVIDIA 开发者驱动 635.05；本机实际驱动 621.40（Win32_VideoController `32.0.16.2140`；OpenGL 版本串 `4.6.0 NVIDIA 621.40`），因此 T16 只做静态准备，动态能力查询/微基准留待驱动到位（T17 条件进入 / T18 记录）。
- 不采用已弃用的 SM 6.9 Cooperative Vector 编译路径；不改 GL 路径；不改不相关 RHI/算子/训练逻辑。

## 6. 回退开关与测试

| 开关 | 缺省 | 作用 |
|---|---|---|
| `RHI_SM610_LINALG` | 关 | 开：允许 `_sm610` 选择/编译路径；关：全部回退既有路径 |

- 新增测试：`tests/rhi/test_rhi_dx12_toolchain.cpp`（6 例：Agility 导出与运行时版本、DXC 版本/加载位置、cs_6_2 与 cs_6_10+dx/linalg 静态编译、静态探针、选择层能力轴唯一名、EMULATED 分类）。
- 回归：`test_rhi_dx12` 13 例 11 过（既有 vector_add/grayscale_conversion X3000 红）、`test_device_caps` 4/4、`test_fp16_ops` 33/33、`test_v3_train_fp16` 4/4；`bench_train_perf` 单次 batch median 97.2054 ms/图（非清洁窗）。

## 7. 验证记录与证据

- 2026-12-23 实现轮：DXC 手工静态编译（从 DXC NuGet 包临时提取的 `dxc.exe`，仓库未收存：`dxc.exe -T cs_6_10 -E main -enable-16bit-types -I third_party/dxc-1.10.2611.19/include ...`）输出 DXIL 成功；库内路径经 `test_rhi_dx12_toolchain` 6/6 通过。
- 原始日志：`%TEMP%\\t16_impl_20261223\\`（实现轮证据目录，含 test 运行日志、bench 日志、下载与配置日志）。
