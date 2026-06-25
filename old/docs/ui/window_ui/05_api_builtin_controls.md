# Window UI 模块：内置控件 API 参考

本文档详细记录 Window UI 所有内置控件的 API，包括 `text_editor`, `panel`, `sidebar`, `text_display`, `text_input`, `context_menu`, `dropdown`, `progress_bar`, `scroll_list` 等。

## 1. 控件概览

| 控件 | 文件 | 行数 | 焦点 | 容器 | 子控件 | 说明 |
|------|------|------|------|------|--------|------|
| button | `model/button.h` | ~120 | ✅ | - | - | 基础按钮 |
| label | `model/label.h` | ~100 | - | - | - | 静态标签 |
| text_display | `model/text_display.h` | ~300 | - | - | - | 只读文本+自动换行 |
| text_editor | `model/text_editor.h` | ~1127 | ✅ | - | - | 多行编辑+6高级功能 |
| text_input | `base/text_input.h` | ~283 | ✅ | - | - | 单行输入+验证+密码 |
| panel | `model/panel.h` | ~350 | - | ✅ | ✅ | 面板+折叠 |
| sidebar | `model/sidebar.h` | ~890 | ✅ | - | - | 侧边栏导航 |
| context_menu | `model/context_menu.h` | ~280 | - | - | - | 右键菜单 |
| popup | `model/popup.h` | ~250 | - | - | - | 弹出窗口 |
| toolbar | `model/toolbar.h` | ~150 | - | ✅ | ✅ | 工具栏 |
| status_bar | `model/status_bar.h` | ~120 | - | - | - | 状态栏 |
| checkbox | `model/checkbox.h` | ~130 | ✅ | - | - | 复选框 |
| radio_button | `model/radio_button.h` | ~130 | ✅ | - | - | 单选按钮 |
| slider | `model/slider.h` | ~180 | ✅ | - | - | 滑动条 |
| progress_bar | `model/progress_bar.h` | ~200 | - | - | - | 进度条+不确定模式 |
| dropdown | `model/dropdown.h` | ~250 | ✅ | - | - | 下拉菜单+键盘导航 |
| image | `model/image.h` | ~120 | - | - | - | 图片显示 |
| scroll_list | `model/scroll_list.h` | ~200 | - | - | - | 滚动列表 |
| container | `model/container.h` | ~150 | - | ✅ | ✅ | 容器 |
| layout | `model/layout.h` | ~180 | - | ✅ | ✅ | 布局管理器 |
| i18n_label | `model/i18n_label.h` | ~100 | - | - | - | 国际化标签 |
| i18n_button | `model/i18n_button.h` | ~120 | ✅ | - | - | 国际化按钮 |

## 2. text_editor（文本编辑器）

### 基本 API

```cpp
class text_editor : public control_base {
public:
    static std::shared_ptr<text_editor> create();
    
    // 文本管理
    void set_text(const std::string& text);
    std::string get_text() const;
    void append_text(const std::string& text);
    void insert_text(const std::string& text, size_t pos);
    void clear();
    
    // 选择
    std::string get_selected_text() const;
    void select_all();
    void clear_selection();
    
    // 光标
    size_t cursor_pos() const;
    void set_cursor_pos(size_t pos);
    
    // 行号
    void set_line_numbers(bool show);
    bool line_numbers() const;
    
    // 只读
    void set_read_only(bool ro);
    bool is_read_only() const;
};
```

### 高级功能（P3-1 新增）

```cpp
// === 查找替换（P3-1-1） ===
class text_editor {
public:
    void set_search_text(const std::string& text);
    void set_replace_text(const std::string& text);
    bool find_next();
    bool find_previous();
    void replace_current();
    void replace_all();
    bool has_find_results() const;
    size_t find_result_count() const;
    
    // 查找高亮
    void set_search_highlight_color(color c);
    color search_highlight_color() const;
};

// === 自动缩进（P3-1-2） ===
class text_editor {
public:
    void set_auto_indent(bool enabled);
    bool auto_indent() const;
    void set_tab_width(int width);
    int tab_width() const;
    void set_indent_using_spaces(bool use_spaces);
    bool indent_using_spaces() const;
    
    // Enter 换行时自动缩进
    // 自动延续上一行的缩进级别
    // 支持 "{" 后自动增加一级缩进， "}" 后减少一级
};

// === 括号匹配（P3-1-3） ===
class text_editor {
public:
    void set_bracket_matching(bool enabled);
    bool bracket_matching() const;
    void set_bracket_match_color(color c);
    color bracket_match_color() const;
    
    // 匹配的括号以高亮显示
    // 支持: () {} [] < >
    // 自动跳转到匹配括号（Ctrl+Shift+\）
};

// === 多光标（P3-1-4） ===
class text_editor {
public:
    void add_cursor(size_t pos);
    void remove_cursor(size_t pos);
    void clear_extra_cursors();
    size_t cursor_count() const;
    std::vector<size_t> cursor_positions() const;
    
    // Alt+Click 添加新光标
    // Ctrl+Alt+↑/↓ 在上方/下方添加光标
    // 所有光标同步输入、同步删除、同步移动
};

// === 代码片段（P3-1-5） ===
class text_editor {
public:
    void add_snippet(const std::string& trigger, const std::string& template_text);
    void remove_snippet(const std::string& trigger);
    bool has_snippet(const std::string& trigger) const;
    
    // Tab 展开片段
    // 片段模板支持 ${1:placeholder} 占位符
    // Tab 跳转到下一个占位符
    // 内置片段：for, if, while, class, func
};

// === 代码小地图（P3-1-6） ===
class text_editor {
public:
    void set_minimap(bool show);
    bool minimap() const;
    void set_minimap_width(int width);
    int minimap_width() const;
    
    // 在编辑区右侧显示缩小版代码视图
    // 点击小地图跳转到对应位置
    // 小地图高亮显示当前可视区域
    // 小地图跟随文本变化实时更新
};
```

### 渲染顺序（P1 修复）

```
1. 背景色 fill_rect
2. 行号背景（可选）
3. 搜索高亮区域
4. 选择区域背景（在文本之前） ← P1 修复
5. 括号匹配高亮背景
6. 文本行
7. 光标（闪烁）
8. 行号文本
9. 小地图（可选）
10. 滚动条
```

## 3. text_display（文本显示）

### 自动换行（P3-3 新增）

```cpp
class text_display : public control_base {
public:
    // ...基础 API（get_text/set_text/aligment/font 等）...
    
    // 自动换行（v3.5 新增）
    void set_word_wrap(bool wrap);
    bool is_word_wrap() const;
    
    // 渲染控制
    void set_text_aligment(text_aligment align);
    text_aligment text_aligment() const;
};
```

**自动换行行为**：
- 超出控件宽度时自动折行
- 中文字符宽度处理：通过 `text_metrics::is_cjk()` 判断，CJK 字符宽度 = 2 × 英文字符宽度
- 按空格分词折行（英文），按字符折行（中文/日文）
- 多行渲染支持最大行数限制

## 4. text_input（文本输入）

**文件**：`base/text_input.h`（283 行，继承 `control_base`）

```cpp
class text_input : public control_base {
public:
    static std::shared_ptr<text_input> create();
    
    // 文本管理
    void set_text(const std::string& text);
    std::string get_text() const;
    void clear();
    
    // 密码模式
    void set_password_mode(bool password);
    bool is_password_mode() const;
    void set_password_char(char ch);
    
    // 限制
    void set_max_length(size_t max_len);
    size_t max_length() const;
    
    // 只读
    void set_read_only(bool read_only);
    bool is_read_only() const;
    
    // 验证器
    using validator_fn = std::function<bool(const std::string&)>;
    void set_validator(validator_fn validator);
    bool validate() const;
    
    // 占位符
    void set_placeholder(const std::string& text);
    std::string placeholder() const;
    
    // 回调
    using callback = std::function<void()>;
    void on_change(callback fn);
    void on_submit(callback fn);      // Enter 键
    
    // 焦点
    bool is_focusable() const override;
    void set_focused(bool focused) override;
    bool is_focused() const override;
    
    // 光标
    size_t cursor_pos() const;
    void set_cursor_pos(size_t pos);
};
```

## 5. context_menu（上下文菜单）

### 菜单项 API

```cpp
class context_menu : public control_base {
public:
    // 分隔符
    void add_separator();
    
    // 菜单项（带回调）
    void add_item(const std::string& label, std::function<void()> callback);
    
    // 禁用/启用菜单项
    void set_item_enabled(size_t index, bool enabled);
    
    // 子菜单
    void add_submenu(const std::string& label, std::shared_ptr<context_menu> submenu);
    
    // 图标
    void set_item_icon(size_t index, const std::string& icon);
    
    // 显示在位置
    void show_at(vec2 pos);
    void hide();
};
```

### 滚动支持

`context_menu` 内部集成 `render_scrollbar()`，在菜单项过多时自动显示滚动条，通过 `theme_palette` 运行时解析颜色。

## 6. dropdown（下拉菜单）

### 键盘导航（P3-3 新增）

```cpp
class dropdown : public control_base {
public:
    void add_option(const std::string& value);
    void add_option(const std::string& value, const std::string& display);
    void clear_options();
    
    // 选择
    int selected_index() const;
    std::string selected_value() const;
    void set_selected(int index);
    
    // 展开/收起
    void set_open(bool open);
    bool is_open() const;
    
    // 键盘导航（v3.5 新增）
    // ↑↓ 箭头 → 遍历选项，跳过分隔符
    // Enter → 确认选择，收起菜单
    // Escape → 取消，收起菜单
    // Home → 跳转到第一个选项
    // End → 跳转到最后一个选项
    // 支持自动上展开（空间不够时向上展开）
    
    // 回调
    using callback = std::function<void(int index, const std::string& value)>;
    void on_select(callback fn);
};
```

## 7. progress_bar（进度条）

### 不确定模式（P3-3 新增）

```cpp
class progress_bar : public control_base {
public:
    void set_value(float value);        // 0.0 ~ 1.0
    float value() const;
    
    // 不确定模式（v3.5 新增）
    void set_indeterminate(bool ind);
    bool is_indeterminate() const;
    void update(float dt) override;     // 条纹循环移动
    
    // 颜色
    void set_bar_color(color c);
    void set_bg_color(color c);
    void set_trail_color(color c);      // 尾迹渐变
    
    // 文本
    void set_show_text(bool show);
    void set_format(const std::string& fmt);
};
```

**不确定模式动画**：
- `update(float dt)` 驱动条纹循环移动偏移量
- 条纹从左到右持续循环，模拟「加载中」
- 尾迹渐变效果：`set_trail_color()` 设置尾迹色

## 8. scroll_list（滚动列表）

### 滚动条

```cpp
class scroll_list : public control_base {
public:
    void add_item(const std::string& text);
    void remove_item(int index);
    void clear_items();
    
    // 滚动
    void set_scroll_position(float pos);
    float scroll_position() const;
    void scroll_to(int index);
    void scroll_to_bottom();
    
    // 选择
    int selected_index() const;
    void set_selected(int index);
    
    // 虚拟滚动（大量数据时）
    void set_virtual_mode(bool virtual_mode);
    void set_total_items(size_t count);
};
```

## 9. image（图片控件）

### 纹理生命周期

```cpp
class image : public control_base {
public:
    // 设置纹理（共享所有权，v4.0）
    void set_texture(std::shared_ptr<ui_texture> tex);
    void set_texture_from_file(const std::string& path);
    
    // 缩放模式
    void set_fit_mode(fit_mode mode);    // fill, fit, stretch, none
    fit_mode fit_mode() const;
    
    // 获取原始纹理
    // 兼容旧接口：raw_texture() 返回裸指针（不拥有所有权）
    ui_texture* raw_texture() const;
};
```

**设计变更（P2 修复 → v4.0）**：
- `set_texture()` 使用 `shared_ptr<ui_texture>`（替代裸指针）
- `raw_texture()` 返回裸指针（兼容旧接口，不拥有所有权）
- 资源生命周期由 `shared_ptr` 管理，无悬垂风险

---

**下一节**：进入 **Phase 6**：主题、窗口适配器、后端实现文档。
