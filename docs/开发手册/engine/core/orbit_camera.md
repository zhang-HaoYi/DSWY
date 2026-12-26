# orbit_camera 模块手册

> 适用范围：engine/core 相机控制器及其地面约束扩展；模块文件 include/engine/core/orbit_camera.h（header-only）；示例初值与输入接线见 examples/Robot Control/src/view/camera_pose.h、examples/Robot Control/src/view/camera_input.h
> 职责：orbit 相机控制器 —— 绕目标点旋转 / 滚轮缩放 / 平移目标点，可选地面与仰角约束，并产出 view / projection / view_proj 矩阵供渲染与拾取共用
> 交叉链接：[core/coordinate.md](coordinate.md)（轴向与投影口径唯一权威）、[pick_math.md](pick_math.md)（拾取）、[../../ui/Window/render/view_renderer.md](../../ui/Window/render/view_renderer.md)（消费方）、[../../ui/Window/interaction/pick_tool.md](../../ui/Window/interaction/pick_tool.md)、[../../../../examples/Robot Control/src/view/camera_pose.h](../../../../examples/Robot%20Control/src/view/camera_pose.h)
> 引入任务：T4（方案 §4.3 反哺归属表「相机控制器（orbit/缩放平移）→ engine」）；T3（初始水平、操作模式与地面/90° 上限）

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解与约定](#5-行为详解与约定)
- [6 最小示例](#6-最小示例)
- [7 验收测试](#7-验收测试)
- [8 常见问题](#8-常见问题)

## 1 模块定位

rviz / 三维视口通用的轨道相机：一个目标点 + 偏航 + 俯仰 + 距离，四元数与万向节都不暴露。纯数学、无窗口 / 事件 / 控件依赖 —— 鼠标事件 → 本控制器的 orbit/zoom/pan 调用由调用方（ui 或示例）负责，engine 不反向依赖 ui（方案 §4.8 API 边界）。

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
| `ground_constraint` | `bool` | `false` | T3 可选地面约束开关；默认关闭以保持库通用 +Y 语义 |
| `ground_z` | `float` | `0.0` | 地面高度（世界 z，米；示例场景 z=0） |

常量与辅助类型：

| 名称 | 值 | 说明 |
|---|---|---|
| `kPitchLimit` | `1.55334` | ≈89°，通用模式俯仰夹紧 |
| `kMinDistance` / `kMaxDistance` | `0.2` / `500.0` | 距离范围（米） |
| `kHalfPi` | `1.57079633` | π/2，水平基准向上反转上限 |
| `kMinElevation` | `0.01` | ≈0.57°，避水平视线与 +Y 平行奇异 |
| `kGroundUpAxis` | `(0,0,1)` | 地面场景竖直向上 +Z |
| `ground_angles` | `{azimuth, elevation}` | 地面系方位角（绕 +Z）与眼位相对 target 的水平仰角 |

## 4 API 参考

| 函数 | 说明 |
|---|---|
| `glm::vec3 eye() const` | 相机眼位：`target + distance * (cos(pitch)sin(yaw), sin(pitch), cos(pitch)cos(yaw))` |
| `glm::mat4 view() const` | `look_at(eye(), target, kUpAxis)` |
| `glm::mat4 projection(float aspect) const` | `perspective(fov_y_rad, aspect, znear, zfar, clip_space::opengl)` |
| `glm::mat4 view_proj(float aspect) const` | `projection(aspect) * view()`（拾取时取 `glm::inverse`） |
| `ground_angles to_ground_angles() const` | 把当前 eye - target 换算为地面系 (azimuth, elevation)，不改状态 |
| `void from_ground_angles(float azimuth, float elevation)` | 由地面系角度反解 yaw/pitch，保持 eye() 几何一致；elevation 夹 [kMinElevation, π/2] |
| `void apply_ground_constraint()` | 约束启用时夹紧 target.z >= ground_z、eye.z >= ground_z 与仰角 [kMinElevation, π/2] |
| `static float normalize_angle(float a)` | 角度归一到 (-π, π]，yaw 与 azimuth 共用 |
| `void orbit(float dx_px, float dy_px, float pixels_per_radian = 300.f)` | 通用模式：拖右 → yaw 减小、拖下 → pitch 增大（画面内容跟手）；pitch 夹紧 ±89°、yaw 归一。地面约束模式：改用地面系 azimuth（左右不限）与 elevation（水平基准向上最多 90°） |
| `void zoom(float steps)` | `distance *= pow(0.88, steps)` 后夹到 [kMinDistance, kMaxDistance]；steps>0 拉近；地面约束模式末尾调用 apply_ground_constraint |
| `void zoom_toward(float steps, const glm::vec3& ray_dir)` | 朝向光标缩放：保持 yaw/pitch 不变、只改 distance 与 target，使光标下的世界点缩放前后落到同一屏幕像素（中心光标退化为原地缩放；射线背向/平行时回退 zoom）；地面约束模式末尾调用 apply_ground_constraint |
| `void pan(float dx_px, float dy_px, int vp_w, int vp_h)` | 沿相机右轴 / 上方向平移 target；缩放系数 `2·distance·tan(fov/2)/vp_h`。地面约束模式以 +Z 为世界上方向，俯视/仰视奇异方向回退 +Y 求右轴，末尾夹紧 eye.z >= ground_z |
| `void reset()` | 回到库默认机位（yaw/pitch 0.785、distance 12、target 原点）；末尾调用 apply_ground_constraint |

## 5 行为详解与约定

- 坐标、旋转正方向、深度范围一律引用 `coordinate.h`（右手系、+Y 上、单位米、弧度、`clip_space::opengl`），本头不另立口径。
- `pixels_per_radian = 300` 表示拖 300 px 转 1 弧度；拖动方向（修复轮 2 · 人工验收③重做，与 `pan` 统一为「画面内容跟手」= Blender/rviz/FBX 查看器的直接操纵习惯）：向右拖 → 相机左转、内容右移，向下拖 → 相机抬升、近处内容下移。
- `pan` 的方向（与 `orbit` 同为「画面内容跟手」）：拖右 → target 沿相机右轴的反向移动，拖下 → target 沿上方向移动。
- `zoom_toward` 的几何：取光标射线与「过 target 且垂直视轴」平面的交点 P，把眼位沿光标射线滑移到使 P 在新相机下仍落在同一屏幕像素的位置，再令 `target' = eye' - D·distance'`（D = target→eye 单位向量）。
- 不校验参数、不抛异常；`aspect ≤ 0`、`vp_h ≤ 0` 由调用方保证（`pan` 对 `vp_h ≤ 0` 直接返回）。
- T3 地面约束（`ground_constraint = true`）：示例场景地面 z=0（ROS 口径，+Z 竖直向上），而库世界上方向为 +Y。两者以地面系 (azimuth, elevation) 衔接：
  - azimuth 绕地面竖直轴 +Z，左右不限（仅归一到 (-π, π]），旧「绕绿轴（+Y）旋转可把 eye.z 压到地面以下」的问题由仰角非负与 eye.z 夹紧消除；
  - elevation = eye 相对 target 的水平仰角，夹在 [kMinElevation, π/2]：0 = 与 target 等高（水平基准），π/2 = 正上方俯视（最多向上反转 90°，不越天顶）；
  - `apply_ground_constraint()` 保证 target.z >= ground_z 且 eye.z >= ground_z；pan 下压与 zoom_toward 后同样成立。
- 示例初值（`camera_pose_defaults::apply`）：yaw=0、pitch=-1.26、distance=12、ground_constraint=true、ground_z=0 → 水平摆正（roll=0，屏幕右轴 +X、上轴接近 +Z），视线对地面俯角 ≈17.8°（用户裁定 17° 俯角不变），相机高度 ≈3.67 m。输入模式：左键拖动 pan、滚轮 zoom、Ctrl+左键 orbit、右键不参与相机操作。

## 6 最小示例

```cpp
#include "engine/core/orbit_camera.h"

engine::core::orbit_camera cam;
cam.orbit(+80.0f, -30.0f);      // 拖拽旋转（通用模式：拖右 → yaw 减小）
cam.zoom(+2.0f);                 // 滚轮原地拉近两格
cam.zoom_toward(+2.0f, ray_dir); // 朝光标拉近（ray_dir 由 screen_to_ray 得到）
cam.pan(-40.0f, 10.0f, 730, 668); // 平移

// z=0 地面场景（Robot Control 3D 视图）
cam.yaw = 0.0f;
cam.pitch = -1.26f;
cam.distance = 12.0f;
cam.ground_constraint = true;
cam.ground_z = 0.0f;
cam.apply_ground_constraint();
const glm::mat4 mvp = cam.view_proj(730.0f / 668.0f);
```

实测（examples/Robot Control `--smoke`，修复轮 2 证据 `logs/t4fix2_smoke.log`）：
`verify camera yaw=0.518333 distance=12.000000 (orbit drag applied)`（同一次 +80 px 拖拽在修复前为 1.051667 —— 方向已翻转）、
`[camera] zoom_toward cursor (px=449,473, steps=2) … distance=7.1963 target=(-1.2528,0.2771,0.3247)`、
`[zoomprobe] before pick … x=-3.95662 y=-2.48540` → `after pick … x=-3.95664 y=-2.48551`（同一光标像素下的世界点缩放前后偏差 ≈1e-4 m；修复前为 3.96 m 偏移）。

T3 实测口径见 `--smoke` 日志 `[camera] initial pose yaw=0.0000 pitch=-1.2600 … eyez=3.6699` 与 `[camera] verify Ctrl+LMB orbit drag … eyez=...`，以及验收测试 [test_camera_input.cpp](../../../../tests/engine/test_camera_input.cpp)。

## 7 验收测试

| 文件 | 目标 | 覆盖 |
|---|---|---|
| [test_coordinate.cpp](../../../../tests/engine/test_coordinate.cpp) | `test_coordinate` | 坐标层与 look_at / 投影基础 |
| [test_orbit_camera.cpp](../../../../tests/engine/test_orbit_camera.cpp) | `test_orbit_camera` | 通用 reset 兼容、示例初值水平/17° 俯角、绕绿轴不穿地、绕红轴 90° 上限、pan/zoom_toward 不穿地 |
| [test_camera_input.cpp](../../../../tests/engine/test_camera_input.cpp) | `test_camera_input` | 初始 yaw=0、左键 pan / 滚轮 zoom / Ctrl+左键 orbit、右键零副作用、组合操作地面与 90° 约束 |

## 8 常见问题

**拾取坐标偏了？** 拾取要用与渲染**同一个** `view_proj(aspect)`（aspect = 视口宽/高），见 [pick_math.md](pick_math.md)。

**pitch 翻越天顶？** 通用模式已夹紧到 ±89°；地面约束模式以水平仰角夹在 [0.57°, 90°]，不会越天顶或低于地面。

**绕绿轴转着转着相机钻到地面下？** 开启 `ground_constraint = true` 并设置 `ground_z = 0.0f`，再调用 `apply_ground_constraint()`；此后面绕地面 +Z 左右不限，eye.z 恒 >= 0。

**要接 DX12 深度口径？** 把 `projection()` 里的 `clip_space::opengl` 换成 `clip_space::directx12`（或加参数），其余不变。
