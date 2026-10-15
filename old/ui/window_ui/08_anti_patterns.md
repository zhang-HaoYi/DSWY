# Window UI 模块：反模式与常见陷阱

## 1. 硬编码字符宽度 ❌（v4.0 已修复）

```cpp
// ❌ 反模式：散落 12 处硬编码字符宽度
float char_w = font_size * 9;       // 假设 9px 字符宽度
float col_w = font_size * 3 / 5;   // 手动计算非 CJK 宽度
float line_h = font_size / 2;      // 错误假设行高

// ✅ 正确做法：使用 text_metrics
float char_w = text_metrics::char_width(font_size);
float col_w = text_metrics::char_width(font_size);
float line_h = text_metrics::line_height(font_size);
float text_w = text_metrics::text_width(text, font_size);
```

## 2. 直接使用 SDL_Event ❌（v4.0 已修复）

```cpp
// ❌ 反模式：核心路由直接访问 SDL_Event
void handle_event(const SDL_Event& evt) {  // 强耦合 SDL
    if (evt.type == SDL_MOUSEBUTTONDOWN) { ... }
}

// ✅ 正确做法：使用 event_converter 抽象
void handle_event(const ui_event& evt) {   // 与 SDL 解耦
    if (evt.type == ui_event_type::mouse_down) { ... }
}
```

## 3. 裸指针纹理所有权 ❌（v4.0 已修复）

```cpp
// ❌ 反模式：裸指针，所有权不明确
void image::set_texture(ui_texture* tex) {
    raw_texture_ = tex;  // 谁拥有这个纹理？谁会销毁它？
}

// ✅ 正确做法：shared_ptr
void image::set_texture(std::shared_ptr<ui_texture> tex) {
    texture_ = std::move(tex);  // 明确的共享所有权
}
```

## 4. 忽略焦点导航 ❌

```cpp
// ❌ 反模式：控件不支持焦点，TAB 导航跳过
class my_widget : public control_base {
    // 没有覆盖 is_focusable()，默认返回 false
};

// ✅ 正确做法：实现焦点接口
class my_widget : public control_base {
    bool is_focusable() const override { return enabled_; }
    void set_focused(bool f) override {
        focused_ = f;
        invalidate();  // 标记重绘
    }
};
```

## 5. 硬编码 RGB 颜色 ❌（v3.4 已修复）

```cpp
// ❌ 反模式：6 处硬编码 RGB
r->draw_rect(pos, size, {0x1E, 0x1E, 0x1E});       // 直接写死
r->draw_text(pos, text, {0x00, 0x78, 0xD4});        // 主题不感知

// ✅ 正确做法：运行时从主题解析
auto& pal = theme_manager::get().palette();
if (pal.primary != color::transparent()) {
    r->draw_rect(pos, size, pal.surface);
    r->draw_text(pos, text, pal.primary);
}
```

## 6. 错误的事件分发顺序 ❌（v3.4 已修复）

```cpp
// ❌ 反模式：子控件正序分发（Z-order 错误）
for (auto& child : children_) {
    if (child->handle_event(event)) return true;  // 先添加的先处理
}

// ✅ 正确做法：容器子控件逆序分发
for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
    if ((*it)->handle_event(event)) return true;  // 后添加的先处理
}
```

## 7. 析构时忽略清理顺序 ❌（v3.4 已修复）

```cpp
// ❌ 反模式：静态析构顺序问题
struct GlobalState {
    ~GlobalState() {
        TTF_Quit();              // 先释放 SDL_ttf
        // font_manager 析构时访问已释放的 TTF_Font* → crash
    }
    font_manager fm;             // 后析构
};

// ✅ 正确做法：shutdown_all 中显式控制清理顺序
void shutdown_all() {
    font_manager::instance().clear();    // 1. 先清理字体
    sdl2_font_cache::instance().clear(); // 2. 清理字体缓存
    windows_.clear();                     // 3. 清理窗口资源
    // 4. 调用方再安全调用 TTF_Quit / SDL_Quit
}
```

## 8. 错误的使用 union 事件系统 ❌（v4.0 已修复）

```cpp
// ❌ 反模式：union 事件数据（类型不安全）
struct ui_event_data {
    union {
        ui_mouse_data mouse;
        ui_key_data key;
        ui_window_data window;
    };  // 未定义行为风险：访问错误的 union 成员
};

// ✅ 正确做法：variant 事件数据（类型安全）
using ui_event_data = std::variant<
    std::monostate, ui_mouse_data, ui_key_data, 
    ui_text_input_data, ui_window_data
>;

// 类型安全访问
if (auto* m = event.mouse()) { /* 安全访问鼠标数据 */ }
```

## 9. 跳过事件转换器直接路由 ❌

```cpp
// ❌ 反模式：核心循环直接判断 SDL_Event
SDL_Event e;
SDL_PollEvent(&e);
if (e.type == SDL_WINDOWEVENT) { ... }

// ✅ 正确做法：通过 event_converter 转换
while (SDL_PollEvent(&sdl_evt)) {
    auto ui_evt = event_converter_->convert(&sdl_evt);
    if (ui_evt) {
        route_to_window(ui_evt->source_window_id, *ui_evt);
    }
}
```

## 10. 在窗口重建前未释放设备资源 ❌（v3.4 已修复）

```cpp
// ❌ 反模式：先重建窗口，设备指针悬垂
void set_borderless(bool v) {
    adapter->set_borderless(v);   // 窗口重建
    device->recreate();            // ❌ device 指向旧窗口资源
}

// ✅ 正确做法：先释放设备，再重建窗口
void set_borderless(bool v) {
    m_device.reset();               // 1. 先释放设备
    adapter->set_borderless(v);     // 2. 重建窗口
    m_device = create_device();      // 3. 重新创建设备
}
```

## 11. 全局范围使用剪贴板 system() ❌（v3.4 已修复）

```cpp
// ❌ 反模式：system() 调用执行外部命令（Shell 注入风险）
void paste_special(const std::string& text) {
    std::string cmd = "echo " + text + " | xclip";
    system(cmd.c_str());  // text 包含 "'; rm -rf /" → 严重安全风险
}

// ✅ 正确做法：使用 popen + 临时文件（安全管道写入）
void paste_special(const std::string& text) {
    // CF_UNICODETEXT（Windows）或临时文件 + popen 安全写入
    // 消除 Shell 注入风险
}
```

## 12. 控件的字体管理器 UAF ❌（v3.4 已修复）

```cpp
// ❌ 反模式：register_font 接管所有权
font_id register_font(const ui_font_info& info) {
    auto font = std::make_shared<font_data>(info);
    fonts_.push_back(std::move(font));  // 接管所有权
    return fonts_.size() - 1;
}

// ✅ 正确做法：register_font 不接管所有权
font_id register_font(const ui_font_info& info) {
    auto id = next_id_++;
    font_registry_[id] = info;  // 只保存注册信息
    return id;
    // 字体实际由 sdl2_font_cache 管理，cache 在 shutdown_all 中显式清理
}
```

## 13. 忽略 UTF-8 字符宽度 ❌（v3.5 已修复）

```cpp
// ❌ 反模式：假设所有字符等宽
float text_width = text.length() * char_width;  // 中文显示错误截断

// ✅ 正确做法：使用 text::is_cjk 区分
float width = 0;
for (size_t i = 0; i < text.length();) {
    auto cp = text_metrics::decode_utf8(&text[i]);
    width += text_metrics::is_cjk(cp) ? char_width * 2 : char_width;
    i += text_metrics::utf8_char_len(text[i]);
}
```

## 14. 不实现 create()/get_static_type() ❌

```cpp
// ❌ 反模式：控件未实现工厂所需方法
class my_control : public control_base {
    // 没有 create() 静态方法
    // 没有 get_static_type() 静态方法
};

// ✅ 正确做法：实现工厂接口
class my_control : public control_base {
    static control_base* create() {
        return new my_control();
    }
    static constexpr control_type get_static_type() {
        return control_type::sidebar;  // 注册对应枚举值
    }
};
// 注册：scene::factory_registry().register_factory(my_control::get_static_type(),
//                                                    new factory_impl<my_control>());
```

## 15. 控件不处理 set_font/get_font ❌（v3.4 已修复）

```cpp
// ❌ 反模式：每个控件各自实现 set_font
class button { void set_font(font_id id) { font_ = id; } };
class label  { void set_font(font_id id) { font_ = id; } };  // 7 处重复

// ✅ 正确做法：control_base 统一实现虚方法
class control_base {
    virtual void set_font(font_id id) { font_ = id; }
    virtual font_id get_font() const { return font_; }
};
// 所有控件继承基类实现，消除 7 处重复
```

## 16. 自定义控件未覆盖 get_font() 导致文字不渲染 ❌（v4.1 已修复）

```cpp
// ❌ 反模式：继承 control_base 但未覆盖 get_font()
class my_titlebar : public control_base {
    void render(ui_renderer* r) override {
        r->draw_text("标题", point(10, 10), get_font(), color::white());
        // get_font() 返回 nullptr → draw_text 直接跳过 → 文字不可见
    }
};

// ✅ 正确做法：覆盖 get_font() 返回有效字体
class my_titlebar : public control_base {
    ui_font* get_font() const override {
        return font_manager::instance().get_default_font();
    }
    void render(ui_renderer* r) override {
        r->draw_text("标题", point(10, 10), get_font(), color::white());
        // get_font() 返回有效字体 → 文字正常渲染
    }
};
```

> **根因**：`control_base::get_font()` 默认返回 `nullptr`。`ui_renderer::draw_text()` 检测到 `font == nullptr` 时直接 `return`，不输出任何像素。

## 17. 主题继承未显式覆盖颜色字段 ❌（v4.1 已修复）

```cpp
// ❌ 反模式：浅色主题从暗色派生，未覆盖文字颜色
window_theme make_light_theme() {
    auto t = make_dark_theme();            // 复制暗色所有字段
    t.titlebar.background = 0xF3F3F3;     // 覆盖了背景
    // close_text 未覆盖 → 继承 0xFFFFFF（白色）
    // 白色文字在浅色背景上不可见！
    return t;
}

// ✅ 正确做法：显式覆盖所有明暗相关字段
window_theme make_light_theme() {
    auto t = make_dark_theme();
    t.titlebar.background = 0xF3F3F3;
    t.titlebar.text_color = 0x1B1B1B;     // 显式覆盖
    t.titlebar.close_text = 0x1B1B1B;     // 显式覆盖（白色→深色）
    t.titlebar.close_hover = 0xE81123;    // 按需覆盖
    return t;
}
```

> **规则**：通过继承派生主题时，**每个与明暗语义相关的颜色字段都必须显式覆盖**，不能依赖"看起来差不多"的假设。

## 18. 窗口缩放使用窗口相对坐标导致果冻效应 ❌（v4.1 已修复）

```cpp
// ❌ 反模式：用事件中的窗口相对坐标计算缩放增量
case ui_event_type::mouse_motion: {
    int dx = mx - m_resize_last_x;   // mx 是窗口相对坐标
    window->set_position(wx + dx, wy); // set_position 移动窗口
    window->set_size(ww - dx, wh);
    // 下次鼠标事件的 mx 自动偏移（窗口移动了）→ 正反馈循环 → 果冻效应
}

// ✅ 正确做法：用屏幕绝对坐标计算增量
case ui_event_type::mouse_motion: {
    int screen_mx, screen_my;
    SDL_GetGlobalMouseState(&screen_mx, &screen_my);  // 屏幕绝对坐标
    int dx = screen_mx - m_resize_origin_screen_x;    // 不受窗口移动影响
    window->set_position(origin_x + dx, origin_y);
    window->set_size(origin_w - dx, origin_h);
}
```

> **根因**：`SDL_GetMouseState()` 和 `event.mouse()->x/y` 返回窗口客户区相对坐标。当 `set_position()` 移动窗口后，下次事件的鼠标坐标自动偏移，导致增量计算形成正反馈循环。
> **规则**：窗口缩放/拖拽计算**必须**使用 `SDL_GetGlobalMouseState()` 获取屏幕绝对坐标。

---

## 19. 全局事件监听器阻断 scene 事件管道 ❌

```cpp
// ❌ 反模式：全局监听器拦截所有事件
wm.add_global_event_listener([&](window_id, const ui_event& e) -> bool {
    my_handler(e);  // 处理事件
    return true;    // 所有事件被消费，scene 收不到任何事件
});

// ✅ 正确做法：仅拦截需要的事件，其余放行
wm.add_global_event_listener([&](window_id source, const ui_event& e) -> bool {
    if (e.type == ui_event_type::key_down) {
        // 仅拦截特定按键
        return handle_key(e);
    }
    return false;  // 不处理的事件交给 scene
});
```

> **根因**：`window_manager` 的全局监听器在事件进入 `window_context` 队列之前拦截。返回 `true` 表示事件已消费，不会进入队列。`drain_events()` 处理队列中的事件并调用 `scene.handle_event()`。全局监听器返回 `true` 后，`drain_events()` 的队列为空，scene 控件（标题栏、toolbar、scroll_list 等）收不到任何事件。
> **规则**：全局监听器仅拦截特定事件（如 Escape 退出），其余返回 `false` 让事件流入 scene 管道。

## 20. scene.handle_event() 无条件返回 true ❌

```cpp
// ❌ 当前实现（scene.h）
virtual bool handle_event(ui_event& e) {
    dispatch_to_controls(e);
    return true;  // 无论控件是否处理，都返回 true
}
```

> **根因**：`scene::handle_event()` 调用 `dispatch_to_controls(e)` 后无条件返回 `true`。这导致：1) 全局监听器无法判断 scene 是否处理了事件；2) 事件始终被 scene 消费，后续处理器无法介入。
> **影响**：与 scene 控件交互的自定义逻辑（如 canvas 事件处理）必须绕过 scene 的事件管道，通过 SDL 轮询或其他机制实现。
> **建议**：`dispatch_to_controls` 应返回 `bool`，仅在有控件处理事件时返回 `true`。

## 21. 无边框窗口默认无标题栏 ❌

```cpp
// ✅ 正确做法：显式启用自绘标题栏
ui_config cfg;
cfg.borderless = true;      // 无系统边框
cfg.custom_titlebar = true; // 启用自绘标题栏

auto& ctx = wm.get_window(wid);
auto& scene = ctx.get_scene();
scene.on_enter();

window_theme wtheme = window_theme_manager::active();
wtheme.titlebar.enabled = true;
wtheme.titlebar.height = 32;
scene.init_titlebar(wtheme, title, &ctx);  // 必须传入 window_context*
```

> **根因**：`ui_config` 的 `borderless` 和 `custom_titlebar` 默认均为 `true`，但 `scene.init_titlebar()` 的 `window_context*` 参数默认为 `nullptr`。不传入 `window_context*` 时，标题栏按钮（最小化/最大化/关闭）无法调用窗口管理方法。
> **规则**：使用自绘标题栏时，必须调用 `scene.init_titlebar(theme, title, &ctx)` 并传入有效的 `window_context*`。

## 22. font_manager 未设置 device 导致文字不显示 ❌

```cpp
// ✅ 正确做法：窗口创建后初始化字体管理器
auto& ctx = wm.get_window(wid);
if (ctx.adapter() && ctx.adapter()->get_ui_context()) {
    font_manager::instance().set_device(ctx.adapter()->get_ui_context()->get_device());
}
```

> **根因**：`font_manager::get_default_font()` 依赖 `device_` 成员创建字体。如果 `device_` 为 `nullptr`，返回 `nullptr`，所有 `draw_text()` 调用静默失败，控件文字不显示。
> **规则**：使用 `window_manager` 创建窗口后，必须手动调用 `font_manager::instance().set_device(device)` 初始化字体管理器。

## 23. theme_manager 未初始化导致控件颜色异常 ❌

```cpp
// ✅ 正确做法：窗口创建后立即初始化主题
theme_manager::get().init();
theme_manager::get().set_fluent_dark();  // 或 set_fluent_light()
```

> **根因**：`theme_manager::init()` 注册内置主题并设置默认主题。未调用时，`palette()` 返回空值，控件使用默认颜色可能导致文字与背景同色。
> **规则**：窗口创建后、控件创建前，必须调用 `theme_manager::get().init()` 并设置主题。

## 24. add_control 无法添加自定义控件 ❌

```cpp
// ❌ 错误：add_control 是模板方法，仅支持注册的控件类型
auto* my_ctrl = scene.add_control<MyCustomControl>();  // 编译失败

// ✅ 正确做法：使用 add_control_model 添加已注册控件
auto* toolbar = scene.add_control_model<ui::control::toolbar>();
toolbar->set_bounds(rect(...));
toolbar->add_item({"按钮", callback});
```

> **根因**：`scene::add_control<T>()` 通过 `factory_registry` 创建控件，仅支持已注册的类型（button、label、toolbar 等）。自定义控件需继承 `control_base` 并注册到工厂，或不作为 scene 控件管理。
> **规则**：如需将自定义控件加入 scene，必须先通过 `factory_registry::instance().register_factory()` 注册。否则使用原始指针管理，不纳入 scene 的控件树。

## 25. 关键 API 速查表

| 场景 | API | 说明 |
|------|-----|------|
| 创建窗口 | `wm.create_window(cfg)` | 返回 `window_id` |
| 获取场景 | `wm.get_window(wid).get_scene()` | 场景对象引用 |
| 添加控件 | `scene.add_control_model<T>()` | 返回 `T*` 指针 |
| 标题栏 | `scene.init_titlebar(theme, title, &ctx)` | 必须传 `window_context*` |
| 字体初始化 | `font_manager::instance().set_device(device)` | 窗口创建后调用 |
| 主题初始化 | `theme_manager::get().init()` + `set_fluent_dark()` | 控件创建前调用 |
| 事件拦截 | 全局监听器返回 `false` 放行 | 仅拦截特定事件 |
| 渲染管线 | `adapter->begin_frame() → scene.render() → adapter->end_frame() → adapter->render_ui()` | 标准渲染流程 |
| 窗口关闭 | `wm.shutdown_all()` | 释放所有窗口资源 |

---

**版本历史**：v4.2 新增 19-25（yolo annotation app 开发经验）| v4.1 新增 18 | v4.1 新增 16-17 | v4.1 更新 Pattern 5(factory API) / Pattern 14(shared_ptr→raw_ptr) | v4.0 新增 14-15 | v3.5 新增 13 | v3.4 新增 4-12 | v3.0 新增 1-3

## 22. 标题栏无条件消费 mouse_button_up ❌（已修复于 1.14.21）

`cpp
// ❌ 修复前（window_titlebar.cpp）
case ui_event_type::mouse_button_up: {
    if (mouse->button == 1) {
        // ... 自身按钮状态复位 ...
        return true;   // 无条件返回 true：全窗口左键抬起都被标题栏吞掉
    }
}
`

> **现象**：带自绘标题栏的窗口里，内容区所有 button 的 on_click 永远无法触发（click 判定发生在 mouse_button_up）；而 slider 等纯 down/move 驱动的控件不受影响——表现为"能悬浮、能拖滑块、按钮点了没反应"。
> **根因**：标题栏 handle_event 对左键抬起无条件返回 true，事件不再进入 dispatch_to_controls。
> **修复**：仅在标题栏实际参与交互（m_dragging/自身按钮 pressed）时返回 true，否则放行给控件层。

## 23. GL 下 1px 图元因半像素对齐丢失 ❌

> **现象**：rhi-gl 后端下 draw_line(p, p, c, 1)、draw_rect(r, fill, border, 1) 等线宽为 1 的图元不可见（如自绘标题栏的 —/□/× 符号）。
> **根因**：线宽 1 的四边形中心落在整数像素坐标上，光栅化后只覆盖半个像素，混合后视觉上丢失。
> **规则**：跨后端 UI 图元的描边/线宽**至少 2px**（推荐 3px），不要用 1px 表现关键可见元素；符号尺寸同步加大（如标题栏 X 由 6→7 半径）。SDL2 后端无此问题，但按"就繁原则"以最苛刻后端为准。
