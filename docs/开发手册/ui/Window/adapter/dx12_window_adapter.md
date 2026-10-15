# dx12_window_adapter 模块手册

> 模块文件：include/UI/Window/adapter/dx12_window_adapter.h
> 职责：在 Windows 上把窗口接入 DX12 的 RHI 上下文，走 RHI-only 渲染路径
> 交叉链接：[ui_window_adapter.md §4](ui_window_adapter.md)、[opengl_window_adapter.md §5](opengl_window_adapter.md)、[../backend/rhi](../backend/rhi)

dx12_window_adapter 是 DirectX 12 后端的窗口接入件，整份文件用 #ifdef _WIN32 包裹。Windows 分支创建 dx12_context 与 RHI 设备并注入 rhi_ui_context，注释称其为"RHI-only 模式"，渲染器不再触碰任何 GL 调用。非 Windows 分支提供一个全空转的桩类。

> ⚠️ 使用前须知：shutdown 不处理 m_owns_window，owns_window 为 true 时窗口也不会被删除；begin_3d_scene 与 end_3d_scene 只打日志不做状态切换；非 Windows 桩分支引用 win::window 与 print/MES 却未包含对应头文件，脱离上下文单独包含会编译失败。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

DX12 窗口没有 GL 上下文，早期实现走"无 device 的直接 GL 渲染器"导致访问违例。本适配器（注释称关键修复）改为创建 dx12_device 并注入 UI 上下文，渲染器进入 RHI-only 模式，原生 HLSL、按后端分派。它同时承担窗口语义声明（SDL 窗口走 SDL 语义，否则 HWND）、字体设备注入与 DX12 的 present 与 resize。

## 2 引入方式与依赖

Windows 分支包含 ui_window_adapter.h、../backend/rhi/rhi_ui_context.h、../core/font_manager.h、rhi/directx12 的 dx12_context 与 dx12_device、rhi/active_device.h、rhi/sdl2/window.h、rhi/window/rhi_utils.h，以及 memory、functional。日志经 print(MES::...) 输出。非 Windows 分支只包含 ui_window_adapter.h 与 memory。

## 3 类型定义

类 dx12_window_adapter，基类 ui_window_adapter_base<win::window>。Windows 分支私有成员：

| 成员 | 说明 |
|------|------|
| `rhi::directx12::dx12_context* m_dx12_context` | 适配器 new 与 delete。 |
| `std::unique_ptr<rhi::device> m_rhi_device` | DX12 RHI 设备，适配器持有并注入上下文。 |
| `rhi_ui_context* m_rhi_ui_context` | RHI 专有接口裸指针，所有权在基类。 |
| `color m_clear_color` | 清屏色，取自 config。 |

便捷函数 create_dx12_adapter(win::window*, bool owns_window = false) 两分支均有。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `bool initialize(const ui_window_adapter_config& = {})` | Windows：建 DX12 上下文与 RHI 设备并注入 UI 上下文；非 Windows：打印错误返回 false。 |
| `void shutdown()` | Windows：释放上下文、设备、DX12 上下文；非 Windows：空。 |
| `void begin_frame()` / `end_frame()` | UI 帧起止。 |
| `void render_ui()` | UI present 后再调 m_dx12_context->present()。 |
| `void on_resize(int, int)` | UI set_size 加 DX12 resize。 |
| `rhi::directx12::dx12_context* get_dx12_context() const` | 取 DX12 上下文（仅 Windows 分支）。 |
| `void begin_3d_scene()` / `end_3d_scene()` | 仅打印开始与结束日志。 |
| `void render_ui_overlay()` | renderer reset_stats 加 begin_batch。 |
| `void finish_ui_overlay()` | UI end_frame 加 present。 |

## 5 行为详解

initialize 流程（Windows）：new dx12_context；从 m_window->get_native_window_handle() 取 HWND（失败打印并清理）；initialize_with_window(hwnd, width, height)；get_device() 可能抛异常，用 try/catch 捕获并干净失败。拿到设备后 rhi::set_active_device(...) 设为全局活跃设备，创建 rhi_ui_context 存基类 unique_ptr 并留裸指针，set_rhi_device 注入。

窗口语义与 OpenGL 适配器一致：m_window 能 dynamic_cast 成 sdl2::window 时 set_external_sdl_semantics(true) 并 initialize_from_native(SDL_Window*, nullptr)；否则直接传原生句柄（不声明 SDL 语义，SDL 分支安全空转）。初始化失败的处理是干净失败不崩溃（注释标注里程碑 B），打印"DX12 出图链路未接通或着色器编译失败"，回滚活跃设备、设备、DX12 上下文。

成功后补 set_size、set_title、set_vsync、set_clear_color，并 font_manager::instance().set_device(...) 注入设备（与另两个适配器一致，缺失则控件文字退化成占位方块）。日志打印"初始化成功（RHI-only 模式）"。

render_ui 做两次呈现：ui_context->present() 提交 UI 命令，m_dx12_context->present() 上屏。3D 接口是占位：begin_3d_scene 与 end_3d_scene 只打日志，没有深度状态管理，需要 3D 叠加得自己调 DX12 的管线状态。

shutdown 顺序：reset UI 上下文、清裸指针、set_active_device(nullptr)、reset 设备、shutdown 并 delete dx12_context。与基类和 OpenGL 适配器不同，这里没有 delete m_window 的分支，owns_window 为 true 时窗口也不会被适配器删除，调用方需自行管理窗口生命周期。

非 Windows 分支是桩类：initialize 打印"DirectX 12仅在Windows平台可用"返回 false，其余方法空转。该分支使用 win::window 与 print(MES::...) 但只包含 ui_window_adapter.h 与 memory，两者需要由包含方先行提供，单独包含本头文件时缺声明。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例在 Windows 上初始化 DX12 适配器并跑帧循环。示例未编译运行。

```cpp
#include "UI/Window/adapter/dx12_window_adapter.h"

int main() {
#ifdef _WIN32
    auto* window = new win::window();           // 实际构造参数依窗口库
    auto adapter = create_dx12_adapter(window, /*owns_window=*/false);

    ui_window_adapter_config cfg;
    cfg.clear_color = ui::color(25, 25, 25, 255);
    if (!adapter->initialize(cfg)) return 1;

    while (true) {
        adapter->begin_frame();
        // UI 绘制命令
        adapter->end_frame();
        adapter->render_ui();
    }

    adapter->shutdown();
    delete window;                              // 适配器不代删，手动收尾
#endif
    return 0;
}
```

## 8 常见问题

**owns_window 传 true 窗口还是泄漏？** dx12_window_adapter::shutdown 没有删除窗口的分支，与基类语义不同。请在适配器销毁后自行 delete 窗口。

**begin_3d_scene 里想做深度测试？** 该接口只打日志。DX12 的管线状态需要在自己的渲染代码里设置。

**非 Windows 编译报 win::window 未定义？** 桩分支只包含 ui_window_adapter.h 与 memory。先包含定义 win::window 的窗口头（如 rhi/sdl2/window.h）与 message/print.hpp，或整体只在 Windows 使用该适配器。

**初始化失败日志提示出图链路未接通？** 里程碑 B 的干净失败路径：DX12 出图链路或着色器编译没打通时 initialize 返回 false，资源已回滚。检查 dx12_context 的初始化与 HLSL 着色器编译。
