# Window UI 模块：API 核心字典 — 内置控件

---

## 12. `button` — 按钮控件

### `button`
> 💡 **核心语义**：可点击的按钮控件，支持 filled / text / outlined 三种变体，提供悬停与按下视觉反馈。

**1. 签名与类型**
```cpp
class button : public control_base {
public:
    enum class button_variant { filled, text, outlined };

    button();
    button(const rect& bounds, const std::string& label,
           button_variant variant = button_variant::filled);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 样式
    void set_variant(button_variant variant);
    void set_text_color(const color& c);

    // 回调
    std::function<void()> on_click;
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `bounds` | `rect` | — | 🟢 | 按钮位置和大小 |
| `label` | `const std::string&` | — | 🟢 | 按钮显示文本 |
| `variant` | `button_variant` | `filled` | 🟢 | `filled`=实心, `text`=无背景, `outlined`=边框 |
| `on_click` | `std::function<void()>` | `nullptr` | 🟢 | 点击回调，在 mouse_up 时触发 |

**3. 返回值与副作用**
- **返回值**：`handle_event()` 返回 `bool`（`true` 表示事件已消费）。
- **副作用**：点击时调用 `on_click` 回调；状态变化时重绘。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 按钮最佳实践
auto* btn = scene.add_control<ui::button>(
    ui::rect{100, 50, 120, 40}, "Save", ui::button::button_variant::filled);

btn->set_name("save_button");       // 允许通过名称查找
btn->set_text_color(color::white());

btn->on_click = [&]() {
    save_document();
    btn->set_enabled(false);        // 防止重复点击
    btn->set_text("Saving...");
};

// ✅ Good: 变体对比
auto* filled   = scene.add_control<button>(rect{0,0,100,40}, "Filled",   button_variant::filled);
auto* text     = scene.add_control<button>(rect{0,50,100,40}, "Text",     button_variant::text);
auto* outlined = scene.add_control<button>(rect{0,100,100,40}, "Outlined", button_variant::outlined);
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在 on_click 中删除按钮自身
btn->on_click = [&scene, btn]() {
    scene.remove_control(btn);  // 正在处理事件 → 删除后继续访问 → 崩溃
};

// ✅ 正确：延迟删除
btn->on_click = [&scene, btn]() {
    pending_removals.push_back(btn);  // 延迟到安全时机删除
};
```

---

## 13. `label` — 标签控件

### `label`
> 💡 **核心语义**：纯文本显示控件，支持阴影效果和主题色自动应用。

**1. 签名与类型**
```cpp
class label : public control_base {
public:
    label();
    label(const rect& bounds, const std::string& text);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 特有属性
    void set_shadow(bool enabled);
    void set_shadow_offset(int offset);
    void set_theme_color(const color& c);   // 覆盖主题文本色
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `bounds` | `rect` | — | 🟢 | 标签位置和大小 |
| `text` | `const std::string&` | — | 🟢 | 显示文本 |
| `shadow` | `bool` | `false` | 🟢 | 是否启用文本阴影 |
| `offset` | `int` | `1` | 🟢 | 阴影偏移量（像素） |
| `c` | `color` | — | 🟢 | 自定义文本颜色，覆盖主题默认色 |

**3. 返回值与副作用**
- **返回值**：`handle_event()` 始终返回 `false`（标签不消费事件）。
- **副作用**：仅渲染，无交互副作用。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 标签使用模式
auto* title = scene.add_control<ui::label>(
    ui::rect{20, 20, 300, 40}, "User Profile");
title->set_font(large_font);
title->set_shadow(true);

auto* status = scene.add_control<ui::label>(
    ui::rect{20, 70, 200, 25}, "Status: Online");
status->set_theme_color(color::green());
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 给标签设置 on_click（标签不支持）
auto* lbl = scene.add_control<label>(...);
lbl->on_click = []() { /* ... */ };  // 编译错误: label 没有 on_click 成员

// ❌ Bad: 对标签调用 hit_test 后假设可交互
if (lbl->hit_test(x, y)) {
    lbl->set_state(control_state::pressed);  // 标签不响应鼠标 → 状态不恢复
}
```

---

## 14. `text_input` — 文本输入控件

### `text_input`
> 💡 **核心语义**：单行文本输入框，支持占位符、密码模式、只读模式和最大长度限制。

**1. 签名与类型**
```cpp
class text_input : public control_base {
public:
    text_input();
    text_input(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 文本操作
    std::string get_text() const;
    void set_text(const std::string& text);
    void set_placeholder(const std::string& placeholder);
    void set_max_length(int max_len);

    // 模式
    void set_password_mode(bool enabled);
    void set_read_only(bool enabled);

    // 回调
    std::function<void(const std::string& text)> on_change;
    std::function<void()> on_submit;

    // 获取静态类型
    static control_type get_static_type();
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `bounds` | `rect` | — | 🟢 | 输入框位置和大小 |
| `text` | `const std::string&` | `""` | 🟢 | 初始文本 |
| `placeholder` | `const std::string&` | `""` | 🟢 | 空输入时显示的灰色提示文本 |
| `max_len` | `int` | `INT_MAX` | 🟢 | 最大字符数（UTF-8 字节数） |
| `password` | `bool` | `false` | 🟢 | 密码模式：显示 `*` 替代实际字符 |
| `read_only` | `bool` | `false` | 🟢 | 只读模式：可选择复制但不可编辑 |
| `on_change` | `function<void(const string&)>` | `nullptr` | 🟢 | 文本变化回调 |
| `on_submit` | `function<void()>` | `nullptr` | 🟢 | 按 Enter 时触发 |

**3. 返回值与副作用**
- **返回值**：`get_text()` 返回当前文本内容。
- **副作用**：文本变化时调用 `on_change`；Enter 键触发 `on_submit`。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 登录表单
auto* username = scene.add_control<ui::text_input>(ui::rect{150, 100, 250, 32});
username->set_placeholder("Username");
username->set_name("username_input");

auto* password = scene.add_control<ui::text_input>(ui::rect{150, 150, 250, 32});
password->set_placeholder("Password");
password->set_password_mode(true);
password->set_max_length(64);

auto* submit = scene.add_control<ui::button>(ui::rect{150, 200, 100, 36}, "Login");

// Enter 键提交
password->on_submit = [&]() {
    do_login(username->get_text(), password->get_text());
};

// 实时验证
username->on_change = [](const std::string& text) {
    bool valid = !text.empty() && text.length() >= 3;
    // 更新提交按钮状态...
};

// ✅ Good: 搜索框
auto* search = scene.add_control<ui::text_input>(ui::rect{20, 20, 400, 32});
search->set_placeholder("Search...");
search->on_submit = [&]() {
    perform_search(search->get_text());
};
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在 on_change 中修改文本导致无限循环
input->on_change = [input](const std::string& text) {
    std::string upper = to_upper(text);
    if (upper != text) {
        input->set_text(upper);  // set_text → on_change → set_text → 无限循环!
    }
};

// ✅ 正确：使用标志位防止重入
bool updating = false;
input->on_change = [&](const std::string& text) {
    if (updating) return;
    updating = true;
    std::string upper = to_upper(text);
    if (upper != text) input->set_text(upper);
    updating = false;
};

// ❌ Bad: 不检查 read_only 就直接修改
input->set_read_only(true);
// 其他代码:
input->set_text("hacked");  // 绕过了只读限制
```

---

## 15. `text_display` — 文本显示控件

### `text_display`
> 💡 **核心语义**：可滚动的多行文本显示控件，支持打字机效果和自动换行。

**1. 签名与类型**
```cpp
class text_display : public control_base {
public:
    text_display();
    text_display(const rect& bounds, const std::string& text);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 文本模式
    void set_typing_speed(int chars_per_second);  // 0 = 立即显示
    void set_instant_mode(bool enabled);

    // 自动换行
    void set_word_wrap(bool enabled);

    // 滚动
    void scroll_to_top();
    void scroll_to_bottom();
    void set_scroll_offset(int offset);

    // 静态类型
    static control_type get_static_type();
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `chars_per_second` | `int` | `0` | 🟢 | 打字速度，0 表示立即全部显示 |
| `instant` | `bool` | `false` | 🟢 | 立即模式：跳过打字效果 |
| `word_wrap` | `bool` | `false` | 🟢 | 自动换行：根据控件宽度自动折行 |
| `offset` | `int` | `0` | 🟢 | 滚动偏移量（像素） |

**3. 返回值与副作用**
- **返回值**：`handle_event()` 对滚轮事件返回 `true`，其他返回 `false`。
- **副作用**：打字效果在 `update(dt)` 中推进；滚轮事件修改滚动位置。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 终端风格输出
auto* output = scene.add_control<ui::text_display>(ui::rect{20, 20, 600, 400});
output->set_typing_speed(30);  // 每秒30字符
output->set_word_wrap(true);

// 逐步输出
output->set_text("$ ");
// ... 异步获取结果后 ...
output->set_text("$ ls -la\ntotal 48\ndrwxr-xr-x 5 user staff 160 ...\n$ ");

// ✅ Good: 静态文本（无打字效果）
auto* info = scene.add_control<ui::text_display>(ui::rect{20, 20, 400, 200});
info->set_instant_mode(true);
info->set_text(long_document_text);
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 频繁调用 set_text 导致打字效果重置
for (const auto& line : log_lines) {
    output->set_text(output->get_text() + line + "\n");  // 每次都重启打字动画
}

// ✅ 正确：累积后一次性设置
std::string accumulated;
for (const auto& line : log_lines) {
    accumulated += line + "\n";
}
output->set_text(accumulated);
```

---

## 16. `text_editor` — 代码编辑器控件

### `text_editor`
> 💡 **核心语义**：VSCode 风格的代码编辑器，支持 C++ 语法高亮、行号显示、光标导航、查找替换、自动缩进、括号匹配、多光标、代码片段和小地图。

**1. 签名与类型**
```cpp
class text_editor : public control_base {
public:
    text_editor();
    text_editor(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 文本操作
    std::string get_text() const;
    void set_text(const std::string& text);

    // 语法高亮
    void set_language(const std::string& lang);   // "cpp", "none"
    void set_highlight_enabled(bool enabled);

    // 行号
    void set_line_numbers_enabled(bool enabled);

    // 光标
    void set_cursor_position(int row, int col);

    // 只读
    void set_read_only(bool enabled);

    // 焦点 (P3-4)
    bool is_focusable() const override;
    void set_focused(bool f) override;
    bool is_focused() const override;

    // === P3-1: 查找替换 ===
    void set_search_text(const std::string& text);
    void set_replace_text(const std::string& text);
    void set_search_case_sensitive(bool v);
    void set_search_whole_word(bool v);
    int find_all();                   // 查找所有匹配，返回匹配总数
    void find_next();                 // 跳转到下一个匹配
    void find_prev();                 // 跳转到上一个匹配
    void replace_current();           // 替换当前匹配
    int replace_all();                // 替换所有匹配

    // === P3-1: 代码片段 ===
    void register_snippet(const std::string& trigger, const std::string& body);
    bool try_expand_snippet();        // 在当前位置展开代码片段

    // === P3-1: 多光标 ===
    void add_cursor_at_next_match();  // Ctrl+D 风格添加下一个匹配光标
    void clear_extra_cursors();

    // === P3-1: 小地图 ===
    void set_minimap_visible(bool v);
    bool is_minimap_visible() const;

    // 回调
    std::function<void(const std::string& text)> on_text_changed;

    static control_type get_static_type();
};
```

**2. 参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `lang` | `const std::string&` | `"none"` | 🟢 | 语法语言标识 |
| `highlight` | `bool` | `true` | 🟢 | 启用语法高亮 |
| `line_numbers` | `bool` | `true` | 🟢 | 显示行号列 |
| `row, col` | `int` | — | 🟢 | 光标位置（0-indexed） |
| `read_only` | `bool` | `false` | 🟢 | 只读模式 |

**3. 返回值与副作用**
- **返回值**：`get_text()` 返回全文内容；`find_all()` 返回匹配总数；`replace_all()` 返回替换计数。
- **副作用**：文本修改时调用 `on_text_changed`；键盘事件修改光标和文本。
- **异常抛出**：无。

**4. 场景化代码示例**
```cpp
// ✅ Good: 代码编辑器 + 查找替换
auto* editor = scene.add_control<ui::control::text_editor>(ui::rect{20, 20, 800, 500});
editor->set_language("cpp");
editor->set_line_numbers_enabled(true);
editor->set_text(R"(
#include <iostream>
int main() {
    std::cout << "Hello, World!" << std::endl;
    return 0;
}
)");

// 查找替换
editor->set_search_text("cout");
editor->find_all();           // → 1
editor->replace_all();        // → 1

// 代码片段
editor->register_snippet("main", "int main() {\n    $0\n    return 0;\n}");

// 括号匹配
// 光标在 ( 或 ) 或 { 或 } 上时自动高亮匹配括号

// 小地图
editor->set_minimap_visible(true);
```

**5. 🚫 反模式 (Anti-pattern)**
```cpp
// ❌ Bad: 在 on_text_changed 中设置文本
editor->on_text_changed = [editor](const std::string& text) {
    auto formatted = format_code(text);
    editor->set_text(formatted);  // 无限循环!
};

// ❌ Bad: 不设置语言就期望高亮
editor->set_text cpp_code);
// 忘记调用 editor->set_language("cpp") → 无高亮
```

---

## 17. `panel` / `split_panel` — 面板容器

### `panel`
> 💡 **核心语义**：带标题栏的容器控件，可嵌套子控件，支持折叠和滚动。

```cpp
class panel : public control_base {
public:
    panel();
    panel(const rect& bounds, const std::string& title);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 标题
    void set_title(const std::string& title);
    const std::string& get_title() const;

    // 子控件管理
    void add_child(control_base* child);
    void remove_child(control_base* child);
    const std::vector<control_base*>& get_children() const;

    // 折叠
    void set_collapsible(bool enabled);
    void set_collapsed(bool collapsed);
    bool is_collapsed() const;

    static control_type get_static_type();
};
```

### `split_panel`
> 💡 **核心语义**：可拖拽分割的面板容器，将区域分为左右或上下两部分。

```cpp
class split_panel : public control_base {
public:
    split_panel();
    split_panel(const rect& bounds, bool horizontal = true);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 分割方向
    void set_horizontal(bool horizontal);

    // 子面板
    void set_first_child(control_base* child);
    void set_second_child(control_base* child);

    // 分割位置
    void set_split_ratio(float ratio);  // 0.0 ~ 1.0
    float get_split_ratio() const;

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `title` | `const std::string&` | — | 🟢 | 面板标题栏文本 |
| `horizontal` | `bool` | `true` | 🟢 | `true`=左右分割，`false`=上下分割 |
| `ratio` | `float` | `0.5f` | 🟢 | 分割比例（0.0~1.0），可拖拽调整 |
| `collapsible` | `bool` | `false` | 🟢 | 是否允许折叠 |
| `collapsed` | `bool` | `false` | 🟢 | 初始折叠状态 |

**场景化代码示例**
```cpp
// ✅ Good: IDE 布局
auto* main_split = scene.add_control<ui::split_panel>(ui::rect{0, 30, 1200, 670}, true);

auto* sidebar = scene.add_control<ui::panel>(ui::rect{}, "File Explorer");
auto* editor_split = scene.add_control<ui::split_panel>(ui::rect{}, false);

auto* editor = scene.add_control<ui::text_editor>(ui::rect{});
auto* terminal = scene.add_control<ui::text_display>(ui::rect{});

editor_split->set_first_child(editor);
editor_split->set_second_child(terminal);
editor_split->set_split_ratio(0.7f);

main_split->set_first_child(sidebar);
main_split->set_second_child(editor_split);
main_split->set_split_ratio(0.25f);
```

---

## 18. `checkbox` — 复选框

### `checkbox`
> 💡 **核心语义**：三态复选框（未选中 / 已选中 / 部分选中），点击切换状态。

```cpp
class checkbox : public control_base {
public:
    enum class check_state { unchecked, checked, partial };

    checkbox();
    checkbox(const rect& bounds, const std::string& label,
             check_state initial = check_state::unchecked);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 状态
    void set_check_state(check_state state);
    check_state get_check_state() const;
    bool is_checked() const;  // == checked

    // 回调
    std::function<void(check_state new_state)> on_change;

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `label` | `const std::string&` | — | 🟢 | 复选框旁边显示的文本 |
| `initial` | `check_state` | `unchecked` | 🟢 | 初始状态 |

**场景化代码示例**
```cpp
// ✅ Good: 设置页面
auto* opt1 = scene.add_control<ui::checkbox>(
    ui::rect{20, 20, 250, 24}, "Enable notifications", ui::checkbox::check_state::checked);
auto* opt2 = scene.add_control<ui::checkbox>(
    ui::rect{20, 55, 250, 24}, "Dark mode");
auto* opt3 = scene.add_control<ui::checkbox>(
    ui::rect{20, 90, 250, 24}, "Partial agreement",
    ui::checkbox::check_state::partial);

opt1->on_change = [](ui::checkbox::check_state s) {
    notifications_enabled = (s == ui::checkbox::check_state::checked);
};
```

---

## 19. `slider` — 滑块控件

### `slider`
> 💡 **核心语义**：水平滑块控件，支持步长对齐和拖拽交互。

```cpp
class slider : public control_base {
public:
    slider();
    slider(const rect& bounds, float min_val = 0.0f, float max_val = 1.0f);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 值域
    void set_range(float min_val, float max_val);
    void set_value(float value);
    float get_value() const;

    // 步长
    void set_step(float step);

    // 回调
    std::function<void(float value)> on_change;

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `min_val` | `float` | `0.0f` | 🟢 | 最小值 |
| `max_val` | `float` | `1.0f` | 🟢 | 最大值 |
| `value` | `float` | — | 🟢 | 当前值，自动 clamp 到 [min, max] |
| `step` | `float` | `0.0f` | 🟢 | 步长，0 = 连续值 |

**场景化代码示例**
```cpp
// ✅ Good: 音量控制
auto* volume = scene.add_control<ui::slider>(ui::rect{20, 50, 300, 30}, 0.0f, 100.0f);
volume->set_value(75.0f);
volume->set_step(5.0f);
volume->on_change = [](float val) { audio_set_volume(val / 100.0f); };

// ✅ Good: 透明度控制
auto* opacity = scene.add_control<ui::slider>(ui::rect{20, 100, 300, 30}, 0.0f, 1.0f);
opacity->set_step(0.05f);
opacity->on_change = [&](float val) { ctx.set_opacity(val); };
```

---

## 20. `progress_bar` — 进度条

### `progress_bar`
> 💡 **核心语义**：进度条控件，支持确定模式（百分比）和不确定模式（循环动画）。

```cpp
class progress_bar : public control_base {
public:
    progress_bar();
    progress_bar(const rect& bounds, float initial = 0.0f);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 值
    void set_value(float value);      // 0.0 ~ 1.0
    float get_value() const;

    // 模式
    void set_indeterminate(bool enabled);
    bool is_indeterminate() const;

    // 动画
    void update(float dt);  // 不确定模式动画推进

    // 百分比文本
    void set_show_percentage(bool show);

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `value` | `float` | `0.0f` | 🟢 | 进度值（0.0~1.0），自动 clamp |
| `indeterminate` | `bool` | `false` | 🟢 | 不确定模式：显示循环条纹动画 |
| `show_percentage` | `bool` | `true` | 🟢 | 在进度条上方显示百分比数字 |

**场景化代码示例**
```cpp
// ✅ Good: 文件下载进度
auto* progress = scene.add_control<ui::progress_bar>(ui::rect{20, 50, 400, 24});
progress->set_show_percentage(true);

// 定时更新
download.on_progress = [&](float pct) {
    progress->set_value(pct);  // 0.0 ~ 1.0
};

// ✅ Good: 加载动画
auto* loading = scene.add_control<ui::progress_bar>(ui::rect{20, 100, 200, 8});
loading->set_indeterminate(true);

// 在 update 循环中调用
scene.update = [&](float dt) {
    loading->update(dt);  // 推进条纹动画
};
```

---

## 21. `dropdown` — 下拉选择框

### `dropdown`
> 💡 **核心语义**：下拉选择框（ComboBox），支持键盘导航和分隔符。

```cpp
class dropdown : public control_base {
public:
    dropdown();
    dropdown(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 选项管理
    void add_item(const std::string& label, int id = -1);
    void add_separator();
    void clear_items();

    // 选择
    void set_selected_index(int index);
    int get_selected_index() const;
    std::string get_selected_text() const;

    // 回调
    std::function<void(int index, int id)> on_select;

    // 键盘导航
    // ↑↓ 箭头选择, Enter 确认, Esc 关闭, Home/End 跳转首尾

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `label` | `const std::string&` | — | 🟢 | 选项显示文本 |
| `id` | `int` | `-1` | 🟢 | 选项关联 ID（-1 = 使用 index） |
| `index` | `int` | — | 🟢 | 选项索引（0-indexed），-1 表示无选中 |

**场景化代码示例**
```cpp
// ✅ Good: 语言选择
auto* lang = scene.add_control<ui::dropdown>(ui::rect{20, 20, 200, 32});
lang->add_item("C++", 0);
lang->add_item("Python", 1);
lang->add_separator();
lang->add_item("JavaScript", 2);
lang->add_item("TypeScript", 3);
lang->set_selected_index(0);

lang->on_select = [](int index, int id) {
    current_language = static_cast<Language>(id);
};
```

---

## 22. `context_menu` — 右键菜单

### `context_menu`
> 💡 **核心语义**：右键弹出菜单，支持键盘导航、滚动条和分隔符。

```cpp
class context_menu : public control_base {
public:
    context_menu();

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 菜单项
    void add_item(const std::string& label, std::function<void()> callback);
    void add_item(const std::string& label);  // 无回调（标签项）
    void add_separator();
    void clear();

    // 显示控制
    void show(int x, int y);
    void hide();
    bool is_showing() const;

    // 回调
    std::function<void(int index)> on_item_selected;

    static control_type get_static_type();
};
```

**场景化代码示例**
```cpp
// ✅ Good: 编辑器右键菜单
auto* menu = scene.add_control<ui::context_menu>();
menu->add_item("Cut",   [&]() { clipboard_copy(selected_text); clipboard_delete(); });
menu->add_item("Copy",  [&]() { clipboard_copy(selected_text); });
menu->add_item("Paste", [&]() { insert_text(clipboard_paste()); });
menu->add_separator();
menu->add_item("Select All", [&]() { select_all(); });

// 在编辑器右键时触发
editor->on_right_click = [&](int x, int y) {
    menu->show(x, y);
};

// 点击菜单外部自动隐藏
scene.on_global_click = [&](int x, int y) {
    if (menu->is_showing() && !menu->hit_test(x, y)) {
        menu->hide();
    }
};
```

---

## 23. `scroll_list` — 滚动列表

### `scroll_list`
> 💡 **核心语义**：可滚动的项目列表，支持图标、多选和键盘导航。

```cpp
class scroll_list : public control_base {
public:
    scroll_list();
    scroll_list(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 项目管理
    int add_item(const std::string& label, ui_texture* icon = nullptr);
    void remove_item(int index);
    void clear();

    // 选择
    void set_selected_index(int index);
    int get_selected_index() const;

    // 滚动
    void scroll_to(int index);
    int visible_item_count() const;

    // 回调
    std::function<void(int index)> on_select;
    std::function<void(int index)> on_double_click;

    static control_type get_static_type();
};
```

**场景化代码示例**
```cpp
// ✅ Good: 文件列表
auto* file_list = scene.add_control<ui::scroll_list>(ui::rect{20, 20, 250, 400});

for (const auto& entry : fs::directory_iterator(".")) {
    auto* icon = is_directory(entry) ? folder_icon : file_icon;
    file_list->add_item(entry.path().filename().string(), icon);
}

file_list->on_select = [&](int idx) {
    preview_file(file_list->get_selected_text());
};
file_list->on_double_click = [&](int idx) {
    open_file(file_list->get_selected_text());
};
```

---

## 24. `image` — 图像控件

### `image`
> 💡 **核心语义**：图像显示控件，支持 4 种缩放模式，使用 `shared_ptr<ui_texture>` 管理纹理生命周期，防止外部释放后悬垂。

```cpp
class image : public control_base {
public:
    enum class scale_mode { fit, fill, stretch, center };

    image();
    image(const rect& bounds, const std::string& path);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 图像源管理（P2-1: shared_ptr 防悬垂）
    void set_texture(std::shared_ptr<ui_texture> tex);       // 共享所有权（推荐）
    void set_texture(ui_texture* tex);                        // 兼容旧接口（不拥有所有权）
    ui_texture* get_texture() const;

    // 文件加载
    void load_from_file(const std::string& filepath);

    // 缩放与旋转
    void set_scale_mode(scale_mode mode);
    void set_rotation(float degrees);

    // 着色
    void set_tint(const color& tint);

    static control_type get_static_type();
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `path` | `const std::string&` | — | 🟢 | 图像文件路径（PNG/JPG/BMP） |
| `tex` | `std::shared_ptr<ui_texture>` | — | 🟢 | 共享所有权的纹理指针，控件延长纹理生命周期 |
| `tex` | `ui_texture*` | — | 🟢 | 兼容旧接口，不获取所有权，外部需保证纹理存活 |
| `mode` | `scale_mode` | `fit` | 🟢 | `fit`=保持比例适配, `fill`=填充裁剪, `stretch`=拉伸, `center`=居中原始大小 |
| `degrees` | `float` | `0.0f` | 🟢 | 旋转角度（顺时针，度） |
| `tint` | `color` | `white()` | 🟢 | 着色/混合颜色 |

> ⚠️ **v3.3.0 变更**：`texture_` 从裸指针改为 `std::shared_ptr<ui_texture>`，解决外部释放后悬垂问题。新增 `raw_texture_` 成员兼容旧的裸指针接口（不拥有所有权）。

---

## 25. `toolbar` / `status_bar` — 工具栏与状态栏

### `toolbar`
> 💡 **核心语义**：水平工具栏，支持按钮项和分隔符。

```cpp
class toolbar : public control_base {
public:
    toolbar();
    toolbar(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 项目
    void add_button(const std::string& label, std::function<void()> callback);
    void add_separator();
    void clear();

    static control_type get_static_type();
};
```

### `status_bar`
> 💡 **核心语义**：多段状态栏，显示应用状态信息。

```cpp
class status_bar : public control_base {
public:
    status_bar();
    status_bar(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 段
    void add_segment(const std::string& text, float ratio = 1.0f);
    void set_segment_text(int index, const std::string& text);
    void clear();

    static control_type get_static_type();
};
```

---

## 26. `container` — 通用容器

### `container`
> 💡 **核心语义**：无标题栏的通用子控件容器，支持滚动裁剪。

```cpp
class container : public control_base {
public:
    container();
    container(const rect& bounds);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 子控件
    void add_child(control_base* child);
    void remove_child(control_base* child);
    const std::vector<control_base*>& get_children() const;

    // 滚动
    void set_scrollable(bool enabled);
    void set_scroll_offset(int x, int y);

    static control_type get_static_type();
};
```

---

## 27. `popup` — 弹出窗口

### `popup`
> 💡 **核心语义**：模态弹出窗口，支持自定义按钮和标题。

```cpp
class popup : public control_base {
public:
    popup();
    popup(const rect& bounds, const std::string& title);

    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;

    // 内容
    void set_title(const std::string& title);
    const std::string& get_title() const;

    void set_content(const std::string& text);
    void set_content_control(control_base* control);

    // 按钮
    void add_button(const std::string& label, std::function<void()> callback);

    // 显示控制
    void show();
    void hide();
    bool is_visible() const;

    // 回调
    std::function<void()> on_close;

    static control_type get_static_type();
};
```

---

## 28. `i18n_label` / `i18n_button` — 国际化控件

### `i18n_label`
> 💡 **核心语义**：支持自动翻译的标签控件，根据当前语言设置自动更新文本。

```cpp
class i18n_label : public label {
public:
    i18n_label();
    i18n_label(const rect& bounds, const std::string& key);

    // 国际化键
    void set_i18n_key(const std::string& key);
    const std::string& get_i18n_key() const;

    // 语言变更时自动更新
    // 依赖全局 i18n 系统
};
```

### `i18n_button`
> 💡 **核心语义**：支持自动翻译的按钮控件。

```cpp
class i18n_button : public button {
public:
    i18n_button();
    i18n_button(const rect& bounds, const std::string& key);

    void set_i18n_key(const std::string& key);
    const std::string& get_i18n_key() const;
};
```

---

## 29. 布局管理器

### `horizontal_layout` / `vertical_layout` / `grid_layout` / `border_layout`

> 💡 **核心语义**：自动化布局管理器，按规则排列子控件，无需手动计算坐标。

```cpp
// 水平布局
class horizontal_layout : public control_base {
public:
    horizontal_layout();
    horizontal_layout(const rect& bounds, int spacing = 4,
                      const layout_margin& margin = {});

    void add_item(control_base* child, float stretch = 0.0f);
    void set_spacing(int spacing);
    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;
};

// 垂直布局
class vertical_layout : public control_base {
public:
    vertical_layout();
    vertical_layout(const rect& bounds, int spacing = 4,
                    const layout_margin& margin = {});

    void add_item(control_base* child, float stretch = 0.0f);
    void set_spacing(int spacing);
    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;
};

// 网格布局
class grid_layout : public control_base {
public:
    grid_layout();
    grid_layout(const rect& bounds, int cols, int spacing = 4,
                const layout_margin& margin = {});

    void add_item(control_base* child, int row, int col,
                  int row_span = 1, int col_span = 1);
    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;
};

// 边框布局
class border_layout : public control_base {
public:
    border_layout();
    border_layout(const rect& bounds, int spacing = 0);

    void set_north(control_base* child);
    void set_south(control_base* child);
    void set_east(control_base* child);
    void set_west(control_base* child);
    void set_center(control_base* child);
    control_type get_type() override;
    void render(ui_renderer* renderer) override;
    bool handle_event(ui_event& event) override;
};
```

**参数深度解析**

| 参数 | 类型 | 默认值 | 必填 | 深度描述与约束 |
|---|---|---|---|---|
| `spacing` | `int` | `4` | 🟢 | 子控件间距（像素） |
| `margin` | `layout_margin` | `{0,0,0,0}` | 🟢 | 外边距（top, bottom, left, right） |
| `stretch` | `float` | `0.0f` | 🟢 | 拉伸因子，0 = 使用子控件原始大小 |
| `cols` | `int` | — | 🟢 | 网格列数 |
| `row, col` | `int` | — | 🟢 | 控件在网格中的位置（0-indexed） |
| `row_span, col_span` | `int` | `1` | 🟢 | 控件跨越的行列数 |

**场景化代码示例**
```cpp
// ✅ Good: 响应式表单布局
auto* form = scene.add_control<ui::vertical_layout>(
    ui::rect{20, 60, 500, 400}, 8, {10, 10, 10, 10});

auto* row1 = scene.add_control<ui::horizontal_layout>(ui::rect{}, 8);
row1->add_item(scene.add_control<ui::label>(ui::rect{}, "Name:"), 0.0f);
row1->add_item(scene.add_control<ui::text_input>(ui::rect{}), 1.0f);

auto* row2 = scene.add_control<ui::horizontal_layout>(ui::rect{}, 8);
row2->add_item(scene.add_control<ui::label>(ui::rect{}, "Email:"), 0.0f);
row2->add_item(scene.add_control<ui::text_input>(ui::rect{}), 1.0f);

auto* buttons = scene.add_control<ui::horizontal_layout>(ui::rect{}, 8);
buttons->add_item(scene.add_control<ui::button>(ui::rect{}, "Cancel"));
buttons->add_item(scene.add_control<ui::button>(ui::rect{}, "OK"));

form->add_item(row1, 0.0f);
form->add_item(row2, 0.0f);
form->add_item(buttons, 0.0f);

// ✅ Good: 边框布局（IDE 风格）
auto* layout = scene.add_control<ui::border_layout>(ui::rect{0, 0, 1200, 700}, 0);
layout->set_north(toolbar);
layout->set_south(status_bar);
layout->set_west(sidebar);
layout->set_center(editor);
layout->set_east(properties_panel);
```
