# control 开发手册

> 模块文件：`include/UI/Window/control.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件系统统一入口头，聚合核心层、工具层与全部内置控件头文件。
> 交叉链接：[README.md](README.md)、[control/model.md](./control/model.md)、[scene.md](./scene.md)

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

本文件不含任何类型与函数，只做头文件聚合。按控件细分的职责与 API 见各控件手册；需要控件工厂、模型包装时看 [control/model.md](./control/model.md)。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control.h"
```

头文件内部相对引入：

```text
control.h
├── core/ui_core.h、utils/geometry.h、utils/color.h
├── control/base.h、control/model.h
├── control/model/button.h、label.h、i18n_label.h、popup.h、toolbar.h、
│      scroll_list.h、context_menu.h、panel.h、layout.h、checkbox.h、
│      progress_bar.h、slider.h、container.h、sidebar.h、
│      markdown_renderer.h、code_renderer.h、console_output.h、tree_view.h、
│      dock_system.h、dock_layout.h
└── 注释掉：control/model/image.h、control/model/dropdown.h
```

链接目标：无独立编译单元。控件实现全部内联在各头文件中。

## 3. 类型定义

无。本文件不定义类型。

## 4. API 参考

无。各控件 API 见对应手册：

| 能力 | 手册 |
|---|---|
| 控件基类与模型/工厂 | [control/base.md](./control/base.md)、[control/model.md](./control/model.md) |
| 基础控件 | [control/model/button.md](./control/model/button.md)、[label.md](./control/model/label.md)、[checkbox.md](./control/model/checkbox.md) 等 |
| 容器与布局 | [control/model/panel.md](./control/model/panel.md)、[container.md](./control/model/container.md)、[layout.md](./control/model/layout.md) |
| 文本类 | [control/text_input.md](./control/text_input.md)、[control/model/text_display.md](./control/model/text_display.md)、[text_editor.md](./control/model/text_editor.md) |
| 停靠系统 | [control/model/dock_system.md](./control/model/dock_system.md)、[dock_layout.md](./control/model/dock_layout.md) |

## 5. 行为详解

- `control.h` 引入的控件比 [scene.md](./scene.md) 的内置工厂注册多：`dock_system`、`dock_layout`、`layout` 只被 include，未注册进 `factory_registry`。
- `image.h` 与 `dropdown.h` 在本文件中被注释（源码注释："暂时移除，调试 namespace 问题"），但 [scene.md](./scene.h) 仍包含这两个头。只引入 `control.h` 时用不到这两个控件。

> ⚠️ 想用 `image` / `dropdown` 的代码不要依赖 `control.h`，直接 `#include "UI/Window/control/model/image.h"`（或 `dropdown.h`），并自行注册工厂。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control.h"

using namespace ui;

int main() {
    // 聚合头只负责引入，控件用法见各自手册
    control::button b;
    b.set_text("OK");
    return 0;
}
```

预期输出：无。

> 示例未编译运行。

## 8. 常见问题

**应该包含 `control.h` 还是单个控件头？** 单控件头编译更快、依赖更小；`control.h` 适合需要大量控件的实现文件。两者内容一致，无 ABI 差异。
