# opengl_window_adapter 模块手册

> 模块文件：include/UI/Window/adapter/opengl_window_adapter.h
> 职责：把通用窗口接入 RHI 的 OpenGL 上下文与 rhi_ui_context，提供 2D UI 与 3D 场景共存的帧流程
> 交叉链接：[ui_window_adapter.md §4](ui_window_adapter.md)、[../backend/rhi](../backend/rhi)、[../core/font_manager.md §4](../core/font_manager.md)

opengl_window_adapter 基于模板基类（窗口类型 win::window），负责创建 gl_context、以"外部窗口语义"初始化 rhi_ui_context，并处理清屏、缓冲区交换、深度测试开关这些 GL 细节。头内注释记录了三处关键修复，都是踩过坑后的约束。

> ⚠️ 使用前须知：enable_depth_test 为 true 时 begin_frame 反而关闭深度测试、render_ui 末尾再打开，语义是"帧内保持 UI 无深度"；config 的 share_context 与 enable_blending 未被读取；initialize 会全局改写 font_manager 的 device。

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

RHI 的 GL 路径需要一个把窗口、GL 上下文、UI 上下文串起来的角色。opengl_window_adapter 就是这个角色：从 win::window 拿句柄建 gl_context，创建 rhi_ui_context 做 UI 渲染，帧循环里负责 make_current、清屏、present、swap_buffers、done_current，另给 3D 场景留了 begin_3d_scene 与 end_3d_scene 的深度测试接口。

## 2 引入方式与依赖

```cpp
#include "UI/Window/adapter/opengl_window_adapter.h"
```

包含 ui_window_adapter.h、../backend/rhi/rhi_ui_context.h、../core/font_manager.h、rhi/opengl 的 gl_context 与 gl_device、rhi/sdl2/window.h、rhi/window/rhi_utils.h、message/print.hpp，以及 GL/glew.h、memory、functional。需要链接 GLEW 与 OpenGL。

## 3 类型定义

类 opengl_window_adapter，继承 ui_window_adapter_base<win::window>。私有成员：

| 成员 | 说明 |
|------|------|
| `rhi::opengl::gl_context* m_gl_context` | 由适配器 new 与 delete，非智能指针。 |
| `rhi_ui_context* m_rhi_ui_context` | RHI 专有接口用裸指针，所有权在基类 m_ui_context。 |
| `color m_clear_color` | 每帧清屏色，取自 config.clear_color。 |

另有便捷函数 `create_opengl_adapter(win::window*, bool owns_window = false)` 与静态工厂 create。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `bool initialize(const ui_window_adapter_config& = {})` | 建 GL 上下文与 UI 上下文，注入 font_manager 设备。 |
| `void shutdown()` | 释放 UI 上下文、GL 上下文，owns_window 时删除窗口。 |
| `void begin_frame()` | make_current，按需关深度测试，清屏，UI begin_frame。 |
| `void end_frame()` | UI end_frame。 |
| `void render_ui()` | UI present，然后 m_window->swap_buffers() 上屏，恢复深度测试，done_current。 |
| `void on_resize(int, int)` | 转发给 ui_context->set_size（新尺寸写入 UI 上下文，渲染器投影同源更新）。 |
| `int get_width() const / int get_height() const` | **优先返回 UI 上下文尺寸**（resize 链路更新的值），上下文未就绪时回退原生窗口缓存。修复轮 2 · T4⑤ 根因：rhi 路径下原生 sdl2::window 的 w/h 只由其自身 dispatcher 回调更新，而 window_manager 自己泵事件、从不调用 sdl2::window::process_events()，基类口径恒为初始值（实测 1280x800 恒定），导致五区布局用旧尺寸、UI 不随窗口重排。 |
| `rhi::opengl::gl_context* get_gl_context() const` | 取 GL 上下文。 |
| `void begin_3d_scene()` | make_current，开深度测试（GL_LESS）。 |
| `void end_3d_scene()` | 关深度测试。 |
| `void render_ui_overlay()` | 关深度测试、开标准 alpha 混合，renderer reset_stats 并 begin_batch。 |
| `void finish_ui_overlay()` | UI end_frame 加 present。 |

## 5 行为详解

initialize 的步骤：校验 m_window；new gl_context 并用 rhi::window_attachment::from_window 初始化（失败即清理返回 false）；创建 rhi_ui_context 存入基类 unique_ptr 并另留裸指针；从窗口取宽高标题填 ui_config。

窗口语义分支是注释里的关键修复①：m_window 能 dynamic_cast 成 sdl2::window 时，调 set_external_sdl_semantics(true) 并 initialize_from_native(SDL_Window*、GL 上下文)，让 get_native_window_id() 返回真实 SDL windowID，事件路由与缓冲区交换才正常；否则退回自建语义的 initialize(ui_cfg)，没有事件路由增强。initialize_from_native 不收尺寸与标题，之后用 set_size、set_title、set_vsync、set_clear_color 补齐。

随后 font_manager::instance().set_device(...) 注入设备。这是全局副作用：注释说明缺失它会导致控件 get_font 恒为 nullptr、文字退化成占位方块。

begin_frame 里 enable_depth_test 为 true 时执行 glDisable(GL_DEPTH_TEST)，render_ui 末尾再 glEnable。语义是 UI 帧期间不让深度测试干扰 2D 绘制，帧后恢复。清屏（关键修复②）由适配器负责：外部窗口模式下 rhi_ui_context::begin_frame 不 clear，这里用 glClearColor 加 glClear 补上，否则后缓冲残留脏内容。

render_ui（关键修复③）里 ui_context->present() 只提交命令不交换缓冲，必须再调 m_window->swap_buffers()（SDL_GL_SwapWindow）画面才上屏。这是"黑屏一闪即退出"问题的根因记录。

**窗口 resize 链路（修复轮 2 · T4⑤）**：OS 窗口尺寸变化 → window_manager 泵出 `SDL_WINDOWEVENT_RESIZED/SIZE_CHANGED` → `sdl2_event_converter` 转 `window_resize` 事件 → `window_context::drain_events` → `window_context::on_resize(w,h)` → ①本适配器 `on_resize` → `ui_context::set_size`（UI 上下文尺寸与渲染器投影更新）②`scene::on_resize`（stretch 控件重排）。**`get_width()/get_height()` 因此以 UI 上下文尺寸为准**；应用侧每帧用 `adapter()->get_width()` 驱动的布局（如 Robot Control 五区 `layout(w,h)`）随 resize 生效。实测 `--resize-test`：`[resize] adapter=1600x900 ui_ctx=1600x900 scene=1600x900 center_view=(230,106,1050,768)`、缩小到 1000x640 后 `grid=(686,78,308x532) center=(230,106,450x508)`（修复前 adapter 恒 1280x800、五区不动）。

3D 与 UI 叠加的推荐顺序：begin_frame 后 begin_3d_scene 画 3D，end_3d_scene，render_ui_overlay 画 UI，最后 finish_ui_overlay（end_frame 加 present）。注意 render_ui_overlay 只做状态设置与 begin_batch，UI 命令要自己发；finish_ui_overlay 不 swap_buffers，整帧的上屏仍走 render_ui 或外部显式交换。

shutdown 的顺序：reset UI 上下文、清裸指针、shutdown 并 delete gl_context、owns_window 为 true 时 delete 窗口（注释与基类语义对齐：demo 等外部 RAII 持有方传 false 不受影响）。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例跑一个 3D 加 UI 叠加帧。示例未编译运行。

```cpp
#include "UI/Window/adapter/opengl_window_adapter.h"

int main() {
    auto* window = new win::window();           // 实际构造参数依窗口库
    auto adapter = create_opengl_adapter(window, /*owns_window=*/true);

    ui_window_adapter_config cfg;
    cfg.enable_vsync = true;
    cfg.clear_color = ui::color(25, 25, 25, 255);
    if (!adapter->initialize(cfg)) return 1;

    while (true) {
        adapter->begin_frame();

        adapter->begin_3d_scene();
        // 3D 绘制
        adapter->end_3d_scene();

        adapter->render_ui_overlay();
        auto* renderer = adapter->get_ui_context()->get_renderer();
        renderer->draw_rect(ui::rect(10, 10, 120, 40), ui::color::from_hex(0x333333));
        adapter->finish_ui_overlay();

        adapter->render_ui();                    // present + swap_buffers
    }
    return 0;
}
```

## 8 常见问题

**画面黑屏闪一下就退出？** 检查两处修复是否还在：外部窗口必须走 set_external_sdl_semantics 加 initialize_from_native（保证 SDL windowID 正确），render_ui 里必须有 swap_buffers。只调 present 不会上屏。

**文字显示成占位方块？** initialize 里的 font_manager::instance().set_device(...) 被去掉了。注入设备后控件才有字体。

**enable_depth_test 打开后 UI 反而被关了深度？** 这是预期行为。该开关控制的是"帧内保持 UI 无深度、帧后恢复"，3D 深度测试由 begin_3d_scene/end_3d_scene 单独管理。

**share_context 和 enable_blending 设置无效？** 两个字段在本适配器里没有读取代码。混合状态由 render_ui_overlay 直接设定为 GL_SRC_ALPHA 加 GL_ONE_MINUS_SRC_ALPHA。
