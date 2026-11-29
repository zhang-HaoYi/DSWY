# orbit_camera 模块手册

> 模块文件：include/engine/core/orbit_camera.h（header-only）
> 职责：orbit 相机控制器 —— 绕目标点旋转 / 滚轮缩放 / 平移目标点，并产出 view / projection / view_proj 矩阵供渲染与拾取共用
> 交叉链接：[core/coordinate.md](coordinate.md)（轴向与投影口径唯一权威）、[pick_math.md](pick_math.md)（拾取）、[../../ui/Window/render/view_renderer.md](../../../ui/Window/render/view_renderer.md)（消费方）、[../../../ui/Window/interaction/pick_tool.md](../../../ui/Window/interaction/pick_tool.md)
> 引入任务：T4（方案 §4.3 反哺归属表「相机控制器（orbit/缩放平移）→ engine」）

## 1 模块定位

rviz / 三维视口通用的轨道相机：一个目标点 + 偏航 + 俯仰 + 距离，四元数与万向节都不暴露。纯数学、无窗口 / 事件 / 控件依赖 —— **鼠标事件 → 本控制器的 orbit/zoom/pan 调用由调用方（ui 或示例）负责，engine 不反向依赖 ui**（方案 §4.8 API 边界）。

## 2 引入方式与依赖

```cpp
#include "engine/core/orbit_camera.h"   // 需要 glm 头路径（target_link_libraries glm::glm）
```

依赖 `coordinate.h`（`look_at` / `perspective` / `kUpAxis` / `clip_space`）与 `<cmath>` / `<algorithm>`。**header-only，不需链接 `mylib_engine`**。

## 3 类型定义

类 `engine::core::orbit_camera`，公有数据成员（可直接读，写走接口）：

| 成员 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `yaw` | `float` | `0.785` | 绕 +Y 偏航（弧度） |
| `pitch` | `float` | `0.785` | 俯仰（弧度，夹紧在 ±`kPitchLimit`） |
| `distance` | `float` | `12.0` | 目标点到相机距离（米） |
| `target` | `glm::vec3` | `(0,0,0)` | 观察目标点（世界坐标，米） |
| `fov_y_rad` | `float` | `0.9` | 垂直视场角（弧度，≈51.6°） |
| `znear` / `zfar` | `float` | `0.05` / `500.0` | 裁剪面（米） |

常量：`kPitchLimit = 1.55334`（≈89°）、`kMinDistance = 0.2`、`kMaxDistance = 500.0`。

## 4 API 参考

| 函数 | 说明 |
|---|---|
| `glm::vec3 eye() const` | 相机眼位：`target + distance * (cos(pitch)sin(yaw), sin(pitch), cos(pitch)cos(yaw))` |
| `glm::mat4 view() const` | `look_at(eye(), target, kUpAxis)` |
| `glm::mat4 projection(float aspect) const` | `perspective(fov_y_rad, aspect, znear, zfar, clip_space::opengl)` |
| `glm::mat4 view_proj(float aspect) const` | `projection(aspect) * view()`（拾取时取 `glm::inverse`） |
| `void orbit(float dx_px, float dy_px, float pixels_per_radian = 300.f)` | 像素位移 → 弧度增量；**拖右 → yaw 减小、拖下 → pitch 增大（画面内容跟手）**；pitch 夹紧 ±89°，yaw 归一到 (-π, π] |
| `void zoom(float steps)` | `distance *= pow(0.88, steps)` 后夹到 [kMinDistance, kMaxDistance]；steps>0 拉近（绕 target 原地缩放） |
| `void zoom_toward(float steps, const glm::vec3& ray_dir)` | **朝向光标缩放**：`ray_dir` 为世界系单位射线方向（`coordinate.h::screen_to_ray` 产出），保持 yaw/pitch 不变、只改 `distance` 与 `target`，使光标下的世界点缩放前后落到同一屏幕像素（中心光标退化为原地缩放；射线背向/平行时回退 `zoom`） |
| `void pan(float dx_px, float dy_px, int vp_w, int vp_h)` | 沿相机右轴 / 上方向平移 target；缩放系数 `2·distance·tan(fov/2)/vp_h` |
| `void reset()` | 回到默认机位（yaw/pitch 0.785、distance 12、target 原点） |

## 5 行为详解与约定

- 坐标、旋转正方向、深度范围一律引用 `coordinate.h`（右手系、+Y 上、单位米、弧度、`clip_space::opengl`），本头不另立口径。
- `pixels_per_radian = 300` 表示拖 300 px 转 1 弧度；拖动方向（修复轮 2 · 人工验收③重做，与 `pan` 统一为「**画面内容跟手**」= Blender/rviz/FBX 查看器的直接操纵习惯）：向右拖 → yaw 减小（相机绕目标左转、内容右移），向下拖 → pitch 增大（相机抬升、近处内容下移）。
- `pan` 的方向（与 `orbit` 同为「画面内容跟手」）：拖右 → target 沿相机右轴的**反向**移动（相机左移 → 内容右移），拖下 → target 沿上方向移动（相机上移 → 内容下移）。
- `zoom_toward` 的几何：取光标射线与「过 target 且垂直视轴」平面的交点 P，把眼位沿光标射线滑移到使 P 在新相机下仍落在同一屏幕像素的位置，再令 `target' = eye' - D·distance'`（D = target→eye 单位向量）；因此旋转中心始终跟随缩放所指的区域。
- 不校验参数、不抛异常；`aspect ≤ 0`、`vp_h ≤ 0` 由调用方保证（`pan` 对 `vp_h ≤ 0` 直接返回）。

## 6 最小示例

```cpp
#include "engine/core/orbit_camera.h"

engine::core::orbit_camera cam;
cam.orbit(+80.0f, -30.0f);      // 拖拽旋转（拖右 → yaw 减小）
cam.zoom(+2.0f);                 // 滚轮原地拉近两格
cam.zoom_toward(+2.0f, ray_dir); // 朝光标拉近（ray_dir 由 screen_to_ray 得到）
cam.pan(-40.0f, 10.0f, 730, 668); // 平移
const glm::mat4 mvp = cam.view_proj(730.0f / 668.0f);
```

实测（examples/Robot Control `--smoke`，修复轮 2 证据 `logs/t4fix2_smoke.log`）：
`verify camera yaw=0.518333 distance=12.000000 (orbit drag applied)`（同一次 +80 px 拖拽在修复前为 1.051667 —— 方向已翻转）、
`[camera] zoom_toward cursor (px=449,473, steps=2) … distance=7.1963 target=(-1.2528,0.2771,0.3247)`、
`[zoomprobe] before pick … x=-3.95662 y=-2.48540` → `after pick … x=-3.95664 y=-2.48551`（同一光标像素下的世界点缩放前后偏差 ≈1e-4 m；修复前为 3.96 m 偏移）。

## 7 常见问题

**拾取坐标偏了？** 拾取要用与渲染**同一个** `view_proj(aspect)`（aspect = 视口宽/高），见 [pick_math.md](pick_math.md)。

**pitch 翻越天顶？** 已夹紧到 ±89°，不会翻转；需要自由翻滚请自行放宽 `kPitchLimit`。

**要接 DX12 深度口径？** 把 `projection()` 里的 `clip_space::opengl` 换成 `clip_space::directx12`（或加参数），其余不变。
