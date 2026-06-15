# Window UI 多窗口系统与窗口主题 实施计划

> 文档版本：v1.0 | 日期：2026-06-13

## 一、目标

1. 引入 `uid` 模块实现窗口 ID 计数
2. 引入线程池模块实现独立事件泵
3. 添加多窗口系统（`window_manager` + `window_context`）
4. 添加窗口主题（无边框、自绘标题栏、半透明窗口等）

### 决策记录

| 决策项 | 结论 |
|--------|------|
| Window ID | 复用 `uid::UID`，薄封装 |
| 事件泵架构 | 单事件泵 + window_context 事件队列（逻辑独立） |
| 自绘标题栏 | 不使用系统标题栏时，跨平台统一外观风格 |
| 窗口主题 | 与 `theme_manager` 互补：theme_manager 管控件，window_theme 管窗口壳 |
| 透明窗口 | 阶段 1 仅 `set_opacity()` 整体不透明度，像素级透明按需实现 |
| 优先后端 | SDL2 优先，RHI 跟进（GL → DX → 未来 Vk） |

---

## 二、当前窗口调用路径

```
┌─────────────────────────────────────────────────────────────────────┐
│ 应用层 (test_theme_window.cpp / scene)                              │
│   main() → 创建 sdl2::window → create_sdl2_adapter()               │
│          → adapter->initialize(config)                              │
│   主循环: SDL_PollEvent → adapter->begin_frame() → render           │
│         → adapter->end_frame()                                     │
└──────────────────────────────┬──────────────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────────────┐
│ 适配器层 (ui_window_adapter → sdl2/opengl/dx12)                     │
│   sdl2_window_adapter                                                │
│     ├─ initialize(config)                                            │
│     │   ├─ sdl2_context::initialize_from_native(sdl_window, renderer)│
│     │   └─ setup_event_forwarding()  ← RHI→UI 事件桥接             │
│     ├─ begin_frame() → SDL_RenderClear()                            │
│     ├─ end_frame() → sdl2_renderer->flush()                        │
│     ├─ render_ui() → SDL_RenderPresent()                            │
│     └─ process_events() → event_dispatcher::process_sdl_events()   │
└──────────────────────────────┬──────────────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────────────┐
│ 核心抽象层 (ui_context / ui_renderer / ui_event)                     │
│   ui_context: set_title/set_size/set_vsync/set_clear_color           │
│   ui_renderer: draw_rect/draw_text/draw_circle/draw_line (纯虚)     │
│   ui_event: variant<ui_mouse_data, ui_key_data, ui_window_data, ...>│
└──────────────────────────────┬──────────────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────────────┐
│ 平台窗口层 (rhi::window → sdl2::window)                              │
│   sdl2::window 构造:                                                 │
│     ├─ sdl2_init() → SDL_Init(SDL_INIT_VIDEO)                      │
│     ├─ SDL_CreateWindow(title, flags)                                │
│     ├─ SDL_CreateRenderer() / SDL_GL_CreateContext()                 │
│     └─ event_dispatcher::init()                                      │
│   析构: SDL_DestroyWindow() + SDL_DestroyRenderer()                 │
└─────────────────────────────────────────────────────────────────────┘
```

**当前问题**：

- 所有层只持有**单一窗口指针**（`sdl2_context::m_window`、`sdl2_window_adapter::m_window`）
- scene 不持有窗口引用，不知道在哪个窗口渲染
- 事件通过单一 `m_event_callback` 分发，无法区分窗口来源
- focused/hovered 控件是单一指针，多窗口场景下需按窗口隔离

---

## 三、复用模块分析

### 3.1 ID 模块 (`uid`)

| 文件 | 路径 |
|------|------|
| 头文件 | `include/id/uid.hpp` |
| 实现 | `src/id/uid.cpp` |
| CMake 目标 | `mylib_id`（静态库，依赖 `mylib_message`） |

核心 API：

```cpp
namespace uid {
    class uid_manager {  // 单例
        static uid_manager& getInstance();
        uid_basic* get_uid(std::string uuid);    // 获取或创建（引用计数+1）
        void delete_uid(uid_basic* uid);          // 释放引用（归零时回收）
    };

    class UID {
        explicit UID(std::string uuid);
        UID(const UID& other);          // 拷贝（引用计数+1）
        UID();                           // 默认（uuid="empty"）
        ~UID();                          // 析构（引用计数-1）

        long long get_uid() const;       // 数字 ID
        std::string get_uuid() const;    // UUID 字符串
        bool operator==(const UID&) const;
    };
}
```

线程安全：`uid_manager` 内部使用 `std::mutex` 保护。ID 分配自增 + free list 复用。

**使用方式**：window_id 薄封装 `uid::UID`，对外暴露简洁 API。

### 3.2 线程池模块 (`thread`)

| 文件 | 路径 |
|------|------|
| 头文件 | `include/thread/pool.hpp` |
| 实现 | `src/thread/pool.cpp` |
| CMake 目标 | `mylib_thread`（静态库，依赖 `mylib_message`） |

核心 API：

```cpp
namespace thread {
    class thread_pool {  // 单例
        static thread_pool& get_instance();
        void init(size_t core_threads, bool allow_expand, size_t max_threads);
        void shut_down();

        template<typename Func, typename... Args>
        auto submit(Func&& func, Args&&... args)
            -> task_token<std::invoke_result_t<Func, Args...>>;
    };

    thread_pool& get_pool();  // 便捷函数
}
```

特性：核心线程 + 临时线程动态扩展，`task_token<T>` 支持阻塞获取结果。

**使用方式**：并行渲染、资源异步加载、未来扩展物理独立事件泵。

---

## 四、多窗口架构设计

### 4.1 目标架构

```
┌──────────────────────────────────────────────────────────────────┐
│ window_manager (全局单例)                                         │
│   ├─ unordered_map<uint64_t, unique_ptr<window_context>>         │
│   ├─ process_events()     ← 单事件泵 SDL_PollEvent               │
│   ├─ update(dt)           ← 遍历 window_context drain_events     │
│   ├─ render_all()         ← 遍历 window_context render           │
│   └─ shutdown_all()       ← 逆序关闭                             │
│                                                                   │
│ window_context (单窗口全状态容器)                                 │
│   ├─ window_id id                                        │
│   ├─ unique_ptr<ui_window_adapter> adapter                │
│   ├─ unique_ptr<scene> scene                              │
│   ├─ deque<ui_event> + mutex    ← 独立事件队列              │
│   ├─ model* focused/hovered     ← 窗口级焦点隔离            │
│   └─ window_theme_config        ← 窗口主题覆盖              │
└──────────────────────────────────────────────────────────────────┘
```

### 4.2 事件路由

```
主线程 SDL_PollEvent()
  │
  ├─ SDL_GetWindowID(event) → native_id
  │
  ├─ find_window_by_native_id(native_id) → window_id
  │
  ├─ 全局事件回调拦截（可选）
  │
  └─ window_context.push_event(ui_event)  ← 加锁入队
       │
       └─ update() 时 drain_events()  → scene.handle_event()
```

---

## 五、分阶段实施

### Phase 1：窗口 ID + 窗口属性扩展（1-2天）

#### 1.1 新增 `window_id.h`

薄封装 `uid::UID`，对外暴露简洁 API：

```cpp
#pragma once
#include "id/uid.hpp"
#include <functional>

namespace ui {

class window_id {
public:
    window_id();
    explicit window_id(const std::string& name);

    long long value() const;
    std::string name() const;
    bool is_valid() const;

    bool operator==(const window_id& o) const;
    bool operator!=(const window_id& o) const;
    bool operator<(const window_id& o) const;

    static window_id invalid();

private:
    uid::UID m_uid;
};

struct window_id_hash {
    size_t operator()(const window_id& id) const {
        return std::hash<long long>{}(id.value());
    }
};

} // namespace ui
```

#### 1.2 扩展 `ui_config`

文件：`include/UI/Window/core/ui_types.h`

```cpp
struct ui_config {
    // === 现有 ===
    std::string title = "WindowUI";
    int width = 800, height = 600;
    bool resizable = true, vsync = true, high_dpi = true;
    color clear_color = color::from_hex(0x1E1E1E);

    // === 新增：位置 ===
    int x = -1;     // -1 = 窗口系统居中
    int y = -1;

    // === 新增：尺寸约束 ===
    int min_width = 0, min_height = 0;
    int max_width = 0, max_height = 0;

    // === 新增：窗口样式 ===
    bool borderless = false;
    bool fullscreen = false;
    bool always_on_top = false;
    float opacity = 1.0f;
    bool transparent_bg = false;

    // === 新增：自绘标题栏 ===
    bool custom_titlebar = false;
};
```

#### 1.3 扩展 `ui_context` 虚接口

文件：`include/UI/Window/core/ui_context.h`

```cpp
class ui_context {
public:
    // === 新增 ===
    virtual void set_position(int x, int y) = 0;
    virtual void get_position(int& x, int& y) const = 0;
    virtual void set_min_size(int w, int h) = 0;
    virtual void set_max_size(int w, int h) = 0;
    virtual void set_fullscreen(bool enable) = 0;
    virtual void set_opacity(float opacity) = 0;
    virtual float get_opacity() const = 0;
    virtual void set_always_on_top(bool enable) = 0;
    virtual void set_borderless(bool enable) = 0;
    virtual uint32_t get_native_window_id() const = 0;
};
```

#### 1.4 SDL2 实现

文件：`include/UI/Window/backend/sdl2/sdl2_context.h` + `src/ui_sdl2/sdl2_context.cpp`

```cpp
// 实现要点
void sdl2_context::set_position(int x, int y) {
    if (x == -1) x = SDL_WINDOWPOS_CENTERED;
    if (y == -1) y = SDL_WINDOWPOS_CENTERED;
    SDL_SetWindowPosition(m_window, x, y);
}

void sdl2_context::set_opacity(float opacity) {
    SDL_SetWindowOpacity(m_window, std::clamp(opacity, 0.0f, 1.0f));
}

float sdl2_context::get_opacity() const {
    float opacity = 1.0f;
    SDL_GetWindowOpacity(m_window, &opacity);
    return opacity;
}

void sdl2_context::set_borderless(bool enable) {
    // SDL2 不支持动态切换 borderless，需重建窗口
    std::string title = SDL_GetWindowTitle(m_window);
    int x, y, w, h;
    SDL_GetWindowPosition(m_window, &x, &y);
    SDL_GetWindowSize(m_window, &w, &h);
    Uint32 flags = SDL_GetWindowFlags(m_window);
    if (enable) flags |= SDL_WINDOW_BORDERLESS;
    else        flags &= ~SDL_WINDOW_BORDERLESS;
    SDL_DestroyRenderer(m_renderer);
    SDL_DestroyWindow(m_window);
    m_window = SDL_CreateWindow(title.c_str(), x, y, w, h, flags);
    m_renderer = SDL_CreateRenderer(m_window, -1, nullptr);
}

void sdl2_context::set_fullscreen(bool enable) {
    SDL_SetWindowFullscreen(m_window,
        enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}

uint32_t sdl2_context::get_native_window_id() const {
    return SDL_GetWindowID(m_window);
}
```

`initialize()` 方法扩展应用新增配置：

```cpp
bool sdl2_context::initialize(const ui_config& cfg) {
    Uint32 flags = SDL_WINDOW_SHOWN;
    if (cfg.resizable)    flags |= SDL_WINDOW_RESIZABLE;
    if (cfg.high_dpi)     flags |= SDL_WINDOW_ALLOW_HIGHDPI;
    if (cfg.borderless)   flags |= SDL_WINDOW_BORDERLESS;         // 新增
    if (cfg.fullscreen)   flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;  // 新增
    if (cfg.always_on_top) flags |= SDL_WINDOW_ALWAYS_ON_TOP;      // 新增

    int x = (cfg.x == -1) ? SDL_WINDOWPOS_CENTERED : cfg.x;
    int y = (cfg.y == -1) ? SDL_WINDOWPOS_CENTERED : cfg.y;

    m_window = SDL_CreateWindow(cfg.title.c_str(), x, y,
                                cfg.width, cfg.height, flags);
    // ... 其余初始化 ...

    if (cfg.min_width > 0 || cfg.min_height > 0)
        SDL_SetWindowMinimumSize(m_window, cfg.min_width, cfg.min_height);
    if (cfg.max_width > 0 || cfg.max_height > 0)
        SDL_SetWindowMaximumSize(m_window, cfg.max_width, cfg.max_height);
    if (cfg.opacity < 1.0f)
        SDL_SetWindowOpacity(m_window, cfg.opacity);
    return true;
}
```

#### 1.5 RHI 适配器转发

文件：`include/UI/Window/backend/rhi/rhi_ui_context.h` + `src/ui_rhi/rhi_ui_context.cpp`

转发到 `win::window` 或在 `rhi_ui_context` 层面维护状态。

#### 1.6 测试

所有旧有分散测试（test_theme、test_controls、test_theme_window、test_multi_window、test_editor、test_editor_window、test_ui、test_ui_sdl2、test_ui_rhi）已合并为统一流式测试程序。

文件：`examples/test_window_ui.cpp` — 统一流式测试程序

**Phase A**（纯逻辑，始终执行，~70项）：
- A1 核心类型（point/rect/color/event/ui_config）——含窗口属性默认值验证
- A2 主题系统（单例/4主题/toggle/回调）
- A3 调色板验证（4主题 palette 值）
- A4 样式变体与排版（button/label/editor/metrics/radius）
- A5 控件逻辑（checkbox/progress_bar/dropdown/slider/scroll_list/text_display）
- A6 布局系统（horizontal/vertical/grid/border/stretch）
- A7 API一致性（text_input继承/panel-popup转发/foreground-background 往返）
- A8 工厂注册（9类控件完整性）
- A9 编辑器 + 窗口ID + 后端检查（含 window_id 构造/比较/有效性、ui_config 字段、window_manager 单例/CRUD）

**Phase B**（SDL2 后端条件编译，6场景键盘驱动）：
- 场景1-2：窗口属性/样式（set_size/opacity/borderless/fullscreen）
- 场景3：多窗口管理
- 场景4：自绘标题栏
- 场景5：完整控件展示
- 场景6：编辑器

**Phase C**（RHI 后端条件编译，6场景镜像 Phase B + GPU加速）

---

### Phase 2：window_context + 场景绑定 + 事件路由（2天）

#### 2.1 新增 `window_context.h` / `window_context.cpp`

文件：`include/UI/Window/window_context.h` + `src/ui_core/window_context.cpp`

```cpp
#pragma once
#include "window_id.h"
#include "scene.h"
#include "core/ui_event.h"
#include <deque>
#include <mutex>
#include <memory>

namespace ui {

class window_context {
public:
    explicit window_context(window_id id,
                            std::unique_ptr<ui_window_adapter> adapter);
    ~window_context();

    // === 标识 ===
    window_id id() const { return m_id; }

    // === 适配器 ===
    ui_window_adapter* adapter() { return m_adapter.get(); }

    // === Scene ===
    scene& get_scene() { return *m_scene; }
    scene* scene_ptr() { return m_scene.get(); }

    // === 独立事件队列（线程安全）===
    void push_event(const ui_event& e);
    void push_event(ui_event&& e);
    void drain_events();    // 取出所有事件 → scene.handle_event()

    // === 焦点状态（窗口级隔离）===
    model* focused_control() const { return m_focused; }
    model* hovered_control() const { return m_hovered; }
    void set_focused_control(model* m) { m_focused = m; }
    void set_hovered_control(model* m) { m_hovered = m; }

    // === 窗口属性委托 ===
    void set_title(const std::string& title);
    void set_size(int w, int h);
    void set_position(int x, int y);
    void set_opacity(float opacity);
    void set_borderless(bool enable);
    void set_fullscreen(bool enable);

    // === 渲染 ===
    void render();

    // === 生命周期 ===
    void on_resize(int w, int h);
    void on_close();

private:
    window_id m_id;
    std::unique_ptr<ui_window_adapter> m_adapter;
    std::unique_ptr<scene> m_scene;

    std::mutex m_event_mutex;
    std::deque<ui_event> m_event_queue;

    model* m_focused = nullptr;
    model* m_hovered = nullptr;
};

} // namespace ui
```

核心实现：

```cpp
void window_context::push_event(const ui_event& e) {
    std::lock_guard<std::mutex> lock(m_event_mutex);
    m_event_queue.push_back(e);
}

void window_context::push_event(ui_event&& e) {
    std::lock_guard<std::mutex> lock(m_event_mutex);
    m_event_queue.push_back(std::move(e));
}

void window_context::drain_events() {
    std::deque<ui_event> local;
    {
        std::lock_guard<std::mutex> lock(m_event_mutex);
        local.swap(m_event_queue);
    }
    for (auto& e : local) {
        m_scene->handle_event(e);
    }
}

void window_context::render() {
    auto* renderer = m_adapter->get_renderer();
    if (!renderer) return;
    m_adapter->begin_frame();
    m_scene->render(renderer);
    m_adapter->end_frame();
    m_adapter->render_ui();
}

void window_context::on_resize(int w, int h) {
    m_scene->set_size(w, h);
}

void window_context::on_close() {
    m_scene->on_close();
}
```

#### 2.2 scene 修改

文件：`include/UI/Window/scene.h`

```cpp
class scene {
    // === 新增 ===
    window_id m_bound_window;
    int m_width = 0, m_height = 0;

public:
    void bind_window(window_id id) { m_bound_window = id; }
    window_id bound_window() const { return m_bound_window; }

    void set_size(int w, int h) { m_width = w; m_height = h; }
    int width() const { return m_width; }
    int height() const { return m_height; }

    // === 现有方法签名不变 ===
    void render(ui_renderer* renderer);
    void handle_event(ui_event& event);
    void update(float dt);
};
```

#### 2.3 事件携带 window_id 溯源

文件：`include/UI/Window/core/ui_event.h`

```cpp
struct ui_event {
    ui_event_type type;
    ui_event_data data;
    void* user_data;

    // === 新增 ===
    uint32_t source_window_id = 0;

    // === 现有工厂方法签名不变，新增带窗口ID重载 ===
    static ui_event mouse_down(int x, int y, int button, uint32_t win_id = 0);
    static ui_event mouse_move(int x, int y, uint32_t win_id = 0);
    static ui_event key_down(ui_key_code key, bool repeat = false, uint32_t win_id = 0);
    static ui_event window_resize(int w, int h, uint32_t win_id = 0);
};
```

#### 2.4 适配器事件转发附加 window_id

文件：`src/ui_sdl2/sdl2_window_adapter.cpp`

```cpp
// setup_event_forwarding() 中的 lambda 修改
// 原: notify_event(ui_event::mouse_move(x, y));
// 改:
auto e = ui_event::mouse_move(x, y);
e.source_window_id = SDL_GetWindowID(m_window);
notify_event(e);
```

---

### Phase 3：window_manager 单例 + 单事件泵（2-3天）

#### 3.1 接口定义

文件：`include/UI/Window/window_manager.h`

```cpp
#pragma once
#include "window_id.h"
#include "window_context.h"
#include "core/ui_config.h"
#include <unordered_map>
#include <vector>
#include <functional>

namespace ui {

class window_manager {
public:
    static window_manager& get();

    // === 窗口生命周期 ===
    window_id create_window(const ui_config& cfg);
    void close_window(window_id id);
    bool is_valid(window_id id) const;
    window_context& get_window(window_id id);
    const window_context& get_window(window_id id) const;
    window_context* get_window_ptr(window_id id);
    std::vector<window_id> all_windows() const;
    size_t window_count() const;

    // === 主循环集成（单事件泵 + 路由）===
    void process_events();      // SDL_PollEvent → 按 windowID 路由
    void update(float dt);      // drain_events + scene.update
    void render_all();          // 遍历所有窗口 render
    void shutdown_all();        // 逆序关闭

    // === 焦点管理 ===
    window_id focused_window() const;
    void set_focus(window_id id);

    // === 事件回调 ===
    using global_event_callback = std::function<bool(window_id source, const ui_event& e)>;
    void add_global_event_listener(global_event_callback cb);

    // === 窗口查找 ===
    window_id find_window_by_native_id(uint32_t native_id) const;

private:
    window_manager() = default;
    window_manager(const window_manager&) = delete;
    window_manager& operator=(const window_manager&) = delete;

    void route_sdl_event(const SDL_Event& sdl_event);

    std::unordered_map<uint64_t, std::unique_ptr<window_context>> m_windows;
    window_id m_focused;
    std::vector<global_event_callback> m_global_listeners;
    std::unordered_map<uint32_t, window_id> m_native_id_map;
};

} // namespace ui
```

#### 3.2 核心实现

文件：`src/ui_core/window_manager.cpp`

```cpp
void window_manager::process_events() {
    SDL_Event sdl_event;
    while (SDL_PollEvent(&sdl_event)) {
        route_sdl_event(sdl_event);
    }
}

void window_manager::route_sdl_event(const SDL_Event& e) {
    // 1. 确定目标 native_id
    uint32_t native_id = 0;
    if (e.type >= SDL_WINDOWEVENT && e.type <= SDL_WINDOWEVENT_LAST) {
        native_id = e.window.windowID;
    } else if (e.type == SDL_QUIT) {
        for (auto& [id, ctx] : m_windows) ctx->on_close();
        return;
    } else if (e.type >= SDL_KEYDOWN && e.type <= SDL_MOUSEWHEEL) {
        native_id = e.key.windowID;
    }

    window_id target = find_window_by_native_id(native_id);
    if (!target.is_valid()) return;

    // 2. 转换为 ui_event
    ui_event ui_e = convert_sdl_to_ui(e);
    ui_e.source_window_id = native_id;

    // 3. 全局事件回调拦截
    for (auto& cb : m_global_listeners) {
        if (cb(target, ui_e)) return;
    }

    // 4. 投递到目标窗口
    m_windows[target.value()]->push_event(std::move(ui_e));
}

void window_manager::update(float dt) {
    for (auto& [id, ctx] : m_windows) {
        ctx->drain_events();
        ctx->get_scene().update(dt);
    }
}

void window_manager::render_all() {
    for (auto& [id, ctx] : m_windows) {
        ctx->render();
    }
}

void window_manager::shutdown_all() {
    std::vector<window_id> ids;
    for (auto& [id, ctx] : m_windows) ids.push_back(ctx->id());
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
        close_window(*it);
    }
}

window_id window_manager::find_window_by_native_id(uint32_t native_id) const {
    auto it = m_native_id_map.find(native_id);
    return (it != m_native_id_map.end()) ? it->second : window_id::invalid();
}
```

#### 3.3 主循环集成示例

文件：`examples/test_multi_window.cpp`

```cpp
#include "UI/Window/window_manager.h"
#include "UI/Window/theme.h"

int main() {
    ui::theme_manager::get().init();
    ui::theme_manager::get().set_active("Fluent Dark");
    auto& wm = ui::window_manager::get();

    // 创建主窗口
    ui::ui_config cfg1;
    cfg1.title = "Main Window";
    cfg1.width = 800; cfg1.height = 600;
    auto main_id = wm.create_window(cfg1);

    // 创建设置窗口（无边框 + 自绘标题栏 + 半透明）
    ui::ui_config cfg2;
    cfg2.title = "Settings";
    cfg2.width = 400; cfg2.height = 300;
    cfg2.borderless = true;
    cfg2.custom_titlebar = true;
    cfg2.opacity = 0.95f;
    auto settings_id = wm.create_window(cfg2);

    // 向各窗口的 scene 添加控件
    auto& main_scene = wm.get_window(main_id).get_scene();
    // ... main_scene.add<button>(...) 等

    auto& settings_scene = wm.get_window(settings_id).get_scene();
    // ... settings_scene.add<label>(...) 等

    // 主循环
    bool running = true;
    while (running) {
        wm.process_events();

        float dt = /* 计算 dt */;
        wm.update(dt);
        wm.render_all();

        if (wm.window_count() == 0) running = false;
    }

    wm.shutdown_all();
    return 0;
}
```

---

### Phase 4：窗口主题 + 跨平台自绘标题栏（2天）

#### 4.1 window_theme 结构体

文件：`include/UI/Window/window_theme.h`

```cpp
#pragma once
#include "utils/color.h"

namespace ui {

struct window_theme {
    // === 边框 ===
    bool borderless = false;
    color border_color = color::from_hex(0x444444);
    int border_width = 1;

    // === 阴影 ===
    bool shadow_enabled = true;
    int shadow_radius = 8;
    color shadow_color = color(0, 0, 0, 60);

    // === 透明度 ===
    float opacity = 1.0f;

    // === 自绘标题栏 ===
    struct titlebar {
        bool enabled = false;
        int height = 32;

        // 背景
        color background = color::from_hex(0x2D2D2D);
        color text_color = color::from_hex(0xFFFFFF);

        // 按钮状态色
        color hover_color = color::from_hex(0x3D3D3D);
        color pressed_color = color::from_hex(0x4D4D4D);

        // 关闭按钮（Win 风格红）
        color close_hover = color::from_hex(0xE81123);
        color close_pressed = color::from_hex(0xC42B1C);
        color close_text = color::from_hex(0xFFFFFF);

        // 尺寸
        int button_width = 46;
        int icon_size = 16;
        bool show_icon = true;

        // 交互
        bool draggable = true;
        bool double_click_maximize = true;
    } titlebar;

    // === 动画 ===
    float fade_in_duration = 0.15f;
    float fade_out_duration = 0.1f;
};

// 窗口主题管理器
struct window_theme_manager {
    static window_theme& active();
    static void set_active(const window_theme& theme);

    // 内置窗口主题
    static window_theme fluent_dark();
    static window_theme fluent_light();
    static window_theme material_dark();
    static window_theme material_light();

private:
    static window_theme s_active;
};

} // namespace ui
```

#### 4.2 与 theme_manager 关系

```
theme_manager::active()
    → theme_palette   控件颜色 (primary, surface, on_primary, ...)
    → theme_typography 字体排版
    → theme_metrics    间距/圆角

window_theme_manager::active()
    → window_theme     窗口壳外观
        ├── titlebar.*        自绘标题栏
        ├── border_*, shadow_* 边框和阴影
        └── opacity           窗口透明度

二者互补：theme_manager 管控件外观，window_theme 管窗口壳外观
```

#### 4.3 内置主题定义

```cpp
window_theme window_theme_manager::fluent_dark() {
    window_theme t;
    t.borderless = true;
    t.border_color = color::from_hex(0x444444);
    t.shadow_enabled = true;
    t.shadow_radius = 8;
    t.shadow_color = color(0, 0, 0, 60);
    t.opacity = 1.0f;

    t.titlebar.enabled = true;
    t.titlebar.height = 32;
    t.titlebar.background = color::from_hex(0x2D2D2D);
    t.titlebar.text_color = color::from_hex(0xFFFFFF);
    t.titlebar.hover_color = color::from_hex(0x3D3D3D);
    t.titlebar.pressed_color = color::from_hex(0x4D4D4D);
    t.titlebar.close_hover = color::from_hex(0xE81123);
    t.titlebar.close_pressed = color::from_hex(0xC42B1C);
    t.titlebar.close_text = color::from_hex(0xFFFFFF);
    t.titlebar.button_width = 46;
    t.titlebar.draggable = true;
    t.titlebar.double_click_maximize = true;

    return t;
}

window_theme window_theme_manager::fluent_light() {
    auto t = fluent_dark();
    t.border_color = color::from_hex(0xD1D1D1);
    t.shadow_color = color(0, 0, 0, 30);
    t.titlebar.background = color::from_hex(0xF3F3F3);
    t.titlebar.text_color = color::from_hex(0x1B1B1B);
    t.titlebar.hover_color = color::from_hex(0xE0E0E0);
    t.titlebar.pressed_color = color::from_hex(0xD0D0D0);
    return t;
}

window_theme window_theme_manager::material_dark() {
    auto t = fluent_dark();
    t.titlebar.background = color::from_hex(0x1F1F1F);
    t.titlebar.height = 40;   // Material 标题栏更高
    t.shadow_radius = 12;
    return t;
}

window_theme window_theme_manager::material_light() {
    auto t = fluent_light();
    t.titlebar.height = 40;
    t.shadow_radius = 12;
    return t;
}
```

#### 4.4 theme_manager 集成

文件：`include/UI/Window/theme.h`

```cpp
class theme_manager {
    // ... 现有 ...

    // === 新增 ===
    void set_active(const std::string& name) {
        // ... 现有 palette/typography/metrics 逻辑 ...
        // 根据 theme_type 自动选择窗口主题
        if (theme_type == theme_type::dark)
            m_window_theme = window_theme_manager::fluent_dark();
        else
            m_window_theme = window_theme_manager::fluent_light();
        notify();
    }

    const window_theme& window_theme() const { return m_window_theme; }

private:
    ui::window_theme m_window_theme;
};
```

#### 4.5 跨平台自绘标题栏控件

文件：`include/UI/Window/window_titlebar.h` + `src/ui_core/window_titlebar.cpp`

```cpp
class window_titlebar : public control_base {
public:
    control_type get_type() const override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;

    void set_theme(const window_theme::titlebar& theme);
    void set_title(const std::string& title);
    void set_window_id(window_id id);

private:
    window_theme::titlebar m_theme;
    window_id m_window_id;
    std::string m_title;

    // 按钮区域
    rect m_icon_rect;
    rect m_title_rect;
    rect m_minimize_rect;
    rect m_maximize_rect;
    rect m_close_rect;

    // 状态
    bool m_maximized = false;
    bool m_hover_minimize = false;
    bool m_hover_maximize = false;
    bool m_hover_close = false;
    bool m_hover_titlebar = false;
    bool m_pressed_minimize = false;
    bool m_pressed_maximize = false;
    bool m_pressed_close = false;

    // 拖拽
    bool m_dragging = false;
    int m_drag_offset_x = 0, m_drag_offset_y = 0;
    uint64_t m_last_click_time = 0;

    // 渲染
    void render_background(ui_renderer* r);
    void render_icon(ui_renderer* r);
    void render_title(ui_renderer* r);
    void render_minimize_button(ui_renderer* r);
    void render_maximize_button(ui_renderer* r);
    void render_close_button(ui_renderer* r);

    // 交互
    void update_button_rects(int width);
    void on_minimize();
    void on_maximize_toggle();
    void on_close();
    void start_drag(int mouse_x, int mouse_y);
};
```

渲染实现要点：

```cpp
void window_titlebar::render(ui_renderer* r) {
    render_background(r);
    if (m_theme.show_icon) render_icon(r);
    render_title(r);
    render_minimize_button(r);
    render_maximize_button(r);
    render_close_button(r);
}

void window_titlebar::render_background(ui_renderer* r) {
    r->draw_rect(bounds_, m_theme.background);
}

void window_titlebar::render_title(ui_renderer* r) {
    // 标题文字居中偏左（在图标右侧）
    int text_x = m_theme.show_icon ? (m_theme.icon_size + 8) : 8;
    int text_y = (m_theme.height - font_height) / 2;
    r->draw_text(m_title, text_x, text_y, m_theme.text_color);
}

void window_titlebar::render_close_button(ui_renderer* r) {
    color bg = color::transparent();
    if (m_hover_close) bg = m_theme.close_hover;
    if (m_pressed_close) bg = m_theme.close_pressed;

    if (bg.a > 0) r->draw_rect(m_close_rect, bg);
    // 绘制 X 符号
    r->draw_text("✕", center_x, center_y, m_theme.close_text);
}
```

交互实现要点：

```cpp
bool window_titlebar::handle_event(ui_event& e) {
    int mx = e.mouse()->x, my = e.mouse()->y;

    switch (e.type) {
    case ui_event_type::mouse_motion: {
        // 更新按钮悬停状态
        m_hover_minimize = m_minimize_rect.contains(mx, my);
        m_hover_maximize = m_maximize_rect.contains(mx, my);
        m_hover_close = m_close_rect.contains(mx, my);
        m_hover_titlebar = bounds_.contains(mx, my) &&
            !m_hover_minimize && !m_hover_maximize && !m_hover_close;

        // 拖拽
        if (m_dragging) {
            auto& wm = window_manager::get();
            auto& ctx = wm.get_window(m_window_id);
            int wx, wy;
            ctx.adapter()->get_position(wx, wy);
            ctx.set_position(wx + mx - m_drag_offset_x,
                             wy + my - m_drag_offset_y);
            return true;
        }
        return false;
    }

    case ui_event_type::mouse_button_down: {
        if (m_hover_close) { m_pressed_close = true; return true; }
        if (m_hover_minimize) { m_pressed_minimize = true; return true; }
        if (m_hover_maximize) { m_pressed_maximize = true; return true; }
        if (m_hover_titlebar && m_theme.draggable) {
            start_drag(mx, my);
            return true;
        }
        return false;
    }

    case ui_event_type::mouse_button_up: {
        if (m_pressed_close && m_hover_close) { on_close(); }
        else if (m_pressed_minimize && m_hover_minimize) { on_minimize(); }
        else if (m_pressed_maximize && m_hover_maximize) { on_maximize_toggle(); }
        m_pressed_close = false;
        m_pressed_minimize = false;
        m_pressed_maximize = false;
        m_dragging = false;
        return true;
    }

    case ui_event_type::mouse_button_downDoubleClick: {
        if (m_hover_titlebar && m_theme.double_click_maximize) {
            on_maximize_toggle();
            return true;
        }
        return false;
    }
    }
    return false;
}
```

#### 4.6 scene 修改

文件：`include/UI/Window/scene.h`

```cpp
class scene {
    // === 新增 ===
    std::unique_ptr<window_titlebar> m_titlebar;

public:
    void init_titlebar(const window_theme& wtheme, const std::string& title) {
        if (wtheme.titlebar.enabled) {
            m_titlebar = std::make_unique<window_titlebar>();
            m_titlebar->set_theme(wtheme.titlebar);
            m_titlebar->set_title(title);
            m_titlebar->set_bounds(rect(0, 0, m_width, wtheme.titlebar.height));
        }
    }

    void render(ui_renderer* renderer) {
        // 1. 标题栏优先渲染（在所有控件之上）
        if (m_titlebar) m_titlebar->render(renderer);
        // 2. 再渲染控件
        for (auto& model : controls_) {
            if (model->is_visible()) model->render(renderer);
        }
    }

    void handle_event(ui_event& e) {
        // 标题栏优先处理
        if (m_titlebar && m_titlebar->handle_event(e)) return;
        // 再分发到控件
        dispatch_to_controls(e);
    }
};
```

---

## 六、文件变更汇总

### 新增文件（10个）

| 文件 | 职责 |
|------|------|
| `include/UI/Window/window_id.h` | window_id 类型（封装 uid::UID） |
| `include/UI/Window/window_context.h` | 单窗口全状态容器接口 |
| `src/ui_core/window_context.cpp` | window_context 实现 |
| `include/UI/Window/window_manager.h` | 单例窗口管理器接口 |
| `src/ui_core/window_manager.cpp` | window_manager 实现 |
| `include/UI/Window/window_theme.h` | 窗口壳主题结构体 |
| `include/UI/Window/window_titlebar.h` | 自绘标题栏控件接口 |
| `src/ui_core/window_titlebar.cpp` | 标题栏渲染与交互实现 |
| `examples/test_window_ui.cpp` | 统一流式测试程序（替换9个旧测试文件） |

### 修改文件（10个）

| 文件 | 变更内容 |
|------|---------|
| `include/UI/Window/core/ui_types.h` | `ui_config` 扩展 8 个字段 |
| `include/UI/Window/core/ui_context.h` | 新增 9 个纯虚方法 |
| `include/UI/Window/core/ui_event.h` | 新增 `source_window_id` + 工厂方法重载 |
| `include/UI/Window/backend/sdl2/sdl2_context.h` | 新增 9 个 override 方法 |
| `include/UI/Window/backend/rhi/rhi_ui_context.h` | RHI 转发 |
| `include/UI/Window/scene.h` | `bind_window`、`init_titlebar`、标题栏集成 |
| `include/UI/Window/theme.h` | `window_theme` 集成 |
| `src/ui_sdl2/sdl2_window_adapter.h` | 事件附加 `source_window_id` |
| `CMakeLists.txt` | 新增源文件、链接 `mylib_id` |
| `examples/CMakeLists.txt` | 9个旧测试→1个统一测试 |

### CMake 变更

```cmake
# ui_core 库新增源文件
target_sources(ui_core PRIVATE
    src/ui_core/window_context.cpp
    src/ui_core/window_manager.cpp
    src/ui_core/window_titlebar.cpp
)

# 链接依赖
target_link_libraries(ui_core PUBLIC mylib_id)
```

---

## 七、向后兼容性

1. `ui_config` 新增字段都有默认值，现有代码无需修改
2. `ui_context` 新增纯虚方法，`sdl2_context` 和 `rhi_ui_context` 需同步实现
3. `scene` 的 `render()` 和 `handle_event()` 签名不变
4. 不引入 `window_manager` 为强制依赖——单窗口模式继续可用 adapter + scene 直连
5. `ui_event` 新增字段 `source_window_id` 默认值 0，现有工厂方法不变

---

## 八、实施顺序

```
Phase 1 (1-2天)                 Phase 2 (2天)
window_id.h + ui_config 扩展  →  window_context + scene 修改 + 事件路由
         ↓                              ↓
Phase 3 (2-3天)                        ↓
window_manager + 单事件泵    ←─────────┘
         ↓
Phase 4 (2天)
window_theme + 自绘标题栏
         ↓
examples/test_multi_window.cpp
```

**总计预估：7-9天**

---

## 九、未来扩展（Phase 5+）

- 像素级透明窗口（Win32 `WS_EX_LAYERED`）
- 物理独立事件泵（每窗口独立线程，使用 `thread::thread_pool`）
- 窗口动画（淡入淡出、滑动）
- Vulkan 后端多窗口支持
- 窗口快照与恢复
