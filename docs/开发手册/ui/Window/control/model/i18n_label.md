# i18n_label 开发手册

> 模块文件：`include/UI/Window/control/model/i18n_label.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：国际化文本控件，`i18n_label` 与 `i18n_button` 在渲染前把源文本翻成当前语言。
> 交叉链接：[README.md](../../README.md)、[label.md](./label.md)、[button.md](./button.md)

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

| 类 | 基类 | 差异 |
|---|---|---|
| `i18n_label` | [label.md](./label.md) | 渲染前刷新译文 |
| `i18n_button` | [button.md](./button.md) | 同上，按钮版 |

设计要点：保存中文源文本，`update_translation()` 调 `config/language.h` 的翻译接口把结果写回 `set_text`；翻译是按需刷新，不是实时查询。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/i18n_label.h"
```

内部引入：`label.h`（连带 `button.h` 可用）、`../../../../config/language.h`（翻译接口）。链接目标：无独立编译单元，但需要 config 语言模块参与链接。

## 3. 类型定义

两个类：`i18n_label`（`control_type::i18n_label`）与 `i18n_button`（`control_type::i18n_button`），都提供 `create()` 工厂方法。

## 4. API 参考

```cpp
void set_source_text(const std::string& chinese_text);  // 保存源文本并刷新译文
const std::string& get_source_text() const;
void update_translation();                               // 重新翻译并写回文本
void render(ui_renderer*) override;                      // 仅 i18n_label：渲染前刷新
```

两个类的这四个方法签名一致，行为一致。

## 5. 行为详解

- `set_source_text` 保存源文本并立即做一次翻译；`update_translation` 在语言切换后调用。
- `i18n_label::render` 在绘制前刷新译文，语言切换后无需手动调用；`i18n_button` 没有自动刷新路径，切语言后要显式 `update_translation()`。

> ⚠️ `i18n_button` 的按钮文字不会随语言自动刷新。切换语言的代码要遍历调用 `update_translation()`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/i18n_label.h"

using namespace ui;
using namespace ui::control;

int main() {
    i18n_label lb;
    lb.set_bounds(rect(10, 10, 200, 24));
    lb.set_source_text("确定");   // 源文本 + 立即翻译
    lb.update_translation();      // 切换语言后手动刷新
    return 0;
}
```

预期输出：无。

> 示例未编译运行。翻译结果取决于 `config/language.h` 的当前语言与词条表。

## 8. 常见问题

**`set_text` 还能用吗？** 能，它是基类接口，直接改显示文本。但下次 `update_translation()` 会用源文本的译文覆盖它。需要固定文本就别调 `update_translation`。
