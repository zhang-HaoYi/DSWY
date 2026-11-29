# view_scene_data 模块手册

> 模块文件：include/UI/Window/render/view_scene_data.h（header-only，纯 CPU，无 GL 依赖）
> 职责：3D 视图图层的数据容器（渲染件族·数据面）与统一伪彩口径
> 交叉链接：[README.md](README.md)、[layer_state.md](layer_state.md)、[view_renderer.md](view_renderer.md)、[../../../engine/core/depth_backproject.md](../../../engine/core/depth_backproject.md)
> 引入任务：T4（方案 §4.3 渲染件族）

## 1 模块定位

九类图层的数据结构：栅格（地图 / costmap / 深度图）、折线（路径）、点集（激光 / 点云）、TF 位姿、机器人网格。**调用方持有并填充，renderer 只读**；数据可以来自示例 mock（T4）或真实订阅（T5）。

## 2 引入方式与依赖

```cpp
#include "UI/Window/render/view_scene_data.h"   // 只依赖 <cstdint>/<vector>
```

## 3 类型定义

| 类型 | 字段 | 说明 |
|---|---|---|
| `rgba` | `r,g,b,a`（0..1） | 颜色 |
| `vec3` | `x,y,z` | 世界坐标点（米） |
| `raster_layer` | `width,height, origin_x, origin_y, cell, values, unknown, alpha` | 栅格：行主序 `values ∈ [0,1]`，**`-1 = 未知（灰）`**；`origin` 为左上角格子中心的世界坐标，`cell` 格边长（米），列向 +x、行向 -y（ROS map 车道口径）；`empty()` = 宽高或数据为空 |
| `polyline_layer` | `points, color` | 折线；`empty()` = 点数 < 2 |
| `point_set_layer` | `points, color, size` | 点集；`size` = `gl_PointSize`；`empty()` = 无点 |
| `tf_layer` | `position, yaw, axis_len, visible` | TF 位姿（yaw 绕 +Z，弧度） |
| `mesh_layer` | `positions, indices, color` | 三角网格（索引 3 个一组）；`empty()` = 无索引 |
| `view_scene_data` | 见下 | 一帧的全部图层数据 |

`view_scene_data` 字段：

```cpp
float grid_extent = 10.f;  float grid_step = 1.f;      // 网格半边长 / 间距（米）
rgba  grid_color{0.24,0.30,0.36,1};
rgba  grid_axis_x{0.75,0.30,0.30,1};   // +X 轴高亮（红）
rgba  grid_axis_y{0.30,0.70,0.35,1};   // +Y 轴高亮（绿）
raster_layer map, costmap, depth;
polyline_layer path;
point_set_layer laser, cloud;
tf_layer robot, home;   bool has_home = false;
mesh_layer robot_mesh;
```

## 4 伪彩口径

`inline rgba pseudo_color(float t)`：`t ∈ [0,1]` → 五段线性插值 **深蓝 → 青 → 绿 → 黄 → 红**（越界先夹取）。地图 / costmap / 深度图共用同一套，避免各处各写一套梯度。

五段色标由 `pseudo_color()` 内的 `static const rgba kStops[5]` 定义（`view_scene_data.h:39-45`，2026-11-29 修复轮点名）：深蓝 `{0.10,0.15,0.55,1}` → 青 `{0.05,0.65,0.75,1}` → 绿 `{0.15,0.75,0.25,1}` → 黄 `{0.95,0.85,0.15,1}` → 红 `{0.90,0.20,0.15,1}`；`s = t*4` 取整段下标后在 `kStops[i]` 与 `kStops[i+1]`（上界夹到 4）之间线性插值。

未知值（`value < 0`）用 `raster_layer::unknown`（默认灰 0.55），透明度额外乘 0.6。

## 5 约定

- 世界单位米、右手系（+X 右、+Y 上、+Z 朝外），与 `engine/core/coordinate.h` 一致。
- 本头**不依赖 GL、不依赖 engine**；点云若由深度图反投影得到，换算在调用方完成（见 `engine/core/depth_backproject.md`）。
- 图层名与界面文本 ASCII（见 [layer_state.md](layer_state.md)）。

## 6 最小示例

```cpp
ui::render::view_scene_data d;
d.map.width = 60; d.map.height = 60; d.map.cell = 0.1f;
d.map.origin_x = -3.f; d.map.origin_y = 3.f;
d.map.values.assign(60u * 60u, 0.12f);
d.path.points = {{-2.f,-2.f,0.f}, {2.f,2.f,0.f}};
```

实测数据源：`examples/Robot Control/src/view/view_data.h`（MOCK，T5 换真实订阅）。
