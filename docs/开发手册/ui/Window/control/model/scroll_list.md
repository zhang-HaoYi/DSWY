# scroll_list 手册

> 模块文件：`include/UI/Window/control/model/scroll_list.h`（声明与实现同文件，全部内联）
> 职责：提供带滚动条的竖向列表控件 scroll_list，支持选中、hover、图标色块与副标题
> 交叉链接：[base.md §4](../base.md)、[theme.md §4](../../theme.md)
> 验收测试：[tests/ui/test_scroll_list_scrollbar.cpp](../../../../../tests/ui/test_scroll_list_scrollbar.cpp)（T6 反哺：拖动、命中、clamp 边界）

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

scroll_list 渲染一个可滚动的竖向列表，每行包含主文字、可选副标题与可选图标色块，支持单选、hover 高亮、滚轮滚动与拖动滚动条。控件类型为 `control_type::list_view`，默认尺寸 200x300，行高默认 28 像素。实现全部在头文件内，无 .cpp。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/scroll_list.h>
```

依赖 `control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`theme.h`。列表数据存在控件内部的 std::vector 中，不依赖外部模型。经 `mylib_ui_core` 目标使用。

## 3 类型定义

`ui::control::list_item`，列表行数据：

| 字段 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| text | std::string | 空 | 主文字 |
| subtitle | std::string | 空 | 副标题，画在主文字下方 |
| text_color | color | color(180, 182, 190) | 未选中未悬停时的文字色 |
| bg_color | color | transparent | 行背景，透明时不画 |
| icon_color | color | transparent | alpha 大于 0 时画 14x14 色块作图标 |
| icon_id | int | -1 | 预留字段，渲染未使用 |
| user_data | void* | nullptr | 用户数据指针，控件不解释 |
| selected | bool | false | 选中标记，select_item 会维护它 |
| enabled | bool | true | false 的行不响应点击且文字用 on_surface_variant |

## 4 API 参考

### class ui::control::scroll_list

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::list_view |
| 工厂 | `static control_base* create()` | 返回 new scroll_list |
| 构造 | `scroll_list()` | bounds_ 置为 rect(0, 0, 200, 300) |
| 类型 | `control_type get_type() const override` | 返回 control_type::list_view |
| 追加行 | `void add_item(const list_item& item)` | 追加到末尾 |
| 插入行 | `void insert_item(size_t index, const list_item& item)` | index 大于 size 时忽略 |
| 删除行 | `void remove_item(size_t index)` | 同步修正 selected_index_ |
| 清空 | `void clear_items()` | 同时复位选中与滚动 |
| 设文字 | `void set_item_text(size_t index, const std::string& text)` | 越界忽略 |
| 设选中 | `void set_item_selected(size_t index, bool selected)` | true 时更新 selected_index_ |
| 选中索引 | `int get_selected_index() const` | 无选中返回 -1 |
| 选中行 | `const list_item* get_selected_item() const` | 无选中返回 nullptr |
| 行数 | `size_t get_item_count() const` | 返回 items_.size() |
| 取行 | `const list_item& get_item(size_t index) const` | 不做越界检查 |
| 设行高 | `void set_item_height(int height)` | 写入 item_height_，不重置滚动 |
| 取行高 | `int get_item_height() const` | 默认 28 |
| 设滚动 | `void set_scroll_offset(int offset)` | clamp 到 [0, 内容高-可视高] |
| 取滚动 | `int get_scroll_offset() const` | 像素单位 |
| 滚到行 | `void scroll_to_item(size_t index)` | 仅在行不可见时调整 |
| 选中回调 | `void set_on_select(std::function<void(int)> callback)` | 参数为行索引 |
| 双击回调 | `void set_on_double_click(std::function<void(int)> callback)` | 见 ⚠️ |
| 渲染 | `void render(ui_renderer* renderer) override` | 列表 + 滚动条 |
| 事件 | `bool handle_event(ui_event& e) override` | 滚轮、移动、按下、抬起 |
| 设字体 | `void set_font(ui_font* font)` | 注册为全局 default 字体 |
| 取字体 | `ui_font* get_font() const` | 取全局 default 字体 |
| 设图标色 | `void set_icon_color(const color& c)` | 写入 icon_color_，见 ⚠️ |

## 5 行为详解

渲染先画整块背景（surface_variant 填充、outline_variant 描边），随后 push_scissor 裁剪到 bounds_ 内逐行绘制。可见行范围由 start_idx = scroll_offset_ / item_height_ 与 pixel_offset = scroll_offset_ % item_height_ 推出，行 y 坐标扣除 pixel_offset 实现像素级滚动。行背景优先级为：选中（含 items_[i].selected 或 i 等于 selected_index_）取 primary_container 并带 alpha 120，hover 取 surface_variant 并带 alpha 80，否则取 list_item::bg_color。图标只是一块 14x14 的 icon_color 实心矩形。主文字基线在有字体时按 (行高 + ascent - descent) / 2 垂直居中，副标题画在行中部偏下，颜色 on_surface_variant。

滚动条几何（内容高度超过可视高度时才出现）：轨道宽 10 像素，紧贴 bounds 右边缘（x 从 right-10 到 right），绘制区与命中区完全一致。滑块高度 thumb_h = max(20, track_h * track_h / content_height)，滑块 y 由 scroll_offset_ 在 [0, max_scroll] 的比例线性映射到轨道剩余空间。绘制色沿用调色板：轨道 outline_variant，滑块 outline。

事件处理采用「拖动优先」：先处理滚动条拖动相关的抬起与移动，再判 bounds_ 内命中。鼠标抬起若正在拖动，结束拖动并返回 true；鼠标移动若正在拖动，按 delta = 当前 y - 按下时记录的 y 计算 scroll_offset_ = clamp(起始 offset + delta, 0, max_scroll)，指针移出控件范围仍持续更新，返回 true。非拖动状态下，鼠标需先落在 bounds_ 内，否则清空 hovered_index_ 并返回 false。滚轮事件按 wheel_y * item_height_ 移动像素滚动并 clamp，返回 true；普通移动更新 hovered_index_ 并返回 true。按下事件先判断是否落在滚动条热区（bounds 右侧 10 像素带，且内容超一屏）：若按在滑块上则进入拖动；若按在轨道空白处则先按方向翻一页（一个可视高度）再进入拖动；两种情况都记录起始 y 与起始 offset 并返回 true。否则命中行时，enabled 的行调用 select_item 单选并触发 on_select 回调。select_item 会清掉上一个选中行的 selected 标志再写入新行。

> ⚠️ set_on_double_click 注册的 on_double_click_ 在整个源文件中没有任何调用点，handle_event 不做双击检测。该接口是预留位，当前不会触发回调。

> ⚠️ set_icon_color 写入的 icon_color_ 成员不参与渲染，render 只读 list_item::icon_color。要显示图标必须给每一行设置 icon_color。

> ⚠️ remove_item 只修正 selected_index_，不重排其余行的 selected 标志。若之前手工调用过 set_item_selected，删除行后可能出现 items_ 中 selected 为 true 但 selected_index_ 为 -1 的不一致。

## 6 旧版兼容接口

set_font 与 get_font 沿用旧约定，set_font 把字体注册为 font_manager 的全局 "default" 键，作用范围覆盖所有控件。set_on_double_click 是预留接口，见上文 ⚠️。

## 7 完整示例

```cpp
#include <UI/Window/control/model/scroll_list.h>

ui::control::scroll_list list;
list.set_position(10, 10);
list.set_size(240, 300);
list.set_item_height(30);

ui::control::list_item item;
item.text = "window_manager";
item.subtitle = "include/UI/Window/window_manager.h";
list.add_item(item);
list.add_item({"theme", "", ui::color(180, 182, 190)});

list.set_on_select([](int idx) { /* 选中第 idx 行 */ });
list.set_item_selected(0, true);
list.scroll_to_item(5);

if (list.get_selected_item()) {
    // 读取 list.get_selected_item()->text
}
list.render(renderer);
```

示例未编译运行。

## 8 常见问题

**点击一行后怎么拿选中内容？**
用 get_selected_index 拿索引或 get_selected_item 拿行指针。回调 on_select 的参数就是行索引。

**滚轮为什么一次滚很多？**
滚动量按 wheel_y * item_height_ 计算，wheel_y 为 1 即滚一整行。想变慢只能调大 bounds 或减小 item_height_。

**get_item 会检查越界吗？**
不会。get_item 直接按索引取 vector 元素，越界是未定义行为，调用方先用 get_item_count 判断。

**滚动条怎么拖？点轨道会怎样？**
在右侧 10 像素滚动条带内按下滑块即可拖动，鼠标移动实时改变可见内容；按在滑块上方的轨道空白处向上翻一页，按在下方的轨道空白处向下翻一页，随后可继续拖动。拖动时指针移出列表仍生效，抬起结束拖动。内容不足一屏时不显示滚动条，也不响应滚动条命中。
