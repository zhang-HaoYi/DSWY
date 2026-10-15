# i18n_label 开发手册

> 模块文件：`include/UI/Terminal/control/i18n_label.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：国际化标签 `terminal_i18n_label`，在直接文本与多语言键值文本之间切换，按当前语言渲染。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[widgets.md](./widgets.md)、[../../i18n.md](../../i18n.md)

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
| [widgets.md](./widgets.md) 的 `terminal_label` | 静态文本标签 | 本控件多了语言查表 |
| [../../i18n.md](../../i18n.md) | 全局翻译入口 `tr()` | 本控件自带翻译表，不调用 `tr()` |

设计要点：

1. 两种文本来源：直接文本（`set_text`）与"源文本 + 翻译表"（`set_source_text` + `set_translation`）。
2. 查找顺序：当前语言的翻译，未命中回退源文本（与实现一致）。
3. 渲染只占一行，长文本按区域宽度截断。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/i18n_label.h"
```

头文件内部相对引入：

```text
i18n_label.h
├── widget.h        → control/widget.h（控件基类）
└── ../primitives.h → Terminal/primitives.h
```

标准库依赖：`<string>`、`<unordered_map>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 class terminal_i18n_label（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `direct_text_` | `std::string` | 空 | 直接文本 |
| `source_text_` | `std::string` | 空 | 源文本（回退值） |
| `current_lang_` | `std::string` | `"en"` | 当前语言 |
| `translations_` | `std::unordered_map<std::string, std::string>` | 空 | 语言到译文的映射 |
| `use_direct_` | `bool` | `true` | 当前使用直接文本模式 |

## 4. API 参考

```cpp
void set_text_direct(const std::string& text);
void set_text(const std::string& text) override;      // 等价 set_text_direct
const std::string& get_text() const override;

void set_source_text(const std::string& text);
const std::string& get_source_text() const;
void set_translation(const std::string& lang, const std::string& text);
void set_language(const std::string& lang);
const std::string& get_language() const;

void render(canvas& cvs) override;
```

| 参数 | 说明 |
|---|---|
| `text` | 文本或译文 |
| `lang` | 语言键，任意字符串，默认 `"en"` |

`get_text` 处理流程（与实现一致）：

1. `use_direct_` 为真返回 `direct_text_`。
2. 在 `translations_` 查 `current_lang_`，命中返回译文。
3. 未命中返回 `source_text_`。

`render`：整块铺 `pal.bg`（前景 `pal.fg`），文本画在 `(b.x, b.y)`，宽度限 `b.width`，只画第一行。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 构造后立即 `get_text` | 返回空串 | `use_direct_` 初始为 `true`，`direct_text_` 为空 |
| `set_text` 后再 `set_source_text` | 切回翻译模式，`get_text` 按语言查表 | `set_source_text` 置 `use_direct_ = false` |
| 当前语言无译文 | 返回 `source_text_` | 查找未命中回退 |
| 多行文本 | 只画第一行 | `draw_text_bounded` 单行语义 |

> ⚠️ 源码注释提到的 `set_translations`（批量设置）在实现中不存在，只有逐条的 `set_translation`（与实现一致）。批量注册用循环调 `set_translation`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/i18n_label.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    terminal_i18n_label label(rect{0, 0, 20, 1});
    label.set_source_text("确定");
    label.set_translation("en", "OK");
    label.set_translation("zh", "确定");

    std::cout << label.get_language() << "\n";   // en
    std::cout << label.get_text() << "\n";       // OK

    label.set_language("zh");
    std::cout << label.get_text() << "\n";       // 确定

    label.set_language("fr");                    // 无译文，回退源文本
    std::cout << label.get_text() << "\n";       // 确定
    return 0;
}
```

预期输出：

```text
en
OK
确定
确定
```

## 8. 常见问题

**`set_text` 和 `set_text_direct` 有区别吗？** 没有，`set_text` 就是基类接口版本的 `set_text_direct`，两者都切到直接文本模式。

**语言键有约定吗？** 没有。`lang` 是普通字符串，`"en"` 只是默认值。用什么命名由应用自己定，与 [../../i18n.md](../../i18n.md) 的 config 语言系统无关。
