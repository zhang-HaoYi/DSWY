# rhi/debug 分支手册（开关与旁路映射）

> 适用范围：`include/rhi/debug/`（声明）、`include/debug/debug_config.hpp`（开关统合登记）与构建侧入口 `cmake/Variables.cmake`、`cmake/DSWYDebugConfig.cmake`。本页是 rhi/debug 手册树的总览页，承载「联合调试层唯一入口 + 派生链 + 旁路开关统一映射表」；各头的接口细节在 §6 分册索引。交叉链接：[rhi 分支总览](../README.md) · [debug 分支手册（测试框架侧）](../../debug/README.md) · [rhi_debug_config](rhi_debug_config.md) · 方案 `docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md` §1 C2/C3、§6 T2。文中路径自仓库根相对。

**目录**

1. [分支职责](#1-分支职责)
2. [最小开始：联合调试层入口](#2-最小开始联合调试层入口)
3. [派生链与覆盖口](#3-派生链与覆盖口)
4. [旁路开关统一映射表](#4-旁路开关统一映射表)
5. [易错点](#5-易错点)
6. [分册索引](#6-分册索引)

## 1 分支职责

`include/rhi/debug/` 是 rhi 的编译期调试层：宏层头 `rhi_debug_config.h` 永远编译、自己就是开关；其余重头整头 `#if DSWY_RHI_DEBUG_ENABLE` 包裹，关闭态零类型、零符号、零字符串。本页回答三个问题：

| 问题 | 答案位置 |
|---|---|
| 怎么打开/关闭整个调试层 | §2 唯一入口 `DSWY_DEBUG_LAYER` |
| 三个宏为什么永远同值 | §3 派生链（结构性保证，外部覆盖口已封死） |
| 还有哪些绕过入口的旁路开关 | §4 统一映射表（登记制，全部列在此处） |

开关层级收敛目标（方案 §2 基线）：调试开关从 7 层收敛到不超过 2 层——**cmake 唯一入口（编译期，决定代码存不存在）+ 运行期级别（`rhi::debug::set_debug_level`，决定输出多少）**；其余一律是登记在册的旁路，不再各自为政。

## 2 最小开始：联合调试层入口

```powershell
# 开态：全局 -DDSWY_V3_PROFILE=1，rhi 追踪层与 NN v3 profile 层同时开
cmake -S . -B build -DDSWY_DEBUG_LAYER=ON
cmake --build build --config Release --target test_rhi

# 关态：不下发任何定义，沿用头文件缺省（_DEBUG ? 1 : 0）
cmake -S . -B build -DDSWY_DEBUG_LAYER=OFF
cmake --build build --config Release --target test_rhi
```

预期输出（配置期日志）：

```text
-- 调试层 DSWY_DEBUG_LAYER: ON
```

入口定义点与消费点均在 `cmake/Variables.cmake`：`option(DSWY_DEBUG_LAYER ...)` 为 ON 时 `add_compile_definitions(DSWY_V3_PROFILE=1)` 全局下发，作用于 `src/`、`tests/`、`examples/` 全部后续目标。C3 纪律：**禁止任何 target 级 `COMPILE_DEFS` / `target_compile_definitions` 私带 `DSWY_V3_PROFILE` 或 `DSWY_DEBUG_PROFILE`**（目标级宏与链接库取值分叉即 ODR 混态），开态取证一律先配置入口再定向构建探针。

## 3 派生链与覆盖口

```text
cmake/Variables.cmake        DSWY_DEBUG_LAYER=ON ⇒ 全局 -DDSWY_V3_PROFILE=1
        │                         （OFF：不下发，走头文件缺省）
        ▼
include/debug/debug_config.hpp
    #ifndef DSWY_V3_PROFILE ⇒ 缺省 _DEBUG ? 1 : 0（外部 -D 优先级最高）
    #define DSWY_DEBUG_PROFILE  DSWY_V3_PROFILE        ← 严格派生，不留覆盖口
        │
        ▼
include/debug/debug_config.hpp
    #define DSWY_RHI_DEBUG_ENABLE  DSWY_DEBUG_PROFILE        ← 统合登记（必须与 DSWY_DEBUG_PROFILE 同值）
        │
        ▼
include/rhi/debug/rhi_debug_config.h
    RHI_DEBUG_ENABLE 旧名别名 → DSWY_RHI_DEBUG_ENABLE（宏层据此生成 RHI_TRACE）
```

| 宏 | 取值 | 覆盖口 |
|---|---|---|
| `DSWY_V3_PROFILE` | 派生链根：外部 -D > 手动旋钮 > 构型缺省 | `#ifndef`（统一入口经此通道下发） |
| `DSWY_DEBUG_PROFILE` | 恒等于 `DSWY_V3_PROFILE` | 无（独立定义会触发 `#error`） |
| `DSWY_RHI_DEBUG_ENABLE` | 恒等于 `DSWY_DEBUG_PROFILE` | 无：外部 `-DRHI_DEBUG_ENABLE=...` 直接编译期 `#error`；`DSWY_RHI_DEBUG_ENABLE` 与 `DSWY_DEBUG_PROFILE` 不等值同样 `#error`，提示改走 `-DDSWY_DEBUG_LAYER=ON` |

- 联动不变量（C2）：`DSWY_RHI_DEBUG_ENABLE == DSWY_DEBUG_PROFILE == DSWY_V3_PROFILE` 是结构性保证——三者同值不是约定，而是「后两者无条件取自前者」的必然；两层同开的断言测试由 T4 不变量测试钉住。
- 第二层（运行期）：`rhi::debug::set_debug_level(debug_level)` 在开态下调节输出级别，不重编译即可 A/B。
- 手动旋钮 `DSWY_DEBUG_PROFILE_FORCE`（改 `include/debug/debug_config.hpp`，0/1/未定义三态）仍保留，但优先级低于外部 -D：入口 ON 时强制关不生效。

## 4 旁路开关统一映射表

全部绕过统一入口的开关登记于此（登记制：新增旁路必须同轮补行）。层级分四类：cmake option（配置期）、编译宏（预处理期）、实例成员（运行期、逐对象）、环境变量（进程启动读取；规范键为 `DSWY_RHI_*`，旧键 `RHI_*` / `MYLIB_RHI_*` 在兼容区回退读取，`DSWY_DEBUG_LOG_LEVEL` 为 T3 新增的统一运行期级别通道）。

| 开关 | 层级 | 缺省 | 生效方式 | 定义点 / 代码位置 |
|---|---|---|---|---|
| `DSWY_DEBUG_LAYER` | cmake option（唯一入口） | `OFF` | `-DDSWY_DEBUG_LAYER=ON` 配置期全局下发 | `cmake/Variables.cmake` |
| `DSWY_V3_PROFILE` | 编译宏（派生链根） | `_DEBUG ? 1 : 0` | 经入口下发，或配置期 `-D` | `include/debug/debug_config.hpp` |
| `DSWY_DEBUG_PROFILE` | 编译宏（严格派生） | `= DSWY_V3_PROFILE` | 不可独立定义 | `include/debug/debug_config.hpp` |
| `DSWY_RHI_DEBUG_ENABLE` | 编译宏（严格派生） | `= DSWY_DEBUG_PROFILE` | 外部 `RHI_DEBUG_ENABLE` 直接 `#error`；与 `DSWY_DEBUG_PROFILE` 不等值或非 0/1 时 `#error` | `include/debug/debug_config.hpp`（别名区含 `RHI_DEBUG_ENABLE` 映射） |
| `DSWY_DEBUG_PROFILE_FORCE` | 编译宏（手改头旋钮） | 未定义（跟构型） | 手改 `debug_profile.h` 加 `#define` | `include/debug/debug_config.hpp` |
| `DSWY_PERF_TIMELINE` | 编译宏（统合派生） | 外部 `DSWY_PERF_TIMELINE` / 旧键 `MYLIB_PERF_TIMELINE` > `DSWY_PERF_PROFILE` / `MYLIB_PERF_PROFILE` 存在性 > `DSWY_DEBUG_PROFILE` > 0 | `-D` 定义，或随调试层自动开；`perf_timeline.h` 只消费 | `include/debug/debug_config.hpp`（消费点 `include/rhi/debug/perf_timeline.h`） |
| `DSWY_PERF_PROFILE` | 编译宏（标记宏） | 未定义 | 配置期/命令行 `-D` 定义即开时间轴与 fence 记账语义 | 外部标记；消费于 `include/debug/debug_config.hpp` |
| `DSWY_PERF_FENCE_STATS` | 编译宏（缺省已登记） | `1` | 配置期 `-DDSWY_PERF_FENCE_STATS=0` 全局下发（非缺省值才下发） | `include/rhi/types.h`，登记 `cmake/Variables.cmake` |
| `DSWY_V3_E2E_PROFILE` | 编译宏（缺省已登记） | `0` | 目标级 `=1`（如 `examples/yolov8_demo` 的 `run_yolov8_e2e`）或配置期全局 `-D=1` | `include/debug/e2e_profile.hpp`，登记 `cmake/Variables.cmake` |
| `enable_debug_log` | 实例成员（恒 false 起步） | `false` | 无环境变量通道，运行期直接赋 `true` 才输出 [DIAG] 日志 | `include/rhi/compute_shader.h` |
| `DSWY_RHI_GL_DISPATCH_DEBUG_LOG` | 环境变量 | 关 | 进程启动前 `=1`（或运行期赋 `gl_dispatch_debug_log`） | `include/rhi/opengl/gl_command.h` |
| `DSWY_RHI_GL_FULL_ERROR_CHECK` | 环境变量 | 关 | 同上（恢复逐 dispatch 全量 `glGetError` 诊断） | `include/rhi/opengl/gl_command.h` |
| `DSWY_RHI_GL_LEGACY_ALL_BARRIERS` | 环境变量 | 关 | 同上（uav_barrier 回退 ALL 掩码旧行为） | `include/rhi/opengl/gl_command.h` |
| `DSWY_RHI_GL_SUBMIT_EXECUTOR` | 环境变量 | 开 | 进程启动前设置；首字符为 `0` 关闭（其余值视为开；旧键 `RHI_GL_SUBMIT_EXECUTOR` 兼容且同首字符语义） | `include/rhi/opengl/gl_submit_executor.h` |
| `DSWY_RHI_DESC_CACHE_FORCE_HASH_COLLISION` | 环境变量 | 关 | `=1` 强制全部描述符指纹同哈希（反证臂） | `include/rhi/compute_shader.h` |
| `DSWY_RHI_DESC_CACHE_NO_BUCKET_COMPARE` | 环境变量 | 关 | `=1` 跳过桶内完整键二次比对（反证臂） | `include/rhi/compute_shader.h` |
| `DSWY_BUILD_TESTING`（兼容 `DEBUG_BUILD_TESTING`） | cmake option | `OFF` | 构建 `dswy_debug_test` 框架组件；统合入口 `cmake/DSWYDebugConfig.cmake` 保证两入口双向同步 | `cmake/Variables.cmake`、`cmake/DSWYDebugConfig.cmake`，消费 `src/debug/CMakeLists.txt` |
| `DSWY_ENABLE_ASAN`（兼容 `MYLIB_ENABLE_ASAN`） | cmake option | `OFF` | ASAN 管道链路，T6 接线；全局同步下发 `DSWY_ASAN_ACTIVE` / `MYLIB_ASAN_ACTIVE` | `cmake/Variables.cmake`，消费根 `CMakeLists.txt` |
| `DSWY_DEBUG_LOG_LEVEL`（兼容旧键 `MYLIB_DEBUG_LOG_LEVEL`） | 环境变量（T3 新增） | 开态 `info` / 关态 `error` | 进程启动读一次；取值 none/error/warning/info/verbose/all，非法值回退缺省；`env_on` 优先 `DSWY_` 键并回退 `MYLIB_` 键，运行期可用 `refresh_debug_level_from_env()` 重新求值 | `include/rhi/debug/rhi_debug_config.h`，解析走 [debug/env.md](../../debug/env.md) |
| `DSWY_RHI_HOOK_ENABLE` | 编译宏（严格派生） | `= DSWY_DEBUG_PROFILE` | 同 `DSWY_RHI_DEBUG_ENABLE`；旧名 `RHI_HOOK_ENABLE` | `include/debug/debug_config.hpp` |
| `DSWY_RHI_DEBUG_REPORT` | 环境变量（退出报告文件路径） | 未设（写 stderr） | 进程启动前设置；旧键 `MYLIB_RHI_DEBUG_REPORT` 兼容 | `include/rhi/debug/debug_exit_report.h` |
| `DSWY_RHI_T15_PROF` | 环境变量（录制成本打点） | 关（仅精确 "1" 开） | 进程启动前设置；规范键已设置时以其为准，仅未设置时回退旧键 `MYLIB_T15_PROF`（精确 "1" 语义一致） | `include/rhi/compute_shader.h`、`include/rhi/directx12/dx12_descriptor_set.h` |
| `DSWY_RHI_DESC_HEAP_POOL` | 环境变量（DX12 共享描述符堆池） | 开（仅精确 "0" 关） | 进程启动前设置；旧键 `MYLIB_RHI_DESC_HEAP_POOL` 兼容 | `include/rhi/directx12/dx12_descriptor_set.h` |
| `DSWY_RHI_DESC_CACHE_LARGE` | 环境变量（描述符缓存容量） | 开（仅精确 "0" 关） | 进程启动前设置；旧键 `MYLIB_RHI_DESC_CACHE_LARGE` 兼容 | `include/rhi/compute_shader.h` |
| `DSWY_RHI_VK_VALIDATION` | 环境变量（Vulkan validation） | 关（debug 构型默认开） | 进程启动前设置；旧键 `MYLIB_RHI_VK_VALIDATION` 兼容 | `include/rhi/vulkan/vk_utils.h` |
| `DSWY_RHI_DX12_LEGACY_PER_BARRIERS` | 环境变量（逐条 UAV 屏障回退） | 关 | 进程启动前设置；旧键 `RHI_DX12_LEGACY_PER_BARRIERS` 兼容 | `include/rhi/directx12/dx12_command.h` |
| `DSWY_RHI_FP16_LEGACY_FP32` / `DSWY_RHI_SM610_LINALG` | 环境变量 | 关 | 进程启动前设置；旧键 `RHI_FP16_LEGACY_FP32` / `RHI_SM610_LINALG` 兼容 | `include/rhi/fp16_env.h`、`include/rhi/sm610_env.h` |
| `DSWY_RHI_AGILITY_SDK` / `DSWY_RHI_DXC_1_10` / `DSWY_RHI_FP16_HAS_DXC` | 编译宏（探测结果） | 由构建/头探测决定 | 旧名 `MYLIB_RHI_*` 在 `include/debug/debug_config.hpp` 别名区双向映射 | `src/rhi/CMakeLists.txt`、`include/rhi/fp16_env.h`、`include/debug/debug_config.hpp` |

兼容映射总表（旧名只在别名区映射，正文不得使用）：

| 旧名 | 规范名 |
|---|---|
| `MYLIB_PERF_TIMELINE` / `MYLIB_PERF_PROFILE` / `MYLIB_PERF_FENCE_STATS` | `DSWY_PERF_TIMELINE` / `DSWY_PERF_PROFILE` / `DSWY_PERF_FENCE_STATS` |
| `RHI_DEBUG_ENABLE` / `RHI_HOOK_ENABLE` | `DSWY_RHI_DEBUG_ENABLE` / `DSWY_RHI_HOOK_ENABLE` |
| `MYLIB_RHI_DEBUG_REPORT` / `MYLIB_T15_PROF` | `DSWY_RHI_DEBUG_REPORT` / `DSWY_RHI_T15_PROF` |
| `MYLIB_RHI_DESC_HEAP_POOL` / `MYLIB_RHI_DESC_CACHE_LARGE` | `DSWY_RHI_DESC_HEAP_POOL` / `DSWY_RHI_DESC_CACHE_LARGE` |
| `MYLIB_RHI_VK_VALIDATION` / `RHI_DX12_LEGACY_PER_BARRIERS` | `DSWY_RHI_VK_VALIDATION` / `DSWY_RHI_DX12_LEGACY_PER_BARRIERS` |
| `RHI_GL_DISPATCH_DEBUG_LOG` / `RHI_GL_FULL_ERROR_CHECK` / `RHI_GL_LEGACY_ALL_BARRIERS` / `RHI_GL_SUBMIT_EXECUTOR` | `DSWY_RHI_GL_*` 同名 |
| `MYLIB_RHI_HAS_OPENGL` / `MYLIB_RHI_HAS_DX12` / `MYLIB_RHI_HAS_VULKAN` / `MYLIB_RHI_WITH_VULKAN` / `MYLIB_RHI_VULKAN_ENABLED` | `DSWY_RHI_*` 同名 |
| `MYLIB_RHI_AGILITY_SDK` / `MYLIB_RHI_DXC_1_10` / `MYLIB_RHI_FP16_HAS_DXC` | `DSWY_RHI_*` 同名 |
| `MYLIB_DEBUG_LAYER` / `MYLIB_V3_PROFILE` / `MYLIB_DEBUG_PROFILE` / `MYLIB_DEBUG_PROFILE_FORCE` / `MYLIB_V3_E2E_PROFILE` | `DSWY_*` 同名 |


## 5 易错点

- 外部 `-DRHI_DEBUG_ENABLE=0/1` 始终是编译期错误（旧名封口，报错文本提示改走 `-DDSWY_DEBUG_LAYER=ON`）；规范名 `-DDSWY_RHI_DEBUG_ENABLE=0/1` 仅在与 `DSWY_DEBUG_PROFILE` 同值时合法，不等值或非 0/1 才报错。旧脚本里的 `-DRHI_DEBUG_ENABLE` 必须删除。
- Debug 构型缺省就是开态（`_DEBUG ⇒ DSWY_V3_PROFILE=1`）：验证「关态」要在 Release 配型且入口 `OFF`，验证「开态差异」要在 Release 配型且入口 `ON`；Debug 下两态同值，测不出差异。
- 目标级私带宏（`COMPILE_DEFS DSWY_V3_PROFILE=1`）已被 C3 禁止并全部移除：探针（`t10_pose_prof`、`train_profile_probe`）与镜像测试（`test_v3_train_profile`）的开态取证必须先配置入口再定向构建，否则拿到的是构型缺省态。
- 环境变量旁路是进程启动时读一次：先设 `DSWY_RHI_GL_*=1`（旧键 `RHI_GL_*` 兼容）再启动进程，运行中改环境变量无效（实例成员可运行期赋值，两者通道不同）。`DSWY_DEBUG_LOG_LEVEL` 在静态初始化期求值；需要运行期切换时显式调用 `refresh_debug_level_from_env()`。
- 入口 `ON` 与手动旋钮 `DSWY_DEBUG_PROFILE_FORCE=0` 同时存在时以入口（外部 -D）为准，强制关被压过：二选一，不要混用。

## 6 分册索引

`include/rhi/debug/` 共 16 个头，15 本分册（`debug_hook.h` 并入 `debug_layer.md`）：

| 分册 | 头文件 | 职责 |
|---|---|---|
| [rhi_debug_config](rhi_debug_config.md) | `rhi_debug_config.h` | 宏层：`DSWY_RHI_DEBUG_ENABLE` 定义点、`debug_level`、`RHI_TRACE` 宏体 |
| [debug_macros](debug_macros.md) | `debug_macros.h` | 兼容壳：只 include 宏层 |
| [debug_layer](debug_layer.md) | `debug_layer.h` + `debug_hook.h` | context 包装钩子槽（`install`/`get_context_wrapper`） |
| [debug_exit_report](debug_exit_report.md) | `debug_exit_report.h` | 退出报告（直接 I/O，不走 message） |
| [debug_device](debug_device.md) | `debug_device.h` | 包装设备 |
| [debug_resource](debug_resource.md) | `debug_resource.h` | 资源泄漏追踪（分配点栈由 T4 补） |
| [resource_viewer](resource_viewer.md) | `resource_viewer.h` | 资源查看器注册表 |
| [buffer_inspector](buffer_inspector.md) | `buffer_inspector.h` | 缓冲区检查 |
| [texture_preview](texture_preview.md) | `texture_preview.h` | 纹理预览 |
| [profiler](profiler.md) | `profiler.h` | 采样器 |
| [statistics](statistics.md) | `statistics.h` | 渲染统计 |
| [frame_history](frame_history.md) | `frame_history.h` | 帧历史 |
| [gpu_timer](gpu_timer.md) | `gpu_timer.h` | GPU 计时 |
| [metrics_timer](metrics_timer.md) | `metrics_timer.h` | 指标计时 |
| [perf_timeline](perf_timeline.md) | `perf_timeline.h` | GPU 时间轴（自洽开关 `DSWY_PERF_TIMELINE`，不整头包裹） |
