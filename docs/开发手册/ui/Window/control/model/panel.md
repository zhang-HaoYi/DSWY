# panel 开发手册

> 模块文件：`include/UI/Window/control/model/panel.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：带标题栏的容器面板（可折叠），以及同文件的 `split_panel` 分割面板。
> 交叉链接：[README.md](../../README.md)、[container.md](./container.md)、[../base.md](../base.md)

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

| 类 | 分工 | 与 [container.md](./container.md) 的差异 |
|---|---|---|
| `panel` | 标题栏 + 内容区 + 折叠 | 内容区扣除标题高度，`set_text` 映射标题 |
| `split_panel` | 双面板 + 可拖拽分割条 | 自带两个子区域与比例/像素两种分割 |

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/panel.h"
```

内部引入：`../base.h`、`../model.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`../../theme.h`、`<string>`、`<memory>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 class panel

标题、头高、折叠与样式字段（均为面板私有状态）：`title_`、`show_header_`、`header_height_`、`bg_color_`、`border_color_`、`border_width_`、`header_color_`、`elevation_`、`border_radius_`、`collapsible_`、`collapsed_`。

### 3.2 class split_panel

| 成员 | 类型 | 说明 |
|---|---|---|
| `orientation` | `enum class { horizontal, vertical }` | 分割方向 |
| `split_ratio_` | `float` | 比例模式，`set_split_ratio` 夹到 `[0.05, 0.95]` |
| `first_panel_size_` / `second_panel_size_` | `int` | 像素模式两侧尺寸 |

## 4. API 参考

### 4.1 panel

```cpp
void set_title(const std::string&);      const std::string& get_title() const;
void set_text(const std::string&) override;   // 转发 set_title
void set_show_header(bool);  void set_header_height(int);
void set_background_color / set_border_color / set_border_width / set_header_color(...);
void set_elevation(int);     void set_border_radius(int);
rect get_content_rect() const;
void add_child(control_base*);  void adopt_child_model(std::unique_ptr<model>);
void remove_child(control_base*);  void clear_children();  size_t child_count() const;
void set_collapsible(bool);  void set_collapsed(bool);  bool is_collapsed() const;
bool is_expanded() const;    void toggle_collapsed();
void set_on_collapse_changed(std::function<void(bool)>);
void on_parent_resize(const rect& available) override;
void render(ui_renderer*) override;
bool handle_event(ui_event& e) override;
```

| 方法 | 行为 |
|---|---|
| `set_collapsed` | 切换折叠状态并触发 `on_collapse_changed` |
| `get_content_rect` | 扣除标题栏后的子控件可用区 |
| `on_parent_resize` | 自身调整后把内容区变化传播给子控件 |

### 4.2 split_panel

```cpp
void set_orientation(orientation);
void set_split_position(int pos);   int get_split_position() const;
void set_split_ratio(float ratio);  float get_split_ratio() const;
void set_first_panel_size(int);     void set_second_panel_size(int);
rect get_first_panel_rect() const;  rect get_second_panel_rect() const;
void render(ui_renderer*) override;
bool handle_event(ui_event& e) override;
void on_parent_resize(const rect& available) override;
```

## 5. 行为详解

- `set_text_color` 是空实现，`get_text_color` 恒返回 `color::transparent()`：面板标题颜色由 `set_header_color` 控制。
- 字体取 `font_manager` 的默认字体。
- `split_panel::handle_event` 处理分割条拖拽（28 行实现）；`on_parent_resize` 在比例模式下重算 `split_position`。
- 子控件所有权约定与 [container.md](./container.md) 相同：`add_child` 不拥有，`adopt_child_model` 接管 model。

> ⚠️ 面板的 `set_text_color` 不生效。想改标题颜色用 `set_header_color`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/panel.h"

using namespace ui;
using namespace ui::control;

int main() {
    panel pnl;
    pnl.set_bounds(rect(10, 10, 320, 240));
    pnl.set_title("Settings");        // set_text 与之等价
    pnl.set_collapsible(true);
    pnl.set_on_collapse_changed([](bool collapsed) { /* 状态变化 */ });
    pnl.toggle_collapsed();

    split_panel split;
    split.set_orientation(split_panel::orientation::horizontal);
    split.set_split_ratio(0.3f);
    return pnl.is_collapsed() ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**`set_text` 和 `set_title` 一样吗？** 一样。`set_text/get_text` 是 API 一致性接口，转发到标题字段。
