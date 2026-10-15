# Window UI 模块：内置控件 API 参考

本文档详细记录 Window UI 所有内置控件的 API，包括 `text_editor`, `panel`, `sidebar`, `tree_view`, `text_display`, `text_input`, `context_menu`, `dropdown`, `progress_bar`, `scroll_list`, `console_output` 等。

## 1. 控件概览

| 控件 | 文件 | 行数 | 焦点 | 容器 | 子控件 | 说明 |
|------|------|------|------|------|--------|------|
| button | `model/button.h` | ~120 | ✅ | - | - | 基础按钮 |
| label | `model/label.h` | ~100 | - | - | - | 静态标签 |
| text_display | `model/text_display.h` | ~300 | - | - | - | 只读文本+自动换行 |
| text_editor | `model/text_editor.h` | ~1127 | ✅ | - | - | 多行编辑+6高级功能 |
| text_input | `control/text_input.h` | ~283 | ✅ | - | - | 单行输入+验证+密码 |
| panel | `model/panel.h` | ~350 | - | ✅ | ✅ | 面板+折叠+子控件管理 |
| sidebar | `model/sidebar.h` | ~890 | ✅ | - | - | 侧边栏导航 |
| context_menu | `model/context_menu.h` | ~280 | - | - | - | 右键菜单 |
| popup | `model/popup.h` | ~250 | - | - | - | 弹出窗口 |
| toolbar | `model/toolbar.h` | ~150 | - | ✅ | ✅ | 工具栏 |
| status_bar ¹ | `model/toolbar.h` | ~120 | - | - | - | 状态栏（与toolbar同文件） |
| checkbox | `model/checkbox.h` | ~130 | ✅ | - | - | 复选框 |
| slider | `model/slider.h` | ~180 | ✅ | - | - | 滑动条 |
| progress_bar | `model/progress_bar.h` | ~200 | - | - | - | 进度条+不确定模式 |
| dropdown | `model/dropdown.h` | ~250 | ✅ | - | - | 下拉菜单+键盘导航 |
| image | `model/image.h` | ~120 | - | - | - | 图片显示(shared_ptr纹理) |
| scroll_list | `model/scroll_list.h` | ~200 | - | - | - | 滚动列表 |
| container | `model/container.h` | ~150 | - | ✅ | ✅ | 容器 |
| layout | `model/layout.h` | ~180 | - | ✅ | ✅ | 布局管理器 |
| i18n_label | `model/i18n_label.h` | ~100 | - | - | - | 国际化标签 |
| i18n_button ¹ | `model/i18n_label.h` | ~120 | ✅ | - | - | 国际化按钮（与i18n_label同文件） |
| markdown_renderer | `model/markdown_renderer.h` | ~550 | - | - | - | Markdown 渲染控件 |
| code_renderer | `model/code_renderer.h` | ~350 | - | - | - | 代码语法高亮控件 |
| **console_output** | `model/console_output.h` | ~510 | ✅ | - | - | **控制台输出（环形缓冲+ANSI色+搜索高亮）** |
| **tree_view** | `model/tree_view.h` | ~870 | ✅ | - | - | **树形视图（多级节点+展开折叠+键盘导航+搜索过滤）** |
| **dock_system** | `model/dock_system.h` | ~500 | ✅ | ✅ | ✅ | **Dock停靠系统（可拖拽面板/4方向停靠/浮动窗口）** |
| **dock_layout** | `model/dock_layout.h` | ~300 | - | - | - | **布局持久化（JSON格式存储/恢复/自动保存/多方案）** |
| **canvas** | `control/canvas.h` | ~220 | - | - | - | **画布控件（v4.11.3 新增：renderer 直通/软件帧缓冲两模式互斥，纯回调无虚基类）** |

> ¹ 标记的控件与上一行同文件：`status_bar` 定义于 `toolbar.h`，`i18n_button` 定义于 `i18n_label.h`。
> 物理文件总数 25 个，控件类总数 28 个。

## 2. text_editor（文本编辑器）

### 基本 API（工厂创建，无公开构造函数）

```cpp
class text_editor : public control_base {
public:
    // 工厂注册标识
    static constexpr control_type get_static_type();
    static control_base* create();   // 工厂模式返回 control_base*（非 shared_ptr）
    control_type get_type() const override;
    
    // 焦点管理
    bool is_focusable() const override;
    bool is_focused() const override;
    void set_focused(bool f) override;
    
    // 文本管理
    void set_text(const std::string& text);   // 自动按换行符拆分到 lines_ 向量
    const std::string& get_text() const override;  // 返回缓存拼接文本 cached_text_
    std::string get_content() const;          // 始终从 lines_ 实时拼接（含换行符）
    void clear();
    
    // 光标（基于行/列坐标）
    void set_cursor(int line, int col);
    int get_cursor_line() const;
    int get_cursor_column() const;
    
    // 主题
    void set_theme(const editor_theme& theme);
    const editor_theme& get_theme() const;
    
    // 事件处理
    bool handle_event(ui_event& e) override;   //鼠标点击/拖拽/滚动/键盘导航/文本输入
};
```

### 高级功能（P3-1 新增，6 功能）

```cpp
// === P3-1-1: 查找替换 ===
class text_editor {
public:
    void set_search_text(const std::string& text);
    void set_replace_text(const std::string& text);
    void set_search_case_sensitive(bool v);
    void set_search_whole_word(bool v);
    
    int find_all();                          // 执行搜索，返回匹配数量
    void find_next();                        // 跳转到下一处匹配
    void find_prev();                        // 跳转到上一处匹配
    void replace_current();                  // 替换当前选中匹配
    int replace_all();                       // 全部替换，返回替换次数
    
    int get_search_result_count() const;
    int get_current_match_index() const;
    const std::vector<std::pair<int,int>>& get_search_results() const;  // {行,列} 集合
};

// === P3-1-2: 自动缩进（硬编码，无用户开关） ===
// Enter 键自动保持上一行缩进级别
// 内部辅助: get_line_indent(int line_idx) -> std::string
// 在 handle_key_event 中硬编码处理

// === P3-1-3: 括号匹配 ===
class text_editor {
public:
    std::pair<int,int> find_matching_bracket() const;  // 返回匹配括号的 {行,列}
                                                       // 未匹配时返回 {-1, -1}
    // 支持的括号: () {} [] <>
    // 仅高亮显示，无自动跳转
};

// === P3-1-4: 多光标 ===
class text_editor {
public:
    void add_cursor_at_next_match();    // Ctrl+D 添加下一处匹配为额外光标
    void clear_extra_cursors();
    const std::vector<std::pair<int,int>>& get_extra_cursors() const;  // {行,列} 集合
    
    // 所有额外光标在主光标同步操作时同时生效
    // 当前仅在搜索匹配模式下支持多光标（Ctrl+D 风格）
    // Alt+Click / Ctrl+Alt+↑↓ 尚未实现
};

// === P3-1-5: 代码片段 ===
class text_editor {
public:
    void register_snippet(const std::string& trigger, const std::string& body);
    bool try_expand_snippet();           // 在当前光标处尝试展开匹配的片段
    
    // 键入触发词后 Tab 展开
    // 内置触发词: for, if, while, class, func
    // 占位符: 暂不支持 ${1:placeholder} 跳转（仅简单文本替换）
};

// === P3-1-6: 小地图 ===
class text_editor {
public:
    void set_minimap_visible(bool v);
    bool is_minimap_visible() const;
    
    // 渲染：编辑区右侧缩小版代码视图像素行
    // 点击小地图跳转到对应行
    // 无高亮可视区域框，无宽度自定义
};
```

### 渲染顺序（P1 修复后）

```
1. 编辑器背景 fill_rect
2. 行号栏背景 + 分隔线
3. 当前行高亮
4. 行号文本
5. 括号匹配高亮（匹配的括号背景+前景着色）
6. 选择区域背景（文本之前绘制） ← P1 修复：选择区域在文本下方
7. 文本行（语法着色）
8. 主光标（闪烁）
9. 额外多光标
10. 滚动条
11. 小地图（可选）
```

### 内部数据结构

```cpp
// lines_: std::vector<std::string>  // 每行文本独立存储，向量下标即为行号
// cached_text_: std::string          // get_text() 返回的缓存拼接
// cursor_line_: int                  // 光标行（0 基）
// cursor_col_: int                   // 光标列（0 基）
// selection_rect: 选择区域矩形
// search_results_: std::vector<std::pair<int,int>>  // 搜索结果 {行,列} 集合
// snippets_: std::unordered_map<std::string, std::string>  // 代码片段映射
// extra_cursors_: std::vector<std::pair<int,int>>  // 额外光标集合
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

**文件**：`control/text_input.h`（283 行，继承 `control_base`）

```cpp
class text_input : public control_base {
public:
    // 工厂注册标识（无公开构造函数）
    static constexpr control_type get_static_type();
    static control_base* create();
    control_type get_type() const override;
    
    // 文本管理
    void set_text(const std::string& text) override;
    std::string get_text() const override;
    void clear();
    
    // 密码模式
    void set_password_mode(bool password);
    bool is_password_mode() const;
    
    // 限制
    void set_max_length(size_t max_len);
    size_t get_max_length() const;
    
    // 只读
    void set_read_only(bool read_only);
    bool is_read_only() const;
    
    // 验证器
    using validator_fn = std::function<bool(const std::string&)>;
    void set_validator(validator_fn validator);
    
    // 占位符
    void set_placeholder(const std::string& text);
    std::string get_placeholder() const;
    
    // 回调
    using callback = std::function<void()>;
    void set_on_change(callback fn);
    void set_on_submit(callback fn);       // Enter 键
    
    // 焦点
    bool is_focusable() const override;
    void set_focused(bool focused) override;
    bool is_focused() const override;
    
    // 样式（API 审查 v3 统一）
    void set_style(const style_variant& s);
    style_variant get_style() const;
    void set_font_family(const std::string& family);
    std::string get_font_family() const;
    void set_font_size(float size);
    float get_font_size() const;
    void set_font(const font_spec& spec);
    font_spec get_font() const override;
};
```

## 5. context_menu（上下文菜单）

```cpp
class context_menu : public control_base {
public:
    // 工厂创建
    static constexpr control_type get_static_type();
    static control_base* create();
    
    // 添加菜单项
    void add_item(const menu_item& item);                       // 完整配置项
    void add_item(const std::string& text,
                  std::function<void()> callback,
                  const std::string& shortcut = "");             // 快速添加
    void add_action(const std::string& text,
                    std::function<void()> callback,
                    const std::string& shortcut = "");            // 别名
    void add_separator();
    void clear_items();
    
    // 显示控制
    void show_at(int x, int y);
    void hide();
    bool is_visible() const;
    
    // 滚动
    void set_max_visible_items(int count);
    int max_visible_items() const;
    
    // 自动定位边界
    void set_window_bounds(int w, int h);
    
    // 字体
    void set_font(ui_font* font);
    ui_font* get_font() const;
    
    // 菜单项数据结构
    struct menu_item {
        std::string text;
        bool is_separator = false;
        bool enabled = true;
        std::function<void()> callback;
        std::string shortcut;
        color text_color;
        int icon_id = -1;           // 预留图标索引
        color icon_color = color::transparent();
    };
};

// 键盘导航: ↑↓ 遍历（跳过分隔符）, Enter 确认, Escape 取消
// 自动位置调整：超出窗口边界自动偏移
// 滚动条：项数超过 max_visible_items 时自动显示
```

## 6. dropdown（下拉菜单）

```cpp
class dropdown : public control_base {
public:
    // 工厂创建
    static constexpr control_type get_static_type();
    static control_base* create();
    
    // 菜单项管理
    void add_item(const std::string& text);
    void add_separator();
    void clear_items();
    int item_count() const;
    const std::string& item_at(int idx) const;
    
    // 选择
    int selected_index() const;
    std::string selected_text() const;
    void set_selected_index(int index);
    void set_selected_text(const std::string& text);
    
    // 展开/收起
    bool is_open() const;
    bool is_dropup() const;              // 自动向上展开（窗口底部空间不足时）
    void set_container_bounds(const rect& bounds);  // 父容器边界，用于自动定位
    void open_popup();
    void close_popup();
    void toggle_popup();
    
    // 内部事件转发
    bool handle_popup_click(int mx, int my);
    void handle_popup_hover(int mx, int my);
    
    // 回调
    using select_handler = std::function<void(int index)>;
    void on_select(select_handler fn);
    using popup_handler = std::function<void()>;
    void on_open(popup_handler fn);
    void on_close(std::function<void()> fn);
    
    // 样式
    void set_style(const dropdown_style& s);
    dropdown_style get_style() const;
    void set_font_size(int size);
    int get_font_size() const;
};

// dropdown_style 结构
struct dropdown_style {
    color arrow_color = color{180, 180, 180, 255};
    color hover_item_bg = color{230, 230, 240, 255};
    color selected_item_bg = color{200, 200, 220, 255};
    color selected_text_color = color{50, 50, 80, 255};
    color popup_bg = color{255, 255, 255, 255};
    color popup_border = color{180, 180, 180, 255};
    int item_height = 26;
    int popup_max_height = 200;
    int arrow_size = 8;
    int padding_left = 10;
};

// 键盘导航: ↑↓ 跳过分隔符, Enter 确认, Escape 取消
// Home → 第一项, End → 最后一项
// 自动上展开: 弹出框底部超出容器边界时自动向上展开
// 运行时间色: 通过 theme_manager MD3 palette 解析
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

## 10. markdown_renderer（Markdown 渲染控件）

| 项目 | 值 |
|------|----|
| 类型枚举 | `control_type::markdown_renderer` |
| 头文件 | `control/model/markdown_renderer.h` |
| 继承 | `control_base` |
| 功能 | 解析并渲染 Markdown 文本，支持标题/粗体/代码块 |

### API

```cpp
class markdown_renderer : public control_base {
public:
    // 工厂注册标识
    static constexpr control_type get_static_type();
    static control_base* create();
    control_type get_type() const override;

    // 核心接口
    void set_markdown(const std::string& md);   // 设置 markdown 内容
    const std::string& get_markdown() const;

    // 打字机模式（AI 流式输出）
    void set_typewriter_mode(bool enable);     // 启用打字机流式输出
    void set_typewriter_speed(float chars_per_sec); // 设置打字机速度（字符/秒）
    void update(float dt);                     // 动画帧更新（打字机推进）
    void skip_to_end();                        // 跳过打字机动画
    bool is_complete() const;                  // 打字机是否完成

    // 字体/排版配置
    void set_font_size(int size);
    void set_font_family(const std::string& family);
    void set_headline_font_size(int h1, int h2, int h3);
    void set_color(const color& text_color);

    // 代码块主题
    void set_code_theme(const code_theme& theme);

    // 渲染
    void render(ui_renderer* renderer) override;

    // 焦点
    bool is_focusable() const override;        // 返回 false

    // 回调
    void set_on_complete(std::function<void()> callback);
};
```

### 支持的 Markdown 元素（一期）

| 元素 | 语法 | 渲染方式 |
|------|------|---------|
| 标题 | `# H1` `## H2` `### H3` | 大号字体 + 加粗 + 上边距 |
| 段落 | 普通文本 | 自动换行绘制 |
| 粗体 | `**text**` | font_bold = true |
| 斜体 | `*text*` | font_italic = true |
| 行内代码 | `` `code` `` | 等宽字体 + 背景色块 |
| 代码块 | ` ```lang ... ``` ` | 语法高亮 + 行号 + 圆角背景 |
| 无序列表 | `- item` | 缩进 + 圆点标记 |
| 分隔线 | `---` | 横线 |

### 内部架构

```
markdown_renderer
  ├── Markdown 解析器（内部 struct）
  │   ├── parse(const string&) → Block 数组
  │   └── Block 类型: h1/h2/h3, paragraph, code_block, list_item
  │
  ├── 渲染器
  │   ├── 遍历 Block[]
  │   ├── 普通文本: 绘制带格式文本（粗体/斜体/行内代码）
  │   ├── 标题:    大号字体 + 加粗 + 上边距
  │   └── 代码块:  调用 code_renderer 渲染逻辑
  │
  └── 打字机动画
       ├── 逐字符推进 current_display_length
       └── 控制每帧 reveal 速度
```

## 11. code_renderer（代码语法高亮控件）

| 项目 | 值 |
|------|----|
| 类型枚举 | `control_type::code_renderer` |
| 头文件 | `control/model/code_renderer.h` |
| 继承 | `control_base` |
| 功能 | 显示带语法高亮的代码片段，支持多语言 |

### API

```cpp
class code_renderer : public control_base {
public:
    // 工厂注册标识
    static constexpr control_type get_static_type();
    static control_base* create();
    control_type get_type() const override;

    // 核心接口
    void set_code(const std::string& code, const std::string& language = "");
    const std::string& get_code() const;
    const std::string& get_language() const;

    // 配置
    void set_show_line_numbers(bool show);     // 显示/隐藏行号
    void set_font_size(int size);              // 设置字体大小
    void set_word_wrap(bool wrap);             // 自动换行

    // 主题
    void set_theme(const code_theme& theme);
    const code_theme& get_theme() const;

    // 语言注册表
    void set_language_registry(const std::string& lang, const language_registry& reg);

    // 渲染
    void render(ui_renderer* renderer) override;

    // 焦点
    bool is_focusable() const override;        // 返回 false
};
```

### code_theme 结构

```cpp
struct code_theme {
    color keyword_color;       // 关键字
    color string_color;        // 字符串字面量
    color comment_color;       // 注释
    color number_color;        // 数字
    color preprocessor_color;  // 预处理器
    color operator_color;      // 操作符
    color bg_color;            // 代码块背景
    color text_color;          // 普通文本
    color line_number_color;   // 行号颜色
    color border_color;        // 边框颜色
    int  border_radius;        // 圆角

    int font_size;
    int line_height;
    int gutter_width;
    std::string font_family;

    void apply_theme();        // 从 theme_manager 同步
};
```

### 初期支持语言

| 语言 | 分词方式 |
|------|---------|
| cpp   | 复用 text_editor 现有 `highlight_cpp_line()` |
| js    | 新写简易 tokenizer (关键字+字符串+注释+正则) |
| python | 新写简易 tokenizer (关键字+字符串+注释+缩进) |

---

## 12. panel（面板 + 分割面板）

**文件**：`model/panel.h` | **控件类**：`panel` + `split_panel`

### panel — 容器面板

```cpp
class panel : public control_base {
public:
    void set_title(const std::string& title);
    const std::string& get_title() const;

    // 子控件管理
    void add_child(control_base* child);
    void remove_child(control_base* child);
    void clear_children();
    const std::vector<control_base*>& children() const override;

    // 折叠功能
    void set_collapsible(bool enabled);
    void set_collapsed(bool collapsed);
    void toggle_collapsed();

    // 布局（v4.2.0 新增）
    rect get_content_rect() const;          // 返回内容区（减去标题栏）
    void on_parent_resize(const rect& available) override;  // 通知子控件新内容区
};
```

### split_panel — 分割面板

```cpp
class split_panel : public control_base {
public:
    void set_orientation(orientation o);    // horizontal / vertical
    void set_split_position(int pos);       // 手动设置分割位置（清除比例）
    int get_split_position() const;         // 比例模式时动态计算

    // 比例模式（v4.2.0 新增）：resize 时自动保持比例
    void set_split_ratio(float ratio);      // 0.05 ~ 0.95
    float get_split_ratio() const;

    rect get_first_panel_rect() const;
    rect get_second_panel_rect() const;
};
```

---

## 13. container（通用容器）

**文件**：`model/container.h`

```cpp
class container : public control_base {
public:
    // 子控件管理
    void add_child(control_base* child);
    void remove_child(control_base* child);
    void clear_children();
    const std::vector<control_base*>& children() const override;

    // 滚动
    void set_scroll_offset(int x, int y);
    void set_scrollable(bool s);

    // 布局（v4.2.0 新增）
    virtual rect get_content_rect() const;  // 返回内容区（默认= bounds）
    void layout_children(int depth = 0);    // 递归通知子控件布局变化
};
```

---

## 14. console_output（控制台输出）

**文件**：`model/console_output.h`（~510 行 header-only）

```cpp
// 日志级别
enum class log_level { debug, info, warning, error, fatal };

// 日志行数据
struct log_line {
    std::string text;
    log_level level;
    float timestamp;
    float alpha;         // 淡入动画 0→1
    float slide_offset;  // 滑入偏移 20→0
};

// ANSI 16色解析（SGR 30-37/90-97 前景色）
// 搜索匹配结构
struct search_match { int line, start, length; };

// 控制台主题
struct console_theme {
    color bg, text, error_text, warn_text, info_text, debug_text, fatal_text;
    color line_number, scrollbar, scrollbar_bg, search_hl, gutter_bg, border;
    int font_size, line_height, gutter_width, scrollbar_width;
    void sync_from_theme();
};

class console_output : public control_base {
public:
    static constexpr control_type get_static_type();
    static control_base* create();
    control_type get_type() const override;

    // 焦点
    bool is_focusable() const override;   // true
    bool is_focused() const override;
    void set_focused(bool f) override;

    // 文本接口（兼容 scene::add_control）
    void set_text(const std::string& text) override;

    // ===== 日志操作 =====
    void append(const std::string& text, log_level level = log_level::info);
    void append_line(const std::string& line, log_level level = log_level::info);
    void clear();

    // ===== 配置 =====
    void set_max_lines(int n);           // 默认 10000（环形缓冲）
    int get_max_lines() const;
    void set_auto_scroll(bool v);        // 默认 true
    bool is_auto_scroll() const;
    void set_show_timestamp(bool v);
    bool is_show_timestamp() const;
    void set_show_line_numbers(bool v);  // 默认 true
    bool is_show_line_numbers() const;
    void set_log_level_filter(log_level level);  // 默认 debug（显示全部）
    log_level get_log_level_filter() const;

    // ===== 搜索 =====
    void search(const std::string& query);
    void set_search_query(const std::string& query);

    // ===== 主题 =====
    void set_theme(const console_theme& theme);
    const console_theme& get_theme() const;

    // ===== 动画更新 =====
    void update(float delta_time) override;  // 驱动淡入/滑入/滚动条淡出

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override;

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override;  // 滚轮滚动 + 滚动条交互

    // ===== 查询 =====
    size_t get_line_count() const;
    const std::deque<log_line>& get_lines() const;
};
```

### 特性说明

| 特性 | 实现 |
|------|------|
| 环形缓冲区 | `std::deque<log_line>`，超出 `max_lines_` 自动 `pop_front()` 淘汰旧行 |
| ANSI 16色 | SGR 30-37（标准色）、90-97（亮色）、0/1/22（属性），仅前景色 |
| 新行淡入 | `alpha` 从 0→1，速率 8.0f/s（~0.125s 完成） |
| 新行滑入 | `slide_offset` 从 20px→0，速率 200px/s |
| 自动滚动 | `pending_scroll_` 标记延迟到渲染时计算 `scroll_offset_` |
| 精确搜索高亮 | 逐字符匹配 `search_results_`，亮橙色背景 `0xFF8C00` |
| 滚动条淡出 | 2s 无操作后 `scrollbar_alpha_` 从 1.0→0.0，速率 2.0f/s |
| 日志级别过滤 | `filter_level_` 过滤低于指定级别的行 |

### 使用示例

```cpp
auto* console = scene.add_control<control::console_output>("");
console->set_bounds(rect(60, 370, 680, 200));
console->set_search_query("error");

// 追加不同级别日志（支持 ANSI 转义）
console->append("[INFO] 服务启动", log_level::info);
console->append("[ERROR] 连接失败", log_level::error);
console->append("\x1b[32mANSI 绿色文本\x1b[0m", log_level::info);
```

---

## 15. tree_view（树形视图）

### 基本 API

```cpp
class tree_view : public control_base {
public:
    // 工厂注册
    static constexpr control_type get_static_type();
    static control_base* create();
    control_type get_type() const override;

    // 节点管理
    void add_node(const tree_node& node);
    void add_nodes(const std::vector<tree_node>& nodes);
    void remove_node(int node_id);
    void clear_nodes();
    tree_node* find_node(int node_id);
    size_t node_count() const;

    // 展开/折叠
    void expand_node(int node_id);
    void collapse_node(int node_id);
    void toggle_node(int node_id);
    void expand_all();
    void collapse_all();

    // 选择管理
    void select_node(int node_id);
    void toggle_select(int node_id);
    int get_selected_id() const;
    void set_multi_select(bool multi);

    // 搜索过滤
    void set_show_search(bool show);
    void set_search_placeholder(const std::string& text);
    void set_on_search_changed(std::function<void(const std::string&)> cb);

    // 外观配置
    void set_item_height(int h);
    void set_indent_size(int px);
    void set_show_icons(bool show);
    void set_show_lines(bool show);

    // 回调
    void set_on_node_select(std::function<void(int)> cb);
    void set_on_node_toggle(std::function<void(int, bool)> cb);

    // 焦点
    bool is_focusable() const override;
    void set_focused(bool focused) override;
    bool is_focused() const override;
};
```

### 节点数据结构

```cpp
struct tree_node {
    std::string text;       // 显示文本
    std::string icon;       // 图标文本（如 "[D]" 文件夹、"[f]" 文件）
    int id = -1;            // 唯一标识
    int parent_id = -1;     // 父节点 ID（-1 = 根节点）
    bool enabled = true;
    bool expanded = false;  // 展开/折叠状态
    bool selected = false;  // 选中状态
    void* user_data = nullptr;
    int depth = 0;          // 层级深度（运行时计算）
    int sort_order = 0;     // 排序序号
};
```

### 特性说明

| 特性 | 实现 |
|------|------|
| 多级嵌套 | 通过 `parent_id` 构建层级，自动计算 `depth` |
| 展开/折叠 | 点击箭头或键盘 Left/Right 切换 |
| 单选/多选 | `multi_select_` 控制模式 |
| 图标 | `show_icons_` 启用，显示 `[D]`/`[f]` 等文本图标 |
| 树形连接线 | `show_lines_` 启用，绘制竖线+横线 |
| 键盘导航 | Up/Down 移动，Left/Right 折叠/展开，Space 切换展开 |
| 搜索过滤 | `show_search_` 启用，子串匹配过滤节点 |
| 虚拟滚动 | 仅渲染可见区域节点 |

### 使用示例

```cpp
auto* tree = scene.add_control<control::tree_view>("");
tree->set_bounds(rect(60, 100, 300, 400));
tree->set_show_icons(true);
tree->set_show_lines(true);

// 添加节点
tree->add_node({"项目根目录", "[D]", 1, -1, true, true, false, nullptr, 0, 0});
tree->add_node({"src", "[D]", 2, 1, true, false, false, nullptr, 1, 0});
tree->add_node({"main.cpp", "[f]", 3, 2, true, false, false, nullptr, 2, 0});

// 展开根节点
tree->expand_node(1);

// 设置回调
tree->set_on_node_select([](int id) {
    std::cout << "选中节点: " << id << std::endl;
});
```

### 键盘快捷键

| 按键 | 功能 |
|------|------|
| Up/Down | 上/下移动选中 |
| Left | 折叠当前节点 / 移动到父节点 |
| Right | 展开当前节点 / 移动到第一个子节点 |
| Home/End | 跳转到首/末节点 |
| Space | 切换展开/折叠 |
| Enter | 触发选中回调 |

---

## 16. canvas（画布控件）

> **v4.11.3 / 1.14.20 新增**：调用者自行绘制的空白画布（`control/canvas.h`），配套公共软件帧缓冲工具 `ui::sw_framebuffer`（`control/sw_framebuffer.h`）。
> **纯回调设计（无虚基类）**：业务逻辑留在调用者自己的类里，canvas 只收 `std::function`。
> **参考实现**：`examples/大庚剑阵`（普通逻辑类 `sword_painter` + 双 canvas 分层）。

### 两种绘制模式（同实例互斥，software 优先）

| 模式 | 启用方式 | 回调签名 | 特点 |
|------|----------|----------|------|
| **A：renderer 直通** | `set_paint(fn)` | `void(ui_renderer*, const rect& content, float dt)` | 零纹理开销，每帧直接用 renderer 画（可用字体管线画文字） |
| **B：软件帧缓冲** | `enable_software_buffer()` + `set_software_paint(fn)` | `void(sw_framebuffer& fb, const rect& content, float dt)` | canvas 托管 `sw_framebuffer` + `ui_texture` 生命周期，**仅尺寸变化重建纹理 + 脏标记才上传** |

**互斥语义**：同实例同时设置两个 paint 时输出 `_war` 告警，software 优先（模式 A 回调被忽略/清除）。
文字绘制无法进 framebuffer（需走 `ui_renderer` 字体管线），且两模式互斥——需要自绘 + 文字混合时**拆成两个 canvas 叠放**（后挂载的在上层）。

### 模式 A 示例（renderer 直通，可画文字）

```cpp
#include <UI/Window/control/canvas.h>

auto hud = model::create<ui::control::canvas>();
hud->set_size(400, 80);
hud->set_paint([](ui_renderer* r, const ui::rect& rc, float dt) {
    r->draw_rect(rc, color::from_hex(0xCC000000));      // 半透明底
    r->draw_text({rc.x + 12, rc.y + 12}, "HP 87/100", color::white());
});
scene.add_control_model(hud);
```

### 模式 B 示例（软件帧缓冲）

```cpp
auto cv = model::create<ui::control::canvas>();
cv->set_size(640, 640);
cv->enable_software_buffer();                            // 先启用再设回调
cv->set_software_paint([](ui::sw_framebuffer& fb, const ui::rect& rc, float dt) {
    fb.clear(8, 10, 16);                                 // 不透明背景 = 整块覆盖
    fb.line_add(x0, y0, x1, y1, 180, 220, 255, 200);     // 加色直线（光效）
    fb.disc_add(cx, cy, 24, 255, 240, 180, 220);         // 加色实心圆（光晕）
});
scene.add_control_model(cv);
```

- 动画画布默认**每帧自动置脏**（software 模式）；静态内容 `set_continuous(false)`，之后仅在调 `mark_dirty()` 时重传纹理
- 尺寸变化时 canvas 自动重建缓冲与纹理，无需手动干预（`rebuild_now()` 供特殊场景强制刷新）

### 钩子与设备注入

```cpp
void set_on_event(event_fn);    // bool(canvas*, ui_event&)，返回 true 表示消费（阻止默认处理）
void set_on_attach(attach_fn);  // 首帧 render 触发一次（挂到 scene 后自然发生），可缓存字体/初始状态
void set_on_resize(resize_fn);  // content 变化时触发（含首帧；软件模式已自动重建缓冲）
void set_device(ui_device*);    // 模式 B 创建纹理用；缺省从 font_manager 取
```

### 语义约定（四条）

1. **坐标**：rect 均为逻辑像素，与 `ui_renderer` 同坐标系；模式 B 的 framebuffer 尺寸 = content 尺寸（逻辑像素 1:1）
2. **混合**：上屏走 `draw_texture` 标准 alpha 混合——`clear` 成不透明色等效整块覆盖；写 `alpha < 255` 即半透明画布
3. **布局**：建议显式 `set_size` 或 stretch（fill 父容器）；无 size 且父容器 shrink-to-fit 时会塌缩为 0（预期行为）
4. **所有权**：canvas 不持有回调捕获对象的所有权，lambda 悬垂由调用者负责

### sw_framebuffer 绘图原语（ui::sw_framebuffer）

纯 CPU、后端无关（SDL2 / GL / DX 上屏均由 `ui_renderer::draw_texture` 完成）；像素布局 RGBA（小端 `0xAABBGGRR`，对齐 `SDL_PIXELFORMAT_RGBA32`），默认填充不透明黑。

| 原语 | 说明 |
|------|------|
| `clear(r,g,b)` | 清屏为不透明背景色 |
| `blend(x,y,r,g,b,a)` | alpha 混合画点 |
| `add(x,y,r,g,b,a)` | 加色混合画点（光晕/天雷） |
| `line(...)` / `line_add(...)` | 带宽度 alpha 直线 / 加色直线 |
| `disc(...)` / `disc_add(...)` | alpha 实心圆 / 加色实心圆（边缘衰减柔光） |
| `ring(...)` | 加色圆环（描边圆） |

### 参考实现

`examples/大庚剑阵`：逻辑收敛到普通类 `sword_painter`（`update(dt)`/render 逻辑保留，非控件类），挂载**动画 canvas（模式 B**，software framebuffer 光晕/剑气）；HUD（状态文字/按钮/滑块/调色盘/相机预览）已改用**原生控件**（label/button/slider/color_picker/image_popup），后挂载于动画 canvas 之上；主循环 `wm.update(dt)` 后调 `painter.update(dt)`；鼠标事件经全局监听器转发给 painter，控件交互走 scene 事件分发。

---

## 26. 动画集成指南

所有控件均可通过 `animations()` 方法使用动画引擎，无需额外头文件（已集成在 `control_base` 中）。

### 基本模式

```cpp
class my_control : public control::control_base {
    color bg_color_ = color::from_hex(0x333333);

    void on_mouse_enter() override {
        animations().animate(bg_color_, color::from_hex(0x555555), 0.15f,
            animation::easing::ease_out);
    }

    void on_mouse_leave() override {
        animations().animate(bg_color_, color::from_hex(0x333333), 0.15f,
            animation::easing::ease_out);
    }

    void render(ui_renderer* r) override {
        r->draw_rounded_rect(bounds_, 4, bg_color_);
    }
};
```

### 注意事项

- `animations()` 首次调用自动创建 `animation_manager`，后续调用复用
- 动画在 `update(delta_time)` 中自动驱动，无需手动调用
- 不使用动画的控件不持有 `animation_manager`，零开销
- 详见 [动画引擎 API 文档](06_animation_engine.md)

---

**下一节**：[动画引擎 API 文档](06_animation_engine.md) | [主题、窗口适配器、后端实现文档](06_api_theme_adapter_backend.md)。

---

## 27. color_picker（颜色选择器）

HSV 选色控件（v1.0，源自 examples/大庚剑阵 调色盘下沉）：色相环 + SV 方块 + 预览条 + 标签，纯 `ui_renderer` 图元绘制，后端无关。

### 基本 API

```cpp
control::color_picker* p = scene.add_control_model<control::color_picker>();
p->set_bounds(rect(100, 100, 225, 170));       // 推荐尺寸 = preferred_width/height()
p->on_change([](float h, float s, float v) {   // 拖动选色实时回调（h/s/v 均 0~1）
});
p->set_hsv(0.33f, 1.0f, 1.0f);                 // 编程设值（同样触发 on_change）
p->get_rgb(r, g, b);                           // 当前颜色 RGB（0~255）
p->set_ring_radii(60, 45);                     // 色相环外/内半径
p->set_sv_size(70);                            // SV 方块边长
```

要点：色相环/SV 方块支持按下拖动（拖动中可移出控件）；`color_picker::hsv_to_rgb` 为公开静态工具可复用。

## 28. image_popup（弹出式图片窗口）

把一张图片当弹出窗口显示（相机实时预览、截图查看等）。标题栏 + 关闭按钮（点击 X 隐藏并触发 `on_close`），图片区域等比缩放居中（fit）。

### 基本 API

```cpp
control::image_popup* ip = scene.add_control_model<control::image_popup>();
ip->set_bounds(rect(320, 120, 640, 520));
ip->set_title("摄像机预览");
ip->set_visible(false);                        // 初始收起
ip->on_close([] { /* 释放底层资源，如停止相机采集 */ });
// 喂图（内部持有 rgba8 纹理：尺寸变化重建，否则整块 update_data）
ip->set_image_rgb(frame.data, w, h);           // RGB 3 通道（实时帧每帧一次上传）
ip->set_image_rgba(frame.data, w, h);          // RGBA 4 通道
```

要点：设备获取同 canvas（`set_device` 显式注入优先，缺省 `font_manager`）；弹窗吞掉自身区域点击不穿透；仅隐藏不销毁，`set_visible(true)` 可复用。参考实现：`examples/大庚剑阵`（摄像机实时预览 + 挂载手势识别——手势引擎在 ORB 之后运行，与预览共用同一路帧获取与检测结果）。
