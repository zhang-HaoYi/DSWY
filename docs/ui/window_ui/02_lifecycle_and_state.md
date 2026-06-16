# Window UI 模块：生命周期与状态机

## 1. 窗口生命周期

Window UI 的窗口生命周期由 `window_manager` 统一管理，经历 **创建 → 运行 → 关闭 → 销毁** 四个阶段。

### 1.1 生命周期流程图（Mermaid）

```mermaid
stateDiagram-v2
    [*] --> Created : create_window(config)
    Created --> Active : adapter->initialize()
    Active --> Active : update(dt) / render()
    Active --> Paused : on_pause()
    Paused --> Active : on_resume()
    Active --> Closing : close_window(id) / should_close()
    Closing --> Destroyed : adapter->shutdown()
    Destroyed --> [*]
    
    Active --> Resize : on_resize(w,h)
    Resize --> Active : 重新布局
```

### 1.2 创建阶段

```
用户代码                    Window Manager                    Window Context
   |                            |                                 |
   |-- create_window(config) -->|                                 |
   |                            |-- adapter = create_adapter() -->|
   |                            |                    adapter->initialize(config)
   |                            |<---- window_id -----------------|
   |<--- window_id ------------|                                 |
```

**关键步骤**：
1. `window_manager::create_window(ui_config)` 分配唯一 `window_id`。
2. 根据后端类型创建对应的 `ui_window_adapter`（SDL2/OpenGL/DX12）。
3. 调用 `adapter->initialize(config)` 创建原生窗口。
4. 创建 `window_context`，绑定适配器和空场景。
5. 返回 `window_id` 供后续操作使用。

```cpp
// ✅ Good: 创建窗口的标准流程
auto& wm = ui::window_manager::get();
ui::ui_config cfg;
cfg.title = "My App";
cfg.width = 1280;
cfg.height = 720;
cfg.vsync = true;

auto win_id = wm.create_window(cfg);
auto& ctx = wm.get_window(win_id);

// 绑定场景并添加控件
auto& scene = ctx.get_scene();
scene.init_titlebar(ui::theme_manager::get().active_window_theme(), "My App");

auto btn = scene.add_control<ui::button>(ui::rect{100, 100, 120, 40}, "Click Me");
btn->on_click = []() { /* ... */ };
```

### 1.3 运行阶段

主循环由 `window_manager` 驱动：

```mermaid
flowchart TD
    A[主循环开始] --> B[process_events<br/>SDL 事件泵]
    B --> C[route_sdl_event<br/>按 windowID 路由]
    C --> D[window_context::push_event<br/>线程安全入队]
    D --> E[window_context::drain_events<br/>逐个出队分发]
    E --> F[scene::handle_event<br/>控件事件分发]
    F --> G[window_context::render<br/>渲染管线]
    G --> H[scene::render<br/>控件渲染]
    H --> I[adapter->present<br/>呈现到屏幕]
    I --> J[更新帧统计]
    J --> A
```

**帧循环伪代码**：
```cpp
// window_manager::main_loop() 内部逻辑
while (!should_quit) {
    // 1. 事件泵
    process_events();          // SDL_PollEvent → route by windowID
    
    // 2. 更新所有窗口
    float dt = calculate_delta_time();
    for (auto& [id, ctx] : m_windows) {
        ctx.drain_events();    // 线程安全：出队所有事件 → scene.handle_event
        ctx.get_scene().update(dt);
    }
    
    // 3. 渲染所有窗口
    for (auto& [id, ctx] : m_windows) {
        ctx.render();          // adapter->begin_frame → scene.render → adapter->present
    }
}
```

### 1.4 关闭与销毁阶段

```cpp
// 方式1：关闭单个窗口
wm.close_window(win_id);        // 触发 adapter->shutdown()

// 方式2：程序退出时的完整清理（推荐）
wm.shutdown_all();               // 内部执行：
                                 // 1. font_manager::instance().clear()
                                 // 2. sdl2_font_cache::instance().clear()
                                 // 3. 逆序关闭所有窗口

// 方式3：用户点击关闭按钮
// → SDL_QUIT 事件 → window_context::on_close()
// → adapter->should_close() 返回 true
// → 自动调用 close_window()
```

> ⚠️ **v3.3.0 重要**：必须在 `TTF_Quit()` / `SDL_Quit()` 之前调用 `shutdown_all()`。`shutdown_all()` 会在关闭窗口之前显式释放 `font_manager` 和 `sdl2_font_cache` 的缓存资源，避免静态析构顺序导致的崩溃。

**销毁顺序**（严格的逆序释放）：
1. `font_manager::instance().clear()` — 释放所有缓存字体（调用 `TTF_CloseFont`）。
2. `sdl2_font_cache::instance().clear()` — 释放 LRU 字体缓存。
3. `scene` 中所有控件模型析构（`unique_ptr<model>` 自动释放）。
4. `window_titlebar` 析构。
5. `window_context` 析构（事件队列清空）。
6. `ui_window_adapter::shutdown()` 释放原生资源。
7. `window_id` 从管理器映射中移除。

## 2. 控件生命周期

### 2.1 控件状态机（Mermaid）

```mermaid
stateDiagram-v2
    [*] --> Normal : 创建
    Normal --> Hovered : mouse_enter
    Hovered --> Normal : mouse_leave
    Hovered --> Pressed : mouse_down
    Pressed --> Hovered : mouse_up (hit)
    Pressed --> Normal : mouse_up (miss)
    Normal --> Focused : focus_gain
    Focused --> Normal : focus_loss
    Normal --> Disabled : set_enabled(false)
    Disabled --> Normal : set_enabled(true)
    Normal --> Hidden : set_visible(false)
    Hidden --> Normal : set_visible(true)
```

### 2.2 控件创建与注册

所有内置控件通过 **工厂模式** 创建，自动注册到 `factory_registry`：

```cpp
// 控件头文件中的自动注册宏
// static inline bool _registered = []() {
//     ui::factory_registry::get().register_type<button>("button");
//     return true;
// }();

// 创建控件的三种方式

// 方式1：通过 scene 模板方法（推荐）
auto btn = scene.add_control<ui::button>(rect{0,0,100,40}, "Label");

// 方式2：通过工厂注册表
auto* ctrl = ui::factory_registry::get().create("button");
ctrl->set_text("Label");
ctrl->set_bounds({0, 0, 100, 40});
scene.add_control_model_ptr(std::unique_ptr<ui::control::model>(ctrl));

// 方式3：手动创建（需自行管理内存）
auto model = std::make_unique<ui::control::model>();
auto* btn = new ui::button();
btn->set_text("Label");
btn->set_bounds({0, 0, 100, 40});
model->set_control(btn);
scene.add_control_model_ptr(std::move(model));
```

### 2.3 控件渲染管线

```mermaid
flowchart TD
    A[scene::render] --> B[渲染 titlebar]
    B --> C[遍历 models]
    C --> D{control->is_visible?}
    D -->|否| E[跳过]
    D -->|是| F[push_scissor<br/>裁剪区域]
    F --> G[control->render]
    G --> H[控件内部绘制]
    H --> I[pop_scissor]
    I --> C
```

### 2.4 控件事件分发

事件按 **正序** 分发（先添加的控件先收到事件）：

```cpp
// scene::dispatch_to_controls 内部逻辑
for (auto& model : controls_) {
    if (model->handle_event(event)) break;  // 事件被消费，停止传播
}
```

**事件传播规则**：
1. `scene` 先将事件发给 `titlebar`。
2. 若 titlebar 未消费，逆序遍历所有控件模型。
3. `control::model` 检查 hit_test，更新 hover/press 状态。
4. 委托给 `control_base::handle_event` 处理。
5. 返回 `true` 表示消费事件，停止传播；`false` 继续传播。

## 3. 场景生命周期

### 3.1 场景状态机（Mermaid）

```mermaid
stateDiagram-v2
    [*] --> Inactive : 创建
    Inactive --> Active : on_enter()
    Active --> Paused : on_pause()
    Paused --> Active : on_resume()
    Active --> Inactive : on_exit()
    Inactive --> [*]
    
    Active --> Active : update(dt) / render()
```

### 3.2 场景切换模式

```cpp
// 单窗口多场景切换（如游戏菜单 → 游戏画面）
auto& scene1 = ctx.get_scene();  // 菜单场景

// 切换到游戏场景
scene1.on_pause();               // 暂停菜单（停止更新，但保留状态）

// 创建并激活游戏场景
auto& scene2 = ctx.get_scene();  // 注意：当前实现每个 window_context 只有一个 scene
// 需要通过 scene 的状态管理实现多场景

scene1.on_exit();                // 卸载菜单
scene2.on_enter();               // 激活游戏
```

> ⚠️ **需人工补充**：当前架构中 `window_context` 持有单一 `scene`，多场景管理需要扩展或在应用层自行维护场景栈。

## 4. 主题切换状态机

### 4.1 主题切换流程（Mermaid）

```mermaid
flowchart TD
    A[用户调用 set_active] --> B[查找已注册主题]
    B -->|未找到| C[返回 false]
    B -->|找到| D[更新 m_active 指针]
    D --> E{主题类型?}
    E -->|dark| F[设置 window_theme = fluent_dark]
    E -->|light| G[设置 window_theme = fluent_light]
    F --> H[notify: 回调所有监听器]
    G --> H
    H --> I[控件重绘<br/>自动使用新主题色]
```

### 4.2 主题同步机制

`theme_manager` 管理两套独立但同步的系统：

| 系统 | 职责 | 数据结构 |
|------|------|----------|
| `theme_palette` | 控件颜色（背景、文本、边框等） | 20+ 颜色令牌 |
| `window_theme` | 窗口外壳（标题栏、边框、阴影） | 颜色 + 度量 |

**同步规则**：
- `set_active(name)` 根据 `theme_type` 自动选择对应的 `window_theme`。
- 可通过 `set_window_theme()` 手动覆盖自动选择。
- `on_changed(callback)` 注册监听器，响应主题切换。

```cpp
// ✅ Good: 主题切换最佳实践
auto& tm = ui::theme_manager::get();

// 注册切换回调
tm.on_changed([](const ui::theme& t) {
    std::cout << "Theme switched to: " << t.name << std::endl;
});

// 运行时切换
tm.toggle_light_dark();                    // 同品牌明暗切换
tm.set_active("Material Light");           // 指定主题
tm.set_material_dark();                    // 快捷方法

// 获取当前主题令牌
const auto& pal = tm.palette();
auto btn_bg = pal.primary;
auto btn_text = pal.on_primary;
```

## 5. 后端切换状态机

### 5.1 后端注册与选择

```mermaid
flowchart TD
    A[程序启动] --> B[静态注册<br/>backend_auto_register]
    B --> C[ui_backend_registry<br/>SDL2 → sdl2_context 创建器]
    B --> D[ui_backend_registry<br/>OpenGL → rhi_ui_context 创建器]
    C --> E[用户选择后端]
    D --> E
    E -->|SDL2| F[create_context<br/>返回 sdl2_context]
    E -->|RHI| G[create_context<br/>返回 rhi_ui_context]
    F --> H[adapter->initialize]
    G --> H
```

### 5.2 后端切换注意事项

| 事项 | 说明 |
|------|------|
| **切换时机** | 仅在窗口创建前可选择后端，运行时不可切换 |
| **资源迁移** | 纹理、字体等 GPU 资源不跨后端共享，需重新创建 |
| **特性差异** | RHI 后端支持 SDF 圆角、批处理优化；SDL2 后端更简单直接 |
| **编译条件** | 使用 `#ifdef WINDOW_UI_USE_RHI` / `WINDOW_UI_USE_SDL2` 条件编译 |

## 6. 线程安全模型

### 6.1 线程安全边界

| 组件 | 线程安全 | 说明 |
|------|----------|------|
| `window_context::push_event()` | ✅ 是 | 使用 `std::mutex` 保护事件队列 |
| `window_context::drain_events()` | ✅ 是 | 单线程消费，无需额外锁 |
| `window_manager` | ⚠️ 部分 | 事件泵单线程，但 `create/close` 可能竞争 |
| `control_base` | ❌ 否 | 非线程安全，仅限主渲染线程访问 |
| `theme_manager` | ❌ 否 | 非线程安全，仅限主线程切换 |

### 6.2 跨线程事件投递模式

```cpp
// ✅ Good: 工作线程安全投递事件
void worker_thread(ui::window_id win_id) {
    auto& ctx = ui::window_manager::get().get_window(win_id);
    
    // 线程安全：push_event 使用 mutex
    auto event = ui::ui_event::window_resize(1024, 768);
    ctx.push_event(event);
    
    // 注意：drain_events 仅在主线程调用
}
```

---

**下一步**：请确认本部分内容，我将进入 **Phase 3**：API 核心字典（分批输出）。
