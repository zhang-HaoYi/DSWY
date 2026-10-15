# popup 开发手册

> 模块文件：`include/UI/Window/control/model/popup.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：弹窗控件（info/confirm/input/select/custom 五类）与管理它们的 `popup_manager` 单例。
> 交叉链接：[README.md](../../README.md)、[context_menu.md](./context_menu.md)、[../base.md](../base.md)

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

| 类 | 分工 |
|---|---|
| `popup` | 单个弹窗控件：标题、消息、按钮组、输入框、下拉选项 |
| `popup_manager` | 进程内单例，管理"当前弹窗"并转发渲染与事件 |

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/popup.h"
```

内部引入：`../base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`../../theme.h`、`<functional>`、`<string>`、`<vector>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct popup_button

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `text` | `std::string` | 空 | 按钮文字 |
| `callback` | `std::function<void()>` | 空 | 点击回调 |
| `bg_color` / `text_color` | `color` | `transparent` | 主题回填：`primary` / `on_primary` |
| `width` | `int` | `80` | 按钮宽度 |

### 3.2 enum class popup::popup_type

| 枚举值 | 含义 |
|---|---|
| `none` | 未设置 |
| `info` | 信息框 |
| `confirm` | 确认框 |
| `input` | 输入框 |
| `select` | 选择列表 |
| `custom` | 自定义按钮组 |

## 4. API 参考

### 4.1 popup

```cpp
void set_popup_type(popup_type);  popup_type get_popup_type() const;
void set_title(const std::string&);  void set_text(const std::string&) override;
void set_message(const std::string&);  const std::string& get_message() const;
void set_input_text(const std::string&);  const std::string& get_input_text() const;
void add_button(const popup_button&);  void clear_buttons();  const std::vector<popup_button>& get_buttons() const;
void add_select_item(const std::string&);  void clear_select_items();
const std::vector<std::string>& get_select_items() const;  int get_selected_index() const;
void set_on_confirm(std::function<void(bool)>);
void set_on_input(std::function<void(const std::string&)>);
void set_on_select(std::function<void(int)>);
void show();  void hide();  bool is_visible() const;
void set_window_size(int width, int height);
void render(ui_renderer*) override;
bool handle_event(ui_event& e) override;
```

### 4.2 popup_manager

```cpp
static popup_manager& instance();
void show_info(const std::string& title, const std::string& message, std::function<void()> on_close = nullptr);
void show_confirm(const std::string& title, const std::string& message, std::function<void(bool)> on_result);
void show_input(const std::string& title, const std::string& placeholder, std::function<void(const std::string&)> on_submit);
void show_select(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> on_select);
popup* get_current_popup();  bool has_popup() const;
void set_window_size(int w, int h);  void set_font(ui_font*);
void render(ui_renderer*);  bool handle_event(ui_event&);  void close();
```

四个 `show_*` 是便捷工厂：创建 `popup`、按类型配好按钮与回调、置为当前弹窗并 `show()`。

## 5. 行为详解

- `show()` / `hide()` 切换可见性（带淡入淡出动画状态），`is_visible()` 查询。
- 弹窗渲染带背景、标题、消息、按钮（或输入框/选项列表）；事件处理（47 行）覆盖按钮点击、输入与选择。
- `popup_manager` 只保留一个 `current_popup_`，新的 `show_*` 会替换旧弹窗；`close()` 隐藏并释放当前弹窗。

> ⚠️ `popup_manager` 不会自动把弹窗加进场景。需要在主循环里显式调 `popup_manager::instance().render(renderer)` 与 `handle_event(e)`，否则弹窗不出现、不响应。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/popup.h"

using namespace ui;
using namespace ui::control;

int main() {
    auto& pm = popup_manager::instance();
    pm.set_window_size(800, 600);
    pm.show_confirm("Delete", "Delete this file?",
                    [](bool ok) { /* ok 为用户选择 */ });
    return pm.has_popup() ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**`set_text` 改的是哪里？** 标题。`popup` 与 [panel.md](./panel.md) 一样把 `set_text` 映射到 `set_title`；消息正文用 `set_message`。
