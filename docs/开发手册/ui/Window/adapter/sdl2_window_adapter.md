# sdl2_window_adapter 模块手册

> 模块文件：include/UI/Window/adapter/sdl2_window_adapter.h
> 职责：把 SDL2 窗口接入 sdl2_context，接管渲染器复用、事件转发与字体设备注入
> 交叉链接：[ui_window_adapter.md §4](ui_window_adapter.md)、[../backend/sdl2](../backend/sdl2)、[../core/ui_event.md §4](../core/ui_event.md)

sdl2_window_adapter 继承 ui_window_adapter_base<sdl2::window>，是 SDL2 后端的窗口接入件。它复用 sdl2::window 已建的 SDL_Renderer、初始化 SDL_image 与 SDL_ttf、把窗口事件翻译成 ui_event 转发给回调，并把设备注入 font_manager。

> ⚠️ 使用前须知：鼠标滚轮转发的坐标恒为 (0, 0)；按键转发不携带修饰键，Ctrl/Shift 组合在此路径上不可见；未知鼠标按键被映射成左键；IMG_Init 与 TTF_Init 失败只忽略不报错。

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

SDL2 路径的窗口（sdl2::window）自带 SDL_Renderer 与事件分发器。适配器的任务是把它们接到 ui_context：初始化 sdl2_context 并注入已有渲染器，把分发器上的窗口、鼠标、键盘、文本事件翻成 ui_event 交给 set_event_callback 注册的回调。帧三步直接委托上下文，present 由 sdl2_context 内部完成。

## 2 引入方式与依赖

```cpp
#include "UI/Window/adapter/sdl2_window_adapter.h"
```

包含 ui_window_adapter.h、../backend/sdl2 的 sdl2_context、sdl2_renderer、sdl2_device、../core/font_manager.h、rhi/sdl2 的 window 与 event，以及 SDL2、SDL_image、SDL_ttf 头。需链接 SDL2、SDL2_image、SDL2_ttf。

## 3 类型定义

类 sdl2_window_adapter，基类 ui_window_adapter_base<sdl2::window>。私有成员：SDL_Renderer* m_sdl_renderer、bool m_owns_renderer（渲染器是否由适配器创建）。便捷函数 create_sdl2_adapter(sdl2::window*, bool owns_window = false)。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `bool initialize(const ui_window_adapter_config& = {})` | 建渲染器（必要时）、初始化 IMG/TTF、建上下文、挂事件转发、注入字体设备。 |
| `void shutdown()` | 毁上下文、毁自有渲染器、owns_window 时删窗口。 |
| `void begin_frame()` / `end_frame()` / `render_ui()` | 委托 ui_context 的 begin_frame、end_frame、present。 |
| `void on_resize(int, int)` | 转发 ui_context->set_size。 |
| `void process_events()` | 委托 m_window->process_events()。 |
| `bool should_close() const` | 取自 ui_context，上下文为空返回 false。 |
| `SDL_Renderer* get_sdl_renderer() const` | 取当前渲染器。 |
| `sdl2::event_dispatcher* get_event_dispatcher() const` | 取窗口事件分发器，窗口为空返回 nullptr。 |

## 5 行为详解

initialize 的渲染器策略是复用优先：先取 m_window->get_renderer()，再试 SDL_GetRenderer(sdl_window)，都没有才 SDL_CreateRenderer 新建（先试 ACCELERATED 加 PRESENTVSYNC，失败退 SOFTWARE）。新建时 m_owns_renderer 置 true，销毁责任归适配器；复用时为 false。注意新建分支的 vsync 标志写死 PRESENTVSYNC，config.enable_vsync 在这条路上不生效，只在 sdl2_context 侧记录。

IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG) 与 TTF_Init() 失败均被忽略继续运行（注释明确"但继续运行"），之后依赖图片或字体的功能会静默降级。支持的图片格式只有 PNG 与 JPG。

sdl2_context 用 initialize_from_native(SDL_Window*, SDL_Renderer*) 接管已有资源，失败时连带销毁自建的渲染器。随后 setup_event_forwarding 注册转发，font_manager::instance().set_device(...) 注入设备（与 OpenGL 适配器一致的全局副作用）。

事件转发覆盖九类：window_resize（同时调 on_resize）、mouse_motion、mouse_button_down、mouse_button_up、mouse_wheel、key_down（带 is_repeat）、key_up、text_input、window_close。每条都用 SDL_GetWindowID 填 source_window_id 后经 notify_event 交给回调。转发的已知缺口：滚轮事件的坐标固定传 (0, 0)；键盘事件经 ui_event::key_down/key_up 工厂生成，modifiers 与 scan_code 恒为 0，Ctrl+S 之类的组合键在此路径拿不到；mouse_enter、mouse_leave、焦点事件没有转发。

convert_mouse_button 把 win::mouse_button 映射到 ui_mouse_button 五键，未知按键的 default 分支返回 left。convert_key_code 覆盖回车、Esc、退格、Tab、空格、方向、导航区、字母、数字、F1 到 F12 与左右 Shift/Ctrl/Alt；小键盘、标点符号键落 default 返回 unknown，需要文本时走 text_input 事件。

shutdown 顺序是先毁 UI 上下文（释放 UI 资源），再销毁自有渲染器，最后在 owns_window 时 delete m_window。注释说明 sdl2::window 的析构负责 event_dispatcher、SDL_Renderer、SDL_Window 与 TTF_Quit、IMG_Quit、SDL_Quit 的收尾。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例建窗口、跑事件循环。示例未编译运行。

```cpp
#include "UI/Window/adapter/sdl2_window_adapter.h"

int main() {
    auto* window = new sdl2::window();          // 实际构造参数依窗口库
    auto adapter = create_sdl2_adapter(window, /*owns_window=*/true);

    ui_window_adapter_config cfg;
    cfg.clear_color = ui::color(30, 30, 30, 255);
    if (!adapter->initialize(cfg)) return 1;

    adapter->set_event_callback([](const ui::ui_event& e) {
        // 交给控件树；注意滚轮坐标是 (0,0)
        (void)e;
    });

    while (!adapter->should_close()) {
        adapter->process_events();
        adapter->begin_frame();
        adapter->end_frame();
        adapter->render_ui();
    }

    adapter->shutdown();
    return 0;
}
```

## 8 常见问题

**滚轮事件拿不到鼠标位置？** 转发代码把坐标写死为 (0, 0)。需要滚轮位置时自行改转发或从 win 事件直接取。

**Ctrl+C 这类组合键判断不了？** key_down/key_up 转发不带 modifiers。请维护自己的修饰键状态（监听左右 Shift/Ctrl/Alt 的按下释放），或改转换路径补齐修饰键。

**图片加载失败但程序没报错？** IMG_Init 失败被忽略，只有 PNG 与 JPG 被请求初始化。确认 SDL2_image 库完整且图片格式在支持列表内。

**vsync 设置无效？** 自建渲染器的分支写死 PRESENTVSYNC。要关 vsync 得保证窗口库先建好渲染器（复用路径），或改此处的创建标志。
