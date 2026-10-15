# Window UI 模块：多窗口/场景/控件 API 文档

本文档记录多窗口管理、场景系统和核心控件 API，包括 `window_manager`, `window_context`, `scene`, `control_base`, `panel`, `split_panel`, `sidebar`, `window_titlebar`, 子控件遍历, 焦点导航。

> **文档版本**：v4.1.1 — 与实际代码 API 对齐。  
> **上次更新**：2026-06-27  
> **更新内容**：新增 ui_context::minimize()、窗口缩放坐标系说明、边缘检测规则。

---

## 1. window_manager（窗口管理器）

**文件**：`include/UI/Window/window_manager.h`

```cpp
class window_manager {
public:
    static window_manager& get();               // 单例引用（非指针）

    // === 窗口管理 ===
    window_id create_window(const ui_config& cfg);
    window_id register_window(
        std::unique_ptr<ui_window_adapter> adapter,
        const std::string& name = "");          // 外部已初始化适配器注册
    void close_window(window_id id);

    bool is_valid(window_id id) const;

    // === 事件处理 ===
    void process_events();                       // 所有窗口事件批量处理
    void update(float dt);                       // 更新所有场景
    void render_all();                           // 渲染所有窗口

    // === 全局事件监听（P3-2 解耦后） ===
    using global_event_callback = std::function<bool(window_id source, const ui_event& e)>;
    void add_global_event_listener(global_event_callback cb);

    // === 窗口查询 ===
    window_context& get_window(window_id id);
    const window_context& get_window(window_id id) const;
    window_context* get_window_ptr(window_id id); // 安全空指针兼容版
    std::vector<window_id> all_windows() const;
    size_t window_count() const;
    window_id focused_window() const;
    void set_focus(window_id id);
    window_id find_window_by_native_id(uint32_t native_id) const;

    // === 资源清理 ===
    void shutdown_all();                         // P1 修复：显式清理引用计数
};
```

### 创建窗口

```cpp
auto& wm = window_manager::get();

// 方式1：通过 ui_config 创建（推荐 — 一站式创建 SDL 窗口 + 适配器 + 上下文）
ui_config cfg;
cfg.title = "Main";
cfg.width = 1280;
cfg.height = 720;
cfg.resizable = true;
cfg.borderless = false;
window_id wid = wm.create_window(cfg);
auto& ctx = wm.get_window(wid);                 // 获取 window_context 引用

// 方式2：register_window — 注册外部适配器（精细控制 SDL 窗口参数）
auto sdl_win = std::make_unique<sdl2::window>(
    "Tool", 800, 600,
    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
    SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE,
    win::backend_rendering::sdl2
);
auto adapter = std::make_unique<sdl2_window_adapter>(
    sdl_win.release(), true  // owns_window = true
);
ui_window_adapter_config adapter_cfg;
adapter_cfg.enable_vsync = true;
adapter->initialize(adapter_cfg);
window_id wid2 = wm.register_window(std::move(adapter), "Tool Window");
```

> **IME 提示（v3.11.7）**：`create_window` 在创建原生 SDL 窗口前会设置
> `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`——Windows 下 SDL2 默认不显示输入法候选窗
> （仅 composition 输入生效），该 hint 必须在窗口创建**前**设置；经 `register_window`
> 注册外部适配器时需自行保证。

### 多窗口管理

`window_manager` 内部维护 `std::unordered_map<window_id, std::unique_ptr<window_context>>` 和 `std::unordered_map<uint32_t, window_id>` 双映射表（原生 ID 快速查找）。

```cpp
// 创建多个窗口
window_id main_wid  = wm.create_window(cfg);
cfg.title = "Tool";
window_id tool_wid = wm.create_window(cfg);

// 查询
if (wm.is_valid(main_wid)) { /* 窗口存在 */ }
auto all = wm.all_windows();                     // 所有窗口 ID 列表
auto& main_ctx = wm.get_window(main_wid);

// 主循环
// dt = 实时帧时间（秒），详见 02 文档「dt — 帧时间（delta time）」章节
while (running) {
    wm.process_events();    // 批量处理所有窗口事件
    wm.update(dt);          // 更新所有窗口（按 dt 缩放动画速度）
    wm.render_all();        // 渲染所有窗口
}
```

### 事件处理流程（P3-2 重构后）

```cpp
void window_manager::process_events() {
    SDL_Event sdl_event;
    while (SDL_PollEvent(&sdl_event)) {
        // 1. 事件转换器抽象（P3-2）
        ui_event ui_evt;
        uint32_t native_win_id;
        if (!event_converter_->convert(&sdl_event, ui_evt, native_win_id))
            continue;

        // 2. 全局事件监听器先处理
        bool consumed = false;
        for (auto& cb : global_listeners_) {
            if (cb(native_win_id, ui_evt)) { consumed = true; break; }
        }
        if (consumed) continue;

        // 3. 窗口路由（通过 native_id → window_id 双映射）
        auto it = m_native_id_map.find(native_win_id);
        if (it != m_native_id_map.end()) {
            if (auto* ctx = get_window_ptr(it->second))
                ctx->push_event(ui_evt);
        }
    }

    // 4. 批量分发
    for (auto& [id, ctx] : m_windows)
        ctx->drain_events();
}
```

### 全局事件监听

```cpp
// 在所有窗口之前拦截事件（如全局快捷键）
wm.add_global_event_listener([](window_id source, const ui_event& e) -> bool {
    if (e.type == ui_event_type::key_down) {
        auto* k = e.key();
        if (k && k->key_code == static_cast<int>(ui_key_code::escape)) {
            // 全局 Escape 处理
            return true;   // 已消费，不再分发给窗口
        }
    }
    return false;           // 未消费，继续分发
});
```

---

## 2. window_context（窗口上下文）

**文件**：`include/UI/Window/window_context.h`

每个窗口对应一个 `window_context` 实例，由 `window_manager` 持有所有权。

```cpp
class window_context {
public:
    // 构造：必须提供 window_id 和已创建的适配器
    window_context(window_id id,
                   std::unique_ptr<ui_window_adapter> adapter);

    // === 身份 ===
    window_id id() const;
    ui_window_adapter* adapter();
    const ui_window_adapter* adapter() const;
    void set_adapter(std::unique_ptr<ui_window_adapter> adapter);  // 延迟绑定

    // === 场景访问 ===
    scene& get_scene();
    const scene& get_scene() const;
    scene* scene_ptr();                     // 可能为 nullptr

    // === 事件队列 ===
    void push_event(const ui_event& e);     // 拷贝入队
    void push_event(ui_event&& e);          // 移动入队（高效）
    void drain_events();                    // 批量分发事件到 scene

    // === 焦点 ===
    control::model* focused_control() const;
    control::model* hovered_control() const;
    void set_focused_control(control::model* m);
    void set_hovered_control(control::model* m);

    // === 窗口操作（代理到 adapter / ui_context） ===
    void set_title(const std::string& title);
    void set_size(int w, int h);
    void set_position(int x, int y);
    void set_opacity(float opacity);        // 0.0 ~ 1.0
    void set_borderless(bool enable);       // P1 修复：安全切换
    void set_fullscreen(bool enable);
    void minimize();                        // 最小化窗口到任务栏

    // === 渲染 ===
    void render();                          // 触发 scene::render()

    // === 生命周期回调 ===
    void on_resize(int w, int h);
    void on_close();                        // 触发关闭事件
};
```

### 资源生命周期

| 资源 | 创建时机 | 销毁时机 |
|------|----------|----------|
| `window_context` | `create_window()` / `register_window()` | `close_window()` / `shutdown_all()` |
| `ui_window_adapter` | 构造时传入 | `window_context` 析构时 |
| `ui_context` | adapter 初始化时 | adapter 析构时 |
| `scene` | `window_context` 构造时创建 | `window_context` 析构时 |
| 事件队列 | `window_context` 构造时 | `window_context` 析构时 |

### set_borderless（无边框切换）

```cpp
ctx.set_borderless(true);    // 切换为无边框
ctx.set_borderless(false);   // 恢复有边框
```

#### 创建时设置（推荐）

```cpp
ui_config cfg;
cfg.borderless = true;                 // 创建时直接指定无边框
cfg.custom_titlebar = true;            // 配合自定义标题栏
window_id wid = wm.create_window(cfg);
```

创建时设置 `borderless = true` 后，原生窗口直接以无边框形式创建，**不涉及重建**。

#### 运行时切换（SDL2 后端重建 device）

SDL2 后端**不支持**动态切换边框样式，必须销毁并重建窗口：

```
set_borderless(true)
  ├─ 1. 保存当前窗口状态（title、position、size、flags）
  ├─ 2. m_device.reset()                ← P1 修复：防渲染器悬垂
  ├─ 3. SDL_DestroyRenderer()
  ├─ 4. SDL_DestroyWindow()             ← 销毁旧窗口
  ├─ 5. SDL_CreateWindow(new_flags)      ← 用新标志重建
  ├─ 6. SDL_CreateRenderer()
  └─ 7. 创建新的 sdl2_device             ← 绑定新渲染器
```

> **关键**：运行时切换边框**会重建 device 和渲染器**（SDL2 限制）。所有纹理、字体等 GPU 资源需要从后端重新创建或重新上传。
> `window_context` 实例本身保持同一引用，scene 和控件树不重建。
> 建议在窗口创建时通过 `cfg.borderless` 设置，避免运行时切换的高昂代价。

#### 无边框 + custom_titlebar

```cpp
// 创建时（推荐）
cfg.borderless = true;
cfg.custom_titlebar = true;
window_id wid = wm.create_window(cfg);
wm.get_window(wid).get_scene().init_titlebar(wtheme, "App", &wm.get_window(wid));
```

### set_opacity（窗口透明度）

```cpp
ctx.set_opacity(0.85f);                // 窗口 85% 不透明
ctx.set_opacity(0.5f);                 // 窗口 50% 透明
ctx.set_opacity(1.0f);                 // 完全不透明
```

- 值域：`0.0`（完全透明） ~ `1.0`（完全不透明）
- 影响窗口**整体**（内容 + 边框 + 标题栏），不改变内容像素的 alpha 值
- SDL2 后端通过 `SDL_SetWindowOpacity()` 实现
- `ui_config` 中对应的创建时字段：`cfg.opacity = 0.85f`

### 窗口背景透明（transparent_bg）

`transparent_bg` 在 `ui_config` 中定义为：

```cpp
cfg.transparent_bg = true;             // 启用背景透明
```

**当前状态**：

| 后端 | 支持 | 说明 |
|------|------|------|
| SDL2 | **字段已声明，未实现** | `sdl2_context` 初始化时未处理 `transparent_bg` 字段 |
| RHI | 未实现 | 待开发 |

> `opacity` 与 `transparent_bg` 的区别：
> - `opacity` = GPU 合成层的整体 alpha（窗口整体淡入淡出）
> - `transparent_bg` = 窗口背景区域像素的 alpha 通道（形状不规则窗口）

---

## 3. scene（场景）

**文件**：`include/UI/Window/scene.h`

场景是控件的容器和管理者，负责事件分发、更新、渲染和焦点导航。

```cpp
class scene {
public:
    scene() = default;                       // 默认构造，延迟绑定窗口
    virtual ~scene() = default;

    // === 窗口绑定 ===
    void bind_window(window_id id);
    window_id bound_window() const;          // 获取绑定的窗口 ID
    void set_size(int w, int h);
    int width() const;
    int height() const;

    // === 标题栏（可选） ===
    void init_titlebar(const window_theme& wtheme,
                       const std::string& title,
                       window_context* ctx = nullptr);
    window_titlebar* get_titlebar();

    // === 生命周期 ===
    virtual void on_enter();                 // 进入场景（控件 enter 后触发）
    virtual void on_exit();                  // 退出场景
    virtual void on_pause();                 // 暂停
    virtual void on_resume();                // 恢复

    // === 布局（v4.2.0 新增） ===
    void on_resize(int w, int h);            // 窗口 resize 时触发：更新尺寸 + 布局传播
    void layout_all_controls();              // 遍历所有根控件，对 stretch!=manual 调用 on_parent_resize

    // === 更新与渲染 ===
    virtual void update(float delta_time);
    // renderer 由框架通过 adapter→ui_context→get_renderer() 自动传入，
    // 指向具体实现（sdl2_renderer / rhi_ui_renderer / mock_renderer）。
    // 用户无需创建 renderer，scene::render() 内部将其转发给每个控件的 render()。
    // 详见 03 文档「1.1 如何获取 ui_renderer 实例」。
    virtual void render(ui_renderer* renderer);

    // === 控件管理 ===
    template<typename ControlType, typename... Args>
    ControlType* add_control(Args&&... args);
    // 示例：auto* btn = scene.add_control<button>("Click");

    template<typename ControlType>
    ControlType* add_control_model();
    // 示例：auto* sb = scene.add_control_model<sidebar>();

    control::model* add_control_model_ptr(
        std::unique_ptr<control::model> model);
    // 示例：scene.add_control_model_ptr(std::move(model_ptr));

    void remove_control(control::model* model);
    control::model* get_control(const std::string& name);
    const std::vector<std::unique_ptr<control::model>>&
        get_controls() const;                // 控件列表（只读）

    // === 事件分发 ===
    virtual bool handle_event(ui_event& e);  // 返回 true = 已消费
    void dispatch_to_controls(ui_event& e);  // 内部事件分发（Tab 预处理 → 标题栏 → 控件）

    // === 焦点导航（P3-4 新增） ===
    void navigate_focus(bool backward = false);  // 深度优先焦点切换

    // === 场景状态 ===
    scene_state get_state() const;
    void set_state(scene_state s);

    // === 场景名称 ===
    const std::string& get_name() const;
    void set_name(const std::string& name);

    // === 场景管理器（scene_manager 可选框架） ===
    scene_manager* get_manager() const;
    void set_manager(scene_manager* manager);
};
```

### 场景创建与初始化

```cpp
// 方式1：默认构造 + 绑定（推荐）
scene s;
s.bind_window(wid);                          // 绑定到已创建的窗口
s.set_size(1280, 720);
s.init_titlebar(wtheme, "App", &ctx);       // 可选：自定义标题栏
scene.add_control<button>("Click");

// 方式2：通过 window_context 获取已有场景
auto& s = wm.get_window(wid).get_scene();

// 方式3：继承 scene 实现自定义场景
class MyScene : public ui::scene {
    void on_enter() override { /* 进入时创建控件 */ }
    void on_exit() override  { /* 退出时清理 */ }
    void update(float dt) override { /* 自定义更新 */ }
};
```

### 控件创建 API

scene 提供三种控件添加方式，全部返回**裸指针**（`T*`），非 `shared_ptr`：

```cpp
// 方法1：一步创建 + 添加 + 设置文本（推荐）
auto* btn = s.add_control<button>("Click Me");
btn->set_bounds({10, 10, 100, 30});

// 方法2：创建 + 添加 + 后设置
auto* label = s.add_control_model<label>();
label->set_text("Hello");

// 方法3：预创建 model 再注册
auto mdl = std::make_unique<control::model>();
mdl->load(button::get_static_type());
auto* raw_btn = mdl->get<button>();
raw_btn->set_text("OK");
raw_btn->set_bounds({0, 0, 80, 28});
s.add_control_model_ptr(std::move(mdl));
```

>> 注意：`add_control<T>(args...)` 通过 `set_text(args...)` 转发文本参数。
>> 内部调用 `factory_registry::create_control(type)` 创建控件实例，然后通过 `unique_ptr<model>` 存入 `scene.get_controls()` 容器。

#### 控件裁剪矩形（v3.11.7 新增）

`control::model` 支持可选裁剪矩形，渲染时压入/弹出 scissor（`push_scissor`/`pop_scissor`），
用于滚动区域内的控件避免越界绘制（如聊天气泡限制在消息区内，不覆盖输入框）：

```cpp
// 方式1：预创建 model（可直接设置裁剪），再注册进 scene
auto mdl = std::make_unique<control::model>();
mdl->load(label::get_static_type());
mdl->set_clip_rect(ui::rect{10, 10, 400, 500});   // 仅在该矩形内绘制
s.add_control_model_ptr(std::move(mdl));

// 方式2：对已注册的 model 补设/取消裁剪
for (auto& m : s.get_controls()) {   // const std::vector<unique_ptr<control::model>>&
    m->set_clip_rect(ui::rect{10, 10, 400, 500});
    // m->clear_clip_rect();         // 取消裁剪
}
```

### 事件分发策略

```cpp
bool scene::handle_event(ui_event& e) {
    // 1. Tab 键预处理 → 焦点导航
    if (e.type == ui_event_type::key_down) {
        auto* k = e.key();
        if (k && (k->key_code == static_cast<int>(ui_key_code::tab))) {
            bool backward = (k->mod & static_cast<int>(ui_key_mod::shift)) != 0;
            navigate_focus(backward);
            return true;
        }
    }

    // 2. 标题栏优先处理
    if (m_titlebar && m_titlebar->handle_event(e))
        return true;

    // 3. 正序遍历控件（先添加的先处理）
    for (auto& m : get_controls()) {
        if (m->handle_event(e))
            return true;                     // 消费事件，终止分发
    }

    return false;                            // 未消费
}
```

> **滚轮兜底（v3.11.7）**：`handle_event` 实际实现中，`dispatch_to_controls` 未消费
> 且事件为 `mouse_wheel` 时，会调用公共成员 `on_wheel`（`std::function<bool(ui_event&)>`），
> 回调返回 `true` 表示已消费。适用于控件层无人处理滚轮的场景（如自由气泡布局的消息区），
> 滚轮值位于 `event.mouse()->wheel_y`：
>
> ```cpp
> scene.on_wheel = [&area](ui_event& e) {
>     return area.scroll(e.mouse()->wheel_y);   // 返回 true 即已消费
> };
> ```
>

### 焦点导航算法（P3-4 新增）

```cpp
void scene::navigate_focus(bool backward) {
    auto& controls = get_controls();
    if (controls.empty()) return;

    // 1. 获取当前焦点控件在树中的位置索引
    int current_idx = -1;
    std::vector<control::model*> flat = flatten_focusable(controls);
    for (int i = 0; i < flat.size(); ++i) {
        // 通过 window_context 的 focused_control 判断
        if (/* flat[i] == scene's focused_control */) {
            current_idx = i;
            break;
        }
    }

    // 2. 深度优先遍历（正向/逆向），寻找下一个可聚焦控件
    int step = backward ? -1 : 1;
    int count = static_cast<int>(flat.size());
    for (int i = 1; i <= count; ++i) {
        int idx = (current_idx + i * step + count) % count;
        if (auto* ctrl = flat[idx]->get<control_base>()) {
            if (ctrl->is_focusable()) {
                // 取消旧焦点，设置新焦点
                if (current_idx >= 0)
                    flat[current_idx]->get<control_base>()->set_focused(false);
                ctrl->set_focused(true);
                // 通过 window_context 更新焦点状态
                return;
            }
        }
    }
}
```

**可聚焦控件**：`button`, `text_input`, `text_editor`, `dropdown`, `sidebar`  
**可聚焦判断**：`control_base::is_focusable()` 虚方法，默认返回 `false`

---

## 4. control_base（控件基类）

**文件**：`include/UI/Window/control/base.h`

### 类定义

```cpp
class control_base {
public:
    control_base() = default;
    virtual ~control_base() = default;

    // === 类型信息 ===
    virtual control_type get_type() const = 0;

    // === 文本属性 ===
    virtual void set_text(const std::string& text);
    virtual const std::string& get_text() const;

    // === 位置和尺寸 ===
    virtual void set_position(int x, int y);
    virtual int get_x() const;
    virtual int get_y() const;
    virtual void set_size(int w, int h);
    virtual int get_width() const;
    virtual int get_height() const;
    virtual void set_bounds(const rect& r);
    virtual rect get_bounds() const;

    // === 渲染 ===
    virtual void render(ui_renderer* renderer) = 0;

    // === 事件处理（传递 ui_event 引用） ===
    virtual bool handle_event(ui_event& e);

    // 具体事件处理方法（所有方法均返回 bool 表示是否消费事件）
    virtual bool on_mouse_down(ui_event& e);
    virtual bool on_mouse_up(ui_event& e);
    virtual bool on_mouse_move(ui_event& e);
    virtual bool on_mouse_enter();
    virtual bool on_mouse_leave();
    virtual bool on_key_down(ui_event& e);
    virtual bool on_key_up(ui_event& e);
    virtual bool on_text_input(ui_event& e);

    // === 碰撞检测 ===
    virtual bool hit_test(int px, int py) const;

    // === 可见性和启用状态 ===
    virtual void set_visible(bool visible);
    virtual bool is_visible() const;
    virtual void set_enabled(bool enabled);
    virtual bool is_enabled() const;

    // === 控件状态 ===
    virtual control_state get_state() const;
    virtual void set_state(control_state s);

    // === 名称 ===
    virtual void set_name(const std::string& name);
    virtual const std::string& get_name() const;

    // === 样式应用 ===
    virtual void apply_style(const color& bg, const color& text,
                             const color& border);

    // === 字体管理 ===
    virtual void set_font(ui_font* font);
    virtual ui_font* get_font() const;

    // === P3-4: 焦点管理 ===
    virtual bool is_focusable() const;          // 默认 false
    virtual void set_focused(bool focused);
    virtual bool is_focused() const;

    // === P3-5: 子控件遍历 ===
    virtual const std::vector<control_base*>& children() const;
    virtual void for_each_child(
        std::function<void(control_base*, int depth)> callback,
        int depth = 0);
    virtual control_base* find_child(
        std::function<bool(control_base*)> predicate);
    virtual control_base* find_child_by_name(const std::string& name);

protected:
    std::string text_;
    std::string name_;
    rect bounds_;
    bool visible_ = true;
    bool enabled_ = true;
    control_state state_ = control_state::normal;
    color background_color_ = color::from_hex(0x404040);
    color text_color_ = color::white();
    color border_color_ = color::transparent();
    int border_width_ = 0;
};
```

### 事件处理方法特点

- **所有事件处理方法均返回 `bool`**（`true` = 已消费，`false` = 未消费）
- **传递 `ui_event&` 引用**（非分解的参数），事件处理者通过 `e.mouse()`, `e.key()` 等访问器获取数据
- **`handle_event` 默认实现**：按事件类型路由到对应的 `on_*` 方法
- 子类可通过重写 `handle_event` 完全替换分发逻辑，或重写单个 `on_*` 方法

### 子控件遍历（P3-5 新增）

```cpp
// 深度优先遍历所有子控件（含子树）
control_base* found = panel->find_child_by_name("save_button");
if (found) found->set_visible(false);

// 按谓词遍历
panel->for_each_child([](control_base* child, int depth) {
    if (child->get_name().starts_with("tool_"))
        child->set_enabled(false);
});
```

### 事件处理优先级

| 优先级 | 处理方 | 条件 |
|--------|--------|------|
| 1 | `scene::handle_event()` Tab 预处理 | Tab/Shift+Tab 键 |
| 2 | 标题栏 | `m_titlebar` 存在且消费 |
| 3 | 控件正序 | `controls_` 按添加顺序遍历 |
| 4 | 容器逆序 | panel/container 子控件逆序（Z-order） |

---

## 5. panel（面板控件）

**文件**：`include/UI/Window/control/model/panel.h`

```cpp
class panel : public control_base {
public:
    static constexpr control_type get_static_type();  // = control_type::panel

    // === 标题 ===
    void set_title(const std::string& title);
    const std::string& get_title() const;
    // API 一致性：set_text/get_text 转发到 title
    void set_text(const std::string& text) override;
    const std::string& get_text() const override;

    // === 外观 ===
    void set_show_header(bool show);
    bool get_show_header() const;
    void set_header_height(int height);
    int get_header_height() const;
    void set_bg_color(const color& c);
    void set_border_color(const color& c);
    void set_header_color(const color& c);
    void set_elevation(int e);                // 阴影层级
    void set_border_radius(int r);            // 圆角半径

    // === 内容区域 ===
    rect get_content_rect() const;            // 根据折叠/标题栏计算可用区域

    // === 子控件管理（P3-4 新增） ===
    void add_child(control_base* child);      // 裸指针！生命周期由 scene 管理
    void remove_child(control_base* child);
    void clear_children();
    const std::vector<control_base*>& children() const override;
    size_t child_count() const;

    // === 折叠功能（P3-4 新增） ===
    void set_collapsible(bool enabled);
    bool is_collapsible() const;
    void set_collapsed(bool collapsed);
    bool is_collapsed() const;
    bool is_expanded() const;
    void toggle_collapsed();
    void set_on_collapse_changed(std::function<void(bool)> callback);

    // === 渲染与事件 ===
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;

    // === 字体 ===
    void set_font(ui_font* font) override;
    ui_font* get_font() const override;
};
```

### 使用示例

```cpp
auto* p = scene.add_control_model<panel>();
p->set_bounds({10, 10, 300, 200});
p->set_title("文件浏览器");
p->set_collapsible(true);
p->set_elevation(2);
p->set_border_radius(4);

// 添加子控件
auto* btn = new button();                     // 子控件，由 scene 管理
btn->set_bounds({10, 30, 80, 28});
btn->set_text("打开");
p->add_child(btn);
```

> **注意**：`add_child()` 接受 `control_base*` 裸指针。子控件的生命周期由 `scene` 管理，**不是**由 panel 持有 `shared_ptr/unique_ptr`。panel 仅维护一个观察者指针列表。

### 容器事件分发

```
容器控件收到事件
    └── 子控件列表逆序遍历
         ├── 子控件1（最后添加的，Z-order 最上层）
         ├── 子控件2
         └── 子控件3（最先添加的，Z-order 最底层）
         └── 若子控件是容器，递归逆序分发
```

---

## 5a. split_panel（分割面板控件）

**文件**：`include/UI/Window/control/model/panel.h`（与 panel 同文件，~370 行起）

`split_panel` 是一个可拖拽分隔条的面板分割控件，支持水平和垂直两种方向。

```cpp
class split_panel : public control_base {
public:
    enum class orientation {
        horizontal,      // 左右分割（默认）
        vertical         // 上下分割
    };

    static constexpr control_type get_static_type();  // = control_type::split_panel

    // === 方向 ===
    void set_orientation(orientation o);
    orientation get_orientation() const;

    // === 分割位置 ===
    void set_split_position(int pos);         // 分割条偏移量（像素）
    int get_split_position() const;
    void set_first_panel_size(int size);      // 第一面板尺寸
    void set_second_panel_size(int size);     // 第二面板尺寸

    // === 面板区域查询 ===
    rect get_first_panel_rect() const;        // 分割条左侧/上方区域
    rect get_second_panel_rect() const;       // 分割条右侧/下方区域

    // === 渲染与事件 ===
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;  // 支持拖拽调整分割位置
};
```

### 使用示例

```cpp
auto* sp = scene.add_control_model<split_panel>();
sp->set_bounds({0, 0, 800, 600});
sp->set_orientation(split_panel::orientation::horizontal);
sp->set_split_position(300);                 // 左侧 300px，右侧 500px

// 获取子面板区域
rect left  = sp->get_first_panel_rect();
rect right = sp->get_second_panel_rect();
```

**特性**：
- **拖拽分隔条**：鼠标拖动分割条调整两侧面板比例
- **最小/最大限制**：内置 `min_split_`（50px）和 `max_split_`（按父容器计算）
- **自动裁剪**：面板区域自动适配父容器尺寸
- **悬停高亮**：拖拽时分隔条高亮为 `pal.primary`，常规态为 `pal.outline`

---

## 6. sidebar（侧边栏控件，v4.0 新增）

**文件**：`include/UI/Window/control/model/sidebar.h`

sidebar 是一个现代化侧边栏控件，约 890 行 header-only，支持多级嵌套导航、Tab 切换、搜索过滤、双边缘拖拽调整宽度、折叠为图标模式。

### 6.1 数据结构

```cpp
// 侧边栏导航项
struct sidebar_item {
    std::string text;                        // 显示文本
    std::string tooltip;                     // 工具提示（可选）
    int id = -1;                             // 唯一标识
    bool enabled = true;
    bool selected = false;
    std::function<void(int)> on_click;       // 点击回调（参数 = item id）
};

// 侧边栏分区（支持递归嵌套）
struct sidebar_section {
    std::string title;
    bool expanded = true;                    // 展开/折叠
    int id = -1;
    std::vector<sidebar_item> items;
    std::vector<sidebar_section> children;   // 子分区（递归嵌套）

    sidebar_item* find_item(int id);
    sidebar_section* find_section(int id);
    int total_visible_count() const;
};

// 侧边栏 Tab
struct sidebar_tab {
    std::string title;
    int id = -1;
    bool enabled = true;
};
```

### 6.2 sidebar 类定义

```cpp
class sidebar : public control_base {
public:
    static constexpr control_type get_static_type();  // = control_type::sidebar

    sidebar();                              // 默认尺寸 260×600

    // === 分区管理 ===
    void add_section(const sidebar_section& section);
    void remove_section(int section_id);
    void clear_sections();
    sidebar_section* find_section(int section_id);
    const std::vector<sidebar_section>& get_sections() const;

    // === Tab 管理 ===
    void add_tab(const sidebar_tab& tab);
    void remove_tab(int tab_id);
    void select_tab(int tab_id);
    int get_selected_tab() const;
    void set_show_tabs(bool show);
    bool get_show_tabs() const;
    void set_tab_bar_height(int h);
    void set_on_tab_switch(std::function<void(int)> cb);

    // === 选择管理 ===
    void select_item(int item_id);
    int get_selected_item() const;
    void set_on_item_select(std::function<void(int)> cb);

    // === 搜索过滤 ===
    void set_show_search(bool show);         // ⚠ 注意：不是 set_search_enabled
    bool get_show_search() const;
    void set_search_placeholder(const std::string& text);
    void set_on_search_changed(std::function<void(const std::string&)> cb);

    // === 尺寸配置 ===
    void set_width(int w);
    int get_width() const;
    void set_min_width(int w);
    void set_max_width(int w);
    void set_item_height(int h);
    void set_section_header_height(int h);
    void set_indent_size(int px);

    // === 双边缘拖拽 ===
    void set_resizable_left(bool r);
    void set_resizable_right(bool r);        // 默认 true
    bool is_resizing() const;

    // === 折叠为图标模式 ===
    void set_collapsible(bool enabled);      // 先启用折叠能力
    void collapse_to_icons(bool collapse);   // 切换折叠/展开
    bool is_collapsed_to_icons() const;
    void set_collapsed_icon_width(int w);    // 默认 48px

    // === 焦点 ===
    bool is_focusable() const override;      // 返回 true
    void set_focused(bool focused) override;
    bool is_focused() const override;

    // === 渲染与事件 ===
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& e) override;
};
```

### 6.3 sidebar_style（内嵌样式）

```cpp
// sidebar 内部定义的样式结构
struct sidebar_style {
    // 19 个颜色字段 + 回退到主题
    color bg, border;
    color tab_bg, tab_active_bg, tab_text, tab_active_text;
    color section_header, section_text;
    color item_text, item_hover_bg, item_active_bg;
    color item_active_indicator, item_active_text;
    color search_bg, search_border, search_text;
    color scrollbar_thumb, collapsed_bg, resize_hover;

    void apply_theme();   // 从 theme_manager::palette() 解析默认值
};
```

### 6.4 使用示例

```cpp
auto* sb = scene.add_control_model<sidebar>();
sb->set_bounds({0, 0, 260, 600});

// 添加导航项
sidebar_item item1{"打开文件", "打开项目文件", 1, true, false,
                   [](int) { /* 打开文件 */ }};
sidebar_item item2{"保存", "保存当前文件", 2, true, false,
                   [](int) { /* 保存 */ }};

// 添加分区
sidebar_section files;
files.title = "文件";
files.id = 101;
files.items = {item1, item2};

// 添加子分区（递归嵌套）
sidebar_section sub;
sub.title = "最近文件";
sub.id = 102;
sub.items = {
    {"main.cpp", "", 201, true, false, nullptr},
    {"utils.h",  "", 202, true, false, nullptr}
};
files.children.push_back(sub);

sb->add_section(files);
sb->select_item(1);

// 搜索过滤
sb->set_show_search(true);
sb->set_search_placeholder("搜索文件...");

// 双边缘拖拽
sb->set_resizable_right(true);
sb->set_min_width(120);
sb->set_max_width(500);

// 折叠为图标
sb->set_collapsible(true);
// sb->collapse_to_icons(true);  // 切换

// 选中回调
sb->set_on_item_select([](int item_id) {
    printf("选中: %d\n", item_id);
});
```

### 6.5 特性汇总

| 特性 | 状态 |
|------|------|
| 多级嵌套导航（递归 `children`） | ✅ |
| 双边缘拖拽（左/右均可） | ✅ |
| 搜索过滤（子串匹配，不区分大小写） | ✅ |
| 键盘导航（↑↓←→ Enter/Escape/Home/End） | ✅ |
| 折叠为图标模式 | ✅ |
| Tab 栏切换 | ✅ |
| 单选/选中回调 | ✅ |
| 滚动条（内容溢出时自动显示） | ✅ |
| `sidebar_style` 19 个颜色字段 + `apply_theme()` | ✅ |
| `control_type::sidebar` 枚举 | ✅ |
| Scene 工厂注册 | ✅ |

### 6.6 键盘导航映射

| 按键 | 行为 |
|------|------|
| ↑ | 选择上一个可见项 |
| ↓ | 选择下一个可见项 |
| → | 展开当前项所属分区 |
| ← | 折叠当前项所属分区 |
| Enter | 激活当前选中项（触发 `on_click`） |
| Escape | 取消焦点 |
| Home | 跳转到第一个可见项 |
| End | 跳转到最后一个可见项 |

---

## 7. window_titlebar（自定义标题栏）

**文件**：`include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

`window_titlebar` 是一个继承自 `control::control_base` 的控件，支持拖拽移动窗口、双击最大化、右键系统菜单、应用图标渲染、窗口缩放等功能。

### 7.1 初始化调用要求（重要）

标题栏渲染依赖三个前提条件，**缺少任一都会导致渲染异常**：

```cpp
// ===== 正确的初始化顺序 =====

// 1. 主题初始化（必须在 create_window 之前或之后尽早调用）
//    init() 内部会调用 set_active("Fluent Light")，初始化 m_window_theme
auto& tm = theme_manager::get();
tm.init();

// 2. 创建窗口（cfg.custom_titlebar=true 时自动调用 init_titlebar）
ui_config cfg;
cfg.title = "My App";
cfg.width = 800;
cfg.height = 600;
cfg.borderless = true;          // 推荐：无边框 + 自绘标题栏
cfg.custom_titlebar = true;     // 启用自绘标题栏
window_id wid = wm.create_window(cfg);

// 3. 激活场景（必须！否则 scene::render 检测到 state != active 直接跳过）
auto& ctx = wm.get_window(wid);
auto& scene = ctx.get_scene();
scene.on_enter();               // ← 关键：设置 state_ = active
```

> **常见错误**：
> - 忘记调用 `scene.on_enter()` → 场景处于 `inactive` 状态 → `render()` 不执行 → 窗口纯黑
> - 忘记调用 `theme_manager::init()` → `m_window_theme.titlebar.enabled = false` → `init_titlebar()` 不创建标题栏
> - 在 `create_window()` 之前调用 `init_titlebar()` → 无效（`create_window` 内部会重新初始化）

### 7.2 get_font() 约定

`window_titlebar` 覆盖了 `control_base::get_font()`，返回 `font_manager::instance().get_default_font()`：

```cpp
// control_base 基类默认实现
virtual ui_font* get_font() const { return nullptr; }  // ← 返回 nullptr！

// window_titlebar 覆盖实现
ui_font* get_font() const override {
    return font_manager::instance().get_default_font();  // ← 返回有效字体
}
```

> **为什么基类返回 nullptr**：`control_base` 是抽象基类，不持有字体实例。具体控件（如 `label`、`button`）通过 `style_.get_effective_font()` 返回自有字体。`window_titlebar` 不使用 `style_` 体系，直接走 `font_manager` 全局字体。

> **自定义控件继承 `control_base` 时**：如果需要渲染文字，**必须**覆盖 `get_font()` 返回有效字体，否则 `ui_renderer::draw_text()` 检测到 `font == nullptr` 会直接跳过渲染。

### 7.3 标题栏主题结构

```cpp
// 标题栏主题
struct window_titlebar_theme {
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
    color close_text = color::from_hex(0xFFFFFF);    // ⚠ 浅色主题需显式覆盖！

    // 尺寸
    int button_width = 46;
    int icon_size = 16;

    // 交互
    bool show_icon = true;
    bool draggable = true;
    bool double_click_maximize = true;
};
```

> **⚠ 主题继承陷阱**：`fluent_light()` 从 `fluent_dark()` 派生（`auto t = fluent_dark()`），未显式覆盖的字段会继承暗色值。**必须显式覆盖所有与明暗相关的颜色字段**，尤其是 `close_text`（白色在浅色背景上不可见）。

### 功能

| 功能 | 说明 | 状态 |
|------|------|------|
| **拖拽移动窗口** | 标题栏区域鼠标按下并拖动 → 调用原生窗口拖拽 | ✅ |
| **双击最大化** | 双击标题栏切换最大化/还原（300ms 阈值） | ✅ A2 |
| **最小化/最大化/关闭** | 标题栏右侧三个按钮，Windows 风格 | ✅ |
| **右键系统菜单** | 右击标题栏弹出菜单（还原/移动/大小/最小化/最大化/关闭） | ✅ A3 |
| **应用图标渲染** | 标题栏左侧显示 SDL_Surface 图标 | ✅ A4 |
| **窗口缩放提示条** | borderless 模式支持四边 resize handle（6px 检测区域） | ✅ A6 |
| **标题溢出保护** | 窗口过小时标题自动省略号截断 | ✅ A7 |
| **主题可定制** | 所有颜色通过 `window_titlebar_theme` 配置 | ✅ A5/A8 |
| **按钮区域排除** | hit_test 排除按钮区域，防止误触发拖动 | ✅ A9 |

### 通过 scene 初始化

```cpp
// 在 scene 中启用自定义标题栏
window_theme wtheme;
wtheme.titlebar = window_titlebar_theme{/* 自定义颜色 */};
scene.init_titlebar(wtheme, "My Application", ctx.get());

// 随后可通过 get_titlebar() 获取指针
if (auto* tb = scene.get_titlebar()) {
    tb->set_title("新标题");
    tb->set_icon(sdl_surface_ptr);  // 设置图标
}
```

> **注意**：
> - `on_minimize()`、`on_maximize_toggle()`、`on_close()` 是 `window_titlebar` 的**私有成员**，通过 `window_context` 内部的事件路由触发。
> - 标题栏通过 `set_window_context()` 获取 `window_context*` 指针，直接调用适配器方法，无需通过 `window_manager` 单例查找。

### 窗口缩放坐标系（⚠ 关键）

SDL2 提供两种鼠标坐标，**混用会导致缩放果冻晃动**：

| API | 坐标系 | 用途 |
|-----|--------|------|
| `event.mouse()->x/y` | **窗口相对**（客户区坐标） | 控件碰撞检测、悬停判断 |
| `SDL_GetMouseState()` | **窗口相对**（同上） | ❌ 不可用于缩放计算 |
| `SDL_GetGlobalMouseState()` | **屏幕绝对**（显示器坐标） | ✅ 缩放增量计算 |

**为什么不能用窗口相对坐标做缩放**：
```
用户拖拽左边缘 → set_position() 移动窗口 →
下次鼠标事件的窗口相对坐标自动偏移 →
增量计算形成正反馈循环 → 窗口忽大忽小（果冻效应）
```

**正确做法**：
```cpp
// 缩放开始时：记录屏幕绝对坐标
SDL_GetGlobalMouseState(&m_resize_mouse_x, &m_resize_mouse_y);

// 缩放过程中：用屏幕绝对坐标计算增量
int screen_mx, screen_my;
SDL_GetGlobalMouseState(&screen_mx, &screen_my);
int dx = screen_mx - m_resize_mouse_x;  // 屏幕坐标增量，不受窗口移动影响
```

### 边缘检测规则

- **边缘检测**使用**窗口相对坐标**（`mx < hs` 而非 `mx < wx + hs`）
- **缩放计算**使用**屏幕绝对坐标**（`SDL_GetGlobalMouseState`）
- **仅 borderless 模式**启用自定义缩放（`uictx->get_config().borderless`）
- **标题栏区域内**优先拖拽，不检测上边缘（避免冲突）
- **检测区域**：10px（`hs = 10`）

---

## 附录：API 变更对照

### v3.0 文档 → v4.0.1 实际代码

| 旧文档（v3.0） | 实际代码（v4.0.1） | 说明 |
|---------------|-------------------|------|
| `wm->create_window(title, w, h, backend)` | `wm.create_window(const ui_config& cfg)` | 参数改为配置结构体 |
| `wm->instance()` | `wm.get()` | 返回引用而非指针 |
| `scene(ctx, id, w, h)` | `scene() = default` | 默认构造，延迟绑定 |
| `scene.add_control<T>()` 返回 `shared_ptr<T>` | 返回 `T*` | 裸指针，所有权在 scene |
| `scene.controls()` | `scene.get_controls()` | 返回 `vector<unique_ptr<model>>&` |
| `scene.context()` | 不存在 | 通过 `bound_window()` 转 `wm.get_window()` |
| `scene.focused_control()` | 无公共方法（protected） | 通过 `window_context::focused_control()` 访问 |
| `ui_event.source_window_id` 为 `window_id` | 为 `uint32_t`（原生 SDL ID） | 在 `window_manager` 中通过双映射转换 |
| `ui_event.timestamp` 字段 | 没有 timestamp 字段 | 已移除 |
| `on_mouse_down(vec2, button)` | `on_mouse_down(ui_event& e)` | 事件结构体传递 |
| `on_key_down(uint32_t, mod)` | `on_key_down(ui_event& e)` | 事件结构体传递 |
| `panel.add_child(shared_ptr)` | `panel.add_child(control_base*)` | 裸指针，scene 拥有所有权 |
| `sidebar.set_search_enabled(bool)` | `sidebar.set_show_search(bool)` | 方法名不同 |
| `window_titlebar.on_minimize(fn)` | 无公共回调设置器（私有方法） | 通过 `window_context` 内部路由 |

---

**下一节**：[内置控件 API 参考](05_api_builtin_controls.md)（text_editor, text_display, text_input, context_menu, dropdown, progress_bar, scroll_list, image 等）。
