# tooltip 开发手册（Window UI）

> 模块文件：include/UI/Window/control/model/tooltip.h（header-only，含 tooltip 与 tooltip_manager）
> 职责：独立悬浮气泡提示控件，悬浮静止延时后显示全文，鼠标移动即隐藏，并按窗口左右边界钳制避免被截断。
> 交叉链接：[../../core/ui_types.md](../../core/ui_types.md)、[label.md](label.md)、[../../../Widget/text_policy.md](../../../Widget/text_policy.md)、[../../../Terminal/control/tooltip.md](../../../Terminal/control/tooltip.md)、[../../../../../../tests/ui/test_window_tooltip.cpp](../../../../../../tests/ui/test_window_tooltip.cpp)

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
| ui::control::Tooltip | 独立可复用气泡控件，继承 control_base，纳入 control_type::tooltip 与工厂注册 |
| ui::control::TooltipManager | 整棵控件树共享一个气泡实例，按 Hover 事件自动选目标、计延时与渲染 |

气泡绘制全部经 ui_renderer 的 draw_rounded_rect / draw_text 抽象接口，不引入裸 GL 调用。

## 2 引入方式与依赖

```cpp
#include "UI/Window/control/model/tooltip.h"
```

依赖 ../base.h、../../core/text_metrics.h、../../core/font_manager.h、../../theme.h、../../../Widget/text_policy.h。header-only，属 mylib_ui_core 头文件集。

## 3 类型定义

| 项 | 值 | 说明 |
|---|---|---|
| control_type::tooltip | 控件类型枚举新增项 | 已在 scene.h 的 ensure_builtin_controls 注册工厂 |
| node_type::tooltip | HTML 语义标签 tooltip | compiler 将其映射到 control_type::tooltip |
| 默认 delay_ms_ | 450 | 静止 400–500ms 后显示 |
| 默认 padding_ | 6 | 气泡内边距（像素） |

## 4 API 参考

### 4.1 tooltip

| 方法 | 说明 |
|---|---|
| set_text / get_text | 气泡显示的完整文本 |
| set_delay_ms / get_delay_ms | 延时阈值（毫秒） |
| set_text_policy / get_text_policy | 通用策略（含默认延时与省略号） |
| set_window_bounds / get_window_bounds | 窗口边界，用于气泡钳制 |
| set_anchor / get_anchor | 锚点（通常为被悬浮控件的左下角） |
| set_padding / get_padding | 内边距 |
| set_hovered / is_hovered | 进入/离开悬浮态，进入时重置静止计时 |
| on_mouse_motion(int x, int y) | 鼠标移动即隐藏并重置计时 |
| update(float) / update_ms(int) | 推进静止计时，达到阈值后显示 |
| hide() | 立即隐藏并清计时 |
| is_shown() | 气泡当前是否显示 |
| get_bubble_rect() | 实际绘制矩形（已按窗口边界钳制） |
| render(ui_renderer*) override | 经抽象渲染器绘制圆角气泡与文本 |

### 4.2 tooltip_manager

| 方法 | 说明 |
|---|---|
| bubble() | 访问内部共享气泡 |
| set_window_bounds(const rect&) | 同步窗口边界 |
| set_external_hover(const rect&, const std::string&) | 注册非 control_base 宿主区域（如标题栏标题） |
| handle_event(ui_event&, const RootContainer&) | 处理 mouse_motion 与按键/滚轮隐藏 |
| update(float) / render(ui_renderer*) | 推进计时、最后叠加绘制 |

ui::scene 持有 m_tooltip_，经 get_tooltip_manager() 暴露；scene::on_resize / set_size 自动同步窗口边界，scene::handle_event 与 scene::update / render 自动驱动气泡。

## 5 行为详解

| 步骤 | 行为 |
|---|---|
| 悬浮目标判定 | 遍历控件树，命中且 get_tooltip_enabled() 为真的控件；其 effective_tooltip_text() 优先取显式 set_tooltip_text，否则仅当 is_text_truncated() 为真时返回全文 |
| 延时 | hovered_ 为真时累计 update_ms，达到 delay_ms_ 后 shown_=true |
| 移动即隐藏 | 任意 mouse_motion 调用 on_mouse_motion，立刻 shown_=false 且 elapsed_ms_=0，重新计时 |
| 边界钳制 | 气泡宽度按字体实测宽度加内边距，x 钳制在 [window.x, window.right - w]，y 先尝试锚点下方，空间不足时翻到上方，再钳制上下边界 |
| 可覆盖 | set_ellipsis_enabled(false) 关闭自动省略；set_ellipsis_text("..") 覆盖省略号；set_tooltip_enabled(false) 关闭气泡 |

已接入控件：label、button（按字体实测宽度截断）、window_titlebar、property_grid 标签列与只读值列；宿主可在任意控件上调用 set_text_policy 与 set_tooltip_text。

## 6 最小示例

```cpp
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/tooltip.h"
#include "UI/Window/core/mock_renderer.h"

int main() {
    ui::control::Tooltip tip;
    tip.set_text("完整全文");
    tip.set_window_bounds(ui::rect(0, 0, 200, 100));
    tip.set_anchor(ui::point(180, 20));
    tip.set_hovered(true);
    tip.update_ms(450);
    ui::mock_renderer renderer;
    tip.render(&renderer);
    return tip.is_shown() ? 0 : 1;
}
```

预期输出：无；气泡矩形被钳制在 200x100 窗口内。

## 7 验收测试

| 测试 | 覆盖 |
|---|---|
| [test_window_tooltip.cpp](../../../../../../tests/ui/test_window_tooltip.cpp) | ASCII/CJK 截断、省略号非表情、覆盖开关、450ms 延时、移动隐藏、左右钳制、scene 事件链与 HTML 映射 |

## 8 常见问题

**气泡为何不显示？** 检查控件是否超宽（is_text_truncated()）或显式设置了 set_tooltip_text，以及 get_tooltip_enabled() 是否为真；鼠标移动会重置计时，须静止达到阈值。

**如何避免气泡被窗口裁掉？** ui::scene 会自动同步窗口边界；独立使用 tooltip 时须调用 set_window_bounds。
