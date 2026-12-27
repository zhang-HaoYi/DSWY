# rhi_hook

> 模块文件：`include/rhi/hook/rhi_hook.h`（公共入口） / `include/rhi/hook/rhi_hook_types.h`（数据形态） / `include/rhi/hook/rhi_hook_config.h`（编译开关） / `include/rhi/hook/dx12_present_hook.h`、`include/rhi/hook/gl_present_hook.h`（平台专属，受 `#if` 门控）；实现 `src/rhi/hook/rhi_hook.cpp`、`src/rhi/hook/rhi_hook_dx12.cpp`、`src/rhi/hook/rhi_hook_gl.cpp`
> 职责：rhi 侧图形 API present 抓帧钩子——原子槽（默认透明、显式安装）、DX12 present 前 CopyTextureRegion → READBACK → Map 抓原始像素、GL `glReadPixels`、VK 接口预留软失败；输出原始像素字节 + 宽高 + `backend_type` + 帧号；不依赖 CV / OpenCV。
> 交叉链接：[rhi 分支总览](../README.md) · [types](../types.md)（`backend_type`） · [context](../context.md) · [backend_registry](../backend_registry.md) · [dx12_context](../directx12/dx12_context.md) · [dx12_texture_staging](../directx12/dx12_texture_staging.md) · [gl_context](../opengl/gl_context.md) · 方案 `docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md` §6 T2
> 测试：[tests/rhi/hook/test_rhi_hook.cpp](../../../tests/rhi/hook/test_rhi_hook.cpp)

## 目录

1. [模块定位与设计纪律](#1-模块定位与设计纪律)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型与 API 参考](#3-类型与-api-参考)
4. [抓帧路径](#4-抓帧路径)
5. [缓冲所有权与运行时依赖](#5-缓冲所有权与运行时依赖)
6. [编译期门控（DSWY_RHI_HOOK_ENABLE）](#6-编译期门控rhi_hook_enable)
7. [最小开始](#7-最小开始)
8. [测试清单](#8-测试清单)
9. [易错点](#9-易错点)

## 1. 模块定位与设计纪律

`rhi::hook` 是「接在 rhi 既有 present 路径上的钩子槽」，不是平行抽象。方案 C16 与用户裁定（Q5、新增依赖 3）要求代码风格与对现有功能的引用融入现有 rhi。

| 纪律 | 落地 | 复用的现有 rhi 资产 |
|---|---|---|
| 默认透明、显式安装 | 未安装时抓帧入口返回 `unsupported`，对现有 present 行为零影响 | `rhi::debug::context_wrap_slot`（[debug_hook.h](../../../include/rhi/debug/debug_hook.h)）、`rhi::context_provider_slot`（[context.h](../../../include/rhi/context.h)）的原子槽范式 |
| 原子快照槽 | `std::atomic<std::shared_ptr<const present_hook>>`，inline 函数局部静态 = 全进程唯一 | `context_provider_slot` / `set_context_provider` 同款手法 |
| 复用抽象，不另立 | 后端类型、上下文、设备、交换链全用现有类型 | `rhi::backend_type`（[types.h](../../../include/rhi/types.h)）、`rhi::context` / `context_factory`、`rhi::device`（[device.h](../../../include/rhi/device.h)）、`rhi::swapchain`（[resources.h](../../../include/rhi/resources.h)）、`backend_registry` |
| 依赖单向 | rhi 不依赖 CV / OpenCV | CMake 依赖只含 `rhi` 与 runtime 三库 |
| 命名空间 | `rhi::hook`（两级嵌套，rhi 主分支全小写） | STANDARDS §1.2 / §1.3 |

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/hook/rhi_hook.h>
```

头文件依赖（公共面只包含标准库 + rhi 中立头，不引后端 SDK）：

| 头 | 用途 | 是否受门控 |
|---|---|---|
| `rhi_hook_config.h` | 编译开关 `DSWY_RHI_HOOK_ENABLE`（派生自中立头 `debug/debug_config.hpp`） | 永远编译 |
| `rhi_hook_types.h` | `frame_capture` / `capture_status`（含 `backend_type`，不引 SDK） | 永远编译（数据形态） |
| `rhi_hook.h` | 原子槽 API + 统一入口；关闭态整头为空 | 整头 `#if DSWY_RHI_HOOK_ENABLE` |
| `dx12_present_hook.h` / `gl_present_hook.h` | 平台抓帧函数声明 | 整头 `#if` + 平台/后端门控 |

依赖目标：

| 目标 | 作用 | 来源 |
|---|---|---|
| `dswy_rhi_hook` | 本模块（独立 STATIC 库） | `src/rhi/hook/CMakeLists.txt`，`dswy_add_library(NAME rhi_hook ...)` |
| `dswy_rhi` | 复用 backend_type/context/device/swapchain/backend_registry | `DEPENDS rhi` |
| `dswy_runtime` / `dswy_runtime_memory` / `dswy_runtime_registry` | 线程池（守卫）、MemoryToken + BufferPool、registry（依赖显式声明） | `DEPENDS runtime runtime_memory runtime_registry` |

平台实现需要真实设备时由宿主链接对应后端库（`dswy_rhi_dx12` / `dswy_rhi_opengl`），与 rhi 其余部分「符号声明在头、实现随库、最终 exe 解析」的补链纪律一致。

## 3. 类型与 API 参考

### 3.1 数据形态（`rhi_hook_types.h`）

| 类型 | 字段 / 取值 | 说明 |
|---|---|---|
| `capture_status` | `ok` / `unsupported` / `failed` | `unsupported` 统一表达「无上下文 / 后端未实现 / 无 GPU 设备」 |
| `frame_capture` | `pixels`、`width`、`height`、`backend`、`frame_number`、`status` | 原始像素字节（后端原生布局，逐行紧密）+ 宽高 + `backend_type` + 帧号 + 结果码；本层不做颜色空间转换 |

### 3.2 原子槽 API（`rhi_hook.h`，全部 inline，仅启用态存在）

| API | 签名要点 | 语义 |
|---|---|---|
| `present_hook` | `std::function<frame_capture(context*, uint64_t)>` | 抓帧钩子函数形态 |
| `present_hook_slot()` | `std::atomic<std::shared_ptr<const present_hook>>&` | 进程唯一槽（inline 函数局部静态） |
| `install_present_hook(fn)` | 传空函数 = 卸载 | 线程安全原子换槽，release 写 |
| `get_present_hook()` | `std::shared_ptr<const present_hook>` | 快照读（acquire），调用方持强引用直至用完 |
| `is_present_hook_installed()` | `bool` | 是否已安装（快照语义） |
| `capture_present_frame(ctx, frame_number)` | `frame_capture` | 统一入口：未安装 → `unsupported`（零影响）；已安装 → 转发钩子 |
| `install_default_hook(backend_type)` | `bool` | 依 `backend_registry` 探测后为 DX12/GL 安装默认钩子；未注册/未实现 → `false` 软失败，槽位不变 |

### 3.3 平台抓帧函数（声明在平台头，实现在 `src/rhi/hook/`）

| 函数 | 后端 | 失败语义 |
|---|---|---|
| `capture_frame_dx12(ctx, frame_number)` | `directx12::dx12_context`（dynamic_cast） | 非 DX12 上下文 / 无设备 → `unsupported`；底层调用失败 → `failed` |
| `capture_frame_gl(ctx, frame_number)` | `opengl::gl_context`（dynamic_cast） | 非 GL 上下文 / 无窗口 → `unsupported`；`glReadPixels` 出错 → `failed` |
| Vulkan | 无平台头，`install_default_hook` 走 `false` 软失败 | swapchain 未实现，不抓帧 |

## 4. 抓帧路径

### 4.1 DX12（present 前）

参考 `include/rhi/directx12/dx12_texture_staging.h` 的 `download_from_gpu` 与 `dx12_context.h` 的 `present` / `readback_pixel_debug`。

| 步骤 | 操作 | 防护 |
|---|---|---|
| ① 识别 | `dynamic_cast<dx12_context*>`，取 `get_dx12_device` / `get_command_queue` / `get_current_render_target` | 空指针即 `unsupported` |
| ② 求 footprint | `GetCopyableFootprints` 得 `D3D12_PLACED_SUBRESOURCE_FOOTPRINT` 的对齐行距与总字节数 | 行距/总字节为 0 即软失败 |
| ③ 屏障 | `PRESENT`（跟踪态）→ `COPY_SOURCE`，提交后 `COPY_SOURCE` → 跟踪态 | 成对转换，`set_backbuffer_state` 写回原跟踪态，不改渲染语义 |
| ④ 复制 | 一次性命令列表 `CopyTextureRegion` 到 READBACK 堆，`ExecuteCommandLists` + `wait_for_gpu` | 失败即 `failed`，不抛异常 |
| ⑤ 读回 | `Map` → 逐行 `memcpy`（跨过对齐 padding）→ `Unmap` | 拷入自有 `vector`，无裸指针跨线程逃逸 |

### 4.2 GL（present 前）

参考 `gl_context.h` 的 `make_current_on_thread` 与 `gl_device.h` 的 `gl_swapchain_texture::readback_pixels`。

| 步骤 | 操作 | 防护 |
|---|---|---|
| ① 识别 | `dynamic_cast<gl_context*>` + `is_valid` | 非 GL / 无效上下文即 `unsupported` |
| ② 绑上下文 | `make_current_on_thread()`（GL 线程亲和） | 绑定失败即 `unsupported`；不自行 `glewInit` |
| ③ 取尺寸 | `glGetIntegerv(GL_VIEWPORT)` | 宽高为 0 即软失败 |
| ④ 读回 | `glReadPixels(..., GL_RGBA, GL_UNSIGNED_BYTE, lease.data())` + `glGetError` 检查 | 出错即 `failed`，不改当前帧缓冲绑定 |

## 5. 缓冲所有权与运行时依赖

runtime 是本库基础全局依赖，但本层只做「租借 + 拷贝 + 归还」，不自行 `init` / `shut_down` 线程池、不提交异步任务（同步抓帧在 present 调用点完成，异步分发留给上层联合库）。

| 设施 | 用途 | 纪律 |
|---|---|---|
| `runtime::memory::MemoryToken` | 帧缓冲预算（`rhi_hook_frame` 令牌） | inline 函数局部静态，进程唯一 |
| `runtime::memory::BufferPool` | 固定块租借（1080p RGBA8 块） | `get_buffer` / `release_buffer` 成对；超限降级令牌直分配 |
| `frame_buffer_lease`（内部） | RAII 租借句柄 | 析构即归还；裸指针只在租借期内有效，产出立刻拷入 `frame_capture::pixels` |

## 6. 编译期门控（DSWY_RHI_HOOK_ENABLE）

沿用 rhi debug 层编译期纪律（`include/rhi/debug/rhi_debug_config.h`）：

| 项 | 值 |
|---|---|
| 开关定义 | `DSWY_RHI_HOOK_ENABLE == DSWY_DEBUG_PROFILE`（取自中立头 `debug/debug_config.hpp`，缺省 `_DEBUG ? 1 : 0`） |
| 外部覆盖 | 禁止 `#define DSWY_RHI_HOOK_ENABLE`，命令行 `-D` 直接编译期 `#error`，须走 `-DDSWY_DEBUG_LAYER=ON` |
| 关闭态 | `rhi_hook.h` 整头为空，不产生槽、符号、串联依赖；平台 TU 整段 `#if` 掉 |
| 平台头门控 | DX12 头 `#if DSWY_RHI_HOOK_ENABLE && (WIN32)`；GL 头 `#if DSWY_RHI_HOOK_ENABLE && DSWY_RHI_HAS_OPENGL` |

## 7. 最小开始

```cpp
#include <rhi/hook/rhi_hook.h>
#include <cstdio>

int main() {
    // 默认未安装：查询为空，对 present 零影响。
    std::printf("installed=%d\n", rhi::hook::is_present_hook_installed() ? 1 : 0);

    // 显式安装一个钩子（示例：回显帧号，无 GPU 依赖）。
    rhi::hook::install_present_hook([](rhi::context*, uint64_t n) {
        rhi::hook::frame_capture out;
        out.status = rhi::hook::capture_status::ok;
        out.frame_number = n;
        return out;
    });

    // 抓帧：无上下文时走软失败；安装后由钩子决定输出。
    auto frame = rhi::hook::capture_present_frame(nullptr, 1);
    std::printf("status=%d frame=%llu\n", static_cast<int>(frame.status),
                static_cast<unsigned long long>(frame.frame_number));

    rhi::hook::install_present_hook(rhi::hook::present_hook{}); // 卸载
    return 0;
}
```

预期输出（Debug 构型，`DSWY_RHI_HOOK_ENABLE=1`；Release 构型钩子 API 不存在，需 `#if DSWY_RHI_HOOK_ENABLE` 包裹上述调用）：

```text
installed=0
status=0 frame=1
```

其中 `status=0` 为 `capture_status::ok`（枚举顺序：`ok=0`、`unsupported=1`、`failed=2`；示例钩子返回 `ok`，帧号 1 为回显值）。

构建与链接：

```cmake
# 本模块作为独立库，依赖已显式声明
target_link_libraries(your_app PRIVATE dswy_rhi_hook)
```

## 8. 测试清单

| 测试文件 | 覆盖 | 门禁 |
|---|---|---|
| [tests/rhi/hook/test_rhi_hook.cpp](../../../tests/rhi/hook/test_rhi_hook.cpp) | 默认槽空、安装/卸载换槽、backend_type 映射、软失败、缓冲所有权 | 纯 rhi + rhi_hook + debug_test，无真实 GPU；两态都编得过 |

## 9. 易错点

- 关闭态（Release）`rhi_hook.h` 整头为空，任何钩子 API 调用都必须用 `#if DSWY_RHI_HOOK_ENABLE` 包裹，否则编译期找不到符号。
- `install_default_hook` 依 `backend_registry` 判断注册情况；未链接对应后端库时返回 `false`（软失败），不会安装钩子。
- `capture_present_frame` 的 `ctx` 可为空，未安装钩子时安全返回 `unsupported`；不要假设返回值一定有像素。
- DX12 抓帧的回缓冲状态必须成对还原（`PRESENT → COPY_SOURCE → PRESENT`），状态处理不当会影响渲染；默认不安装钩子是安全底线。
- `frame_buffer_lease` 的裸指针只在租借期内有效，务必在析构前拷入 `frame_capture::pixels`，不要跨线程持有。
- 枚举 `backend_type` / `capture_status` 是 `enum class`，用 `debug::test` 的 `DEBUG_EXPECT_EQ` 比较前须 `static_cast<int>`，否则触发 C2679。
- 本模块不依赖 CV / OpenCV，像素为后端原生布局；转 `cv::Mat` / BGR 转换是上层联合库（T3）职责。
