# canvas 开发手册

> 模块文件：`include/UI/Window/control/canvas.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：调用者自行绘制的空白画布控件，提供 renderer 直通与软件帧缓冲两种互斥绘制模式。
> 交叉链接：[README.md](../README.md)、[base.md](./base.md)、[sw_framebuffer.md](./sw_framebuffer.md)、[../core/ui_renderer.md](../core/ui_renderer.md)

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
| [sw_framebuffer.md](./sw_framebuffer.md) | CPU 像素缓冲与绘图原语 | 模式 B 的绘制目标 |
| [../core/ui_renderer.md](../core/ui_renderer.md) | 后端无关渲染接口 | 模式 A 直接使用；模式 B 用 `draw_texture` 上屏 |
| [base.md](./base.md) | 控件基类 | 本类继承 `control_base`，重写 render/update/事件 |

设计要点：

1. 纯回调设计，没有虚绘制接口：业务画图逻辑留在调用者类里，canvas 只收 `std::function`。
2. 两种模式同实例互斥：模式 A（`set_paint`）renderer 直通零纹理开销；模式 B（`enable_software_buffer` + `set_software_paint`）canvas 托管 `sw_framebuffer` 与 `ui_texture`。
3. canvas 不持有回调捕获对象的所有权，悬垂风险由调用者承担。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/canvas.h"
```

头文件内部相对引入：

```text
canvas.h
├── base.h、sw_framebuffer.h（本目录）
├── ../core/font_manager.h（缺省设备来源）
├── ../../../message/print.hpp（模式冲突告警）
└── <functional>、<memory>
```

链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 回调签名

| 别名 | 签名 | 说明 |
|---|---|---|
| `paint_fn` | `void(ui_renderer*, const rect& content, float dt)` | 模式 A 每帧调用 |
| `software_paint_fn` | `void(sw_framebuffer& fb, const rect& content, float dt)` | 模式 B 每帧调用 |
| `event_fn` | `bool(canvas*, ui_event& e)` | 事件直通，返回 `true` 消费 |
| `attach_fn` | `void(canvas*, const rect& content)` | 首次 render 触发一次 |
| `resize_fn` | `void(canvas*, const rect& old_content, const rect& new_content)` | content 变化时触发（含首帧） |

### 3.2 class canvas

`get_static_type()` / `get_type()` 返回 `control_type::canvas`，`create()` 返回 `new canvas()`。

## 4. API 参考

```cpp
void set_paint(paint_fn fn);                        // 模式 A
void enable_software_buffer();                      // 模式 B
sw_framebuffer& framebuffer();
void set_software_paint(software_paint_fn fn);
void set_continuous(bool on);
void mark_dirty();
void set_on_event(event_fn fn);
void set_on_attach(attach_fn fn);
void set_on_resize(resize_fn fn);
void set_device(ui_device* device);
void render(ui_renderer* renderer) override;
void update(float delta_time) override;
void on_parent_resize(const rect& available) override;
bool handle_event(ui_event& e) override;
void rebuild_now();
static control_base* create();
```

| 方法 | 说明 |
|---|---|
| `set_paint` | 设模式 A 回调；rect 为 content 区域，逻辑像素 |
| `enable_software_buffer` | 切到模式 B，canvas 持有 `sw_framebuffer` 与纹理 |
| `framebuffer()` | 返回内部缓冲，绘制目标（仅模式 B 有意义） |
| `set_software_paint` | 设模式 B 回调 |
| `set_continuous` | 每帧自动置脏（动画画布默认开）；关闭后只在 `mark_dirty()` 后重传纹理 |
| `mark_dirty` | 下一次 render 重新 upload 缓冲 |
| `set_device` | 模式 B 建纹理用的设备；缺省从 `font_manager` 取 |
| `rebuild_now` | 立即重建软件缓冲与纹理（尺寸钩子后强制刷新） |

## 5. 行为详解

- rect 语义统一为逻辑像素，与 `ui_renderer` 同坐标系；模式 B 的 framebuffer 尺寸与 content 尺寸 1:1。
- 纹理只随尺寸变化重建，其余帧最多做一次 `update_data`；`set_continuous(false)` 的静态画布只在脏时上传。
- 上屏走 `draw_texture` 的标准 alpha 混合：`clear` 成不透明色等效整块覆盖，想要半透明画布就写 alpha < 255。
- 布局：建议显式 `set_size` 或 `stretch` 铺满父容器。没有 size 且父容器 shrink-to-fit 时尺寸塌缩为 0，属于预期行为。
- `handle_event` 默认不消费任何事件（canvas 是被动绘制面，避免整块画布吞掉点击）；`set_on_event` 的回调返回 `true` 才消费。
- `on_attach` 在首次 `render` 触发一次；`set_on_resize` 在 content 变化时触发（含首帧，软件模式下缓冲已按新尺寸重建）。

> ⚠️ 同一实例同时设置 `set_paint` 与 `set_software_paint` 会打 `_war` 告警，software 优先，模式 A 回调被忽略。要切换模式用新实例。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/canvas.h"

using namespace ui;
using namespace ui::control;

int main() {
    canvas c;
    c.set_position(0, 0);
    c.set_size(200, 150);

    // 模式 A：renderer 直通
    c.set_paint([](ui_renderer* r, const rect& area, float) {
        r->draw_rect(area, color::from_hex(0x203040));
    });

    // 或模式 B：软件帧缓冲（与模式 A 互斥，示例仅演示）
    // c.enable_software_buffer();
    // c.set_software_paint([](sw_framebuffer& fb, const rect&, float) {
    //     fb.clear(32, 48, 64);
    //     fb.disc(100, 75, 30, 255, 200, 0, 255);
    // });
    return 0;
}
```

预期输出：无（绘制结果在渲染帧中）。

> 示例未编译运行。

## 8. 常见问题

**canvas 能收到鼠标点击吗？** 默认不消费。挂 `set_on_event`，在回调里命中检测后返回 `true` 即可；事件参数是原始 `ui_event`。

**模式 B 什么时候重传纹理？** content 尺寸变化（重建纹理）或脏标记存在（`mark_dirty()` 或 `set_continuous(true)` 每帧自动置脏）时上传。
