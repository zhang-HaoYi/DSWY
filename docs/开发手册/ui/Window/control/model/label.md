# label 开发手册

> 模块文件：`include/UI/Window/control/model/label.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：文本标签控件，支持对齐、换行、省略号、阴影、粗体/斜体/下划线与主题排版层级。
> 交叉链接：[README.md](../../README.md)、[button.md](./button.md)、[../../core/style.md](../../core/style.md)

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
| [i18n_label.md](./i18n_label.md) | 国际化标签 | 继承本类，渲染前替换翻译文本 |
| [text_display.md](./text_display.md) | 可滚动多行文本 | 需要滚动或多行编辑时用它 |

设计要点：样式在 `label_style`，主题排版层级（headline/subtitle/body/caption）直接取 `theme_typography` 的字号与字重；文字效果（阴影、斜体等）与颜色分开配置。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/label.h"
```

内部引入：`../base.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 enum class text_align_mode

| 枚举值 | 含义 |
|---|---|
| `left` | 左对齐（默认） |
| `center` | 居中 |
| `right` | 右对齐 |

### 3.2 struct label_style : public style

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shadow_color` | `color` | `transparent` | 阴影色（透明即无阴影） |
| `font_bold` / `font_italic` / `font_underline` | `bool` | `false` | 字形开关 |
| `text_align` | `text_align_mode` | `left` | 对齐 |
| `word_wrap` | `bool` | `false` | 自动换行 |
| `text_ellipsis` | `bool` | `false` | 超宽省略号 |
| `shadow_offset_x` / `shadow_offset_y` | `int` | `0` | 阴影偏移 |

排版方法：`set_typography_headline()`（20/700）、`set_typography_subtitle()`（16/600）、`set_typography_body()`（14/400）、`set_typography_caption()`（12/400），数值来自 `theme_typography` 默认值；`apply_label_theme()` 写入主题默认文本色。

## 4. API 参考

```cpp
void set_text(const std::string&) override;   const std::string& get_text() const override;
void set_style(const label_style&);           label_style& get_style();
void set_color(const color&);                 // text_color 便捷入口
void set_text_color / set_background_color / set_border_color / set_border_width(...);
void set_font_size(int);  void set_font(ui_font*);  ui_font* get_font() const;
void set_font_family(const std::string&);  void set_font_bold / set_font_italic / set_font_underline(bool);
void set_text_align(text_align_mode);
void set_word_wrap(bool);  void set_text_ellipsis(bool);
void set_shadow_color(const color&);  void set_shadow_offset(int x, int y);
void render(ui_renderer*) override;
static control_base* create();                // new label()
```

## 5. 行为详解

- `render` 先画圆角背景（背景/边框 alpha 为 0 时跳过），再走内部 `draw_text` 完成对齐、换行、省略与阴影绘制。
- 颜色便捷接口全部转发到 `style_`，与 `style_mixin` 的同名接口一致，可互换调用。
- `set_font(ui_font*)` 把字体注册进 `font_manager`（家族 + 字号），`get_font()` 用 `style_.get_effective_font()` 解析。

> ⚠️ 标签的背景默认值来自 `style` 基类。需要"背景完全透明、随主题"时显式 `set_background_color(color::transparent())`，渲染时按 alpha 判断跳过。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/label.h"

using namespace ui;
using namespace ui::control;

int main() {
    label lb;
    lb.set_bounds(rect(10, 10, 200, 24));
    lb.set_text("Hello, WindowUI");
    lb.set_text_align(text_align_mode::center);
    lb.get_style().set_typography_subtitle();
    lb.set_shadow_color(color(0, 0, 0, 128));
    lb.set_shadow_offset(1, 1);
    return 0;
}
```

预期输出：无（绘制结果在渲染帧中）。

> 示例未编译运行。

## 8. 常见问题

**`set_color` 和 `set_text_color` 有区别吗？** 没有，都写 `style_.text_color`，前者是便捷入口。
