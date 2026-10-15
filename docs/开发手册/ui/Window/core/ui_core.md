# ui_core 模块手册

> 模块文件：include/UI/Window/core/ui_core.h
> 职责：核心层统一入口，聚合核心接口头文件并提供版本号
> 交叉链接：[ui_types.md §3](ui_types.md)、[ui_event.md §3](ui_event.md)、[ui_renderer.md §3](ui_renderer.md)

ui_core.h 是 WindowUI 核心层的总入口头文件，本身不含类定义。它定义 NOMINMAX 宏、按固定顺序包含七个核心头文件，并声明版本常量与版本字符串函数。

> ⚠️ 使用前须知：text_metrics.h、animation.h、mock_renderer.h、event_converter.h 不在聚合范围内，需要各自单独包含；版本号是手工维护的常量，与任何构建产物或外部配置无关联。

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

ui_core.h 承担两个职责。第一，屏蔽 Windows 头文件的 min/max 宏污染：在包含任何核心头之前，若 NOMINMAX 未定义则定义它，使核心代码可以自由使用 std::min 与 std::max。第二，把核心层对外的公共面收敛为一个 include：ui_types、ui_event、ui_renderer、ui_device、ui_context、font_manager、style。此外声明版本三元组与 get_version_string()。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_core.h"
```

聚合包含的头文件及其作用：

| 头文件 | 提供内容 |
|--------|----------|
| ui_types.h | 基础枚举与 point/size/rect/color、ui_config |
| ui_event.h | 事件结构与工厂 |
| ui_renderer.h | 渲染器、字体、纹理抽象 |
| ui_device.h | 设备资源创建抽象 |
| ui_context.h | 窗口上下文抽象 |
| font_manager.h | 字体管理器单例 |
| style.h | 通用样式与样式表 |

不在聚合范围内的核心头：text_metrics.h（文本度量工具）、animation.h（补间动画）、mock_renderer.h（测试用渲染器）、event_converter.h（平台事件转换抽象）。使用它们时需单独 include。

标准库依赖来自被包含的头文件（string 等），本文件直接使用 std::string 与 std::to_string，自身不包含标准库头。

## 3 类型定义

无。本文件不定义任何类型。

## 4 API 参考

| 名称 | 说明 |
|------|------|
| `static constexpr int version_major` | 主版本号，当前为 2。 |
| `static constexpr int version_minor` | 次版本号，当前为 3。 |
| `static constexpr int version_patch` | 补丁号，当前为 0。 |
| `inline std::string get_version_string()` | 返回 "major.minor.patch" 形式的版本字符串，当前为 "2.3.0"。 |

## 5 行为详解

NOMINMAX 的定义带 `#ifndef` 保护，调用方预先定义该宏时不会重复定义，行为不变。该宏必须在包含 windows.h 之前生效才起作用，本头文件放在 include 列表最前正是为此。

三个版本常量是 static constexpr，每个翻译单元各持一份同值常量。get_version_string 每次调用重新拼接字符串，无缓存。

包含顺序固定为 types、event、renderer、device、context、font_manager、style。style.h 反向依赖 control/model/layout.h 与 utils/color.h、theme.h，因此包含 ui_core.h 会连带拉入这些头文件。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例打印版本号并确认核心头可用。示例未编译运行。

```cpp
#include "UI/Window/core/ui_core.h"
#include <iostream>

int main() {
    std::cout << ui::get_version_string() << "\n";  // 2.3.0

    ui::ui_config cfg;
    cfg.title = "demo";
    cfg.width = 1280;
    cfg.height = 720;
    return 0;
}
```

## 8 常见问题

**编译器报 std::min 与 min 宏冲突？** NOMINMAX 由本头文件定义，但它必须先于 windows.h 生效。若某个第三方头提前包含了 windows.h，请把 ui_core.h 移到该头之前，或在项目编译选项里全局定义 NOMINMAX。

**包含 ui_core.h 后找不到 text_metrics、animation？** 它们不在聚合列表里。按需追加 `#include "UI/Window/core/text_metrics.h"` 或 `#include "UI/Window/core/animation.h"`。

**版本号从哪里来？** 三个常量写死在 ui_core.h 中，与构建系统无关。发版时需要手动同步修改。
