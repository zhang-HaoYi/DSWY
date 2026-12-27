# perf_timeline

> 模块文件：`include/rhi/debug/perf_timeline.h`（声明） / 无独立 `.cpp`
> 职责：定义与后端无关的性能时间戳抽象 `perf_timeline`、进程级挂载点与恒不可用实现位。
> 交叉链接：[rhi 分支总览](../README.md) · [rhi_debug_config](rhi_debug_config.md) · [metrics_timer](metrics_timer.md) · [gpu_timer](gpu_timer.md) · `include/rhi/directx12/dx12_perf_timeline.h` · 方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md` §4 / §7.4

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [编译期开关 DSWY_PERF_TIMELINE](#3-编译期开关-dswy_perf_timeline)
4. [刻意不做整头包裹](#4-刻意不做整头包裹)
5. [类型定义](#5-类型定义)
6. [API 参考](#6-api-参考)
7. [最小示例](#7-最小示例)
8. [易错点](#8-易错点)

## 1. 模块定位

`perf_timeline` 是 rhi debug 层的**顶层设施**，给上层（v3 执行器性能调试层）提供一个与后端无关的
时间戳抽象：帧起点/帧终点、成对打点（`begin_mark` / `end_mark`）、批量取回（`collect`）。

真实实现由各后端在自己的 `register_backend()` 里经 `install_perf_timeline()` 幂等挂载到进程级槽位；
**抽象头本身零后端依赖**——只含标准库，绝不把 `windows.h` / `d3d12.h` / GL 头拖进普通 TU。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `perf_timeline` | 设备侧时间戳的总体抽象（后端挂载点） | 后端实现类继承它；上层只经 `get_perf_timeline()` 取用 |
| `timeline_mark` | 单条打点结果（标签 + 毫秒） | 由 `collect()` 追加输出 |
| `unavailable_perf_timeline` | 恒不可用实现位（`available()` 恒 `false`） | GL / VK 当前形态的基类 |
| `detail::perf_timeline_slot()` | 进程级惰性钩子（`std::atomic<perf_timeline*>`） | 缺省 `nullptr` = 未挂载 = 不可用 |

与既有设施的关系（**刻意不相关，避免激活死代码**）：

| 既有设施 | 为什么不复用 |
|---|---|
| [gpu_timer](gpu_timer.md) | GL 专用（`GL_TIME_ELAPSED`、硬依赖 `GL/glew.h`、节点内阻塞取值），与「批量取回、后端无关」契约不同 |
| [metrics_timer](metrics_timer.md) | 纯 CPU 计时（`chrono`），不涉及 GPU 时间轴 |
| `debug/resource_tracker`、`debug/profiler` | 本层既有设施，与本抽象无包含关系 |

## 2. 引入方式与依赖

```cpp
#include <rhi/debug/perf_timeline.h>
```

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../../debug/debug_config.hpp` | 无条件包含；仅预处理器逻辑，是 `DSWY_PERF_TIMELINE` 的唯一派生来源 |
| `#include` | `<atomic>` `<cstdint>` `<vector>` | 仅 `DSWY_PERF_TIMELINE=1` 时拉入 |
| `#include` | 无其它 rhi / AI / 平台头 | **零后端依赖**是硬约束（同 `include/rhi/fp16_env.h` 的写法：公共头零后端依赖 + 惰性钩子 + 缓存位） |

`DSWY_PERF_TIMELINE=0` 时本头只包含 `debug_config.hpp`（预处理器逻辑），不拉重头，接口定义整段消失。

## 3. 编译期开关 DSWY_PERF_TIMELINE

`DSWY_PERF_TIMELINE` 的唯一派生点是 `include/debug/debug_config.hpp`；`perf_timeline.h` 只消费不派生。

| 输入（按优先级） | 结果 |
|---|---|
| 外部已定义 `DSWY_PERF_TIMELINE` | 以外部值为准 |
| 外部已定义旧键 `MYLIB_PERF_TIMELINE` | `DSWY_PERF_TIMELINE = MYLIB_PERF_TIMELINE` |
| 已定义 `DSWY_PERF_PROFILE` 或旧键 `MYLIB_PERF_PROFILE`（存在性语义） | `DSWY_PERF_TIMELINE = 1` |
| 否则 `DSWY_DEBUG_PROFILE` 为真（继承 `DSWY_V3_PROFILE` / `DSWY_DEBUG_LAYER`） | `DSWY_PERF_TIMELINE = 1` |
| 以上都不满足 | `DSWY_PERF_TIMELINE = 0` |

- 派生代码位于 `include/debug/debug_config.hpp`（`#ifndef DSWY_PERF_TIMELINE` 链式判断，然后旧名别名区提供 `MYLIB_PERF_TIMELINE` 与 `DSWY_PERF_TIMELINE` 同值）。
- `perf_timeline.h` 无条件 `#include "../../debug/debug_config.hpp"` 后仅判断 `#if DSWY_PERF_TIMELINE`；不再自行定义，避免包含顺序下的宏重定义或旧键被覆盖。
- cpp 入口处可声明 `DSWY_PERF_PROFILE` + 内部 `#if` 展开，不经 CMake option（避免触碰顶层 CMake 禁区）；旧的 `MYLIB_PERF_TIMELINE` / `MYLIB_PERF_PROFILE` 仍按上表优先级兼容。
- 关闭时**整个接口定义消失**（不是空函数体）：不留符号、不留字符串、不留分支——这是 T1 契约，
  调用方同样必须整段 `#if DSWY_PERF_TIMELINE` 包起来。

## 4. 刻意不做整头包裹

本头**没有** `#if DSWY_RHI_DEBUG_ENABLE` 整头包裹（方案 §7.4，2026-12-01 父裁定把它移出包裹名单）：

| 理由 | 说明 |
|---|---|
| 已有自洽开关 | `DSWY_PERF_TIMELINE` 派生自 T1 的 `DSWY_PERF_PROFILE`，关闭态零成本已由 T1 契约达成，不需要第二层 |
| 被产品真实包含 | `include/rhi/directx12/dx12_perf_timeline.h:55`、`src/rhi/directx12/dx12_backend_register.cpp`、`src/AI/neural_network/v3/run/profile_layer.cpp:33` |
| 叠加会打残后端实现 | 若再套 `DSWY_RHI_DEBUG_ENABLE`，在 `DSWY_PERF_TIMELINE=1 && DSWY_RHI_DEBUG_ENABLE=0` 组合（如 Release + 显式 `-DDSWY_PERF_PROFILE`）下，`dx12_perf_timeline.h` 的 `#if DSWY_PERF_TIMELINE` 段引用不到 `rhi::debug::perf_timeline` ⇒ **C2039**，破坏 T1 契约 |
| C3 由自身开关保证 | 关闭态（`DSWY_PERF_TIMELINE=0`）类型/符号/字符串同样全消失，不叠加第二层 |

编译矩阵佐证（R1b 质量轮 56 次编译之一）：`perf_timeline` 头在 `DSWY_RHI_DEBUG_ENABLE=0` 与 `=1` 两态下
obj **逐字节相同**（Release 659/659、Debug 1994/1994）——正是「不受 `DSWY_RHI_DEBUG_ENABLE` 影响」的直接证据。

## 5. 类型定义

### `struct timeline_mark`

| 字段 | 类型 | 说明 |
|---|---|---|
| `label` | `const char*` | 调用方保活的标签指针（实现只存指针，**不复制字符串**） |
| `ms` | `double` | GPU 时间轴上的区间耗时（毫秒） |

### `class perf_timeline`

设备侧时间戳总体抽象，全部成员函数为纯虚（除析构）。

| 成员 | 说明 |
|---|---|
| `k_invalid_slot` | `static constexpr std::uint32_t = 0xFFFFFFFFu`，`begin_mark()` 失败返回值 |

### `class unavailable_perf_timeline : public perf_timeline`

恒不可用实现位。用途一：无时间戳后端的实现位（GL/VK 当前形态——留挂载点、报不可用、**不伪造数据**）；
用途二：未知/占位后端（`backend_name` 缺省 `"none"`）。

### `class gl_perf_timeline` / `class vk_perf_timeline`

`final` 派生自 `unavailable_perf_timeline`，`backend_name` 分别为 `"gl"` / `"vk"`。
放抽象头内而非各后端目录：两后端当前都只提供「报不可用」的行为，不需要后端私有头/资源，
放在此处可保证它们参与编译，且不把 GL/glew/vulkan 头拖进任何包含了抽象头的 TU。

## 6. API 参考

### 6.1 抽象接口（`perf_timeline`，全部 `noexcept`）

| API | 参数 | 返回 | 语义契约 |
|---|---|---|---|
| `available()` | 无 | `bool` | `false` ⇒ 本后端无时间戳，调用方应整段跳过，**不得报数** |
| `backend_name()` | 无 | `const char*` | `"dx12"` / `"gl"` / `"vk"` / `"none"` |
| `begin_frame()` | 无 | `bool` | 帧起点；`false` ⇒ 本帧不打点（不要继续 `begin_mark`） |
| `begin_mark(label)` | `const char*` | `std::uint32_t` | 返回 slot 索引；失败返回 `k_invalid_slot` |
| `end_mark(slot)` | `std::uint32_t` | `void` | 关闭该 slot（未配对成功的 slot 在 `collect` 中被跳过） |
| `end_frame()` | 无 | `bool` | 帧终点，**不取回**（不阻塞） |
| `collect(out)` | `std::vector<timeline_mark>&` | `void` | 帧末调用一次，批量取回本帧各 mark；**唯一允许阻塞的点** |
| `reset()` | 无 | `void` | 清空本帧账本（不销毁后端资源） |

### 6.2 进程级挂载点

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `get_perf_timeline()` | 无 | `perf_timeline*` | 取当前挂载的实现；缺省 `nullptr` = 未挂载 = 不可用 |
| `install_perf_timeline(tl)` | `perf_timeline*` | `void` | 由后端 `register_backend()` 幂等调用（重复覆盖为同一实现，无副作用） |

存储用函数内 `static std::atomic<perf_timeline*>`：inline 函数内的 static 局部量在全程序唯一（ODR 保证），
无需新增 `.cpp`、无需 `dswy_rhi` 源列表变更。

### 6.3 稳定单例访问

| API | 返回 | 说明 |
|---|---|---|
| `gl_perf_timeline_instance()` | `gl_perf_timeline&` | 供后端 `register_backend()` 接线与测试取用；`available()` 恒 `false` |
| `vk_perf_timeline_instance()` | `vk_perf_timeline&` | 同上 |

## 7. 最小示例

```cpp
// 可编译的最小示例：只读挂载点，不依赖任何后端。
#include <rhi/debug/perf_timeline.h>
#include <cstdio>

int main() {
#if DSWY_PERF_TIMELINE
    rhi::debug::perf_timeline* tl = rhi::debug::get_perf_timeline();
    if (tl == nullptr) {
        std::printf("perf_timeline: not installed (treated as unavailable)\n");
        return 0;
    }
    if (!tl->available()) {
        std::printf("perf_timeline: backend=%s available=false\n", tl->backend_name());
        return 0;
    }
    std::printf("perf_timeline: backend=%s\n", tl->backend_name());
#else
    std::printf("perf_timeline: compiled out (DSWY_PERF_TIMELINE=0)\n");
#endif
    return 0;
}
```

预期输出（三种典型构型，均无 GPU 参与）：

```text
# 缺省构型（未定义 DSWY_PERF_PROFILE、未挂载任何后端）
perf_timeline: compiled out (DSWY_PERF_TIMELINE=0)

# -DDSWY_PERF_PROFILE 且进程级槽位仍为 null（GL/VK 当前形态）
perf_timeline: not installed (treated as unavailable)

# -DDSWY_PERF_PROFILE 且已 install_perf_timeline(&gl_perf_timeline_instance())
perf_timeline: backend=gl available=false
```

## 8. 易错点

> **不要给本头加 `#if DSWY_RHI_DEBUG_ENABLE` 整头包裹。** 叠加后在 `DSWY_PERF_TIMELINE=1 && DSWY_RHI_DEBUG_ENABLE=0`
> 组合下 `dx12_perf_timeline.h` 的 `#if DSWY_PERF_TIMELINE` 段引用不到 `rhi::debug::perf_timeline` ⇒ C2039。

> **`label` 指针由调用方保活。** 实现只存指针、不复制字符串；传临时 `std::string::c_str()` 会在 `collect()`
> 之前悬空。

> **`collect()` 是唯一允许阻塞的点。** `end_frame()` 明确「不取回」，在节点内调用 `collect()` 会把
> GPU 等待摊到每个节点上，等价于退回 `gpu_timer` 的节点内阻塞形态。

> **未挂载 ≠ 可用。** `get_perf_timeline()` 返回 `nullptr` 时调用方必须整段跳过，**不得报数**；
> 这与「误报可用」严格不同（不会伪造数据）。

> **关闭态调用方也要整段 `#if DSWY_PERF_TIMELINE`。** 关闭时整个接口定义消失（不是空函数体），
> 不门控直接调用是编译错误，不是零成本。

> **`gl_perf_timeline` / `vk_perf_timeline` 当前恒不可用。** 后端具备真实 query 能力时的接线步骤：
> ① 重写实现（GL: `GL_TIME_ELAPSED` 同步取值需改批量异步 fence 形态）；
> ② 在 `opengl::register_backend()` / `vulkan::register_backend()` 里调用
> `install_perf_timeline(&gl_perf_timeline_instance())`。

## 待确认清单

- 两后端（GL/VK）真实时间戳接线未做，当前只提供「报不可用」实现位（方案 §4 未要求本轮落地）。
- `dx12_perf_timeline` 的真实实现见 `include/rhi/directx12/dx12_perf_timeline.h`（该头暂无独立手册页，属存量缺口）。
