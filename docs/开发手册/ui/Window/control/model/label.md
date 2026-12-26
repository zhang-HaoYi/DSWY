# label 开发手册

> 模块文件：`include/UI/Window/control/model/label.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：文本标签控件，支持对齐、自动省略号截断（默认 ASCII 三点 ...）、悬浮气泡全文、阴影、粗体/斜体/下划线与主题排版层级。
> 交叉链接：[README.md](../../README.md)、[button.md](./button.md)、[tooltip.md](./tooltip.md)、[../../core/style.md](../../core/style.md)、[../../../Widget/text_policy.md](../../../Widget/text_policy.md)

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
| `text_ellipsis` | `bool` | `true` | 超宽自动省略号截断（默认 ...） |
| `shadow_offset_x` / `shadow_offset_y` | `int` | `0` | 阴影偏移 |

排版方法：`set_typography_headline()`（20/700）、`set_typography_subtitle()`（16/600）、`set_typography_body()`（14/400）、`set_typography_caption()`（12/400），数值来自 `theme_typography` 默认值；`apply_label_theme()` 写入主题默认**文本色与边框色**（**不回填背景色**，见 §5.1）。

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
void set_text_policy(const ui::widget::TextPolicy&);  const ui::widget::TextPolicy& get_text_policy() const;
void set_ellipsis_enabled(bool);  void set_ellipsis_text(const std::string&);
void set_tooltip_text(const std::string&);  void set_tooltip_enabled(bool);  void set_tooltip_delay_ms(int);
bool is_text_truncated() const override;  std::string effective_tooltip_text() const;
void set_shadow_color(const color&);  void set_shadow_offset(int x, int y);
void render(ui_renderer*) override;
static control_base* create();                // new label()

// 只读 getter（label.h 公有；2026-11-29 修复轮补全此前 §4 未列的 17 个，
// get_text / get_style / get_font 上面已列，const 与非 const get_style 重载均在 label.h:105-106）
control_type get_type() const override;          color get_color() const;
color get_text_color() const override;           color get_background_color() const override;
color get_border_color() const override;         int  get_border_width() const override;
int  get_font_size() const;                      const std::string& get_font_family() const;
bool get_font_bold() const;                      bool get_font_italic() const;
bool get_font_underline() const;                 text_align_mode get_text_align() const;
bool get_word_wrap() const;                      bool get_text_ellipsis() const;
const std::string& get_tooltip_text() const;     bool get_tooltip_enabled() const;
int get_tooltip_delay_ms() const;                const std::string& get_ellipsis_text() const;
const color& get_shadow_color() const;           int  get_shadow_offset_x() const;
int  get_shadow_offset_y() const;
```

## 5. 行为详解

- `render` 先画圆角背景（背景 alpha 为 0 时跳过），再走内部 `draw_text` 完成字体实测宽度截断、对齐与阴影绘制。
- `word_wrap` 仅为存储字段，`draw_text` 不做自动换行（2026-12-25 实现口径修正）。
- `text_ellipsis` 默认 `true`，与基类 `text_policy_.ellipsis_enabled` 共同决定是否截断；旧文档「仅为存储字段、无截断」的描述已失效。
- 宽度按 `ui::text_metrics::text_width(font, s)` 逐 UTF-8 码点实测，默认追加 ASCII 三点 `...`（非表情），超宽文本 `is_text_truncated()` 为真时由 `tooltip_manager` 在悬浮静止 450ms 后显示全文气泡。
- 覆盖开关：`set_text_ellipsis(false)` 或 `set_ellipsis_enabled(false)` 关闭自动截断；`set_ellipsis_text("..")` 或 `set_text_policy` 覆盖省略号与延时；`set_tooltip_enabled(false)` 关闭气泡；`set_tooltip_text` 指定显式全文。
- 颜色便捷接口全部转发到 `style_`，与 `style_mixin` 的同名接口一致，可互换调用。
- `set_font(ui_font*)` 把字体注册进 `font_manager`（家族 + 字号），`get_font()` 用 `style_.get_effective_font()` 解析。

### 5.1 背景语义（T5 修复：库级白底缺陷）

**语义**：label 是**纯文本控件**。主题只负责文字色与边框色，**背景保持「未显式设置即透明」**，由所在面板/容器决定底色。

**修复前的问题**：`label_style::apply_label_theme()` 调用基类 `style::apply_theme_defaults()`，那里会把 alpha 为 0 的 `bg_color` 回填成 `theme.palette().surface`（不透明表面色）。而 `render()` 的判定顺序是「先算 `bg_explicit = bg_color.a > 0` → 再 `apply_label_theme()`」，于是：

| 帧 | `bg_color` 进入 render | 绘制行为 |
|---|---|---|
| 第 1 帧 | `transparent`（默认） | 不画背景 ✅ |
| 第 2 帧起 | 已被回填成不透明 `surface`（白） | **每帧画一块主题白底** ❌ |

暗色界面上表现就是「label 白底 + 浅字」，把底图/面板整片盖住。调用方此前只能逐个 label 手动 `set_background_color(与面板同色)` 规避。

**修复后**（`include/UI/Window/control/model/label.h`）：

```cpp
void apply_label_theme() {
    if (text_color.a == 0)   text_color   = theme_manager::get().palette().on_background;
    if (border_color.a == 0) border_color = theme_manager::get().palette().outline;
    // bg_color 不参与主题回填：transparent 保持 transparent
}
```

- **默认 label（未设背景）**：始终透明，不再出现白底。
- **显式 `set_background_color(c)`（alpha > 0）**：行为完全不变，仍画那块背景（含圆角）。
- **边框**：label 维持旧行为不画边框（本次只关掉背景回填，`draw_rect` 的边框参数仍传 `transparent()`）。

**对既有示例的影响**：`examples/Robot Control` 里 `five_zone_ui::mk_label()` 的显式暗底**保留不动**（视觉与既有截图基线一致，方案约束「不为让规避失效而改示例既有行为」）；该规避不再是必需，新增 label 可直接依赖透明默认值。

> ⚠️ 旧文档建议「需要透明时显式 `set_background_color(color::transparent())`」——修复后**不设即透明**，显式设 transparent 同样有效（等价写法）。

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

**默认 label 在暗色界面上会不会有白底？** 不会（T5 起）。`apply_label_theme()` 不再回填 `bg_color`，未显式设背景的 label 始终透明。详见 §5.1。

**显式设过的背景色会被主题覆盖吗？** 不会。`render()` 里 `bg_explicit = style_.bg_color.a > 0` 在 `apply_label_theme()` **之前**求值，显式非透明背景照原样绘制。
