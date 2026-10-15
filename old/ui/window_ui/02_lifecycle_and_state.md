# Window UI 模块：生命周期与状态机

## 1. 窗口生命周期

### 1.1 窗口创建

```cpp
auto& wm = window_manager::get();
ui_config cfg;
cfg.title = "My App";
cfg.width = 1280;
cfg.height = 720;
window_id wid = wm.create_window(cfg);
auto& ctx = wm.get_window(wid);
```

**`ui_config` 关键字段**:
```cpp
struct ui_config {
    std::string title = "WindowUI Application";
    int width = 800;  int height = 600;
    bool resizable = true;  bool vsync = true;
    bool borderless = false;  bool fullscreen = false;
    bool custom_titlebar = false;  // 自绘标题栏
    // ... 还有 x/y/min/max/opacity/transparent 等
};
```

**创建流程**:
1. `window_manager::create_window(const ui_config& cfg)` 调用
2. 为窗口分配唯一 `window_id`
3. 使用 `cfg` 创建原生 SDL 窗口（`SDL_CreateWindow`，含 `SDL_WINDOW_SHOWN`）
4. 创建 `sdl2_window_adapter`，传入 SDL 窗口并接管所有权
5. 初始化适配器：创建 `sdl2_context` / `sdl2_device` / `sdl2_renderer`
6. 创建 `window_context`（绑定适配器 + scene + 事件队列）
7. 设置场景尺寸，应用透明度，初始化标题栏（可选）
8. 注册 `native_id` 到 `window_id` 的映射（供事件路由）
9. 返回 `window_id`（轻量值类型，通过 `wm.get_window(id)` 获取 `window_context&`）

**窗口自动显示**:
- `create_window()` 内部调用 adapter 初始化 → 创建原生窗口（SDL2 后端使用 `SDL_WINDOW_SHOWN` 标志，窗口创建后**立即可见**）
- 用户**无需**额外调用 `show()` 或 `set_visible()` 方法 — 窗口在创建完成后即显示在屏幕上
- 如果创建时设置了 `cfg.x` 和 `cfg.y`，窗口会出现在指定位置；否则由窗口管理器自动定位

**主循环（窗口显示后的持续更新）**:

#### dt — 帧时间（delta time）

`update(float dt)` 的 `dt` 参数代表**上一帧到当前帧的时间间隔**，单位**秒**。

- `dt` 决定了动画速度：`position += speed * dt` 能保证不同帧率下动画速度一致
- `dt = 0.016` ≈ 60 FPS，`dt = 0.033` ≈ 30 FPS
- 使用**实时计时器**而非硬编码值：

```cpp
#include <chrono>

auto& wm = window_manager::get();

// 创建窗口
ui_config cfg;
cfg.title = "My App";
cfg.width = 1280;
cfg.height = 720;
window_id wid = wm.create_window(cfg);

// 主循环 — 实时计时
bool running = true;
auto prev_time = std::chrono::high_resolution_clock::now();
while (running) {
    auto curr_time = std::chrono::high_resolution_clock::now();
    float dt = std::chrono::duration<float>(curr_time - prev_time).count();
    prev_time = curr_time;

    wm.process_events();
    wm.update(dt);           // ← dt = 实时帧时间（秒）
    wm.render_all();
}
```

> 示例中的 `0.016f` 只是硬编码的 60fps 近似值，**不要用于生产代码**。
> 始终使用 `std::chrono` 或其他计时器计算实时 `dt`。
> `dt` 值一般 ≤ 0.05（上限 50ms ≈ 20fps），防止窗口最小化后 dt 过大导致物理跳跃。

**主循环各阶段说明**:

| 阶段 | 方法 | `dt` 的作用 |
|------|------|-------------|
| 事件处理 | `process_events()` | 不涉及 `dt`（事件驱动，非时间驱动） |
| 状态更新 | `update(float dt)` | `dt` 传入每个 `scene::update(dt)` — 驱动 `progress_bar` 动画速度、`dropdown` 过渡时长、`sidebar` 搜索过滤帧率等 |
| 渲染 | `render_all()` | 不涉及 `dt`（渲染按帧进行，不依赖时间缩放） |

> **重要区别**：`create_window()` 只负责**创建并显示**窗口。持续的**更新和重绘**由主循环中的 `process_events()` / `update()` / `render_all()` 驱动。没有主循环，窗口将显示但不会响应输入或重绘。

**后处理**:
- 注册到 `window_manager` 的窗口表（`m_windows` / `m_native_id_map`）
- 如果是第一个窗口，自动设为焦点窗口（`m_focused`）
- scene 通过 `bind_window(id)` 绑定 `window_id`

### 1.1a `register_window()` — 外部适配器注册（高级用法）

当需要自定义 SDL 窗口创建流程时（如嵌入第三方窗口、创建特殊风格的窗口），
可使用 `register_window()` 注册外部创建的适配器：

```cpp
// 1. 手动创建 SDL 窗口（使用 RHI 层的 sdl2::window）
auto sdl_win = std::make_unique<sdl2::window>(
    "Advanced", 800, 600,
    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
    SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE,
    win::backend_rendering::sdl2
);

// 2. 创建适配器（owns_window = true，由适配器管理窗口生命周期）
auto adapter = std::make_unique<sdl2_window_adapter>(
    sdl_win.release(), true
);

// 3. 初始化适配器
ui_window_adapter_config adapter_cfg;
adapter_cfg.enable_vsync = true;
if (!adapter->initialize(adapter_cfg)) {
    // 处理失败
}

// 4. 注册到 window_manager
window_id wid = wm.register_window(std::move(adapter), "Advanced Window");
```

> 注意：对于常规窗口，更推荐使用 `create_window(cfg)` 一站式创建。
> `register_window()` 仅适用于需要精细控制 SDL 窗口创建参数的高级场景。

### 1.2 窗口关闭

```cpp
wm.close_window(wid);
// 或：ctx.on_close() 触发关闭事件
```

**关闭流程**:
1. `on_close()` 向事件队列推送 `window_event_type::close` 事件
2. `drain_events()` 中处理 close 事件 → 调用 `wm.close_window(m_id)`
3. `close_window()` 直接从 `m_windows` 和 `m_native_id_map` 移除记录
4. `unique_ptr<window_context>` 析构 → adapter/device/scene 依次释放

> 注：`close_window()` 不调用 `scene::on_exit()`，scene 的生命周期由 `window_context` 析构自动管理。

### 1.3 窗口无边框与重建

无边框窗口有两种设置方式：**创建时静态设置** 和 **运行时动态切换**。

#### 创建时设置

```cpp
ui_config cfg;
cfg.title = "Borderless App";
cfg.width = 1280;
cfg.height = 720;
cfg.borderless = true;                // 创建时直接指定无边框
cfg.custom_titlebar = true;           // 配合自定义标题栏（scene.init_titlebar）
window_id wid = wm.create_window(cfg);
```

创建时设置 `borderless = true` 后，原生窗口在创建时即添加 `SDL_WINDOW_BORDERLESS` 标志，
窗口直接以无边框形式显示，**不涉及重建**。

#### 运行时切换

```cpp
auto& ctx = wm.get_window(wid);
ctx.set_borderless(true);             // 切换为无边框
ctx.set_borderless(false);            // 恢复有边框
```

#### 后端实现差异

不同后端对运行时切换边框的支持不同：

| 后端 | 行为 | 是否重建 device |
|------|------|-----------------|
| **SDL2** | 销毁旧窗口和渲染器 → 用新标志创建新窗口 → 创建新渲染器 → 创建新 device | **是**（完整重建） |
| **RHI** | 依赖底层平台 API（待实现） | 待定 |

**SDL2 后端切换流程（sdl2_context::set_borderless）**:

```
set_borderless(true)
  ├─ 1. 保存当前窗口状态（title、position、size、flags）
  ├─ 2. m_device.reset()           ← 释放旧的 device/renderer（P1 修复防悬垂）
  ├─ 3. SDL_DestroyRenderer()
  ├─ 4. SDL_DestroyWindow()        ← 销毁旧窗口
  ├─ 5. SDL_CreateWindow(new_flags) ← 用新标志创建新窗口
  ├─ 6. SDL_CreateRenderer()
  └─ 7. 创建新的 sdl2_device        ← 绑定新渲染器
```

> **重要**：运行时切换边框**会重建 device 和渲染器**（SDL2 限制）。所有纹理、字体等 GPU 资源在重建后需要重新创建。
> 但 `window_context` 实例本身保持同一引用不变，scene 和控件树不重建。
>
> **性能影响**：运行时切换边框代价较高（窗口重建），建议在窗口创建时通过 `cfg.borderless` 设置而非频繁切换。

#### 无边框 + 自定义标题栏

无边框窗口通常配合 `custom_titlebar` 使用，以实现自绘标题栏：

```cpp
// 创建时（推荐）
cfg.borderless = true;
cfg.custom_titlebar = true;          // 启用自定义标题栏
window_id wid = wm.create_window(cfg);
auto& ctx = wm.get_window(wid);
ctx.get_scene().init_titlebar(wtheme, "App", &ctx);  // 用 scene 的标题栏

// 运行时可单独切换标题栏
cfg.custom_titlebar = false;         // 使用系统标题栏
```

#### 无边框窗口的事件

无边框窗口下，窗口的**拖拽移动**和**缩放**由 `window_titlebar` 控件处理：
- 标题栏区域 **鼠标按下 + 拖拽** → 调用原生窗口拖拽 API（`SDL_SetWindowPosition`）
- 窗口**缩放**：无边框窗口不支持原生缩放，需要自行实现缩放手柄

### 1.4 窗口透明与背景透明

窗口透明涉及两个独立的概念：**窗口整体透明度**（`opacity`）和 **窗口背景透明**（`transparent_bg`）。

#### 1.4a 窗口整体透明度（opacity）

`opacity` 控制窗口作为一个整体的不透明度，影响窗口内**所有内容**（包括标题栏、控件、边框等）。

```cpp
// 创建时设置
ui_config cfg;
cfg.opacity = 0.85f;                  // 窗口 85% 不透明（0.0=完全透明，1.0=完全不透明）

// 运行时调整
auto& ctx = wm.get_window(wid);
ctx.set_opacity(0.5f);                // 窗口 50% 透明
ctx.set_opacity(1.0f);                // 恢复完全不透明
```

**实现**：SDL2 后端通过 `SDL_SetWindowOpacity(window, opacity)` 设置。

**效果**：
- 整个窗口（内容 + 边框 + 标题栏）按比例透明显示
- 操作**不改变**窗口内容的 alpha 值，仅影响最终合成
- 适用于启动画面、临时弹窗、画中画等场景

#### 1.4b 窗口背景透明（transparent_bg）

`transparent_bg` 控制窗口背景区域（未被控件覆盖的部分）是否透明。

```cpp
ui_config cfg;
cfg.transparent_bg = true;            // 窗口背景透明（仅 SDL2 后端，有平台限制）
```

**当前状态**：

| 后端 | `transparent_bg` 支持 | 说明 |
|------|----------------------|------|
| **SDL2** | **字段已声明，后端尚未实现** | `ui_types.h` 中定义了 `transparent_bg` 字段，但 `sdl2_context` 初始化时未做处理。需要对应平台 SDL 支持 `SDL_WINDOW_TRANSPARENT` 标志（Win10+ / macOS / X11） |
| **RHI** | 未实现 | 待开发 |

> `transparent_bg` 与 `opacity` 的**区别**：
> - `opacity` = 窗口整体透明度（GPU 合成层级的 alpha）
> - `transparent_bg` = 窗口背景区域像素的 alpha 通道（通过 `clear_color` 的 alpha 值控制绘制区域的透明度）
> - 两者可以组合使用：透明背景 + 低透明度窗口

### 1.5 事件处理流程与窗口关闭检测

#### 1.5a `ui::ui_event` 的对象模型与使用方式

**`ui::ui_event` 是什么**：

`ui_event` 是一个**值类型结构体**（定义在 `core/ui_event.h`），包含事件类型和对应的数据变体：

```cpp
struct ui_event {
    ui_event_type type;                     // 事件类型（mouse_down / key_down / text_input ...）
    uint32_t source_window_id;              // 来源窗口的原生 SDL ID（非 window_id）

    // 类型安全的访问器：
    const ui_mouse_data*  mouse()  const;   // 鼠标事件数据（位置、按钮、滚轮）
    const ui_key_data*    key()    const;   // 键盘事件数据（键码、修饰符、重复）
    const ui_text_data*   text()   const;   // 文本输入事件数据（UTF-8 字符串）
    const ui_focus_data*  focus()  const;   // 焦点事件数据（获得/失去焦点）
    const ui_window_data* window() const;   // 窗口事件数据（关闭/移动/缩放）
    const ui_custom_data* custom() const;   // 自定义事件数据（void* user_data）
};
```

**两种方式获得 `ui_event`**：

| 方式 | 来源 | 适用场景 |
|------|------|----------|
| **SDL 事件转换** | `process_events()` 内部自动完成 | 所有用户输入（鼠标点击、键盘按键、文本输入） |
| **程序主动创建** | 使用 `ui_event` 的工厂方法 | 模拟输入、自定义指令、场景间通信 |

**程序主动创建 `ui_event` 的工厂方法**：

```cpp
// 鼠标事件
auto e1 = ui_event::mouse_move(100, 50);            // 鼠标移动到 (100,50)
auto e2 = ui_event::mouse_down(100, 50, 1);          // 左键按下 (x, y, button=1)
auto e3 = ui_event::mouse_up(100, 50, 1);            // 左键释放
auto e4 = ui_event::mouse_wheel(0, -3);              // 滚轮向下 3 格

// 键盘事件
auto e5 = ui_event::key_down(static_cast<int>(ui_key_code::escape));
auto e6 = ui_event::key_up(static_cast<int>(ui_key_code::space));
auto e7 = ui_event::text_input("你好");               // 文本输入

// 焦点事件
auto e8 = ui_event::focus_gained();
auto e9 = ui_event::focus_lost();

// 窗口事件
auto e10 = ui_event::window_close();                  // 窗口关闭

// 自定义事件（携带用户数据的通用通道）
auto e11 = ui_event::create(ui_event_type::custom,    // 类型标记为 custom
    nullptr, nullptr,                                  // 不携带标准数据
    reinterpret_cast<void*>(my_command));              // 通过 user_data 传递自定义指令
```

---

**用户代码中的 `ui::ui_event event;` 怎么用**：

回到你的代码模式：

```cpp
ui::ui_event event;              // ← 这是一个可复用的空事件对象
while (running) {
    wm.process_events();         // ① SDL 事件管道（完全独立，内部创建自己的 ui_event）
    scene_manager.update(event); // ② 你自己创建的 event 传给你的 Scene_Manager
    wm.render_all();             // ③ 渲染
}
```

这个 `event` 对象最典型的用法是**程序化地向你的 scene/system 发送指令**。
`Scene_Manager::update(event)` 内部在收到特定事件时可以触发相应逻辑：

```cpp
// 在你的 Scene_Manager 中：
void Scene_Manager::update(ui::ui_event& event) {
    if (event.type == ui::ui_event_type::custom) {
        // 收到了一个自定义指令
        auto* cmd = reinterpret_cast<MyCommand*>(event.custom()->user_data);
        handle_command(cmd);
        event.type = ui::ui_event_type::none;  // 消费后重置
    }
    // 正常更新当前场景
    // 注意：使用实时 dt（scene 的 update(float dt) 需要帧时间）
    // 这里演示的是硬编码值，实际应通过 wm.update(dt) 获取实时 dt
    if (current_scene_) {
        current_scene_->update(dt_);  // dt_ 由 Scene_Manager 内部计时器更新
    }
}
```

而**什么时候向这个 `event` 写入数据**取决于你的架构设计：

**实用场景举例**：

| 场景 | 做法 | 代码 |
|------|------|------|
| **键盘快捷键触发命令** | 在 scene 的 `handle_event()` 中捕获按键，填入自定义事件 | `event = ui_event::create(ui_event_type::custom, ...);` |
| **模拟按钮点击**（测试用） | 创建一个鼠标按下事件，直接传给场景 | `scene.handle_event(ui_event::mouse_down(x, y, 1));` |
| **切换场景信号** | 在逻辑层调用时填入切换指令 | `event = ui_event::create(custom, ..., (void*)"switch_scene");` |

**完整示例：模拟点击某个按钮**：

```cpp
// 程序化模拟在位置 (200, 150) 处单击左键
ui::ui_event click = ui_event::mouse_down(200, 150, 1);

// 直接传给 scene 的事件处理（不走 SDL 管道，不经过 process_events）
auto& s = wm.get_window(wid).get_scene();
s.handle_event(click);     // scene 会检测哪个控件在此位置，触发其点击

// 再释放
s.handle_event(ui_event::mouse_up(200, 150, 1));
```

---

**`process_events()` 的内部管道（不需要用户参与）**：

```
SDL_PollEvent(&sdl_event)
  └→ event_converter_->convert(&sdl_event, ui_e, native_id)  → bool
       ├→ true（成功转换）
       │    └→ 查找 native_id → 找到 window_context
       │         └→ ctx->push_event(std::move(ui_e))    ← 投递到队列
       │              └→ 在 drain_events() 中分发到 scene::handle_event()
       │                   └→ scene 按优先级发送给标题栏 → 控件
       └→ false（无法转换，如 quit 事件特殊处理）
            └→ is_quit_event() → ctx->on_close()
```

> `process_events()` 内部创建自己的 `ui_event` 实例，**不读取**也不修改你的 `event` 变量。
> 你的 `event` 变量是独立的工具，用来让你的业务代码（如 `Scene_Manager`）在不经过 SDL 管道的情况下通信。

#### 1.5b 检测窗口关闭事件

当用户点击窗口关闭按钮（×）或按下 Alt+F4 时：

**事件源** → **`route_native_event()` 处理** → **用户检测**

```
用户点击   → SDL 产生 SDL_WINDOWEVENT_CLOSE
关闭按钮  
             ① route_native_event() 收到事件
                ├─ convert(&sdl_event, ui_e, native_id) → ui_event_type::window_close
                ├─ 全局监听器可拦截（return true 阻止关闭）
                └─ 未拦截 → ctx->on_close()
                     ├─ scene->on_exit()       ← 场景清理（用户可重写）
                     └─ close_window(m_id)     ← 从窗口表移除，window_count--
```

**检测窗口关闭的唯一可靠方式**：

> 窗口关闭事件在 `route_native_event()` 层被拦截，**不进入** `scene::handle_event()` 管道。
> 场景的关闭清理在 `on_exit()` 中处理，而非 `handle_event()`。

| 方式 | 代码实现 | 窗口关闭事件是否到达 | 场景关闭时机 |
|------|---------|---------------------|-------------|
| **A. 检查窗口数量**（推荐，最简洁） | `if (wm.window_count() == 0) break;` | 不进入事件队列 | `scene::on_exit()` 自动调用 |
| **B. 全局事件监听器拦截** | 检查 `e.type == window_close` 可阻止关闭 | 在 `route_native_event` 层拦截 | `return true` 阻止关闭（不消费则 `on_exit` 触发） |
| **C. Scene 重写 `on_exit()`** | 在场景退出时做清理工作 | 不进入事件队列 | `on_exit()` 由 `on_close()` 调用 |

---

**方式 A — 检查窗口数量（推荐，最简洁）**：

```cpp
bool running = true;
while (running) {
    wm.process_events();
    wm.update(dt);
    wm.render_all();

    // 所有窗口关闭后自动退出
    if (wm.window_count() == 0) {
        running = false;
        print(MES::_inf, "[main] 所有窗口已关闭，退出");
    }
}
```

**原理**（修复后）：用户点击关闭按钮 → `route_native_event()` 检测到 `window_close` → 调用 `window_context::on_close()` → `scene::on_exit()`（场景退出）→ `close_window()`（从窗口表移除）→ `window_count()` 减为 0 → 主循环检测到 → 退出。

---

**方式 B — 全局事件监听器拦截（阻止关闭 / 确认对话框）**：

```cpp
auto& wm = window_manager::get();

// 注册全局事件监听器（在 window_close 处理之前调用）
wm.add_global_event_listener(
    [](window_id source, const ui_event& e) -> bool {
        if (e.type == ui_event_type::window_close) {
            print(MES::_inf, "[main] 窗口准备关闭 - wid=" +
                  std::to_string(source.value()));

            // 返回 true 可阻止窗口关闭（如需"未保存修改"对话框）
            // return true;   ← 阻止关闭
            // return false;  ← 允许关闭（默认）
        }
        return false;  // 不拦截，让关闭继续
    }
);
```

> **注意**：全局事件监听器在 `route_native_event()` 的 `on_close()` 调用**之前**执行：
> - `return true` → **消费事件**，`on_close()` **不会**被调用，窗口保持打开
> - `return false` → `on_close()` 执行 → 场景退出 → 窗口关闭

---

**方式 C — Scene 重写 `on_exit()`（清理自定义资源）**：

窗口关闭时，close 事件不进入 `scene::handle_event()`，而是直接触发 `scene::on_exit()`。
场景应该在 `on_exit()` 中做资源清理：

```cpp
class MyScene : public ui::scene {
public:
    void on_enter() override {
        print(MES::_inf, "[Scene] 场景进入，初始化资源");
    }

    void on_exit() override {
        print(MES::_inf, "[Scene] 场景退出，清理资源");
        // ← 你的 "退出场景" 日志在此处触发
        // 在这里保存数据、释放资源、通知场景管理器等
        save_unsaved_data();
        release_resources();
    }
};
```

场景不需要手动关闭窗口 — `on_close()` → `close_window()` 由 `route_native_event()` 自动完成。

**对于 `scene_manager` 架构**：在 `on_exit()` 中通知 `Scene_Manager` 执行场景切换：

```cpp
void on_exit() override {
    print(MES::_inf, "[Scene] 退出场景");
    if (auto* mgr = get_manager()) {
        mgr->on_scene_exit(get_name());  // 通知管理器
    }
}
```

> **关键**：不要试图在 scene 的 `handle_event()` 中捕获窗口关闭。
> 关闭事件由 `route_native_event()` 直接处理，不经过事件队列。
> 使用 `on_exit()` 做关闭时的清理工作。

#### 1.5c 完整示例：从创建到优雅退出

```cpp
#include <ui/Window/window_manager.h>

int main() {
    auto& wm = ui::window_manager::get();

    // 1. 创建窗口（自动显示）
    ui::ui_config cfg;
    cfg.title = "My App";
    cfg.width = 1280;
    cfg.height = 720;
    cfg.resizable = true;
    cfg.borderless = false;
    ui::window_id wid = wm.create_window(cfg);

    // 2. 初始化标题栏（可选）
    auto& ctx = wm.get_window(wid);
    ctx.get_scene().init_titlebar(
        theme_manager::get().active_window_theme(),
        "My App",
        &ctx
    );

    // 3. 添加控件
    ctx.get_scene().add_control<button>("Hello")
        ->set_bounds({100, 100, 100, 30});

    // 4. 主循环 — 优雅退出
    bool running = true;
    auto prev_time = std::chrono::high_resolution_clock::now();
    while (running) {
        // dt = 实时帧时间（秒），驱动动画/状态更新
        auto curr_time = std::chrono::high_resolution_clock::now();
        float dt = std::chrono::duration<float>(curr_time - prev_time).count();
        prev_time = curr_time;

        wm.process_events();        // 泵送事件（含窗口关闭检测）
        wm.update(dt);              // 更新动画/状态（按实际帧时间）
        wm.render_all();            // 渲染画面

        // 当所有窗口关闭时退出（用户点击X / Alt+F4）
        if (wm.window_count() == 0) {
            running = false;
        }
    }

    // 5. 清理（window_manager::shutdown_all() 在析构时自动调用）
    print(MES::_inf, "[main] 程序正常退出");
    return 0;
}
```

> **关键**：窗口关闭和程序退出是两个步骤。
> - 用户点击关闭按钮 → 窗口关闭（`window_count--`）
> - 主循环检测到 `window_count == 0` → 退出循环 → 程序结束
> - 用 `while(true)` 而不检查退出条件是导致窗口关闭后程序不终止的常见原因

#### 1.5d 主循环中各步骤的职责与顺序

```
while (running) {
    ┌─────────────────────────────────────┐
 ① │ wm.process_events();                │ ← 泵送 SDL 事件队列
    │   ├─ SDL_PollEvent 循环             │    将原始事件转换为 ui_event
    │   ├─ route_native_event()           │    通过 native_id 路由到对应窗口
    │   ├─ is_quit_event() → on_close()   │    处理系统退出
    │   └─ push_event() → 窗口事件队列    │    投递常规事件
    ├─────────────────────────────────────┤
 ② │ wm.update(dt);                      │ ← 更新窗口场景
    │   └─ 遍历窗口                       │
    │        └─ drain_events()            │    分发事件队列到 scene
    │        └─ scene::update(dt)         │    更新场景逻辑/动画
    ├─────────────────────────────────────┤
 ③ │ wm.render_all();                    │ ← 渲染所有窗口
    │   └─ 遍历窗口                       │
    │        └─ adapter->begin_frame()    │    开始帧
    │        └─ scene->render(renderer)   │    控件绘制
    │        └─ adapter->end_frame()      │    结束帧 + presenter()
    └─────────────────────────────────────┘
}
```

> 注意：只有在 `process_events()` 之后调用 `update()` 后再调用 `render_all()`，
> 窗口才会正常响应输入并更新画面。缺少任一环节都会导致窗口无响应或白屏。

### 2.1 创建与添加

```cpp
// 方法1：一步创建+添加，带文本参数（set_text 转发到 button）
auto* btn = scene.add_control<button>("Click");

// 方法2：创建+添加，不带文本
auto* label = scene.add_control_model<label>();

// 方法3：先创建 model 再手动添加
auto model_ptr = std::make_unique<control::model>();
model_ptr->load(button::get_static_type());
auto* btn = model_ptr->get<button>();
scene.add_control_model_ptr(std::move(model_ptr));
```

**创建流程**（`add_control<T>(args...)` 为例）:
1. `scene` 内部 `new control::model()` + `model.load(T::get_static_type())`
2. `factory_registry::instance().create_control(type)` 根据 `control_type` 创建控件实例
3. 调用 `ctrl->set_text(std::forward<Args>(args)...)` 转发文本参数
4. `controls_.push_back(std::unique_ptr<control::model>(model))` 注册到场景
5. 返回 `T*`（直接访问底层 `control_base` 子类）
6. 触发 `control_base::enter()` 生命周期钩子

### 2.3 渲染

```cpp
scene.render(renderer);
```

**渲染流程**:
1. 场景遍历 `controls_` 列表（当前控件索引顺序）
2. 对每个控件调用 `model::render(renderer)` → `control_base::render(renderer)`
3. 控件调用 `renderer->draw_*` 方法进行绘制
4. **容器控件**（panel/container）额外遍历子控件，使用 `push_scissor()` 裁剪到内容区域
5. **panel 折叠模式**：仅渲染标题栏 + 折叠指示器（▶/▼），子控件不渲染
6. `text_editor` 等复杂控件按多图层渲染（背景 → 选中区域 → 文本 → 光标 → 行号 → 小地图）
7. `sidebar` 多图层渲染：
   - 展开模式：背景 → 右边框 → Tab 栏 → 搜索栏 → 内容区域（递归 section/item）→ 滚动条 → 拖拽手柄
   - 折叠图标模式：仅渲染每个 section 首项的首字母图标

### 2.4 事件处理

```cpp
scene.dispatch_to_controls(event);
```

**事件分发流程**（P 层 + 文档修复后）:
1. Tab 键预处理：检查 `event.type == key_down && key == Tab/Shift+Tab`
2. 如果是 Tab 键：调用 `scene::navigate_focus(reverse)` 进行深度优先焦点导航 → **终止分发**
3. 如果不是 Tab 键：
   - 遍历 `controls_` 正序（先添加的控件先处理）
   - 对每个控件，调用 `model::handle_event(event)` → `control_base::handle_event(event)`
   - 如果控件是**容器**（panel/container），**逆序** 分发子控件（Z-order 覆盖优先，最后添加的子控件先接收事件）
   - 只要任一控件的 `handle_event` 返回 `true`，立即终止分发

**panel 特殊事件处理**:
- 折叠指示器/标题栏点击 → `toggle_collapsed()` → 返回 `true`
- 折叠状态：不转发事件给子控件，仅判断命中测试
- 展开状态：**逆序** 遍历子控件，命中则转发（与 container 模式一致）

### 2.5 焦点管理

```cpp
scene.navigate_focus(bool reverse = false);
```

**焦点导航流程**（P3-4 新增）:
1. Tab 键 → `navigate_focus(false)` 正向遍历
2. Shift+Tab → `navigate_focus(true)` 逆向遍历
3. 从当前焦点控件出发，深度优先遍历控件树
4. 跳过非 `is_focusable()` 的控件（返回 false 的控件）
5. 找到第一个可聚焦的控件 → 调用 `set_focused(true)` + 取消旧焦点
6. 容器的子控件递归遍历
7. **支持的控件**：`button`、`text_input`、`text_editor`、`dropdown`、`sidebar`
8. **键盘导航**：Enter = 激活，Escape = 取消焦点，↑↓←→ = 控件内导航

### 2.5a panel 子控件管理

```cpp
panel.add_child(child_control);     // 添加子控件
panel.remove_child(child_control);  // 移除子控件
panel.clear_children();             // 清空子控件
auto& children = panel.children();  // 获取子控件列表（只读）
```

**子控件生命周期**:
1. `add_child()` 将子控件指针存入 `children_` 容器（**非拥有**，由 `scene` 管理生命周期）
2. 子控件渲染时使用 `push_scissor(content_rect)` 裁剪到面板内容区域
3. 事件分发：展开状态下**逆序**遍历子控件，命中则转发
4. `clear_children()` 仅清空容器，不触发 `exit()`（子控件仍归 `scene` 管理）

### 2.5b panel 折叠功能

```cpp
panel.set_collapsible(true);         // 启用折叠
panel.set_collapsed(true);           // 折叠
panel.toggle_collapsed();            // 切换折叠/展开
panel.set_on_collapse_changed(cb);   // 折叠状态变化回调
```

**折叠状态生命周期**:
1. 折叠状态：仅渲染标题栏（高度 = `header_height_`），子控件不渲染
2. 展开状态：渲染完整面板（背景 + 标题栏 + 子控件）
3. 标题栏点击 → `toggle_collapsed()` → 触发 `on_collapse_changed_` 回调
4. `get_content_rect()` 根据折叠状态返回正确的可用区域

### 2.6 sidebar 控件生命周期

```cpp
auto* sb = scene.add_control_model<sidebar>();
// 添加分区、Tab、配置
sb->add_section(section);
sb->add_tab(tab);
sb->set_show_search(true);
sb->set_resizable_right(true);
```

**sidebar 创建与配置**:
1. `scene.add_control_model<sidebar>()` 创建控件实例，返回 `sidebar*`
2. 添加 `sidebar_section`（支持递归嵌套 `children`）和 `sidebar_tab`
3. 配置选项：搜索栏、Tab 栏、双边缘拖拽、折叠图标模式
4. 控件注册后获得 `scene` 和 `window_id` 引用

**sidebar 状态机**:
- `collapsed_to_icons_`：折叠/展开模式切换
- `selected_item_id_` / `selected_tab_id_`：当前选中项
- `has_focus_`：焦点状态（支持键盘导航）
- `scroll_offset_`：滚动位置
- `search_text_`：搜索过滤文本

**sidebar 渲染流程**:
1. 背景绘制
2. Tab 栏（可选）：水平排列 Tab，选中态高亮
3. 搜索栏（可选）：搜索图标 + 输入文本/占位符
4. 内容区域：递归渲染 section → item（支持缩进嵌套）
5. 滚动条（内容溢出时显示）
6. 拖拽手柄（右边缘/左边缘可选）

**sidebar 事件处理**:
- 拖拽优先：左/右边缘拖拽调整宽度，滚动条拖拽
- Tab 栏点击 → 切换 Tab
- 内容区域点击 → 选中 item + 触发回调
- 键盘导航：↑↓ 选择、←→ 折叠/展开 section、Enter 激活、Escape 取消焦点
- 鼠标滚轮 → 滚动内容

### 2.7 移除

```cpp
scene.remove_control(btn.get());
```

**移除流程**:
1. `scene` 从控件列表移除
2. 触发 `control_base::exit()` 生命周期钩子
3. 释放控件的主题引用、字体引用
4. 如果控件当前有焦点，自动转移焦点到下一个可聚焦控件
5. 如果是容器，子控件递归退出

### 2.8 销毁

```cpp
// scene 析构或显式调用 clear_controls()
scene.clear_controls();
```

**销毁流程**:
1. 遍历所有 `model` 实例，触发 `exit()` 钩子
2. 释放模型持有的 `shared_ptr<control_base>`
3. 引用计数归零时，`control_base` 析构函数自动释放纹理、字体引用
4. 清理焦点状态（如果有焦点控件）
5. 清空控件列表

## 3. Scene 生命周期

### 3.1 创建

```cpp
scene s;                        // 默认构造
s.bind_window(wid);             // 绑定窗口
s.set_size(1280, 720);          // 设置尺寸
s.init_titlebar(wtheme, "App", &ctx); // 初始化标题栏（可选）
s.on_enter();                   // ⚠ 必须！否则 render() 不执行
```

**初始化流程**:
1. 默认构造：`state_ = inactive`，空控件列表，无焦点
2. `bind_window(window_id)` 设置 `m_bound_window`
3. `set_size(w, h)` 设置场景尺寸
4. 控件通过 `scene.add_control<T>()` 逐个添加
5. **`on_enter()` 设置 `state_ = active`** — `render()` 和 `update()` 均检查此状态

> **⚠ 关键**：`scene::render()` 第一行检查 `if (state_ != scene_state::active) return;`。忘记调用 `on_enter()` 是窗口纯黑的最常见原因。`window_manager::create_window()` 不会自动调用 `on_enter()`。

### 3.2 更新循环

```text
while (running) {
    wm->process_events();    // 1. 事件处理
    wm->update(dt);          // 2. 场景更新
    wm->render_all();        // 3. 场景渲染
}
```

**process_events**:
1. `window_manager` 遍历窗口表
2. 对每个窗口调用 `event_converter::convert()` 转换 SDL 事件 → `ui_event`
3. 根据 `source_window_id` 路由到对应 `window_context`
4. `window_context::push_event()` 入队
5. 后续 `window_context::drain_events()` 批量分发

**update**:
1. 遍历 `controls_` 更新状态
2. `progress_bar` 不确定模式条纹动画（`update(float dt)` 循环移动偏移量）
3. `dropdown` 动画（例如展开/收起过渡）
4. `sidebar` 搜索过滤缓存重建（当搜索文本变化时）

**render**:
1. 清屏（背景色）
2. 遍历 `controls_` 渲染每个控件
3. 自定义标题栏渲染（如果有 `window_titlebar`）
4. 调用 `present()` 交换缓冲区

### 3.3 场景切换

```cpp
// 方式1：移除所有控件，重新添加新控件
// （当前无 clear_controls()，需逐个 remove_control 或重建 scene）

// 方式2：通过 scene state 控制
s.set_state(scene_state::inactive);  // 暂停旧场景
s.on_exit();                          // 触发退出
// ... 添加新控件 ...
s.on_enter();                         // 触发进入
s.set_state(scene_state::active);
```

**切换流程**:
1. 旧场景 `on_exit()` → `state_ = inactive`（不再更新/渲染）
2. 通过 `remove_control()` 移除旧控件（或重建 scene）
3. 添加新控件 → 触发 `enter()` 钩子
4. 焦点复位（如果没有显式设置焦点）

## 4. 主题切换生命周期

### 4.1 主题注册

```cpp
auto& tm = theme_manager::get();               // 单例，构造时自动初始化
theme_palette fluent = create_fluent_theme();
tm.register_theme("Fluent", fluent);          // 注册主题名 → theme_palette
tm.register_theme("Material", create_material_theme());

// 内置主题快捷注册（无需手写 palette）
tm.set_fluent_light();
tm.set_fluent_dark();
tm.set_material_light();
tm.set_material_dark();
```

### 4.2 主题切换流程

```cpp
tm.set_active("Catppuccin");       // 设置为主题
// 或
tm.toggle_light_dark();            // 在明暗主题间切换
```

1. `theme_manager` 查找主题名
2. 验证控件的 `pal` 结构（主题系统是否可用）
3. 同步更新所有窗口的主题
4. 通知所有 `scene` 重绘
5. 控件在下次渲染时使用新主题的配色

### 4.3 主题色用 Fallback 链

```text
主题调色板 → 渲染器默认色 → color::from_hex(0x...) → 系统默认色
```

- 运行时解析：控件优先使用主题 `pal` 中的颜色
- 回退机制：如果主题色缺失，使用 `color::from_hex()` 硬编码回退值（P2 修复：消除 6 处硬编码 RBG，改为运行时解析）

## 5. 后端切换生命周期

### 5.1 后端注册（不限制）

```cpp
// backend_registry.h
// register_all_backends() 注册所有可用后端
register_all_backends();

// 或按需注册
register_backend<sdl2_backend>("SDL2");
register_backend<rhi_backend>("RHI");
```

### 5.2 后端选择

```cpp
// 通过 ui_config 或外部 adapter 选择后端
// 当前后端在编译时确定，通过 adapter 类型体现
window_id wid = wm.create_window(cfg);          // 默认后端（SDL2，一站式创建）

// 高级：通过 register_window 手动绑定适配器
auto sdl_win = std::make_unique<sdl2::window>(
    "Custom", 800, 600,
    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
    SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE,
    win::backend_rendering::sdl2
);
auto adapter = std::make_unique<sdl2_window_adapter>(sdl_win.release(), true);
adapter->initialize({});
window_id wid2 = wm.register_window(std::move(adapter), "Custom");
```

### 5.3 切换限制

- **不支持运行时切换后端**（当前设计）。切换后端需要销毁所有窗口并重新创建。
- 多窗口可以**同时使用不同后端**，但切换时需要全局重建。

## 6. 资源生命周期管理（审查修复后）

### 6.1 纹理（Texture）

```text
创建: ui_device::create_texture() → unique_ptr<ui_texture>
          ↑ 创建后存入 shared_ptr（控件持有），所有权自动管理
销毁: unique_ptr 析构 → sdl2/rh 后端析构 → m_on_destroy 回调 → m_texture_count--
```

### 6.2 字体（Font）

```text
创建: font_manager::register_font() → 注册骨架（不接管所有权）
          ↑ 实际加载在首次使用时
销毁: font_manager::clear() → 清理所有缓存
      sdl2_font_cache::instance().clear() → 清理 SDL2 字体缓存
      m_on_destroy 回调 → m_font_count--
```

### 6.3 窗口适配器

```text
创建: window_manager 创建 window_context 时同时创建
销毁: window_manager 析构 → 遍历窗口表 → 逐个销毁适配器
```

### 6.4 事件队列（event_converter）

```text
创建: window_manager 初始化时创建（P3-2 解耦后）
      ↑ event_converter 实例注入到 window_manager
销毁: window_manager 析构时销毁
```

### 6.5 控件与 Model

```text
创建: scene.add_control<T>(args...) 或 scene.add_control_model<T>()
      ↑ scene 内部 new model() → model.load(type) → factory_registry.create_control(type)
      ↑ model 通过 unique_ptr<model> 存入 scene.controls_ 容器（scene 拥有所有权）
销毁: scene 析构 → controls_ 逐个析构 → model 析构 → unique_ptr<control_base> 析构
      或显式 scene.remove_control(model_ptr) → 立即从列表移除
```

### 6.6 析构顺序（P1 修复：C-1 静态析构修复）

```cpp
// window_manager::shutdown_all()
void shutdown_all() {
    // 1. 逆序关闭所有窗口
    for (auto it = m_windows.rbegin(); it != m_windows.rend(); ++it) {
        it->second.reset();  // window_context 析构 → adapter + device + scene 依次释放
    }
    m_windows.clear();
    m_native_id_map.clear();
    
    // 2. 释放字体管理器（P1 修复，必须在 TTF_Quit 之前）
    font_manager::instance().clear();
    sdl2_font_cache::instance().clear();
    
    // 3. 清理事件转换器
    m_event_converter.reset();
}
```

---

**下一节**：[核心抽象公共 API 文档](03_api_core_abstractions.md)。
