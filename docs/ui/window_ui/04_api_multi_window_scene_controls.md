# Window UI 模块：API 核心字典 — 多窗口管理、场景与控件基础

---

## 6. `window_manager` — 全局窗口管理器

### `window_manager`
> 💡 **核心语义**：单例全局管理器，驱动 SDL 事件泵、多窗口生命周期、焦点路由和跨窗口通信。

**1. 签名与类型**
```cpp
class window_manager {
public:
    static window_manager& get();  // 单例

    // 窗口生命周期
    window_id create_window(const ui_config& config);
    window_id register_window(std::unique_ptr<ui_window_adapter> adapter,
                              const std::string& name);
    void close_window(window_id id);
    bool is_valid(window_id id) const;

    // 窗口访问
    window_context& get_window(window_id id);
    window_context* get_window_ptr(window_id id);
    const std::unordered_map<window_id, std::unique_ptr<window_context>>&
        all_windows() const;
    size_t window_count() const;

    // 主循环
    void process_events();
    void update(float dt);
    void render_all();
    void shutdown_all();

    // 焦点管理
    window_id focused_window() const;
    void set_focus(window_id id);

    // 全局事件监听
    using global_event_listener = std::function<void(const ui_event&)>;
    void add_global_event_listener(global_event_listener callback);

    // 原生 ID 映射
    window_id find_window_by_native_id(uint32_t native_id) const;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `config` | `ui_config` | — | 🟢 | 窗口配置：title, width, height, vsync, backend_type, borderless, fullscreen, always_on_top, opacity 等 |
| `adapter` | `unique_ptr<ui_window_adapter>` | — | 🟢 | 已初始化的适配器实例，`window_manager` 接管所有权 |
| `name` | `const std::string&` | — | 🟢 | 窗口名称，用于调试和 `get_control(name)` 查找 |
| `id` | `window_id` | — | 🟢 | 窗口唯一标识，由 `create_window()` 返回 |
| `dt` | `float` | — | 🟢 | 帧间隔时间（秒），通常由 `SDL_GetTicks` 计算 |
| `native_id` | `uint32_t` | — | 🟢 | SDL 窗口 ID（`SDL_WindowID`），用于事件路由 |

**3. 返回值与副作用**
- **返回值**：
  - `create_window()` / `register_window()` → `window_id`（新窗口的唯一标识）
  - `get_window()` → `window_context&`（引用，id 无效时抛出 `std::out_of_range`）
  - `get_window_ptr()` → `window_context*`（指针，id 无效时返回 `nullptr`）
  - `focused_window()` → `window_id`（当前焦点窗口，无窗口时返回默认 `window_id{}`）
- **副作用**：
  - `create_window()` 创建原生窗口并注册到内部映射。
  - `close_window()` 销毁原生窗口并从映射中移除。
  - `process_events()` 调用 `SDL_PollEvent`，消耗所有待处理事件。
  - `shutdown_all()` 销毁所有窗口和后端资源。
- **异常抛出**：
  - `get_window(id)` — `std::out_of_range`（id 不存在）
  - `create_window()` — 可能因后端初始化失败返回无效 id（检查 `is_valid()`）

**4. 场景化代码示例**
```cpp
// ✅ Good: 标准应用启动流程
int main() {
    auto& wm = ui::window_manager::get();

    // 创建主窗口
    ui::ui_config cfg;
    cfg.title = "My App";
    cfg.width = 1280;
    cfg.height = 720;
    cfg.vsync = true;

    auto win_id = wm.create_window(cfg);
    if (!wm.is_valid(win_id)) {
        std::cerr << "Failed to create window" << std::endl;
        return -1;
    }

    // 设置场景
    auto& ctx = wm.get_window(win_id);
    auto& scene = ctx.get_scene();
    scene.init_titlebar(ui::theme_manager::get().active_window_theme(), "My App");

    // 添加控件
    auto btn = scene.add_control<ui::button>(ui::rect{100, 100, 120, 40}, "Click Me");
    btn->on_click = [&]() { wm.close_window(win_id); };

    // 主循环
    while (wm.window_count() > 0) {
        wm.process_events();
        wm.update(1.0f / 60.0f);
        wm.render_all();
    }

    wm.shutdown_all();
    return 0;
}

// ✅ Good: 多窗口场景
auto win1 = wm.create_window(cfg1);  // 主编辑器窗口
auto win2 = wm.create_window(cfg2);  // 预览窗口

// 跨窗口通信
auto& ctx1 = wm.get_window(win1);
auto& ctx2 = wm.get_window(win2);
auto event = ui::ui_event::text_input("data");
event.source_window = win1;
ctx2.push_event(event);  // 将事件投递到预览窗口
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在迭代 all_windows() 时修改映射
for (auto& [id, ctx] : wm.all_windows()) {
    wm.close_window(id);  // 修改映射 → 迭代器失效 → UB!
}

// ✅ 正确做法：收集后批量关闭
std::vector<ui::window_id> to_close;
for (auto& [id, ctx] : wm.all_windows()) {
    if (should_close(id)) to_close.push_back(id);
}
for (auto id : to_close) wm.close_window(id);

// ❌ Bad: 忘记调用 shutdown_all()
int main() {
    auto& wm = ui::window_manager::get();
    wm.create_window(cfg);
    // ... 应用逻辑 ...
    return 0;  // window_manager 是静态单例，析构顺序不确定
               // → 可能访问已释放的 SDL 资源
}

// ✅ 正确：显式关闭
int main() {
    auto& wm = ui::window_manager::get();
    wm.create_window(cfg);
    // ... 应用逻辑 ...
    wm.shutdown_all();  // 显式释放所有资源
    return 0;
}
```

---

## 7. `window_context` — 窗口上下文

### `window_context`
> 💡 **核心语义**：每个窗口的运行时上下文，持有适配器、场景、事件队列和焦点状态，是窗口操作的主要入口。

**1. 签名与类型**
```cpp
class window_context {
public:
    window_context(window_id id, ui_window_adapter* adapter);
    ~window_context();
    // 不可拷贝、不可移动
    window_context(const window_context&) = delete;
    window_context& operator=(const window_context&) = delete;

    // 标识
    window_id id() const;
    ui_window_adapter* adapter();

    // 适配器替换
    void set_adapter(ui_window_adapter* adapter);

    // 场景访问
    scene& get_scene();

    // 线程安全事件投递
    void push_event(ui_event& event);
    void push_event(ui_event&& event);
    void drain_events();

    // 焦点控制
    control::model* focused_control() const;
    control::model* hovered_control() const;
    void set_focused_control(control::model* model);
    void set_hovered_control(control::model* model);

    // 窗口属性代理
    void set_title(const std::string& title);
    void set_size(int width, int height);
    void set_position(int x, int y);
    void set_opacity(float opacity);
    void set_borderless(bool borderless);
    void set_fullscreen(bool fullscreen);

    // 渲染与生命周期
    void render();
    void on_resize(int width, int height);
    void on_close();
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `id` | `window_id` | — | 🟢 | 窗口唯一标识，由 `window_manager` 分配 |
| `adapter` | `ui_window_adapter*` | — | 🟢 | 窗口适配器指针，`window_context` **不拥有**该指针的生命周期 |
| `event` | `ui_event&` / `ui_event&&` | — | 🟢 | 待投递事件，入队后由 `drain_events()` 在主线程消费 |

**3. 返回值与副作用**
- **返回值**：
  - `get_scene()` → `scene&`（引用，始终有效）
  - `focused_control()` → `control::model*`（可能为 `nullptr`）
  - `hovered_control()` → `control::model*`（可能为 `nullptr`）
- **副作用**：
  - `push_event()` 向线程安全队列添加事件。
  - `drain_events()` 将队列中所有事件逐个分发给场景。
  - `render()` 触发完整的渲染管线（begin → draw → end → present）。
  - 属性代理方法（`set_size` 等）直接修改原生窗口。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 线程安全的事件投递
void background_worker(ui::window_id win_id) {
    auto& wm = ui::window_manager::get();
    auto* ctx = wm.get_window_ptr(win_id);
    if (!ctx) return;

    // 工作线程安全地投递进度更新事件
    auto event = ui::ui_event::text_input("Processing...");
    ctx->push_event(std::move(event));
}

// ✅ Good: 焦点管理
void handle_tab_navigation(ui::window_context& ctx) {
    auto& scene = ctx.get_scene();
    // P3-4: TAB 导航已内置于 scene::handle_event()
    // 按下 Tab 时自动调用 navigate_focus(false)
    // 按下 Shift+Tab 时自动调用 navigate_focus(true)
    // 控件需重写 is_focusable() 返回 true 以参与焦点导航
}

    if (current) current->set_state(ui::control_state::normal);
    ctx.set_focused_control(next);
    if (next) next->set_state(ui::control_state::focused);
}

// ✅ Good: 窗口属性动态调整
void toggle_fullscreen(ui::window_context& ctx, bool is_fullscreen) {
    if (is_fullscreen) {
        ctx.set_fullscreen(true);
    } else {
        ctx.set_size(1280, 720);
        ctx.set_position(100, 100);
        ctx.set_fullscreen(false);
    }
}
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 从多个线程同时调用 drain_events
std::thread t1([&ctx]() { ctx.drain_events(); });  // 主线程
std::thread t2([&ctx]() { ctx.drain_events(); });  // 工作线程 → 竞态!
// drain_events 虽然线程安全出队，但 handle_event 不是

// ❌ Bad: 在 push_event 后立即 drain（跨线程）
ctx.push_event(event);
// 工作线程中：
ctx.drain_events();  // 可能在主线程也在 drain → 重复处理
```

---

## 8. `window_id` — 窗口标识

### `window_id`
> 💡 **核心语义**：轻量级窗口唯一标识，基于 `uid::UID`，用于所有窗口操作的类型安全引用。

**1. 签名与类型**
```cpp
class window_id {
public:
    window_id();               // 默认构造（无效 id）
    window_id(uint64_t value); // 从数值构造

    uint64_t value() const;
    bool is_valid() const;     // value != 0

    bool operator==(const window_id& other) const;
    bool operator!=(const window_id& other) const;
    bool operator<(const window_id& other) const;  // 用于 std::map 键
};
```

**2. 使用约束**
- 默认构造的 `window_id` 无效（`is_valid()` 返回 `false`）。
- 不可隐式转换为 `uint64_t`，必须调用 `value()`。
- 支持作为 `std::unordered_map` 的键。

```cpp
// ✅ Good: 使用 window_id
auto win = wm.create_window(cfg);
if (!win.is_valid()) { /* 错误处理 */ }

auto& ctx = wm.get_window(win);  // 类型安全
```

---

## 9. `scene` — 场景容器

### `scene`
> 💡 **核心语义**：控件的逻辑容器，管理控件集合的生命周期、事件分发和渲染顺序，绑定到特定窗口。

**1. 签名与类型**
```cpp
class scene {
public:
    scene();
    ~scene();

    // 窗口绑定
    void bind_window(window_id id);
    window_id bound_window() const;

    // 尺寸
    void set_size(int width, int height);
    int width() const;
    int height() const;

    // 标题栏
    void init_titlebar(const window_theme& theme, const std::string& title);
    window_titlebar& get_titlebar();

    // 生命周期钩子
    void on_enter();   // → active
    void on_exit();    // → inactive
    void on_pause();   // → paused
    void on_resume();  // → active

    // 更新与渲染
    void update(float dt);
    void render(ui_renderer* renderer);

    // 控件管理 — 模板方法（推荐）
    template<typename ControlType, typename... Args>
    ControlType* add_control(Args&&... args);

    template<typename ControlType, typename... Args>
    ControlType* add_control_model(Args&&... args);

    void add_control_model_ptr(std::unique_ptr<control::model> model);
    void remove_control(const control::model* model);

    // 控件查询
    control::model* get_control(const std::string& name) const;
    const std::vector<std::unique_ptr<control::model>>& get_controls() const;

    // 事件处理
    bool handle_event(ui_event& event);

    // 名称
    void set_name(const std::string& name);
    const std::string& name() const;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `width/height` | `int` | — | 🟢 | 场景尺寸（像素），通常在窗口 resize 时更新 |
| `theme` | `const window_theme&` | — | 🟢 | 窗口主题引用，用于标题栏渲染 |
| `title` | `const std::string&` | — | 🟢 | 标题栏显示文本 |
| `args...` | 可变参数 | — | 🟢 | 控件构造参数，通常为 `(rect bounds, ...)` |
| `model` | `const control::model*` | — | 🟢 | 控件代理指针，用于 `remove_control` 定位 |

**3. 返回值与副作用**
- **返回值**：
  - `add_control<T>()` → `T*`（原始指针，由 `scene` 管理生命周期）
  - `get_control(name)` → `control::model*`（未找到返回 `nullptr`）
  - `handle_event()` → `bool`（`true` 表示事件被消费）
- **副作用**：
  - `add_control*()` 将控件添加到内部向量（尾部追加）。
  - `remove_control()` 从向量中移除并释放控件。
  - `on_enter/on_exit/on_pause/on_resume()` 修改场景状态。
  - `render()` 按顺序绘制所有可见控件。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 标准场景初始化
auto& scene = ctx.get_scene();
scene.bind_window(win_id);
scene.set_size(1280, 720);
scene.init_titlebar(theme_manager::get().active_window_theme(), "My App");

// 添加控件（自动创建 control::model 包装）
auto* label = scene.add_control<ui::label>(ui::rect{20, 60, 200, 30}, "Name:");
auto* input = scene.add_control<ui::text_input>(ui::rect{230, 60, 200, 30});
auto* btn   = scene.add_control<ui::button>(ui::rect{450, 60, 100, 30}, "Submit");

input->set_placeholder("Enter name...");
input->on_submit = [&]() {
    std::string value = input->get_text();
    // 处理提交...
};

// 通过名称查找控件
auto* ctrl = scene.get_control("submit_button");

// ✅ Good: 场景生命周期管理
scene.on_enter();     // 场景激活
// ... 运行中 ...
scene.on_pause();     // 暂停（如切换到设置页面）
// ... 设置页面 ...
scene.on_resume();    // 恢复
scene.on_exit();      // 卸载
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 保存裸指针跨越帧
auto* btn = scene.add_control<ui::button>(...);
// ... 多帧后 ...
btn->set_text("New Text");  // 如果控件被 remove_control() 移除 → UAF!

// ✅ 正确：通过名称查找或保存 weak_ptr
auto model = scene.get_control("my_button");
if (model) {
    model->get_control()->set_text("New Text");
}

// ❌ Bad: 在 render 回调中修改控件集合
void scene::render(ui_renderer* renderer) {
    for (auto& model : controls_) {
        model->render(renderer);
        // 如果某个控件的 on_click 中调用了 add_control → 修改集合 → UB!
    }
}
```

---

## 10. `control_base` — 控件基类

### `control_base`
> 💡 **核心语义**：所有 UI 控件的抽象基类，定义位置、大小、状态、事件处理和渲染的标准接口。

**1. 签名与类型**
```cpp
class control_base {
public:
    virtual ~control_base() = default;

    // 类型标识（纯虚）
    virtual control_type get_type() = 0;

    // 文本
    void set_text(const std::string& text);
    const std::string& get_text() const;

    // 位置与大小
    void set_position(int x, int y);
    int get_x() const;
    int get_y() const;
    void set_size(int width, int height);
    int get_width() const;
    int get_height() const;
    void set_bounds(const rect& bounds);
    const rect& get_bounds() const;

    // 渲染（纯虚）
    virtual void render(ui_renderer* renderer) = 0;

    // 事件处理（纯虚）
    virtual bool handle_event(ui_event& event) = 0;

    // 命中测试
    bool hit_test(int px, int py) const;

    // 可见性与启用
    void set_visible(bool visible);
    bool is_visible() const;
    void set_enabled(bool enabled);
    bool is_enabled() const;

    // 状态
    control_state get_state() const;
    void set_state(control_state state);

    // 名称
    void set_name(const std::string& name);
    const std::string& get_name() const;

    // 样式
    void apply_style(const color& bg, const color& text, const color& border);

    // 字体
    void set_font(ui_font* font);
    ui_font* get_font() const;

    // P3-4: 焦点管理
    virtual bool is_focusable() const;   // 默认 false
    virtual void set_focused(bool f);     // 默认空操作
    virtual bool is_focused() const;      // 默认 false

    // P3-5: 子控件遍历
    virtual const std::vector<control_base*>& children() const;  // 默认返回空
    virtual void for_each_child(std::function<void(control_base*, int depth)> cb, int depth = 0);
    virtual control_base* find_child(std::function<bool(control_base*)> predicate);
    virtual control_base* find_child_by_name(const std::string& name);

protected:
    std::string text_;
    std::string name_;
    rect bounds_;
    bool visible_ = true;
    bool enabled_ = true;
    control_state state_ = control_state::normal;
    color background_color_ = color(0x40, 0x40, 0x40, 255);
    color text_color_ = color::white();
    color border_color_ = color::transparent();
    int border_width_ = 0;
    ui_font* font_ = nullptr;  // 字体指针（不拥有）
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `text` | `const std::string&` | `""` | 🟢 | 控件显示文本（UTF-8），具体含义因控件类型而异 |
| `x, y` | `int` | — | 🟢 | 控件左上角坐标（窗口客户区坐标系） |
| `width, height` | `int` | — | 🟢 | 控件尺寸（像素），非正数可能导致不可见 |
| `bounds` | `rect` | — | 🟢 | 等价于 `set_position` + `set_size` |
| `px, py` | `int` | — | 🟢 | 命中测试坐标（屏幕空间） |
| `font` | `ui_font*` | `nullptr` | 🟢 | 字体指针（不接管所有权），`nullptr` 使用默认字体 |
| `bg, text, border` | `color` | — | 🟢 | 一次性设置三种颜色令牌 |

**3. 返回值与副作用**
- **返回值**：所有 getter 返回对应值；`hit_test()` 返回 `bool`。
- **副作用**：setter 方法修改内部状态，可能触发重绘（取决于控件实现）。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 自定义控件实现
class my_button : public control_base {
public:
    control_type get_type() override { return control_type::custom; }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 绘制背景
        color bg = (state_ == control_state::pressed) ? press_color_ :
                   (state_ == control_state::hovered) ? hover_color_ :
                   background_color_;
        renderer->draw_rounded_rect(bounds_, radius_, bg, border_color_, border_width_);

        // 绘制文本
        if (font_ && !text_.empty()) {
            renderer->draw_text(text_, get_text_position(), font_, text_color_);
        }
    }

    bool handle_event(ui_event& event) override {
        if (!enabled_) return false;

        auto* m = event.mouse();
        if (!m) return false;

        switch (event.type) {
        case ui_event_type::mouse_button_down:
            if (hit_test(m->x, m->y)) {
                state_ = control_state::pressed;
                return true;
            }
            break;
        case ui_event_type::mouse_button_up:
            if (state_ == control_state::pressed) {
                state_ = control_state::normal;
                if (on_click_) on_click_();
                return true;
            }
            break;
        case ui_event_type::mouse_motion:
            state_ = hit_test(m->x, m->y) ?
                (m->button ? control_state::pressed : control_state::hovered) :
                control_state::normal;
            break;
        }
        return false;
    }

    std::function<void()> on_click_;

private:
    color hover_color_ = background_color_.lighter(0.1f);
    color press_color_ = background_color_.darker(0.1f);
    int radius_ = 4;
};
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 控件不检查 renderer 和 visible
void my_control::render(ui_renderer* renderer) {
    renderer->draw_rect(bounds_, background_color_, ...);  // 可能 nullptr
}

// ❌ Bad: 在 handle_event 中不检查 enabled
bool my_control::handle_event(ui_event& event) {
    // 即使 disabled 也会响应事件
    if (event.type == ui_event_type::mouse_button_down) { /* ... */ }
    return false;
}

// ❌ Bad: hit_test 不考虑可见性
bool my_control::hit_test(int px, int py) const {
    return bounds_.contains(px, py);  // 即使 visible_==false 也返回 true
}
```

---

## 11. `control::model` — 控件代理

### `control::model`
> 💡 **核心语义**：控件的轻量级代理包装，管理悬停/按下状态跟踪和命中测试，将实际渲染与事件处理委托给内部的 `control_base`。

**1. 签名与类型**
```cpp
namespace control {
    class model {
    public:
        model();
        explicit model(control_base* control);
        ~model();

        // 控件访问
        void set_control(control_base* control);
        control_base* get_control() const;

        // 渲染（委托）
        void render(ui_renderer* renderer);

        // 事件处理（委托 + 状态管理）
        bool handle_event(ui_event& event);

        // 控件标识
        control_type type() const;
        const std::string& name() const;

    private:
        control_base* control_ = nullptr;  // 不拥有
    };
}
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `control` | `control_base*` | — | 🟢 | 底层控件指针，`model` **不拥有**其生命周期 |

**3. 返回值与副作用**
- **返回值**：`get_control()` 返回原始指针（可能为 `nullptr`）。
- **副作用**：`render()` 和 `handle_event()` 完全委托给内部 `control_base`。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: model 在 scene 中的使用
auto* btn = scene.add_control<ui::button>(rect{0,0,100,40}, "Click");
// 内部创建 model 包装 button，scene 持有 unique_ptr<model>

// 获取底层控件
auto* raw_btn = scene.get_control("Click")->get_control();
auto* typed_btn = dynamic_cast<ui::button*>(raw_btn);
typed_btn->on_click = []() { /* ... */ };
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 保存 model 指针跨越帧
auto* m = scene.get_control("btn");
// ... 多帧后 ...
m->get_control()->set_text("new");  // 如果 control 已被释放 → UAF!

// ❌ Bad: 在 model 存活时释放底层 control
auto* ctrl = new ui::button();
model.set_control(ctrl);
delete ctrl;              // model.control_ 变成悬空指针!
model.render(renderer);   // 崩溃
```
