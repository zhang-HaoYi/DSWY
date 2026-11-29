# pick_tool 模块手册

> 模块文件：include/UI/Window/interaction/pick_tool.h（header-only，纯逻辑）
> 职责：视图交互取点工具状态机 —— 鼠标事件（down/move/up）→ 当前工具 → 命中视口即取点 → 回调交还屏幕像素
> 交叉链接：[../render/README.md](../render/README.md)（视口与图层）、[../../../engine/core/pick_math.md](../../../engine/core/pick_math.md)（像素 → 世界坐标纯数学）、[../control/model/property_grid.md](../control/model/property_grid.md)（工具由工具栏按钮驱动）
> 引入任务：T4（方案 §4.3「视图交互取点工具（工具状态机）→ ui」、§4.8 API 边界）

## 1 模块定位

方案 §4.8 把取点拆成两半，本头是 **ui 那一半**：

- **ui（本头）**：鼠标事件 → 工具状态机 → 视口内取点 → 回调给出屏幕像素；
- **engine**（`core/pick_math.h`）：`screen_to_ray` / `unproject` / 平面求交纯数学。

**互不反向依赖**：本头不包含任何 engine 头；engine 也不认识本头。像素 → (x, y) 的换算由应用层（示例 main）在回调里完成。

## 2 引入方式与依赖

```cpp
#include "UI/Window/interaction/pick_tool.h"   // 只依赖 ../core/ui_types.h（ui::rect）
```

不依赖 GL、不依赖控件指针、不依赖 engine。

## 3 类型定义

### 3.1 枚举 `ui::interaction::pick_tool`

| 值 | `pick_tool_name()` | 取点？ |
|---|---|---|
| `none = 0` | `None` | 否 |
| `move_camera` | `Move Camera` | 否（相机操控） |
| `select` | `Select` | 否 |
| `pose_estimate` | `2D Pose Estimate` | **是** |
| `nav_goal` | `2D Nav Goal` | **是** |
| `home_point` | `Set Home` | **是** |

### 3.2 `struct pick_result`

`pick_tool tool; int px, py;` —— 一次取点结果，`px/py` 为**视口所在窗口坐标系**下的屏幕像素（原点左上、+y 向下）。

### 3.3 类 `ui::interaction::pick_tool_state`

| 成员 | 说明 |
|---|---|
| `void set_tool(pick_tool)` / `pick_tool tool() const` | 工具切换（工具栏按钮 → 这里） |
| `static bool is_picking_tool(pick_tool)` / `bool is_picking_tool() const` | 是否取点类工具 |
| `void set_viewport(int x, int y, int w, int h)` | 每帧按视口矩形刷新 |
| `const rect& viewport() const` / `bool contains(int x, int y) const` | 视口命中判定 |
| `bool on_mouse_down(int x, int y, int button)` | 左键 + 取点工具 + 命中视口 → 置 pending 并返回 true（消费） |
| `bool on_mouse_move(int x, int y) const` | 恒返回 false（拖拽旋转由相机侧处理） |
| `bool on_mouse_up(int x, int y, int button)` | pending 且抬起仍在视口内 → 产出一次 `pick_result` 回调并返回 true |
| `void cancel()` | 取消 pending（切工具时调用，避免半次取点） |
| `void set_on_pick(pick_handler)` | `std::function<void(const pick_result&)>` |
| `int pick_count() const` | 累计取点次数（冒烟断言用） |

约定：**只响应左键（button == 1）**；`set_tool` 不会自动清 pending，调用方切工具时应 `cancel()`。

## 4 事件接线（应用层）

```cpp
ui::interaction::pick_tool_state picker;
picker.set_tool(ui::interaction::pick_tool::nav_goal);
picker.set_viewport(vr.x, vr.y, vr.width, vr.height);
picker.set_on_pick([&](const ui::interaction::pick_result& r) {
    const auto hit = engine::core::pick_on_plane(/* r.px, r.py, ... */);  // engine 纯数学
    // hit.point.x / hit.point.y → 状态栏与日志
});
// 鼠标事件（RHI process_events 为空，事件由外部 dispatch_event 推入）：
picker.on_mouse_down(x, y, button);
picker.on_mouse_up(x, y, button);
```

## 5 实测证据（examples/Robot Control `--smoke`，logs/t4_smoke.log）

```
[tool] view tool -> 2D Pose Estimate
[pick] tool=2D Pose Estimate frame=map px=(522,473) x=-3.04279 y=-4.30607 err=0.000e+00 m (limit 1e-3)
[pick] tool=2D Nav Goal      frame=map px=(682,373) x= 1.60751 y= 2.67551 err=0.000e+00 m (limit 1e-3)
[pick] tool=Set Home         frame=map px=(595,573) x=-0.00001 y=-3.68989 err=0.000e+00 m (limit 1e-3)
[smoke] verify home pick_count=3 (expect >= 3)
```

状态栏同步回写为 §4.8 格式：`Frame: map  X: …  Y: …  Z: 0.000000  W: 1.000000`（W = 默认姿态四元数 (x,y,z,w) = (0,0,0,1)）。

## 6 常见问题

**点到面板上也会取点吗？** 不会：`contains()` 只认中央视口矩形，面板/工具栏都在视口之外。

**切工具后残留半次取点？** `set_tool` 后调 `cancel()`（示例 `five_zone.set_tool_handler` 里已做）。

**为什么不在本头里算世界坐标？** 保持 §4.8 边界：ui 不包含 engine 头，engine 不包含 ui 头；换算在应用层完成，两侧可独立单测。
