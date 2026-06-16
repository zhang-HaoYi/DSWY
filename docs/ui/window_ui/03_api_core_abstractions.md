# Window UI 模块：API 核心字典 — 核心抽象接口

---

## 1. `ui_renderer` — 渲染器接口

### `ui_renderer`
> 💡 **核心语义**：所有绘制操作的纯虚接口，后端（SDL2/RHI）提供具体实现，控件仅通过此接口绘制。

**1. 签名与类型**
```cpp
class ui_renderer {
public:
    virtual ~ui_renderer() = default;

    // 基础绘制
    virtual void draw_rect(const rect& bounds, const color& fill,
                           const color& border, int border_width) = 0;
    virtual void draw_rounded_rect(const rect& bounds, int radius,
                                   const color& fill, const color& border,
                                   int border_width) = 0;
    virtual void draw_circle(const point& center, int radius,
                             const color& fill, const color& border,
                             int border_width) = 0;
    virtual void draw_line(const point& start, const point& end,
                           const color& color, int width) = 0;
    virtual void draw_path(const std::vector<point>& points,
                           const color& stroke, int width) = 0;

    // 渐变
    virtual void draw_gradient_rect(const rect& bounds,
                                    const color& top_left, const color& top_right,
                                    const color& bottom_left, const color& bottom_right) = 0;

    // 阴影
    virtual void draw_shadow(const rect& bounds, const color& color,
                             int blur, int offset_x, int offset_y) = 0;

    // 文本
    virtual void draw_text(const std::string& text, const point& position,
                           ui_font* font, const color& color) = 0;

    // 纹理
    virtual void draw_image(ui_texture* texture, const rect& dest,
                            const color& tint) = 0;
    virtual void draw_texture(ui_texture* texture, const rect& dest,
                              const rect& src, const color& tint) = 0;

    // 裁剪栈
    virtual void push_scissor(const rect& clip) = 0;
    virtual void pop_scissor() = 0;

    // 帧控制
    virtual void begin_frame() = 0;
    virtual void end_frame() = 0;

    // 统计
    virtual render_stats get_stats() const = 0;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `bounds` | `rect` | — | 🟢 | 绘制区域（x, y, width, height），坐标系原点为窗口左上角 |
| `fill` | `color` | — | 🟢 | 填充颜色，RGBA8 格式。`color::transparent()` 表示无填充 |
| `border` | `color` | — | 🟢 | 边框颜色。`color::transparent()` 表示无边框 |
| `border_width` | `int` | `0` | 🟢 | 边框宽度（像素）。0 表示不绘制边框 |
| `radius` | `int` | — | 🟢 | 圆角半径（像素），仅 `draw_rounded_rect` 使用 |
| `font` | `ui_font*` | — | 🔴 | 字体指针，通过 `font_manager::get_font()` 获取 |
| `clip` | `rect` | — | 🟢 | 裁剪区域，仅该区域内的绘制可见 |

**3. 返回值与副作用**
- **返回值**：所有方法返回 `void`。
- **副作用**：调用后修改 GPU 渲染状态（VAO/VBO/着色器），`draw_*` 系列方法将命令加入批处理队列。
- **异常抛出**：无异常（`noexcept` 设计）。无效参数可能导致渲染异常但不崩溃。

**4. 场景化代码示例**
```cpp
// ✅ Good: 生产级绘制模式
void button::render(ui_renderer* renderer) {
    if (!visible_ || !renderer) return;

    // 1. 根据状态选择颜色
    color bg = (state_ == control_state::pressed) ? style_.press_bg :
               (state_ == control_state::hovered) ? style_.hover_bg :
               style_.normal_bg;

    // 2. 绘制背景（圆角矩形 + 边框）
    renderer->draw_rounded_rect(bounds_, style_.border_radius,
                                bg, style_.border_color, style_.border_width);

    // 3. 绘制文本（居中对齐）
    ui_font* font = style_.get_effective_font();
    if (font && !text_.empty()) {
        int text_x = bounds_.x + (bounds_.width - text_width) / 2;
        int text_y = bounds_.y + (bounds_.height - text_height) / 2;
        renderer->draw_text(text_, {text_x, text_y}, font, style_.text_color);
    }
}

// ✅ Good: 使用裁剪栈保护子控件渲染
void container::render(ui_renderer* renderer) {
    renderer->push_scissor(bounds_);  // 限制绘制区域
    for (auto* child : children_) {
        child->render(renderer);      // 子控件不会溢出容器
    }
    renderer->pop_scissor();          // 恢复裁剪状态
}
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 忘记检查 renderer 和 visible
void my_control::render(ui_renderer* renderer) {
    // renderer 可能为 nullptr（离屏渲染场景）
    // visible_ 为 false 时不应绘制
    renderer->draw_rect(bounds_, color::red(), color::transparent(), 0);
}

// ❌ Bad: 不配对使用 push_scissor / pop_scissor
void bad_render(ui_renderer* renderer) {
    renderer->push_scissor(bounds_);
    // 如果中途 return，pop_scissor 不会被调用 → 裁剪栈破坏
    if (some_condition) return;  // BUG!
    // ... 绘制逻辑 ...
    renderer->pop_scissor();
}
```

---

## 2. `ui_context` — 窗口与帧控制接口

### `ui_context`
> 💡 **核心语义**：封装单个窗口的生命周期、帧控制和平台属性管理，是窗口运行时的核心控制句柄。

**1. 签名与类型**
```cpp
class ui_context {
public:
    virtual ~ui_context() = default;

    // 窗口生命周期
    virtual bool initialize(const ui_config& config) = 0;
    virtual void shutdown() = 0;
    virtual bool should_close() = 0;

    // 帧控制
    virtual void begin_frame() = 0;
    virtual void end_frame() = 0;
    virtual void present() = 0;

    // 窗口属性
    virtual void set_title(const std::string& title) = 0;
    virtual void set_size(int width, int height) = 0;
    virtual void set_position(int x, int y) = 0;
    virtual void set_opacity(float opacity) = 0;
    virtual void set_borderless(bool borderless) = 0;
    virtual void set_fullscreen(bool fullscreen) = 0;
    virtual void set_always_on_top(bool topmost) = 0;

    // 设备与渲染器
    virtual ui_device* device() = 0;
    virtual ui_renderer* renderer() = 0;

    // 事件处理
    virtual void process_events() = 0;

    // 原生句柄
    virtual void* native_handle() = 0;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `config` | `ui_config` | — | 🟢 | 窗口配置：title, width, height, vsync, backend_type |
| `opacity` | `float` | `1.0f` | 🟢 | 窗口不透明度，范围 `[0.0, 1.0]`。SDL2 需要 `SDL_WINDOW_ALWAYS_ON_TOP` 支持 |
| `width/height` | `int` | — | 🟢 | 窗口尺寸（像素）。负值未定义行为 |

> ⚠️ **v3.3.0 安全变更**：`set_borderless()` 在 SDL2 后端内部重建窗口。调用前设备会先重置 `m_device`，重建后重新创建 `sdl2_device`，避免旧 renderer 指针悬垂。

**3. 返回值与副作用**
- **返回值**：`initialize()` 返回初始化是否成功；`should_close()` 返回窗口是否应关闭。
- **副作用**：`initialize()` 创建原生窗口；`shutdown()` 销毁原生窗口；`begin_frame()`/`end_frame()` 控制渲染帧。
- **异常抛出**：`initialize()` 失败时不抛异常，通过返回值通知。

**4. 场景化代码示例**
```cpp
// ✅ Good: 标准窗口初始化流程
auto& ctx = window_manager::get().get_window(win_id);
auto& adapter = ctx.adapter();

// 配置窗口
ui_config cfg;
cfg.title = "My Application";
cfg.width = 1280;
cfg.height = 720;
cfg.vsync = true;
cfg.backend_type = ui_backend_type::opengl;

if (!adapter.initialize(cfg)) {
    std::cerr << "Failed to initialize window" << std::endl;
    return -1;
}

// 运行主循环
while (!adapter.should_close()) {
    adapter.begin_frame();
    ctx.drain_events();
    ctx.get_scene().update(dt);
    ctx.render();
    adapter.end_frame();
    adapter.present();
}
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在非主线程调用 process_events
std::thread worker([&ctx]() {
    ctx.adapter().process_events();  // SDL_PollEvent 非线程安全!
});

// ❌ Bad: 在 shutdown 后继续使用 adapter
adapter.shutdown();
adapter.begin_frame();  // 使用已释放资源 → UAF!
```

---

## 3. `ui_device` — 资源创建接口

### `ui_device`
> 💡 **核心语义**：GPU 资源（纹理、字体）的创建与管理工厂，隔离平台特定的资源加载逻辑。

**1. 签名与类型**
```cpp
class ui_device {
public:
    virtual ~ui_device() = default;

    // 纹理
    virtual ui_texture* create_texture(const std::string& path) = 0;
    virtual ui_texture* create_texture_from_data(const void* data,
                                                 int width, int height,
                                                 int channels) = 0;
    virtual void destroy_texture(ui_texture* texture) = 0;

    // 字体
    virtual ui_font* create_font(const std::string& path, int size) = 0;
    virtual void destroy_font(ui_font* font) = 0;

    // 统计
    virtual render_stats get_stats() const = 0;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `path` | `const std::string&` | — | 🟢 | 文件路径（纹理：PNG/JPG/BMP；字体：TTF/OTF） |
| `data` | `const void*` | — | 🟢 | 原始像素数据指针（RGBA8 格式） |
| `width/height` | `int` | — | 🟢 | 纹理尺寸（像素） |
| `channels` | `int` | — | 🟢 | 颜色通道数（3=RGB, 4=RGBA） |
| `size` | `int` | — | 🟢 | 字体大小（磅值） |

**3. 返回值与副作用**
- **返回值**：资源指针。创建失败返回 `nullptr`。
- **副作用**：将资源上传到 GPU 显存。
- **异常抛出**：无异常。失败通过 `nullptr` 通知。

**4. 场景化代码示例**
```cpp
// ✅ Good: 安全的资源创建与释放
auto* device = adapter.device();
auto* texture = device->create_texture("icon.png");
if (!texture) {
    // 回退到默认纹理或占位图
    texture = device->create_texture_from_data(placeholder_data, 32, 32, 4);
}

// ... 使用 texture ...

device->destroy_texture(texture);  // 必须手动释放
texture = nullptr;                 // 防止悬空指针
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 资源泄漏 — 创建后不销毁
void load_assets(ui_device* device) {
    auto* tex1 = device->create_texture("a.png");
    auto* tex2 = device->create_texture("b.png");
    // 函数结束，tex1/tex2 指针丢失 → GPU 内存泄漏!
}

// ❌ Bad: 跨后端使用纹理指针
auto* device_sdl2 = sdl2_device;
auto* device_rhi = rhi_device;
auto* tex = device_sdl2->create_texture("a.png");
device_rhi->draw_image(tex, ...);  // 不同后端的纹理指针不兼容!
```

---

## 4. `ui_event` — 事件系统

### `ui_event`
> 💡 **核心语义**：类型安全的统一事件容器，封装所有输入和窗口事件，通过 `std::variant` 实现零开销多态。

**1. 签名与类型**
```cpp
// 事件类型枚举
enum class ui_event_type {
    mouse_button_down, mouse_button_up, mouse_motion, mouse_wheel,
    key_down, key_up, text_input,
    window_resize, focus_gain, focus_loss, window_close
};

// 事件数据结构
struct mouse_button_event { int x, y; int button; bool pressed; };
struct mouse_motion_event { int x, y; int button; int wheel_x, wheel_y; };
struct mouse_wheel_event  { int x, y; int wheel_x, wheel_y; };
struct key_event          { int key_code; uint16_t modifiers; bool pressed; };
struct text_input_event   { std::string text; };
struct resize_event       { int width, height; };

// 事件容器
class ui_event {
public:
    ui_event_type type;
    uint32_t timestamp;
    window_id source_window;  // 事件来源窗口（多窗口路由用）

    // 工厂方法（推荐使用）
    static ui_event mouse_down(int x, int y, int button, uint32_t win_id = 0);
    static ui_event mouse_up(int x, int y, int button, uint32_t win_id = 0);
    static ui_event mouse_move(int x, int y, uint32_t win_id = 0);
    static ui_event mouse_wheel(int x, int y, int wx, int wy, uint32_t win_id = 0);
    static ui_event key_down(int key_code, bool repeat = false, uint32_t win_id = 0);
    static ui_event key_up(int key_code, uint32_t win_id = 0);
    static ui_event text_input(const std::string& text, uint32_t win_id = 0);
    static ui_event window_resize(int width, int height);
    static ui_event focus_gain();
    static ui_event focus_loss();
    static ui_event window_close();

    // 类型安全访问
    const mouse_button_event* mouse() const;
    const key_event* key() const;
    const text_input_event* text() const;
    const resize_event* resize() const;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `x, y` | `int` | — | 🟢 | 鼠标坐标（窗口客户区坐标系） |
| `button` | `int` | `0` | 🟢 | 鼠标按键（1=左, 2=中, 3=右）。`mouse_motion` 中为当前按住的按键 |
| `key_code` | `int` | — | 🟢 | 虚拟键码（SDL keycode 映射），见 `ui_key_code` 枚举 |
| `modifiers` | `uint16_t` | `0` | 🟢 | 修饰键位掩码（Ctrl=1, Shift=2, Alt=4, Meta=8） |
| `source_window` | `window_id` | 自动设置 | 🔴 | 事件来源窗口 ID，由 `window_manager` 在路由时自动设置 |

**3. 返回值与副作用**
- **返回值**：`mouse()` / `key()` / `text()` 返回对应数据的 `const` 指针；若事件类型不匹配，返回 `nullptr`。
- **副作用**：纯数据对象，无副作用。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 控件事件处理的标准模式
bool button::handle_event(ui_event& e) {
    if (!enabled_ || !visible_) return false;

    auto* m = e.mouse();
    if (!m) return false;

    switch (e.type) {
    case ui_event_type::mouse_button_down:
        if (hit_test(m->x, m->y)) {
            state_ = control_state::pressed;
            return true;  // 消费事件
        }
        break;

    case ui_event_type::mouse_button_up:
        if (state_ == control_state::pressed) {
            state_ = control_state::hovered;
            if (on_click) on_click();  // 触发回调
            return true;
        }
        break;

    case ui_event_type::mouse_motion:
        if (hit_test(m->x, m->y)) {
            state_ = (m->button != 0) ? control_state::pressed
                                       : control_state::hovered;
        } else {
            state_ = control_state::normal;
        }
        break;
    }
    return false;
}

// ✅ Good: 多窗口事件路由
void window_manager::route_sdl_event(void* sdl_event) {
    auto* e = static_cast<SDL_Event*>(sdl_event);
    auto win_id = find_window_by_native_id(e->window.windowID);
    if (!win_id) return;

    auto ui_event = rhi_event_converter::convert(*e);
    ui_event.source_window = win_id;

    auto& ctx = get_window(win_id);
    ctx.push_event(ui_event);  // 线安全入队
}
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 直接访问 variant 成员而不检查类型
void bad_handler(ui_event& e) {
    auto* m = e.mouse();  // 如果 e 是 key_event → 返回 nullptr
    int x = m->x;         // nullptr 解引用 → 崩溃!
}

// ❌ Bad: 在事件处理中修改事件队列
bool bad_control::handle_event(ui_event& e) {
    auto& ctx = window_manager::get().get_window(win_id);
    ctx.push_event(ui_event::mouse_down(0, 0, 1));  // 迭代中修改 → 未定义行为!
    return false;
}
```

---

## 5. `ui_backend_registry` — 后端注册表

### `ui_backend_registry`
> 💡 **核心语义**：后端工厂的全局注册表，根据类型标识创建对应的 `ui_context` 和 `ui_device` 实例。

**1. 签名与类型**
```cpp
enum class ui_backend_type {
    sdl2, opengl, dx12
};

class ui_backend_registry {
public:
    static ui_backend_registry& instance();  // 单例

    // 注册（同时注册上下文和设备创建器）
    using context_creator = std::function<std::unique_ptr<ui_context>()>;
    using device_creator = std::function<std::unique_ptr<ui_device>()>;
    void register_backend(ui_backend_type type,
                         context_creator ctx_creator,
                         device_creator dev_creator);

    // 仅注册上下文/设备
    void register_context_creator(ui_backend_type type, context_creator creator);
    void register_device_creator(ui_backend_type type, device_creator creator);

    // 创建（不需要 adapter 参数，creator 内部已捕获）
    std::unique_ptr<ui_context> create_context(ui_backend_type type);
    std::unique_ptr<ui_device> create_device(ui_backend_type type);

    // 查询
    bool is_backend_registered(ui_backend_type type) const;
    std::vector<ui_backend_type> get_registered_types() const;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `type` | `ui_backend_type` | — | 🟢 | 后端类型枚举 |
| `ctx_creator` | `context_creator` | — | 🟢 | 上下文创建器，lambda 内部捕获适配器 |
| `dev_creator` | `device_creator` | — | 🟢 | 设备创建器 |

**3. 返回值与副作用**
- **返回值**：`create_context()` / `create_device()` 返回 `unique_ptr`，调用方接管所有权。
- **副作用**：后端通过静态初始化自动注册（`ui_backend_auto_register`）。
- **异常抛出**：未注册的后端类型抛出 `ui_error`。

**4. 场景化代码示例**
```cpp
// ✅ Good: 后端自动注册（在源文件中）
// sdl2_backend.cpp
static ui_backend_auto_register sdl2_reg(
    ui_backend_type::sdl2,
    []() { return std::make_unique<sdl2_context>(); },
    []() { return std::make_unique<sdl2_device>(); }
);

// ✅ Good: 运行时选择后端
auto ctx = ui_backend_registry::instance().create_context(ui_backend_type::sdl2);
auto dev = ui_backend_registry::instance().create_device(ui_backend_type::sdl2);
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 使用未注册的后端
auto ctx = ui_backend_registry::instance().create_context(ui_backend_type::dx12);
// 如果 DX12 未编译/注册 → 抛出 ui_error

// ❌ Bad: 多次注册同一后端
registry.register_backend(ui_backend_type::sdl2, creator1);
registry.register_backend(ui_backend_type::sdl2, creator2);  // 覆盖 creator1
```
