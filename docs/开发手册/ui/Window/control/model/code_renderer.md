# code_renderer 手册

> 模块文件：`include/UI/Window/control/model/code_renderer.h`（声明与实现同文件，全部内联）
> 职责：提供代码语法高亮控件 code_renderer，按语言（C++、JavaScript、Python）分词着色，另含 code_theme 主题与静态块渲染方法
> 交叉链接：[markdown_renderer.md §4](./markdown_renderer.md)、[base.md §4](../base.md)、[text_metrics.md §4](../../core/text_metrics.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

code_renderer 把一段代码文本按行分词并用不同颜色绘制，内置 C++、JavaScript、Python 三套关键字表与分词器，未知语言走通用分词。它有两个使用姿势：作为控件放进场景（set_code 后 render），或用静态的 render_block 画一块固定高度的代码区域（markdown_renderer 的代码块就是这么画的）。控件类型为 `control_type::code_renderer`，默认尺寸 600x400，不可获焦、不处理事件。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/code_renderer.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/font_manager.h`、`core/text_metrics.h`、`theme.h`。文字宽度用 text_metrics 逐 token 累加。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::code_theme`，代码配色：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| keyword_color | color | 0x569CD6 | 关键字 |
| string_color | color | 0xCE9178 | 字符串 |
| comment_color | color | 0x6A9955 | 注释 |
| number_color | color | 0xB5CEA8 | 数字 |
| preprocessor_color | color | 0x9B9B9B | 预处理指令 |
| operator_color | color | 0xD4D4D4 | 操作符 |
| bg_color | color | 0x1E1E1E | 背景 |
| text_color | color | 0xD4D4D4 | 普通文本 |
| line_number_color | color | 0x858585 | 行号 |
| border_color | color | 0x333333 | 边框 |
| border_radius | int | 8 | 圆角 |
| font_size | int | 14 | 字号 |
| line_height | int | 22 | 行高 |
| gutter_width | int | 50 | 行号栏宽 |
| font_family | std::string | "Consolas" | 字体名（渲染取全局 default 字体） |

上表默认值是 code_renderer 构造函数写入的；结构体本身颜色字段无初始化器，单独定义 code_theme 时要自己填或调 apply_theme（只补 bg、text、border、line_number 四个透明字段）。

`ui::control::code_token_type`：normal、keyword、string_literal、comment、number、preprocessor、operator_c、type_name、function_name。`ui::control::code_token`：type、start、length。`ui::control::language_registry`：keywords、types、builtins、preprocessors 四张词表。

## 4 API 参考

### class ui::control::code_renderer

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::code_renderer |
| 工厂 | `static control_base* create()` | 返回 new code_renderer |
| 构造 | `code_renderer()` | bounds_ 600x400，暗色主题，注册三语言 |
| 类型 | `control_type get_type() const override` | 返回 control_type::code_renderer |
| 设代码 | `void set_code(const std::string& code, const std::string& language = "")` | 立即按行解析 |
| 取代码 | `const std::string& get_code() const` / `const std::string& get_language() const` |  |
| 行号 | `void set_show_line_numbers(bool show)` | 默认 true |
| 字号 | `void set_font_size(int size)` | 写 theme_.font_size |
| 换行 | `void set_word_wrap(bool wrap)` | 见 ⚠️，渲染未实现 |
| 主题 | `void set_theme(const code_theme&)` / `const code_theme& get_theme() const` |  |
| 语言注册 | `void set_language_registry(const std::string& lang, const language_registry& reg)` | 覆盖或新增 |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 静态块渲染 | `static int render_block(ui_renderer*, const std::string& code, const std::string& language, const code_theme& theme, int x, int y, int max_width)` | 返回块高度 |
| 焦点 | `bool is_focusable() const override` | 恒 false |

## 5 行为详解

set_code 保存代码与语言名并 parse_lines（按 '\n' 切行、忽略 '\r'）。render 先 apply_theme 补透明色，然后画带边框圆角的背景、可选的行号栏底（比背景 darker 0.1），逐行绘制：行号右对齐在栏内，行内容按 tokenize_line 的 token 序列逐段着色绘制，x 按 text_metrics 宽度累加。

分词按 language_ 派发：cpp、c++、c 走 C++ 分词（复用 text_editor 的规则：// 注释、字符串与字符常量、# 预处理、数字、关键字）；js、javascript 走 JS 分词（含模板字符串）；py、python 走 Python 分词；其他语言走通用分词（字符串、数字、单词）。内置注册表在构造时填好，set_language_registry 可覆盖。语言匹配是大小写敏感的全等比较。

render_block 每次调用构造一个临时 code_renderer，set_code 解析、set_theme、打开行号，按行数算高度（行数 * line_height + font_size * 2）后渲染并返回高度加 font_size。它是 markdown_renderer 代码块的绘制入口。

> ⚠️ render 没有滚动与裁剪。行数超过 bounds 高度会画出控件外，长代码需要外部滚动容器。

> ⚠️ set_word_wrap 只写标志位，render 的绘制路径没有折行逻辑，长行会被截断在可视区外。

> ⚠️ 语言名区分大小写。"C++"、"Python" 这类写法不命中任何分支，走通用分词，关键字不会高亮。传小写全名或缩写（cpp、c++、c、js、javascript、py、python）。

> ⚠️ render_block 每次都新建临时对象并全量分词。文档里代码块多时，每帧调用的开销随代码总量线性增长，高频场景建议常驻 code_renderer 控件。

> ⚠️ code_theme 单独定义时颜色字段没有默认值，只有 border_radius、font_size、line_height、gutter_width、font_family 有。不 set_theme 就用 code_renderer 构造函数内置的暗色主题。

## 6 旧版兼容接口

render_block 是给 markdown_renderer 的静态入口，参数里显式传 theme 而不是用控件成员，属于无状态兼容路径。language_registry 的 types、builtins、preprocessors 三张表是预留位，分词器当前只查 keywords。

## 7 完整示例

```cpp
#include <UI/Window/control/model/code_renderer.h>

ui::control::code_renderer code;
code.set_position(20, 20);
code.set_size(640, 300);
code.set_code(
    "#include <iostream>\n"
    "int main() {\n"
    "    // hello\n"
    "    std::cout << \"hi\";\n"
    "}\n",
    "cpp");
code.set_show_line_numbers(true);
code.render(renderer);

// 或者画一块固定区域（返回高度）
ui::control::code_theme th;
ui::control::code_renderer::render_block(
    renderer, "print(1)", "python", some_theme, 20, 340, 640);
```

示例未编译运行。

## 8 常见问题

**为什么我的关键字没高亮？**
先确认 language 传的是小写的 cpp、js、py 等标识。大小写不匹配会走通用分词。

**能编辑代码吗？**
不能。code_renderer 是只读渲染，编辑用 text_editor。

**想换配色怎么办？**
构造完整 code_theme 后 set_theme。也可以用 set_language_registry 换词表，但颜色映射是固定的 token 类型到 theme 字段。
