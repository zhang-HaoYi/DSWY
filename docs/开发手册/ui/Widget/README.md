# Widget 分支开发手册

> 适用范围：My_lib/include/UI/Widget/ 下的后端无关控件描述与通用策略；本分支不含具体渲染实现。
> 交叉链接：[../Window/README.md](../Window/README.md)、[../Terminal/README.md](../Terminal/README.md)、[text_policy.md](text_policy.md)

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 公共约定](#3-公共约定)
- [4 最小开始](#4-最小开始)
- [5 分册索引](#5-分册索引)

## 1 这个分支是什么

Widget 分支承载 Window UI 与 Terminal UI 双侧共用的描述层与策略：统一控件树（widget_tree / widget_factory）与文本省略号及悬浮气泡策略（TextPolicy）。Window 侧与 Terminal 侧各自把同一份 HTML 描述翻译为本端控件，共用策略保证双侧属性对称。

## 2 文件清单与归属

| 头文件 | 手册 | 作用 |
|---|---|---|
| include/UI/Widget/widget_tree.h | 见 [../Terminal/html/terminal_html.md](../Terminal/html/terminal_html.md) | 统一控件树与 HTML 文本解析 |
| include/UI/Widget/widget_factory.h | 见 [../Terminal/html/terminal_html.md](../Terminal/html/terminal_html.md) | 构建结果类型与错误码 |
| include/UI/Widget/text_policy.h | [text_policy.md](text_policy.md) | 双侧对称的省略号、延时与悬浮气泡策略 |

## 3 公共约定

| 约定 | 说明 |
|---|---|
| 默认省略号 | ASCII 三点 "..."，不是表情 |
| 默认延时 | 450ms 静止后显示全文气泡，落在 400-500ms 建议区间 |
| 属性对称 | 双侧 HTML 共用 ellipsis / ellipsis-text / tooltip / tooltip-enabled / tooltip-delay |
| 命名空间 | ui::widget；参数与函数蛇形小写，常量 k 前缀 |

## 4 最小开始

```cpp
#include "UI/Widget/text_policy.h"

ui::widget::TextPolicy policy;
policy.ellipsis_text = "..";
policy.tooltip_delay_ms = 400;
```

预期输出：无（纯数据结构）。

## 5 分册索引

| 分册 | 对应头文件 | 说明 |
|---|---|---|
| [text_policy.md](text_policy.md) | include/UI/Widget/text_policy.h | 省略号截断、UTF-8 码点安全与属性解析 |
