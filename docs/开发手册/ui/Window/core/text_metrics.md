# text_metrics 模块手册

> 模块文件：include/UI/Window/core/text_metrics.h
> 职责：提供零状态的文本度量与换行工具，消除控件里的硬编码字符宽度
> 交叉链接：[ui_renderer.md §4](ui_renderer.md)、[font_manager.md §4](font_manager.md)、[../control/model/text_display.md §5](../control/model/text_display.md)

text_metrics 是纯静态工具类（头注释标注 P3-7）。它统一了字符宽度、文本宽度、行高、CJK 判定、UTF-8 解码和像素级自动换行，控件不再手写 size * 9 之类的估算。设计上零分配、降级安全，font 为空时返回近似值而不崩溃。

> ⚠️ 使用前须知：char_width 按单字节度量，UTF-8 多字节字符必须走 char_width_utf8；wrap_text 的断行点在空格或 CJK 字符之后，纯 ASCII 长单词会被强制截断；align_x 的对齐参数是 int（0/1/2），text_align::justify 没有实现。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

文本度量散落在各控件里会导致换行、截断、光标定位口径不一。text_metrics 集中四类能力：单字符与整串宽度（基于 ui_font::measure_text）、CJK 与 UTF-8 分类工具、像素级自动换行、行对齐偏移计算。markdown_renderer、text_display、text_editor 等需要排版的控件共用它。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/text_metrics.h"
```

依赖 ui_renderer.h（提供 ui_font 与 size）与 string、cstdint、vector、cstring。无状态，全部静态成员。

## 3 类型定义

无公开类型。私有辅助 fallback_char_width(int font_size) 返回 font_size * 3 / 5，作为无字体时的降级字符宽度。

## 4 API 参考

### 4.1 字符度量

| 函数 | 说明 |
|------|------|
| `static int char_width(ui_font*, char, int font_size = 16)` | 单字节字符宽度；测量失败或无字体时回退 fallback_char_width。 |
| `static int char_width_utf8(ui_font*, const char*, int font_size = 16)` | 单个 UTF-8 字符（可多字节）宽度，回退规则同上。 |

### 4.2 文本度量

| 函数 | 说明 |
|------|------|
| `static int text_width(ui_font*, const std::string&, int font_size = 16)` | 整串像素宽；空串返回 0；无字体或测量失败时按字节数乘 fallback 估算。 |
| `static int line_height(ui_font*)` | get_ascent() 减 get_descent() 加 4 像素行距；无字体返回 20。 |

### 4.3 字符分类

| 函数 | 说明 |
|------|------|
| `static bool is_cjk(uint32_t codepoint)` | 判定 CJK 统一表意（含扩展 A、兼容、扩展 B-F 区段）、全角 ASCII（U+FF01 到 U+FF60）、全角空格 U+3000、日文假名（U+3040 到 U+30FF）、韩文（U+AC00 到 U+D7AF）。 |
| `static uint32_t decode_utf8(const char*)` | 解码首码点，支持 1 到 4 字节序列，非法序列返回 0，不做合法性校验。 |
| `static bool is_cjk_utf8(const char*)` | decode_utf8 加 is_cjk 的组合。 |
| `static int utf8_char_len(const char*)` | 按首字节返回 1 到 4；非法首字节按 1 处理；空指针返回 0。 |

### 4.4 文本布局

| 函数 | 说明 |
|------|------|
| `static std::vector<std::string> wrap_text(ui_font*, const std::string&, int max_width, int font_size = 16)` | 按 max_width 像素换行，先按 '\n' 拆段，再逐段像素级断行。 |
| `static int align_x(ui_font*, const std::string&, int container_width, int font_size = 16, int align = 0)` | 返回行文本起始 x：0 左对齐返回 0，1 居中返回 (容器宽 - 行宽)/2，2 右对齐返回 容器宽 - 行宽，其他值按左对齐。 |

## 5 行为详解

char_width 把单字节字符放进 2 字节数组测宽，测量结果为 0 时回退。对 UTF-8 中文字符的首字节调用它会得到错误值，须用 char_width_utf8 或先解码。text_width 的降级路径按 text.size() 字节数估算，中文串会被显著高估（每字 3 字节）。

wrap_text 的流程：按 '\n' 切出段落，空段落生成空行（字符串结尾的 '\n' 会多产出一个空行）；每段内逐字符解码，用 measure_text 逐字符测宽累计。可断点是空格和 CJK 字符，断行位置在该字符之后；换行时若断点是空格则吃掉行首的续接空格。行宽超限且无断点时强制在当前字符前断行。段落重算剩余行宽用 text_width 整行测一次。

decode_utf8 只按首字节掩码取长度并拼接后续字节，遇到截断序列返回 0。它不校验过长编码（5 字节及以上返回 0），也不校验代理区。utf8_char_len 只看首字节，非法序列按 1 字节推进，保证循环不死。

is_cjk 覆盖的扩展 B-F 区段写作 U+20000 到 U+3FFFF 的整段，包含未分配码位，判宽偏宽但换行安全。全角标点、全角数字、半角片假名（U+FF61 到 U+FF9F）不在判定范围内，半角片假名会被当作可断行的普通字符。

line_height 的公式是 ascent 减 descent 加 4。descent 的符号约定由各字体后端定义，若实现把下降记为负值，结果会比行距更大，以具体后端的 get_descent 语义为准。

align_x 的 align 是普通 int，3（text_align::justify）落到 default 分支按左对齐处理。

## 6 旧版兼容接口

无。头注释说明本层的目标就是替代控件里散落的硬编码宽度。

## 7 完整示例

以下示例测量文本并按容器宽度换行居中。示例未编译运行。

```cpp
#include "UI/Window/core/text_metrics.h"
#include "UI/Window/core/font_manager.h"

void layout_paragraph(ui_font* font) {
    std::string para = "第一行文字\nASCII words wrap here";

    int w = text_metrics::text_width(font, para);
    int lh = text_metrics::line_height(font);
    (void)w; (void)lh;

    auto lines = text_metrics::wrap_text(font, para, 160);
    for (auto& line : lines) {
        int x = text_metrics::align_x(font, line, 160, 16, 1);
        (void)x;
    }

    bool wide = text_metrics::is_cjk(U'汉');      // true
    int len = text_metrics::utf8_char_len("汉");   // 3
    (void)wide; (void)len;
}
```

## 8 常见问题

**为什么中文宽度算成了 3 倍？** 用了 char_width 或无字体时的 text_width 降级路径，两者都按字节数计。中文走 char_width_utf8，或确保传入非空 font。

**wrap_text 为什么把长英文单词截断了？** 断点只认空格与 CJK 字符。没有空格的长串（URL、标识符）在超宽时按强制断行处理，这正是断行点缺失时的兜底行为。

**行高为什么比字号大很多？** line_height 是 ascent 减 descent 加 4，若字体实现把 descent 返回负值会叠加成加法。核对所用后端的 descent 符号约定。

**想要两端对齐（justify）？** align_x 不支持，参数 3 会按左对齐返回 0。需要 justify 得自己按行内字距分布实现。
