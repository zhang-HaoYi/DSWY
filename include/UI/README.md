# UI 模块

跨平台用户界面框架，提供终端 UI 和窗口 UI 两种界面解决方案，满足不同场景的交互需求。

## 模块概述

UI 模块是统一的用户界面抽象层，包含两个独立的子模块：

| 子模块 | 说明 |
|--------|------|
| [Terminal 模块](./Terminal/README.md) | 基于画布的终端 UI 库，支持双缓冲渲染、多颜色模式、交互控件 |
| [Window 模块](./Window/README.md) | 跨平台窗口 UI 框架，支持多种渲染后端（SDL2、OpenGL、Vulkan） |

### 设计理念

- **场景适配**：终端 UI 适用于 CLI 工具、服务器环境；窗口 UI 适用于桌面应用
- **统一抽象**：两个子模块独立设计，各自提供完整的 UI 解决方案
- **跨平台支持**：均支持 Windows / Linux / macOS

## 子模块功能对比

| 特性 | Terminal | Window |
|------|----------|--------|
| 渲染方式 | 终端字符绘制 | 图形渲染（SDL2/OpenGL） |
| 鼠标支持 | 不支持 | 完整支持 |
| 依赖复杂度 | 轻量 | 需要图形库 |
| 适用场景 | CLI 工具、服务器 | 桌面应用、游戏 UI |
| 国际化 | 内置支持 | 控件级支持 |

## 目录结构

```
UI/
├── Terminal/                 # 终端 UI 模块
│   ├── control/             # 交互控件（菜单、输入框）
│   ├── canvas.h             # 画布核心
│   ├── color.h              # 颜色系统
│   ├── primitives.h         # 图形绘制原语
│   └── ...
├── Window/                   # 窗口 UI 模块
│   ├── backend/             # 渲染后端（SDL2、RHI）
│   ├── control/             # 控件系统（按钮、标签、面板）
│   ├── core/                # 核心组件（上下文、渲染器、事件）
│   └── ...
└── README.md                # 本文档
```

## 快速开始

### 终端 UI 示例

```cpp
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/control/control.h"

int main() {
    // 初始化终端 UI
    ui::terminal::terminal_config config;
    config.enable_utf8 = true;
    config.enable_ansi_colors = true;
    ui::terminal::initialize(config);

    // 创建交互菜单
    ui::interactive_menu menu;
    menu.set_title("主菜单");
    menu.add_item({1, "新建文件", "创建新文件"});
    menu.add_item({2, "退出程序", "退出"});

    auto result = menu.run();
    if (result.action == ui::menu_action::selected && result.selected_id == 1) {
        // 处理新建文件
    }

    ui::terminal::shutdown();
    return 0;
}
```

### 窗口 UI 示例

```cpp
#include "UI/Window/core/ui_core.h"
#include "UI/Window/backend/sdl2/sdl2_backend.h"

int main() {
    // 配置窗口
    ui::ui_config config;
    config.title = "WindowUI 示例";
    config.width = 1024;
    config.height = 768;

    // 创建 SDL2 后端上下文
    auto context = ui::create_sdl2_context();
    if (!context->initialize(config)) {
        return -1;
    }

    // 主循环
    while (!context->should_close()) {
        context->process_events();
        context->begin_frame();

        // 渲染 UI 控件...

        context->end_frame();
        context->present();
    }

    context->shutdown();
    return 0;
}
```

## 依赖关系

```
┌─────────────────────────────────────────────────────────┐
│                       UI 模块                            │
├───────────────────────┬─────────────────────────────────┤
│      Terminal         │           Window                │
├───────────────────────┼─────────────────────────────────┤
│  message/print.hpp    │  SDL2 (SDL2 后端)               │
│  message/ansi.hpp     │  RHI (OpenGL/Vulkan 后端)       │
│  message/console.hpp  │  FreeType (字体渲染)            │
│  config/language.h    │                                 │
└───────────────────────┴─────────────────────────────────┘
```

### Terminal 模块依赖

| 依赖 | 用途 |
|------|------|
| `message/print.hpp` | 日志输出 |
| `message/ansi.hpp` | ANSI 转义序列 |
| `message/console.hpp` | 控制台操作 |
| `config/language.h` | 国际化支持（可选） |

### Window 模块依赖

| 依赖 | 用途 | 必需 |
|------|------|------|
| SDL2 | SDL2 后端窗口与渲染 | SDL2 后端必需 |
| RHI | 渲染硬件接口抽象 | RHI 后端必需 |
| FreeType | 字体渲染 | 可选 |

## 选择指南

### 使用 Terminal 模块当：

- 开发 CLI 工具或命令行程序
- 需要在服务器环境（无图形界面）运行
- 追求轻量级、低依赖
- 需要简单的文本交互界面

### 使用 Window 模块当：

- 开发桌面应用程序
- 需要鼠标交互和复杂 UI
- 需要图形渲染能力
- 构建游戏或多媒体应用

## 详细文档

- [Terminal 模块文档](./Terminal/README.md) - 终端 UI 详细使用指南
- [Window 模块文档](./Window/README.md) - 窗口 UI 详细使用指南
