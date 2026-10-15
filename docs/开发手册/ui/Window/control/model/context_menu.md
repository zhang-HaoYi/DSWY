# context_menu 手册

> 模块文件：`include/UI/Window/control/model/context_menu.h`（声明与实现同文件，全部内联）
> 职责：提供右键弹出菜单 context_menu，支持菜单项、分隔条、快捷键文本、滚轮翻页与键盘导航
> 交叉链接：[base.md §4](../base.md)、[theme.md §4](../../theme.md)、[text_metrics.md §4](../../core/text_metrics.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

context_menu 是一个自身管理显隐的浮层菜单。show_at 把它定位到指定坐标并显示，hide 收起。菜单支持普通项、分隔条、右侧快捷键文本、超出可见数时的滚轮翻页，以及 Esc、上下键、Enter 的键盘操作。控件类型为 `control_type::context_menu`，构造时 visible_ 为 false。实现全部在头文件内。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/context_menu.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`core/text_metrics.h`、`theme.h`。文字宽度用 text_metrics::text_width 估算，快捷键右对齐排版依赖它。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::menu_item`，菜单单项：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 项文字 |
| callback | std::function<void()> | 空 | 点击或 Enter 触发 |
| text_color | color | transparent | alpha 大于 0 时优先，否则取主题 on_surface |
| icon_color | color | transparent | 需同时满足 icon_id 大于等于 0 才画 |
| icon_id | int | -1 | 图标占位编号，渲染只画色块 |
| user_param | int | 0 | 用户数据，控件不解释 |
| enabled | bool | true | false 的项不触发回调且文字变灰 |
| is_separator | bool | false | 分隔条，画横线 |
| shortcut | std::string | 空 | 快捷键文本，右对齐显示 |

## 4 API 参考

### class ui::control::context_menu

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::context_menu |
| 工厂 | `static control_base* create()` | 返回 new context_menu |
| 构造 | `context_menu()` | visible_ 为 false，bounds_ 为 rect(0, 0, 200, 0) |
| 类型 | `control_type get_type() const override` | 返回 control_type::context_menu |
| 添加项 | `void add_item(const menu_item& item)` | 完整配置入口 |
| 快捷添加 | `void add_item(const std::string& text, std::function<void()> callback, const std::string& shortcut = "")` | 文本 + 回调 + 快捷键 |
| 别名 | `void add_action(const std::string& text, std::function<void()> callback, const std::string& shortcut = "")` | 快捷添加的别名 |
| 添加分隔条 | `void add_separator()` | is_separator 为 true 的项 |
| 清空 | `void clear_items()` | 同时复位滚动 |
| 显示 | `void show_at(int x, int y)` | 记录锚点并 visible_ 置 true |
| 隐藏 | `void hide()` | visible_ 置 false 且滚动归零 |
| 可见性 | `bool is_visible() const` | 返回 visible_ |
| 设可见项数 | `void set_max_visible_items(int count)` | 默认 10 |
| 设窗口边界 | `void set_window_bounds(int width, int height)` | 用于贴边定位，默认 800x600 |
| 渲染 | `void render(ui_renderer* renderer) override` | 菜单 + 滚动条 |
| 事件 | `bool handle_event(ui_event& e) override` | 见行为详解 |
| 设字体 | `void set_font(ui_font* font)` | 注册为全局 default 字体 |
| 取字体 | `ui_font* get_font() const` | 取全局 default 字体 |

## 5 行为详解

每次添加项或分隔条后 update_size 重算尺寸：宽度取所有项的 text 宽加 20（带 shortcut 时再加 shortcut 宽加 20），下限 150 像素；高度取 min(项数, max_visible_items) * 26 + 4。show_at 保存锚点，渲染时 update_position 把菜单夹在窗口内，四周至少留 4 像素，超出右边或下边时把菜单拉回窗口内侧。

渲染时先画圆角 4 像素的 surface 背景与 outline 描边，再逐项绘制。分隔条画一条左右各留 8 像素的横线。普通项在 hover 且 enabled 时画 surface_variant 圆角高亮；icon_id 大于等于 0 且 icon_color 非透明时画 14x14 色块；主文字在启用时取 text_color 或 on_surface，禁用时取 on_surface_variant；shortcut 用 on_surface_variant 右对齐画出。项数超过 max_visible_items 时在右缘画 4 像素宽滚动条。

事件处理只在 visible_ 为 true 时进行。滚轮按 wheel_y 移动整项滚动，clamp 到 [0, 项数-max_visible_items]，返回 true。移动更新 hovered_index_，返回 true。鼠标按下时，坐标在菜单外直接 hide 并返回 true；坐标在菜单内命中项时，若该项非分隔条、enabled 且 callback 非空则执行回调，随后 hide，返回 true。键盘事件中 Esc 关闭菜单，上下键在跳过分隔条与禁用项后移动 hovered_index_ 并滚动到可见区，Enter 触发 hovered 项的回调并关闭。函数末尾固定 return true。

> ⚠️ visible_ 为 true 时 handle_event 对几乎所有事件都返回 true，包括不相关的按键与菜单外的点击。浮层显示期间会阻塞其他控件的事件，收起前不要把它挂在长生命周期的场景根上。

> ⚠️ navigate_up 与 navigate_down 只单向搜索。起点会绕到另一端，但如果该方向上没有可用项，函数不回退也不环绕到反方向，hovered_index_ 保持不变。

> ⚠️ 成员 item_rects_ 只在 clear_items 清空，update_size 与事件命中都不使用它。命中判定走 get_item_at_position，按滚动偏移即时换算。

## 6 旧版兼容接口

add_action 是快捷添加 add_item(text, callback, shortcut) 的别名，保留给旧调用点。set_font/get_font 沿用全局 "default" 字体的旧约定。

## 7 完整示例

```cpp
#include <UI/Window/control/model/context_menu.h>

ui::control::context_menu menu;
menu.set_window_bounds(1280, 800);
menu.add_item("Copy", [] { /* 复制 */ }, "Ctrl+C");
menu.add_item("Paste", [] { /* 粘贴 */ }, "Ctrl+V");
menu.add_separator();
menu.add_action("Quit", [] { /* 退出 */ });

// 右键按下时弹出
menu.show_at(mouse_x, mouse_y);
menu.render(renderer);

// 可见期间把事件交给它
if (menu.is_visible()) {
    menu.handle_event(e);
}
```

示例未编译运行。

## 8 常见问题

**菜单尺寸需要手工设置吗？**
不需要。每次 add_item 或 add_separator 都会按文字宽度重算 bounds，宽度下限 150 像素。

**为什么菜单挡住了别的控件？**
handle_event 在可见时对几乎所有事件返回 true。用 is_visible 判断后再转发，或在不需要时及时 hide。

**快捷键会真的响应 Ctrl+C 吗？**
不会。shortcut 只是右对齐显示的提示文本，不做按键匹配。
