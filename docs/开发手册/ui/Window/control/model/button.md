# button 开发手册

> 模块文件：`include/UI/Window/control/model/button.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：按钮控件，支持 filled / outlined / text / elevated 变体、hover/按下动画、点击回调与主题化样式。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)、[../../core/style.md](../../core/style.md)、[label.md](./label.md)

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

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [label.md](./label.md) | 文本展示 | 共享 `style` 基类与字体管理方式 |
| [i18n_label.md](./i18n_label.md) | 国际化 | `i18n_button` 继承本类 |
| [../../core/style.md](../../core/style.md) | 样式基类 | `button_style` 继承 `style` |

设计要点：

1. 焦点接口已实现（`is_focusable` 为 `true`），可参与 Tab 焦点导航。
2. 样式集中在 `button_style`，特有颜色默认 `color::transparent()`，渲染时按变体从主题回填。
3. hover 进度与按下缩放是逐帧动画，由 `update_animation()` 推进。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/button.h"
```

内部引入：`../base.h`、`layout.h`（`layout_margin`）、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`message/print.hpp`、`<functional>`、`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct button_style : public style

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `normal_bg` | `color` | `transparent` | 常态背景，默认取 `theme.palette.primary` |
| `hover_bg` | `color` | `transparent` | 悬停背景，默认 primary 变亮 |
| `press_bg` | `color` | `transparent` | 按下背景，默认 primary 变暗 |

`apply_button_theme()` 按 `style::variant` 回填（与实现一致）：

| 变体 | normal / hover / press | 文本色 | 边框 | 圆角 |
|---|---|---|---|---|
| `filled` | `primary` / `primary.lighter()` / `primary.darker()` | `on_primary` | 宽度 0 | `border_radius_sm` |
| `outlined` | 透明 / `surface_variant` / `primary_container` | `primary` | `outline`，宽度不足 1 时置 1 | `border_radius_sm` |
| `text` | 透明 / `primary_container` / `primary.darker()` | `primary` | 宽度 0 | 0 |
| 其他 | 转 `style::apply_theme_defaults()` | | | |

## 4. API 参考

```cpp
static control_base* create();
void set_text(const std::string&) override;   const std::string& get_text() const override;
using click_handler = std::function<void()>;
void on_click(click_handler handler);
void do_click();
void set_style(const button_style&);          button_style& get_style();
void set_colors(const color& normal_bg, const color& hover_bg, const color& press_bg,
                const color& text_color = color::white());
void set_normal_bg / set_hover_bg / set_press_bg(const color&);
void set_background_color(const color&) override;  // 映射到 normal_bg
void set_text_color(const color&) override;
void set_border_width / set_border_color / set_border_radius(...);
void set_font_family / set_font_size / set_font / get_font();
void set_padding(const layout::layout_margin&);
void set_padding(int left, int top, int right, int bottom);
bool is_focusable() const;  void set_focused(bool);  bool is_focused() const;
void render(ui_renderer*) override;
bool on_mouse_down / on_mouse_up / on_mouse_enter / on_mouse_leave(...) override;
static constexpr control_type get_static_type();  // control_type::button
```

| 方法 | 行为 |
|---|---|
| `on_click(handler)` | 保存点击回调 |
| `do_click()` | `enabled_` 为真且回调存在时触发回调 |
| `set_colors` | 一次写入三种背景色与文本色 |

## 5. 行为详解

渲染流程（与实现一致）：① 不可见或 renderer 为空返回；② `apply_button_theme()` 回填主题；③ `update_animation()` 推进动画；④ 按 `state_` 选背景（`pressed`→`press_bg`，`hovered`→`hover_bg`，其余→`normal_bg`）；⑤ 按 `press_scale_` 居中缩放绘制矩形；⑥ `elevated` 变体先画阴影（`theme.palette.shadow`）；⑦ 背景 alpha > 0 画圆角背景（带边框），否则有边框时只画边框；⑧ 文本非空时画居中文本。

点击判定：`on_mouse_down` 记录按下；`on_mouse_up` 只有处于按下状态才处理，抬起点仍在控件内触发 `do_click()`，状态置 `hovered`，否则置 `normal`；该事件被消费（返回 `true`）。

> ⚠️ 回调注册接口是 `on_click(handler)`。`include/UI/Window/README.md` 里的 `set_on_click` 是过时写法，源码中不存在。

> ⚠️ `set_background_color` 只改 `normal_bg`，不改 hover/press。三态一起换用 `set_colors`。

## 6. 旧版兼容接口

无废弃接口。`set_font(ui_font*)` 把字体注册进 `font_manager`（家族名 + 字号），属于兼容入口而非旧 API。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/button.h"
#include <iostream>

using namespace ui;
using namespace ui::control;

int main() {
    button btn;
    btn.set_position(20, 20);
    btn.set_size(140, 40);
    btn.set_text("OK");
    btn.get_style().variant = style_variant::outlined;  // 见 core/style.md
    btn.on_click([]() { std::cout << "clicked\n"; });

    btn.do_click();      // 输出 clicked
    btn.set_focused(true);
    std::cout << btn.is_focused() << "\n";   // 1
    return 0;
}
```

预期输出：

```text
clicked
1
```

> 示例未编译运行。

## 8. 常见问题

**`do_click` 和鼠标点击一样吗？** 触发回调的部分一样（都要 `enabled_`），但不模拟按下动画与状态切换。程序内触发用 `do_click()`。

**想让按钮文字换字体？** `set_font_family` + `set_font_size`（走 `font_manager`），或 `set_font(ui_font*)` 注册自定义字体后再用家族名取。
