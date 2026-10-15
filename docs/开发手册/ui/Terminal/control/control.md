# control 开发手册

> 模块文件：`include/UI/Terminal/control/control.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：终端控件聚合入口，一次包含全部 15 个控件头文件；本文件不含任何类型或函数。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[widgets.md](./widgets.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

包含本文件等价于引入下列控件（按 `control.h` 中的包含顺序）：

| 头文件 | 手册 |
|---|---|
| `interactive_menu.h` | [interactive_menu.md](./interactive_menu.md) |
| `text_input.h` | [text_input.md](./text_input.md) |
| `spinner.h` | [spinner.md](./spinner.md) |
| `list_view.h` | [list_view.md](./list_view.md) |
| `tree_view_terminal.h` | [tree_view_terminal.md](./tree_view_terminal.md) |
| `widget.h` | [widget.md](./widget.md) |
| `widgets.h` | [widgets.md](./widgets.md) |
| `scroll_view.h` | [scroll_view.md](./scroll_view.md) |
| `container.h` | [container.md](./container.md) |
| `split_panel.h` | [split_panel.md](./split_panel.md) |
| `text_editor.h` | [text_editor.md](./text_editor.md) |
| `popup_menu.h` | [popup_menu.md](./popup_menu.md) |
| `code_renderer.h` | [code_renderer.md](./code_renderer.md) |
| `markdown_renderer.h` | [markdown_renderer.md](./markdown_renderer.md) |
| `console_output.h` | [console_output.md](./console_output.md) |
| `i18n_label.h` | [i18n_label.md](./i18n_label.md) |

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/control.h"
```

内部相对引入即上表 15 个同目录头文件，它们各自的依赖见对应手册。链接目标：`mylib_ui_terminal`（经 [canvas.md](../canvas.md) 依赖）。

## 3. 类型定义

无。本文件只有 `#pragma once` 与 15 条 `#include`。

## 4. API 参考

无。各控件 API 见对应手册。

## 5. 行为详解

聚合头没有独立行为。只需要个别控件时直接包含对应头文件，编译更快（与实现一致）。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/control.h"
#include <iostream>

int main() {
    ui::terminal::terminal_panel panel;
    std::cout << panel.show_border() << "\n";
    return 0;
}
```

预期输出：

```text
1
```

## 8. 常见问题

**聚合头会带来什么副作用？** 只是编译依赖变大。类型、命名空间与单独包含完全一致，没有宏或全局状态。
