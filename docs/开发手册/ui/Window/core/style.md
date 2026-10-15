# style 模块手册

> 模块文件：include/UI/Window/core/style.h
> 职责：定义控件通用样式结构与样式表，承载 CSS 式的主题化外观
> 交叉链接：[ui_types.md §4](ui_types.md)、[font_manager.md §4](font_manager.md)、[../../theme.md §4](../theme.md)

style.h 是 S13 阶段样式系统的基础。style 结构聚合颜色、边框、阴影、字体与内边距，button_style、label_style 等控件样式通过组合使用它；stylesheet 提供默认、按控件类型、按名称三套查找途径。

> ⚠️ 使用前须知：get_effective_font 忽略 font_family，永远返回 default 字体；apply_theme_defaults 只在颜色 alpha 为 0 时填充，着色后不随主题刷新；样式表按名称查询返回指针，未注册时是 nullptr 而不是默认样式。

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

外观属性如果散落在各控件的字段里，主题切换和统一改版都要逐控件改。style 把颜色三件套（背景、文字、边框）、边框宽度与圆角、阴影层级、外观变体、字体族与字号、内边距收进一个结构，并给出主题取色的静态入口。stylesheet 在其上做三级样式管理：全局默认、按 control_type、按字符串名。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/style.h"
```

依赖 font_manager.h、../control/model/layout.h（提供 layout_margin）、../utils/color.h、../theme.h 与 string。注意本文件位于 core 却引用 control 与 utils 层，包含它会拉高层级依赖。

## 3 类型定义

### 3.1 style_variant

| 取值 | 语义 |
|------|------|
| filled | 实心按钮/面板 |
| outlined | 描边按钮/面板 |
| text | 纯文字按钮 |
| elevated | 带阴影卡片 |
| subtle | 轻量，无边框无背景 |

### 3.2 style

| 字段 | 默认值 |
|------|--------|
| bg_color / text_color / border_color | 全部 color::transparent()，运行时按主题补 |
| border_width | 0 |
| border_radius | 4（默认小圆角） |
| elevation | 0（0 到 5，0 无阴影） |
| variant | style_variant::filled |
| font_family | "default" |
| font_size | 14 |
| padding | layout::layout_margin{8, 12, 8, 12} |

### 3.3 stylesheet

私有成员：default_style_、type_styles_（unordered_map<control_type, style>）、named_styles_（unordered_map<string, style>）。

## 4 API 参考

### 4.1 style 成员

| 函数 | 说明 |
|------|------|
| `ui_font* get_effective_font() const` | 取 font_manager 默认字体，字号为 font_size，忽略 font_family。 |
| `static color default_bg()` | 主题 palette 的 surface。 |
| `static color default_text()` | palette 的 on_surface。 |
| `static color default_border()` | palette 的 outline。 |
| `static color default_primary()` / `default_primary_text()` | palette 的 primary 与 on_primary。 |
| `void apply_theme_defaults()` | bg_color、text_color、border_color 中 alpha 为 0 的填为主题默认值。 |

### 4.2 stylesheet 成员

| 函数 | 说明 |
|------|------|
| `set_default_style(const style&)` / `get_default_style()` | 全局默认样式。 |
| `set_style(control_type, const style&)` | 按控件类型注册。 |
| `const style& get_style(control_type) const` | 查类型样式，未注册返回 default_style_ 引用。 |
| `set_style(const std::string&, const style&)` | 按名称注册。 |
| `const style* get_style(const std::string&) const` | 查名称样式，未注册返回 nullptr。 |
| `clear()` | 清空两张表并重置默认样式。 |
| `static stylesheet& instance()` | 全局单例。 |

## 5 行为详解

颜色的默认机制是透明即未设置。apply_theme_defaults 只看 alpha 是否为 0，填充后字段不再透明，主题切换后旧值保留。这与控件私有样式里的 apply_theme 缓存行为一致（例如 [../control/model/dropdown.md §5](../control/model/dropdown.md)）。

get_effective_font 的实现只有一行：font_manager::instance().get_default_font(font_size)。font_family 字段目前只存储不生效，指定 "Consolas" 之类不会改变实际字体。需要自定义字体时直接调用 font_manager::get_font。

三级查找的回退规则：get_style(control_type) 未注册时返回 default_style_ 的引用，调用方拿到的永远是有效对象；get_style(string) 返回指针，未注册时为 nullptr，调用方必须判空。clear() 把 default_style_ 重置为默认构造的 style（三色重新变透明）。

padding 的 layout_margin 构造参数顺序来自 layout.h 的定义（8, 12, 8, 12 对应上下左右或左上右下由该结构决定，见 [../control/model/layout.md §3](../control/model/layout.md)）。elevation 与 variant 的组合由各控件解释，style 本身不做校验。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例注册类型样式并应用于按钮外观。示例未编译运行。

```cpp
#include "UI/Window/core/style.h"

using namespace ui;

void setup_styles() {
    style button;
    button.variant = style_variant::outlined;
    button.border_width = 1;
    button.border_radius = 6;
    button.font_size = 14;
    button.apply_theme_defaults();

    auto& sheet = stylesheet::instance();
    sheet.set_default_style(button);

    style danger = button;
    danger.bg_color = color::from_hex(0xB3261E);
    danger.text_color = color::white();
    sheet.set_style("danger", danger);

    const style* d = sheet.get_style("danger");   // 可能为 nullptr，须判空
    ui_font* font = button.get_effective_font();
    (void)d; (void)font;
}
```

## 8 常见问题

**font_family 设置了为什么没生效？** get_effective_font 只用 font_size 取默认字体，忽略 font_family。要换字体请直接用 font_manager::get_font(family, size)。

**主题切换后样式颜色没跟着变？** apply_theme_defaults 只填 alpha 为 0 的字段，填过之后不再刷新。主题切换时需要重新构造 style 或手动赋色。

**get_style 该用哪个重载？** 按 control_type 查返回引用，总是有效；按名称查返回指针，未注册是 nullptr。两者语义不同，注意判空。

**style.h 为什么带出一堆 control 层头文件？** 它包含 control/model/layout.h 拿 layout_margin。布局层反向包含 style.h 时要警惕循环依赖，尽量只在一个方向包含。
