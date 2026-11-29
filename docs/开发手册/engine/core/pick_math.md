# pick_math 模块手册

> 模块文件：include/engine/core/pick_math.h（header-only）
> 职责：视图取点纯数学 —— 屏幕像素 → 世界射线 → 与 z=plane_z 平面求交得 (x, y)，并回传数值误差
> 交叉链接：[core/coordinate.md](coordinate.md)（`screen_to_ray` / `unproject_screen` / `clip_space` 权威）、[orbit_camera.md](orbit_camera.md)（提供 view_proj）、[../../../ui/Window/interaction/pick_tool.md](../../../ui/Window/interaction/pick_tool.md)（ui 侧工具状态机）
> 引入任务：T4（方案 §4.8「engine 提供 screen_to_ray/unproject/平面求交纯数学」）

## 1 模块定位

方案 §4.8 把取点拆成两半：**engine 只出纯数学**（本模块），**ui 出工具状态机**（鼠标事件 → 取点 → 回调），两边互不反向依赖。本头不含任何 ui 类型、不依赖窗口 / 事件 / 控件。

## 2 引入方式与依赖

```cpp
#include "engine/core/pick_math.h"     // 需要 glm 头路径
```

依赖 `coordinate.h`（复用其 `worldRay` / `screen_to_ray` / `unproject_screen` / `clip_space`）与 `<cmath>`。**header-only**。

## 3 类型定义

```cpp
namespace engine::core {
struct plane_hit {
    bool       hit;          // false = 与平面平行(|dir.z|<1e-12) 或交点在射线背后(t<0)
    glm::vec3  point;        // 交点（世界坐标，米）
    float      t;            // 射线参数：point = origin + t * direction
    float      plane_error;  // 数值误差（米）—— §4.8 验收硬指标 ≤ 1e-3
};
}
```

## 4 API 参考

| 函数 | 说明 |
|---|---|
| `plane_hit intersect_plane_z(const worldRay& r, float plane_z)` | 世界射线与 `z = plane_z` 水平面求交（纯数学，double 复算取误差） |
| `plane_hit intersect_plane_z0(const worldRay& r)` | 与地面 `z = 0` 求交简写 |
| `plane_hit pick_on_plane(const glm::vec2& screen_xy, const glm::vec4& viewport, const glm::mat4& inverse_view_proj, clip_space cs, float plane_z = 0.f)` | §4.8 验收主入口：屏幕点击 → 平面交点 |

参数口径（全部沿用 `coordinate.h` §4.4）：

- `screen_xy`：屏幕像素，**原点左上、+y 向下**；GL 后端取窗口坐标（原点左下）须先翻转 `y' = fb_height - 1 - y`。
- `viewport`：`(x, y, width, height)`，与 `screen_xy` 同口径。
- `inverse_view_proj`：`inverse(proj · view)`，与渲染共用同一份矩阵。
- `cs`：裁剪空间深度口径，gl 路径传 `clip_space::opengl`。

## 5 精度口径（T4 验收硬指标）

平面求交在 **double** 里解出参考解 `t = (plane_z - oz) / dz`；同时用 **float 管线**复算一次 `hz_f = oz + t_f * dz`，取

```
plane_error = max( |hz_f - plane_z| , |hz_double - plane_z| )
```

即「调用方实际拿到的 float 反投影射线」到平面的残差，如实量出精度量级。验收线 **≤ 1e-3 m**，由调用方打日志取证。

实测（examples/Robot Control `--smoke`，logs/t4_smoke.log，三次取点）：

```
[pick] tool=2D Pose Estimate frame=map px=(522,473) x=-3.04279 y=-4.30607 err=0.000e+00 m (limit 1e-3) t=14.344
[pick] tool=2D Nav Goal      frame=map px=(682,373) x= 1.60751 y= 2.67551 err=0.000e+00 m (limit 1e-3) t=6.367
[pick] tool=Set Home         frame=map px=(595,573) x=-0.00001 y=-3.68989 err=0.000e+00 m (limit 1e-3) t=12.320
```

## 6 最小示例

```cpp
#include "engine/core/pick_math.h"
#include "engine/core/orbit_camera.h"

engine::core::orbit_camera cam;
const glm::mat4 vp  = cam.view_proj(730.0f / 668.0f);
const glm::mat4 inv = glm::inverse(vp);
const engine::core::plane_hit hit =
    engine::core::pick_on_plane({522.f, 473.f}, {0.f, 0.f, 730.f, 668.f},
                                 inv, engine::core::clip_space::opengl, 0.f);
if (hit.hit) { /* hit.point.x / hit.point.y / hit.plane_error */ }
```

## 7 常见问题

**`hit == false`？** 射线与平面平行（视线水平）或交点在相机背后（看向上方）。调用方应提示「未命中地面」而不是打印 0。

**误差恒为 0？** float 残差在该量级下会四舍五入成 0，属正常（0 ≤ 1e-3）；判定一律用 `plane_error > 1e-3` 才报警，`main.cpp` 的 `[pick] WARN` 即此口径。

**与 ui 的分工？** ui 的 `pick_tool_state` 只负责「鼠标事件 → 视口内像素 → 回调」，**不包含本头**；像素 → (x,y) 的换算在应用层（示例 main）完成。
