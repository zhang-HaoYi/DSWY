# text_editor 手册

> 模块文件：`include/UI/Window/control/model/text_editor.h`（声明与实现同文件，全部内联）
> 职责：提供 VSCode 风格的多行文本编辑器控件 text_editor，含行号、光标、选择、滚动条、语法高亮、查找替换、括号匹配、多光标、代码片段与小地图
> 交叉链接：[base.md §4](../base.md)、[text_metrics.md §4](../../core/text_metrics.md)、[theme.md §4](../../theme.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

text_editor 是一个可编辑的多行文本视图，外观参照 VSCode Dark+。它把内容存在 std::vector<std::string> 的行数组里，提供光标移动、增删字符、回车自动缩进、Tab 插入、鼠标点选与拖拽选择，另有 C++ 语法高亮、查找替换、括号匹配高亮、多光标记录、代码片段展开与右侧小地图。控件类型为 `control_type::text_editor`，默认尺寸 800x600，可获得焦点。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/text_editor.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`utils/color.h`、`theme.h`、`core/text_metrics.h`。列宽换算用 text_metrics::text_width 与 utf8_char_len，UI 底色经 theme_manager 同步。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::editor_theme`，编辑器配色。UI 色（bg、gutter_bg、text、active_line）默认透明，sync_from_theme 从 theme_manager 的 palette 补 background、surface_variant、on_background；语法高亮色独立于主题（keyword 0x569CD6、string_literal 0xCE9178、comment 0x6A9955、number 0xB5CEA8、type_name 0x4EC9B0、function_name 0xDCDCAA、preprocessor 0x9B9B9B、operator_c 0xD4D4D4）。其他字段默认值：cursor 0xAEAFAD、selection 0x264F78、active_line 0x2A2D2E、scrollbar 0x424242、scrollbar_bg 0x1E1E1E、ruler 0x333333、font_size 14、line_height 22、gutter_width 60、scrollbar_width 12、cursor_width 2、font_family "Consolas"。

`ui::control::token_type`：normal、keyword、string_literal、comment、number、type_name、function_name、preprocessor、operator_c、whitespace。

`ui::control::highlight_token`：type、start、length，行内高亮区间。

`ui::control::text_editor::snippet`：trigger 与 body，body 中 $0 表示展开后的光标落点。

自由函数：`inline bool is_cpp_keyword(const std::string&)` 查 C++ 关键字表（含 include、define 等预处理词）；`inline std::vector<highlight_token> highlight_cpp_line(const std::string&)` 做单行 C++ 词法切分；`inline color get_token_color(token_type, const editor_theme&)` 把 token 映射为主题色。

## 4 API 参考

### class ui::control::text_editor

文本操作：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 设文本 | `void set_text(const std::string& text)` | 按 '\n' 分行，忽略 '\r'，复位光标与滚动 |
| 取文本 | `const std::string& get_text() const override` | 拼接行数组，见 ⚠️ |
| 取内容 | `std::string get_content() const` | 同 get_text，按值返回 |
| 清空 | `void clear()` | 恢复为单个空行 |
| 设光标 | `void set_cursor(int line, int col)` | 双向 clamp |
| 光标位置 | `int get_cursor_line() const` / `int get_cursor_column() const` | 列为字节下标 |

查找替换（P3-1 Feature 1）：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 设查找串 | `void set_search_text(const std::string&)` |  |
| 设替换串 | `void set_replace_text(const std::string&)` |  |
| 大小写 | `void set_search_case_sensitive(bool v)` | 默认 false |
| 整词 | `void set_search_whole_word(bool v)` | 默认 false |
| 全部查找 | `int find_all()` | 重建结果表并跳到第一个 |
| 下一个/上一个 | `void find_next()` / `void find_prev()` | 环绕 |
| 替换当前 | `void replace_current()` | 替换后重新 find_all |
| 替换全部 | `int replace_all()` | 返回替换次数 |
| 结果访问 | `int get_search_result_count()` / `int get_current_match_index()` / `const std::vector<std::pair<int,int>>& get_search_results() const` | (行, 列) 对 |

编辑辅助（P3-1 Feature 2-6）：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 行缩进 | `std::string get_line_indent(int line_idx) const` | 返回行首空格与 Tab |
| 括号匹配 | `std::pair<int,int> find_matching_bracket() const` | 光标前字符是括号时找配对，见 ⚠️ |
| 多光标 | `void add_cursor_at_next_match()` | 光标下单词的下一次出现 |
| 清多光标 | `void clear_extra_cursors()` |  |
| 取多光标 | `const std::vector<std::pair<int,int>>& get_extra_cursors() const` |  |
| 注册片段 | `void register_snippet(const std::string& trigger, const std::string& body)` |  |
| 展开片段 | `bool try_expand_snippet()` | 触发词命中时替换并放光标 |
| 小地图 | `void set_minimap_visible(bool v)` / `bool is_minimap_visible() const` | 默认开启 |

其他：

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::text_editor |
| 工厂 | `static control_base* create()` | 返回 new text_editor |
| 构造 | `text_editor()` | bounds_ 为 800x600，单空行，同步主题 |
| 类型 | `control_type get_type() const override` | 返回 control_type::text_editor |
| 焦点 | `bool is_focusable()` / `is_focused()` / `void set_focused(bool)` override |  |
| 主题 | `void set_theme(const editor_theme&)` / `const editor_theme& get_theme() const` |  |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 事件 | `bool handle_event(ui_event& e) override` | 鼠标与键盘 |
| 大小写查找 | `size_t case_insensitive_find(const std::string&, const std::string&, size_t) const` | 按 search_case_sensitive_ 选实现 |
| 跳转匹配 | `void jump_to_match(int idx)` | 移光标并选中匹配文本 |

## 5 行为详解

内容模型是行数组，光标用 (cursor_line_, cursor_column_) 表示，cursor_column_ 在多数路径里是行内字节下标。set_text 按 '\n' 切行并丢掉 '\r'。get_text 与 get_content 都是重新拼接，行间插 '\n'。

键位处理在 handle_key_event：上下键移动行并把列 clamp 到行内，左右键在行边界处跨行，Home/End 到行首行尾，PageUp/PageDown 按整屏移动光标与滚动。Backspace 在行内删一个字节，行首时把当前行并到上一行；Delete 对称。Enter 把光标后内容切到新行，新行继承原行的行首空白（自动缩进）。Tab 插入 4 个空格。text_input 事件把可打印字符逐个插入。任何编辑键都会清掉选择区。

鼠标处理：滚轮每次移动 3 行并点亮滚动条；按下取得焦点，x 在滚动条带内时按比例跳转滚动，否则用 pixel_to_column 换算点击列并把选择起点设为点击处；按住拖动（mouse_motion 且 button 非 0）延伸选择；抬起返回 true。

渲染顺序是背景、行号栏与右侧分隔线、逐行内容（当前行高亮、行号、括号匹配高亮、语法高亮文本、光标）、多光标、滚动条、小地图。语法高亮对每行调 highlight_cpp_line，识别 // 注释、字符串与字符常量、# 预处理行、数字、关键字，其余按普通文本画。滚动条透明度动画用固定步长 0.016 秒推进，2 秒无操作后淡出。

查找替换把匹配存成 (行, 列) 列表。find_all 默认大小写不敏感，整词模式用 alnum 邻居判断；找到后跳到第一个并选中匹配文本。replace_current 替换当前匹配后重查，replace_all 逐行替换并返回次数。

> ⚠️ find_matching_bracket 在反向搜索（光标位于 ')'、'}'、']' 之后）时循环边界写反：起点取 0、终点取 col-1、步长为 -1，c 减到负数后永不等于终点，构成死循环。render 每帧都会调用它，光标停在右括号后会卡住渲染。调用方应避免该场景或先修源码。

> ⚠️ 编辑路径按字节增删（Backspace 删 1 字节、text_input 逐 char 插入、pixel_to_column 却按 UTF-8 字符计数）。中文、emoji 会被拆坏，当前只适合 ASCII 内容。

> ⚠️ 多光标只是位置记录。extra_cursors_ 会被画出来，但编辑操作只作用于主光标，Tab、输入、删除都不会同步到附加光标。

> ⚠️ try_expand_snippet 不与键位绑定，handle_key_event 的 Tab 固定插 4 空格。要用片段必须在 Tab 处理处自行调用 try_expand_snippet。

> ⚠️ 选区背景只在无高亮 token 的行走 draw_line_with_selection。语法高亮分支里两个条件走的是同一绘制代码，被选中的高亮文本不会画选区底色。

> ⚠️ get_text 返回缓存成员的引用，下一次 get_text 或 set_text 会改写同一块内存。要长期保存用 get_content 的按值返回。

## 6 旧版兼容接口

get_text 覆盖基类虚函数以兼容按统一接口取文本的调用点，新代码用 get_content 更安全。get_content 与 get_text 内容一致，差别只在返回方式。search_regex_ 成员是预留位，没有任何读取点，正则查找未实现。

## 7 完整示例

```cpp
#include <UI/Window/control/model/text_editor.h>

ui::control::text_editor ed;
ed.set_position(0, 0);
ed.set_size(900, 600);
ed.set_text("#include <iostream>\nint main() {\n    return 0;\n}\n");
ed.set_cursor(1, 4);

// 查找替换
ed.set_search_text("main");
ed.set_replace_text("entry");
int hits = ed.find_all();     // 返回 1 并选中匹配
ed.replace_all();             // 全部替换

// 代码片段
ed.register_snippet("for", "for (int i = 0; i < N; ++$0) {}");
ed.set_cursor(3, 0);
// 在 Tab 键处理处调用：
ed.try_expand_snippet();

// 每帧
ed.handle_event(e);
ed.render(renderer);
std::string saved = ed.get_content();
```

示例未编译运行。

## 8 常见问题

**支持撤销、复制粘贴吗？**
不支持。handle_key_event 没有 Ctrl 组合键处理，剪贴板对接要靠外部（参见 [clipboard.md](../clipboard.md)）。

**换行符会保留吗？**
set_text 按 '\n' 分行并忽略 '\r'，get_content 拼回时行间统一用 '\n'。CRLF 文档会转成 LF。

**小地图能点击跳转吗？**
不能。draw_minimap 只做可视化，点击事件不区分小地图区域。

**查找为什么匹配到中文没问题、编辑却会乱？**
查找替换按 std::string 字节操作，与存储口径一致；编辑按单字节增删，会拆开多字节字符。
