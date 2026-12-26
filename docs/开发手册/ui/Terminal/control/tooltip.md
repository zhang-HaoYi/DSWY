# tooltip 开发手册（Terminal UI）

> 模块文件：include/UI/Terminal/control/tooltip.h（header-only，含 tooltip 与 tooltip_manager）
> 职责：独立悬浮气泡提示控件，与 Window UI 对称：悬浮静止延时后显示全文，鼠标移动即隐藏，按窗口左右/上下边界钳制。
> 交叉链接：[widget.md](widget.md)、[widgets.md](widgets.md)、[../../Widget/text_policy.md](../../Widget/text_policy.md)、[../../Window/control/model/tooltip.md](../../Window/control/model/tooltip.md)、[../../../../../tests/ui/test_terminal_tooltip.cpp](../../../../../tests/ui/test_terminal_tooltip.cpp)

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

| 类 | 职责 |
|---|---|
| ui::terminal::Tooltip | 独立可复用气泡控件，继承 terminal_widget，渲染到字符格画布 |
| ui::terminal::TooltipManager | 整棵终端控件树共享一个气泡，按 Hover 事件自动选目标与计时 |

terminal_html::terminal_document 持有 tooltip_manager，handle_mouse / update / render 驱动整条悬浮链路。

## 2 引入方式与依赖

```cpp
#include "UI/Terminal/control/tooltip.h"
```

依赖 widget.h、../text_utils.h、../../Widget/text_policy.h。header-only，属 mylib_UI。

## 3 类型定义

| 项 | 值 | 说明 |
|---|---|---|
| HTML 标签 | tooltip | terminal_html 映射为 ui::terminal::Tooltip |
| 默认 delay_ms_ | 450 | 静止 400–500ms 后显示 |
| 默认 padding_ | 1 | 字符格边框内边距（气泡高度 3 行） |
| 气泡边框 | border_style::rounded | 取 palette().border / palette().bg |

## 4 API 参考

### 4.1 tooltip

| 方法 | 说明 |
|---|---|
| set_text / get_text | 气泡显示的完整文本 |
| set_delay_ms / get_delay_ms | 延时阈值（毫秒） |
| set_text_policy / get_text_policy | 双侧通用策略 |
| set_window_bounds / get_window_bounds | 窗口字符格矩形，用于边界钳制 |
| set_anchor / get_anchor | 锚点（通常为被悬浮控件左下角） |
| set_padding / get_padding | 内边距（字符格） |
| set_hovered / is_hovered | 悬浮态切换与计时重置 |
| on_mouse_motion(int x, int y) | 鼠标移动即隐藏并重置计时 |
| update(int delta_ms) | 推进静止计时 |
| hide() / is_shown() | 立即隐藏 / 当前显示状态 |
| get_bubble_rect() | 已按窗口边界钳制的气泡矩形 |
| render(canvas&) override | 画边框与全文文本（UTF-8 安全） |
| handle_mouse(const terminal_mouse_event&, const rect&) override | 移动事件驱动隐藏 |

### 4.2 tooltip_manager 与 terminal_document

| 方法 | 说明 |
|---|---|
| tooltip_manager::handle_mouse(mouse, root) | 查找悬浮目标并设置气泡文本/延时/锚点 |
| tooltip_manager::update(int) / render(canvas&) | 推进计时与叠加绘制 |
| terminal_document::set_window_bounds(int w, int h) | 设置窗口边界（build_document 自动调用） |
| terminal_document::handle_mouse(const terminal_mouse_event&) | 鼠标事件入口，驱动悬浮态与气泡 |

## 5 行为详解

1. 终端显示宽度按 text_utils::char_width 计算，截断走 text_utils::truncate_utf8_with_ellipsis（默认 "..."，UTF-8 安全不切坏多字节）。
2. 气泡在 window_bounds 内左右钳制：x 限制在 [left, right - width + 1]；下方空间不足时翻到锚点上方，再钳制上下边界。
3. 任意 move 事件调用 on_mouse_motion 立刻隐藏并重新计时；press/wheel 等事件调用 hide()。
4. 已接入控件：terminal_label、terminal_button、terminal_checkbox、terminal_dropdown、terminal_status_bar、terminal_list_view、terminal_tree_view 等；所有控件均可经 set_text_policy / set_tooltip_text 覆盖。
5. HTML 属性与 Window 侧同名同义：ellipsis、ellipsis-text、tooltip、tooltip-enabled、tooltip-delay；tooltip 节点另支持 window-width/window-height 与 tooltip-delay。

## 6 最小示例

```cpp
#include "UI/Terminal/control/tooltip.h"
#include "UI/Terminal/canvas.h"

int main() {
    ui::terminal::canvas cvs(30, 10);
    ui::terminal::Tooltip tip;
    tip.set_text("完整全文");
    tip.set_window_bounds(ui::terminal::rect{0, 0, 20, 6});
    tip.set_anchor(ui::terminal::point{18, 2});
    tip.set_hovered(true);
    tip.update(450);
    tip.render(cvs);
    return tip.is_shown() ? 0 : 1;
}
```

预期输出：无；气泡矩形被钳制在 20x6 字符格窗口内。

## 7 验收测试

| 测试 | 覆盖 |
|---|---|
| [test_terminal_tooltip.cpp](../../../../../tests/ui/test_terminal_tooltip.cpp) | ASCII/CJK 截断、省略号非表情、覆盖开关、450ms 延时、移动隐藏、左右钳制、HTML 标签与 Hover 链路 |

## 8 常见问题

**气泡在窗口右边缘会被截断吗？** 不会，get_bubble_rect() 按 window_bounds 左右钳制；使用 terminal_document 时窗口边界由根 width/height 自动设置。

**与 Window 侧属性是否一致？** 一致，双侧共用 include/UI/Widget/text_policy.h 的属性解析，见 [text_policy.md](../../Widget/text_policy.md)。
