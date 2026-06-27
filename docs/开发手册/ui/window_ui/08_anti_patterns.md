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

**版本历史**：v4.1 新增 18 | v4.1 新增 16-17 | v4.1 更新 Pattern 5(factory API) / Pattern 14(shared_ptr→raw_ptr) | v4.0 新增 14-15 | v3.5 新增 13 | v3.4 新增 4-12 | v3.0 新增 1-3
