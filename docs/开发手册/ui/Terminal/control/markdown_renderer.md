# markdown_renderer 开发手册

> 模块文件：`include/UI/Terminal/control/markdown_renderer.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：Markdown 只读渲染控件 `terminal_markdown_renderer`：标题、粗体、行内代码、代码块、引用、列表、滚动条。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[code_renderer.md](./code_renderer.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

---

## 1. 模块定位

`markdown_renderer.h` 提供只读 Markdown 渲染控件 `ui::terminal::terminal_markdown_renderer`，把 Markdown 文本解析为段落元素序列，再以终端字符画形式绘制：标题（H1～H3，H1 带下划装饰线）、粗体、行内代码、代码块、引用块、列表项、分隔线。支持键盘滚动与右缘滚动条。它继承 `terminal_widget`，可嵌入控件树。

解析是行级识别加渲染期内联扫描，不是完整 Markdown 语法实现。未支持的写法按普通文本显示。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/markdown_renderer.h>
```

命名空间：`ui::terminal`。

| 依赖 | 用途 |
|---|---|
| `widget.h` | 基类 `terminal_widget` |
| `../primitives.h` | 绘制辅助（经 `canvas` 间接使用） |
| `<vector>` `<string>` `<sstream>` `<algorithm>` | 段落存储、按行切分 |

构建归属：`mylib_UI`（INTERFACE 库）。基类行为见 `widget.md`。

## 3. 类型定义

### 3.1 `md_element_type`

```cpp
enum class md_element_type {
    text, heading, bold, italic, code_inline, code_block,
    list_item, blockquote, link, image, separator
};
```

解析器实际产出的只有 `heading`、`code_block`、`separator`、`blockquote`、`list_item`、`text` 六种。`bold`、`italic`、`code_inline`、`link`、`image` 在当前实现中不会出现在解析结果里，粗体与行内代码在渲染期于文本内处理，链接与图片没有专属逻辑。

### 3.2 `md_element`

| 字段 | 类型 | 说明 |
|---|---|---|
| `type` | `md_element_type` | 元素类型 |
| `content` | `std::string` | 内容（代码块含换行符） |
| `level` | `int` | 标题级别，解析器只产出 1～3 |
| `language` | `std::string` | 代码块的语言标注（``` 后的原文），渲染时不显示 |

## 4. API 参考

### 4.1 构造

```cpp
terminal_markdown_renderer();
explicit terminal_markdown_renderer(const rect& r);   // set_bounds(r)
```

### 4.2 内容与显示选项

| 签名 | 说明 |
|---|---|
| `void set_markdown(const std::string& md)` | 装入 Markdown 并立即解析 |
| `const std::string& markdown() const` | 返回原文 |
| `void set_wrap_width(int w)` / `int wrap_width() const` | 换行宽度，默认 60。当前实现不消费 |
| `void set_show_cursor(bool)` / `bool show_cursor() const` | 光标开关，默认关。当前实现不消费 |

### 4.3 滚动

| 签名 | 说明 |
|---|---|
| `void scroll_to_top()` | `scroll_y_ = 0` |
| `void scroll_to_bottom()` | `scroll_y_ = max_scroll()` |

### 4.4 覆写的虚函数

| 签名 | 说明 |
|---|---|
| `void update(int delta_ms) override` | 仅转发基类 |
| `void render(canvas& cvs) override` | 绘制段落与滚动条 |
| `bool handle_key(int key_code) override` | 键盘与鼠标折键滚动，见下表 |
| `bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override` | 滚轮滚动 3 行、move 驱动悬浮态（滚动条高亮） |
| `bool is_focusable() const override` | 恒返回 `true` |

`handle_key` 键位（字面常量，与键码表一致）：

| 键值 | 行为 | 返回 |
|---|---|---|
| `0x0100`（Up） | 上滚 3 行 | `true` |
| `0x0101`（Down） | 下滚 3 行 | `true` |
| `0x0107`（Page Up） | 上滚 10 行 | `true` |
| `0x0108`（Page Down） | 下滚 10 行 | `true` |
| `0x0105`（Home） | 到顶 | `true` |
| `0x0106`（End） | 到底 | `true` |
| `kMouseWheelUpKey` / `kMouseWheelDownKey` | 上 / 下滚 3 行（T10A） | `true` |
| 其他 | 无 | `false` |

控件禁用时一律返回 `false`。

## 5. 行为详解

### 5.1 行级解析

`parse_markdown()` 按行扫描，识别顺序从上到下：

1. 标题：`### `（3 级）、`## `（2 级）、`# `（1 级），最长前缀先匹配。`#` 后必须有空格，`#### ` 及以上按普通文本。
2. 代码块：行首三个反引号开启，行内其余内容作语言标注；后续行并入内容（每行补 `\n`），遇到下一个三反引号行结束；未闭合时吞到文末。
3. 分隔线：整行只含同一个字符（`-` 或 `*`）与空格，且该字符至少 3 个。`---`、`***`、`- - -` 都算。
4. 引用块：`> ` 开头。
5. 无序列表：`- ` 或 `* ` 开头。
6. 有序列表：首字符是数字且第二个字符是 `.`。内容取 `substr(2)`，前导空格保留。
7. 其余非空行按普通文本。空行直接丢弃。

> ⚠️ 空行不产生段落，相邻段落在版面上直接相接。需要段间距时自行插入分隔线或空文本行外的手段。

> ⚠️ 有序列表只认单个数字加点，`10. ` 开头的行是普通文本。列表没有嵌套层级，缩进行不缩进显示。

> ⚠️ 代码块的闭合行只要行首是三反引号即可，后面带内容也闭合。代码块内部无法转义三反引号。

### 5.2 段落高度

`calculate_paragraph_height()`：标题 H1 占 2 行（正文加装饰线），其余标题 1 行；代码块按行数（空块算 1 行）；引用块固定 3 行；其他 1 行。参数 `width` 不参与计算，即没有按宽度折行的高度估计。

### 5.3 渲染

`render()` 从 `b.y - scroll_y_` 起自上而下累加段落高度，只画与 bounds 有交叠的段落，最后记录 `total_height_`（所有段落高度之和），超过视口时画滚动条。

> ⚠️ 段落按行裁剪到 bounds 内（T5 修复）：交叠判定后逐行检查上下界，滚出上界的行与溢出下界的行一律跳过，不再画到控件之外；`canvas` 本身仍不裁剪，越界由本控件自行规避。

> ⚠️ 渲染不清 bounds 背景。段落没覆盖到的行保留画布旧内容。

各类段落画法：

- 标题：`pal.title` 色。H1 加粗并在下一行画 `─` 装饰线（`pal.accent`，长度取截断后标题的显示宽度，T5 起按列数而非字节数）；H2 加粗；H3 普通。
- 代码块：逐行经 `draw_text_bounded` 按 UTF-8 码点绘制（T5 修复，中文不再按字节碎裂），前景 `pal.accent`、背景 `pal.input_bg`；起始行加行数上限为 `bounds().height` 并在 bounds 下界截断。语言标注不显示。
- 引用块：左侧 3 行 `│`（`pal.accent`），文本画在第 2 行、右移 2 列，颜色 `pal.dim`。每个引用行独立占 3 行，连续引用不合并。
- 列表项：行首 `•`（`pal.accent`），文本右移 2 列，颜色 `pal.fg`。
- 分隔线：整行 `─`，颜色 `pal.dim`。
- 普通文本：走内联渲染。

> ✅ T5 已修复：普通文本与代码块改为 UTF-8 按码点绘制（经 `text_utils` 解码与截断，按显示宽度推进），中文等多字节文本与标题、引用、列表路径同样多字节安全。回归见 tests/ling_shu/test_lingshu_model_search.cpp 的 markdown 两用例。

### 5.4 内联格式

`render_inline_text()` 在普通文本内识别两种写法：

- `**text**`：加粗，颜色 `pal.fg`。
- `` `code` ``：行内代码，`pal.accent` 前景加 `pal.input_bg` 背景。

未配对的 `**` 或反引号按普通字符显示。单星号斜体、`[text](url)` 链接、图片语法都不解析，原样按字符绘制。标题行内也不做内联解析。

段内位置按显示宽度推进（T5 起 `x_offset` 用 `text_utils::string_width` 的列数推进，普通文本段先扫到下一个标记再整段 `draw_text_bounded`），多字节文本不再错位。

### 5.5 滚动条

总高超过视口时在最右列画滚动条：轨道 `│`（`pal.dim`），滑块 `█`（`pal.accent`）。滑块高度按 `视口高 / 总高` 比例（下限 1），位置按 `scroll_y_` 比例。内容总高在渲染时更新，滚动上限为 `total_height_ - bounds().height`（下限 0）。

> ⚠️ `scroll_to_bottom()` 依赖 `total_height_`，该值在首次 `render()` 之前是 0。构造后立刻调用 `scroll_to_bottom()` 等于没滚。先渲染一次再滚到底。

### 5.6 无实际效果的开关

`set_wrap_width()` 与 `set_show_cursor()` 只存取成员，渲染与解析都不读取。超宽行按宽度截断不换行，光标从不绘制。保留这两个接口是源码现状。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示内容装入、滚动键盘与显示开关。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/markdown_renderer.h>
#include <iostream>

int main() {
    using namespace ui::terminal;

    terminal_markdown_renderer r(rect{0, 0, 40, 12});
    r.set_markdown("# Title\n\nSome **bold** and `code`.\n\n---\n\n- item\n");

    std::cout << (r.markdown().find("# Title") == 0) << "\n";  // 1

    r.set_wrap_width(30);
    std::cout << (r.wrap_width() == 30) << "\n";               // 1
    r.set_show_cursor(true);
    std::cout << r.show_cursor() << "\n";                      // 1

    std::cout << r.handle_key(0x0100) << "\n";   // Up，返回 1
    std::cout << r.handle_key(0x0106) << "\n";   // End，返回 1
    std::cout << r.handle_key('x') << "\n";      // 未映射，返回 0
    return 0;
}
```

预期输出（未运行验证）：

```
1
1
1
1
1
0
```

## 8. 常见问题

**Q：中文显示成乱码怎么办？**

T5 起已修复：普通文本与代码块按 UTF-8 码点绘制，中文正常显示。若在更早版本遇到该问题，按版本升级即可。

**Q：`#### 四级标题` 没有标题样式？**

解析只认 1～3 级（`# `、`## `、`### `）。更高级别与 `#标题`（无空格）都是普通文本。

**Q：设了 `set_wrap_width` 还是不换行？**

该开关无消费方。文本按 `bounds().width` 截断，不折行。高度计算同样不考虑宽度。

**Q：滚动后上方的段落画到了控件外面？**

T5 起已修复：段落逐行裁剪到 bounds 内，滚出上界与溢出下界的行不再绘制。仍受版面宽度截断：超宽行按 bounds 宽度截断不折行（见 5.6）。

**Q：`scroll_to_bottom()` 没生效？**

`total_height_` 要等第一次 `render()` 才有值。先渲染再调用。

**Q：链接会渲染成可点击吗？**

不会。链接语法按普通字符逐字显示，没有解析与交互。

---

> 待确认清单：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，与本模块的交叉行为未核对。
> 2. `set_theme_override()` 的调用约定见 `widget.md`，其中裸指针生命周期限制同样适用。
> 3. 本手册示例未编译运行，输出按源码推导。