# text_policy 模块手册

> 适用范围：include/UI/Widget/text_policy.h（header-only）；Window 与 Terminal 双侧共用。
> 职责：通用省略号截断策略与悬浮气泡属性解析，保证统一 HTML 描述层下两侧控件属性对称。
> 交叉链接：[README.md](README.md)、[../Window/control/model/tooltip.md](../Window/control/model/tooltip.md)、[../Terminal/control/tooltip.md](../Terminal/control/tooltip.md)、[../../../../tests/ui/test_ui_tooltip_symmetry.cpp](../../../../tests/ui/test_ui_tooltip_symmetry.cpp)

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 最小示例](#6-最小示例)
- [7 验收测试](#7-验收测试)
- [8 常见问题](#8-常见问题)

## 1 模块定位

| 消费方 | 用法 |
|---|---|
| Window UI | 控件基类 ui::control::control_base 持有 TextPolicy；label/button/标题栏/属性网格按字体实测宽度截断 |
| Terminal UI | ui::terminal::terminal_widget 持有 TextPolicy；按终端显示宽度与 UTF-8 码点安全截断 |
| 声明式 HTML | compiler 与 terminal_html 调用同一属性解析函数 |

## 2 引入方式与依赖

```cpp
#include "UI/Widget/text_policy.h"
```

仅依赖标准库 <algorithm>、<map>、<optional>、<string>，header-only，无链接目标。

## 3 类型定义

### 3.1 常量

| 常量 | 值 | 说明 |
|---|---|---|
| kDefaultEllipsisText | "..." | ASCII 三点，非表情 |
| kDefaultTooltipDelayMs | 450 | 悬浮静止延时阈值（毫秒） |
| kAttrEllipsis | "ellipsis" | 自动省略号开关属性 |
| kAttrEllipsisText | "ellipsis-text" | 省略号文本覆盖属性 |
| kAttrTooltip | "tooltip" | 显式气泡全文属性 |
| kAttrTooltipEnabled | "tooltip-enabled" | 气泡开关属性 |
| kAttrTooltipDelay | "tooltip-delay" | 气泡延时属性 |

### 3.2 struct TextPolicy

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| ellipsis_enabled | bool | true | 关闭后不自动截断，保留全文 |
| ellipsis_text | std::string | "..." | 可覆盖为空串（仅截断不加省略号）或自定义文本 |
| tooltip_enabled | bool | true | 已截断文本悬浮时是否显示全文气泡 |
| tooltip_delay_ms | int | 450 | 静止延时阈值，负值按 0 处理 |

### 3.3 struct TextPolicyAttributes

| 字段 | 类型 | 说明 |
|---|---|---|
| policy | TextPolicy | 从属性表解析出的策略 |
| tooltip_text | std::optional<std::string> | 显式全文；缺省时截断控件用自身全文 |

## 4 API 参考

| 函数 | 说明 |
|---|---|
| parse_bool_value(const std::string&, bool) | 解析 true/1/yes 与 false/0/no，其余回退 |
| parse_int_value(const std::string&, int) | 整体为整数才解析，否则回退 |
| parse_text_policy_attributes(const map<string,string>&) | 解析双侧共用的五项属性 |
| utf8_codepoint_length(const char*, size_t) | 返回下一 UTF-8 码点字节数，非法续字节按 1 字节处理 |
| truncate_with_ellipsis(text, max_width, policy, width_of) | 按码点安全截断；width_of 由调用方提供像素或终端列宽 |
| is_text_truncated(text, max_width, policy, width_of) | 判断是否发生省略，用于触发全文气泡 |

## 5 行为详解

1. truncate_with_ellipsis 先判 width_of(text) <= max_width，未超宽则原样返回；ellipsis_enabled == false 时原样返回全文。
2. 超宽时预留 width_of(policy.ellipsis_text)，逐 UTF-8 码点累加宽度，保证结果宽度不超过 max_width；若省略号自身都放不下则返回空串。
3. 遍历按码点切分，不切坏多字节序列，CJK 与 ASCII 混排均可安全截断。
4. Window 侧 width_of 用 ui::text_metrics::text_width(font, s)；Terminal 侧用 ui::terminal::text_utils::string_width(s)。

## 6 最小示例

```cpp
#include "UI/Widget/text_policy.h"
#include <iostream>

int main() {
    ui::widget::TextPolicy policy;
    auto ascii_width = [](const std::string& s) { return static_cast<int>(s.size()); };
    std::cout << ui::widget::truncate_with_ellipsis("Hello World", 8, policy, ascii_width);
}
```

预期输出：Hello...（样例以单字节等宽示意；实际渲染按字体或终端列宽计算）。

## 7 验收测试

| 测试文件 | 覆盖 |
|---|---|
| [test_ui_tooltip_symmetry.cpp](../../../../tests/ui/test_ui_tooltip_symmetry.cpp) | 双侧默认策略一致、省略号非表情、同 HTML 属性解析结果一致 |
| [test_window_tooltip.cpp](../../../../tests/ui/test_window_tooltip.cpp) | 字体实测宽度、ASCII 与 CJK 截断、覆盖开关 |
| [test_terminal_tooltip.cpp](../../../../tests/ui/test_terminal_tooltip.cpp) | 显示宽度、UTF-8 安全、覆盖开关 |

## 8 常见问题

**为什么省略号默认不是 Unicode 省略号或表情？** 用户裁定要求 "..." 非表情，且可选覆盖；ASCII 三点在 SDL2/RHI 字体与终端字符格下都有稳定字形。

**关闭 ellipsis 后文本会怎样？** 控件保留全文绘制，不追加省略号，也不会由气泡机制自动弹出全文（除非显式设置 tooltip 文本）。
