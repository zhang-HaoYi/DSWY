# Window UI 模块：API 核心字典 — 主题系统、适配器层与工具类

---

## 30. `theme_manager` — 主题管理器

### `theme_manager`
> 💡 **核心语义**：全局主题管理器单例，管理控件调色板、字体排版和度量单位，支持运行时主题切换。

**1. 签名与类型**
```cpp
class theme_manager {
public:
    static theme_manager& get();  // 单例

    // 主题注册与切换
    void register_theme(std::shared_ptr<theme> t);
    bool set_active(const std::string& name);
    const theme& active() const;
    const theme_palette& palette() const;

    // 便捷方法
    void set_fluent_dark();
    void set_fluent_light();
    void set_material_dark();
    void set_material_light();
    void toggle_light_dark();

    // 列举
    std::vector<std::string> available_themes() const;

    // 监听器
    using changed_callback = std::function<void(const theme&)>;
    void on_changed(changed_callback cb);

    // 窗口主题
    void set_window_theme(const window_theme& wt);
    const window_theme& active_window_theme() const;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `t` | `shared_ptr<theme>` | — | 🟢 | 主题对象，`theme_manager` 共享所有权 |
| `name` | `const std::string&` | — | 🟢 | 主题名称（注册时指定） |

**3. 返回值与副作用**
- **返回值**：
  - `set_active()` → `bool`（`true` 表示切换成功，主题名存在）
  - `active()` → `const theme&`（引用，始终有效）
  - `palette()` → `const theme_palette&`（当前调色板引用）
- **副作用**：
  - `set_active()` 更新内部主题指针，触发所有 `on_changed` 回调。
  - 根据 `theme_type` 自动同步 `window_theme`。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 应用启动时配置主题
auto& tm = ui::theme_manager::get();

// 注册自定义主题
auto custom_theme = std::make_shared<ui::theme>();
custom_theme->name = "MyBrand";
custom_theme->type = ui::theme_type::dark;
custom_theme->palette.primary = ui::color(0xFF, 0x6B, 0x35);  // 自定义主色
tm.register_theme(custom_theme);

// 设置主题
tm.set_active("MyBrand");

// 监听主题变更
tm.on_changed([](const ui::theme& t) {
    std::cout << "Theme: " << t.name << std::endl;
    save_user_preference("theme", t.name);
});

// 运行时切换
tm.toggle_light_dark();  // 明暗切换
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在多线程中切换主题
std::thread([&tm]() {
    tm.set_active("Dark");  // 主线程可能正在使用 palette → 竞态!
});

// ❌ Bad: 使用已移除的主题引用
auto& pal = tm.palette();  // 返回当前 palette 引用
tm.set_active("AnotherTheme");  // palette 引用可能失效
auto color = pal.primary;        // 使用旧引用 → UB!
```

---

## 31. `theme_palette` — 调色板

### `theme_palette`
> 💡 **核心语义**：控件颜色令牌集合，定义所有 UI 元素的语义化颜色。

**1. 签名与类型**
```cpp
struct theme_palette {
    // 背景层级
    color background;          // 最底层背景
    color surface;             // 卡片/面板表面
    color surface_variant;     // 变体表面
    color overlay;             // 弹出层/遮罩

    // 主色
    color primary;             // 主色调（按钮、链接等）
    color primary_variant;     // 主色变体
    color on_primary;          // 主色上的文本

    // 次要色
    color secondary;           // 次要操作
    color secondary_variant;
    color on_secondary;

    // 文本
    color text_primary;        // 主要文本
    color text_secondary;      // 次要/提示文本
    color text_disabled;       // 禁用态文本

    // 状态
    color error;               // 错误状态
    color warning;             // 警告状态
    color success;             // 成功状态
    color info;                // 信息状态

    // 边框
    color border;              // 默认边框
    color border_focus;        // 聚焦态边框
    color border_disabled;     // 禁用态边框
};
```

**2. 使用模式**
```cpp
// ✅ Good: 使用调色板颜色令牌
const auto& pal = ui::theme_manager::get().palette();

// 控件渲染使用语义化颜色
renderer->draw_rounded_rect(bounds_, 4, pal.surface, pal.border, 1);
renderer->draw_text(text_, pos, font, pal.text_primary);

// 状态相关颜色
color btn_bg = enabled_ ? pal.primary : pal.border_disabled;
color btn_text = enabled_ ? pal.on_primary : pal.text_disabled;
```

---

## 32. `theme_typography` — 字体排版

### `theme_typography`
> 💡 **核心语义**：字体排版规范，定义不同层级的字体族、大小和粗细。

```cpp
struct theme_typography {
    std::string font_family;       // 基础字体族
    int title_size = 24;           // 标题大小
    int subtitle_size = 18;        // 副标题大小
    int body_size = 14;            // 正文大小
    int caption_size = 12;         // 说明文字大小
    int button_size = 14;          // 按钮文字大小
    int code_size = 13;            // 代码字体大小
};
```

---

## 33. `theme_metrics` — 度量单位

### `theme_metrics`
> 💡 **核心语义**：UI 度量常量，定义间距、圆角、阴影等全局视觉参数。

```cpp
struct theme_metrics {
    int spacing_xs = 4;           // 极小间距
    int spacing_sm = 8;           // 小间距
    int spacing_md = 16;          // 中等间距
    int spacing_lg = 24;          // 大间距
    int spacing_xl = 32;          // 极大间距

    int radius_sm = 4;            // 小圆角
    int radius_md = 8;            // 中圆角
    int radius_lg = 12;           // 大圆角
    int radius_full = 9999;       // 全圆角（胶囊）

    int shadow_sm = 2;            // 小阴影模糊
    int shadow_md = 4;            // 中阴影模糊
    int shadow_lg = 8;            // 大阴影模糊
};
```

---

## 34. `theme` — 主题对象

### `theme`
> 💡 **核心语义**：完整的主题定义，包含调色板、排版、度量和窗口主题。

```cpp
struct theme {
    std::string name;                      // 主题名称（唯一标识）
    theme_type type;                       // light / dark
    theme_palette palette;                 // 控件调色板
    theme_typography typography;           // 字体排版
    theme_metrics metrics;                 // 度量单位
    window_theme window;                   // 窗口外观
    bool custom = false;                   // 是否自定义主题
};
```

**内置主题**：

| 主题名 | 类型 | 品牌 | 说明 |
|---|---|---|---|
| `Fluent Dark` | dark | Fluent Design | Windows 风格暗色主题 |
| `Fluent Light` | light | Fluent Design | Windows 风格亮色主题 |
| `Material Dark` | dark | Material Design | Google 风格暗色主题 |
| `Material Light` | light | Material Design | Google 风格亮色主题 |

---

## 35. `window_theme` — 窗口主题

### `window_theme`
> 💡 **核心语义**：窗口外壳外观定义，控制标题栏、边框和阴影的视觉表现。

```cpp
struct window_theme {
    color background;           // 标题栏背景色
    color text;                 // 标题栏文本色
    color border;               // 窗口边框色
    color button_hover;         // 标题栏按钮悬停色
    color button_active;        // 标题栏按钮按下色

    int border_width = 1;       // 边框宽度
    int titlebar_height = 32;   // 标题栏高度
    int button_size = 28;       // 关闭/最小化/最大化按钮大小
    int icon_size = 16;         // 标题栏图标大小

    bool show_shadow = true;    // 是否显示窗口阴影
};
```

**场景化代码示例**
```cpp
// ✅ Good: 自定义窗口主题
ui::window_theme wt;
wt.background = ui::color(0x1E, 0x1E, 0x2E);  // Catppuccin Base
wt.text = ui::color(0xCD, 0xD6, 0xF4);         // Catppuccin Text
wt.border = ui::color(0x45, 0x47, 0x5A);       // Catppuccin Surface1
wt.titlebar_height = 36;
wt.button_size = 32;

ui::theme_manager::get().set_window_theme(wt);
```

---

## 36. `stylesheet` — 全局样式表

### `stylesheet`
> 💡 **核心语义**：全局样式覆盖系统，支持按类型或名称设置默认样式。

```cpp
class stylesheet {
public:
    static stylesheet& get();  // 单例

    // 类型级样式（影响所有同类型控件）
    void set_type_style(control_type type, const style& s);
    const style* get_type_style(control_type type) const;

    // 命名样式（影响指定名称的控件）
    void set_named_style(const std::string& name, const style& s);
    const style* get_named_style(const std::string& name) const;

    // 全局默认样式
    void set_default_style(const style& s);
    const style& default_style() const;
};
```

**场景化代码示例**
```cpp
// ✅ Good: 全局按钮样式定制
auto& ss = ui::stylesheet::get();

ui::style btn_style;
btn_style.bg = ui::color(0x3B, 0x82, 0xF6);       // 蓝色背景
btn_style.text = ui::color(0xFF, 0xFF, 0xFF);       // 白色文本
btn_style.border_radius = 8;
btn_style.elevation = 2;
ss.set_type_style(ui::control_type::button, btn_style);

// 特定按钮样式覆盖
ui::style danger_btn;
danger_btn.bg = ui::color(0xEF, 0x44, 0x44);       // 红色
ss.set_named_style("delete_button", danger_btn);
```

---

## 37. `ui_window_adapter` — 适配器接口

### `ui_window_adapter`
> 💡 **核心语义**：平台窗口抽象层，通过 CRTP 模式提供统一的窗口生命周期和帧控制接口。

**1. 签名与类型**
```cpp
// CRTP 基类模板
template<typename WindowType>
class ui_window_adapter_base : public ui_window_adapter {
public:
    // 生命周期
    bool initialize(const ui_config& config) override;
    void shutdown() override;
    bool should_close() override;

    // 帧控制
    void begin_frame() override;
    void end_frame() override;
    void present() override;

    // 窗口属性
    void set_title(const std::string& title) override;
    void set_size(int w, int h) override;
    void set_position(int x, int y) override;
    void set_opacity(float opacity) override;
    void set_borderless(bool borderless) override;
    void set_fullscreen(bool fullscreen) override;

    // 原生句柄
    void* native_handle() override;

    // 设备与渲染器
    ui_device* device() override;
    ui_renderer* renderer() override;

protected:
    WindowType* window_ = nullptr;  // 原生窗口指针
};

// 纯虚接口
class ui_window_adapter {
public:
    virtual ~ui_window_adapter() = default;
    virtual bool initialize(const ui_config& config) = 0;
    virtual void shutdown() = 0;
    virtual bool should_close() = 0;
    virtual void begin_frame() = 0;
    virtual void end_frame() = 0;
    virtual void present() = 0;
    virtual void set_title(const std::string& title) = 0;
    virtual void set_size(int w, int h) = 0;
    virtual void set_position(int x, int y) = 0;
    virtual void set_opacity(float opacity) = 0;
    virtual void set_borderless(bool borderless) = 0;
    virtual void set_fullscreen(bool fullscreen) = 0;
    virtual void* native_handle() = 0;
    virtual ui_device* device() = 0;
    virtual ui_renderer* renderer() = 0;
};
```

**2. 可用适配器实现**

| 适配器 | 原生窗口 | 后端 | 平台 |
|---|---|---|---|
| `sdl2_window_adapter` | `SDL_Window*` | SDL2 | 跨平台 |
| `opengl_window_adapter` | `SDL_Window*` + OpenGL | RHI | 跨平台 |
| `dx12_window_adapter` | `HWND` + DirectX 12 | RHI | Windows |

---

## 38. `clipboard` — 剪贴板工具

### `clipboard`
> 💡 **核心语义**：跨平台剪贴板操作静态类。Windows 使用 `CF_UNICODETEXT` 保留完整 Unicode；Linux 使用 `popen` 安全管道避免 Shell 注入。

**v3.3.0 安全修复**：
- **P0-2**：Linux `system()` → `popen()` 安全管道写入，用户文本不再经过 Shell 解析
- **P1-1**：Windows `CF_TEXT` → `CF_UNICODETEXT`，copy/paste/has_text 三个方法均支持完整 Unicode（UTF-8 ↔ UTF-16 自动转换）

```cpp
class clipboard {
public:
    // 操作
    static bool copy(const std::string& text);
    static std::string paste();
    static bool has_text();
    static void clear();

    // 轮询监控
    class clipboard_watcher {
    public:
        clipboard_watcher(int poll_interval_ms = 500);
        void start(std::function<void(const std::string&)> on_change);
        void stop();
    };
};
```

**场景化代码示例**
```cpp
// ✅ Good: 剪贴板操作
auto* copy_btn = scene.add_control<ui::button>(ui::rect{}, "Copy");
copy_btn->on_click = [&]() {
    ui::clipboard::copy(editor->get_text());
};

auto* paste_btn = scene.add_control<ui::button>(ui::rect{}, "Paste");
paste_btn->on_click = [&]() {
    std::string text = ui::clipboard::paste();
    editor->set_text(text);
};

// ✅ Good: 监听剪贴板变化
static ui::clipboard::clipboard_watcher watcher(500);
watcher.start([](const std::string& new_content) {
    update_paste_preview(new_content);
});
```

---

## 39. `file_dialog` — 文件对话框

### `file_dialog`
> 💡 **核心语义**：跨平台文件对话框静态类，封装 Win32 GetOpenFileName / zenity 回退。

```cpp
class file_dialog {
public:
    // 通用
    static std::string open_file(const std::string& title = "Open",
                                 const std::string& filter = "All files (*.*)");
    static std::string save_file(const std::string& title = "Save",
                                 const std::string& filter = "All files (*.*)");
    static std::string select_folder(const std::string& title = "Select Folder");

    // 媒体类型便捷方法
    static std::string open_image();
    static std::string open_audio();
    static std::string open_video();
    static std::string open_document();
};
```

**场景化代码示例**
```cpp
// ✅ Good: 文件打开操作
auto* open_btn = scene.add_control<ui::button>(ui::rect{}, "Open File");
open_btn->on_click = [&]() {
    auto path = ui::file_dialog::open_image();
    if (!path.empty()) {
        image_control->set_image(path);
    }
};

// ✅ Good: 保存操作
auto* save_btn = scene.add_control<ui::button>(ui::rect{}, "Save");
save_btn->on_click = [&]() {
    auto path = ui::file_dialog::save_file("Save As", "Markdown (*.md)");
    if (!path.empty()) {
        save_to_file(path, editor->get_text());
    }
};
```

---

## 40. `font_manager` — 字体管理器

### `font_manager`
> 💡 **核心语义**：全局字体缓存管理器（Meyer's singleton），按字体族和大小索引字体实例，支持系统字体自动发现。**v3.3.0 修复静态析构顺序风险**：`shutdown_all()` 中显式调用 `clear()`，确保在 `TTF_Quit()` 之前释放所有字体资源。

```cpp
class font_manager {
public:
    static font_manager& get();  // 单例

    // 字体获取
    ui_font* get_font(const std::string& family, int size);

    // 字体注册
    void register_font(const std::string& family, const std::string& path,
                       bool is_system = false);

    // 系统字体发现
    void scan_system_fonts();
    std::vector<std::string> available_families() const;

    // 默认字体
    void set_default_family(const std::string& family);
    std::string default_family() const;

    // 缓存管理（v3.3.0 新增显式清理）
    void clear();  // 释放所有缓存字体，必须在 TTF_Quit() 之前调用
};
```

**场景化代码示例**
```cpp
// ✅ Good: 字体管理
auto& fm = ui::font_manager::get();

// 注册自定义字体
fm.register_font("MyBrand", "assets/fonts/MyBrand-Regular.ttf");
fm.register_font("MyBrand", "assets/fonts/MyBrand-Bold.ttf");

// 设置默认字体
fm.set_default_family("MyBrand");

// 获取字体
auto* title_font = fm.get_font("MyBrand", 24);
auto* body_font = fm.get_font("MyBrand", 14);

// 使用字体
title_label->set_font(title_font);
body_label->set_font(body_font);
```
