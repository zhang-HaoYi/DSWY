# ui/Window/render —— 3D 视图图层渲染件族

> 归属：ui（方案 §4.3 反哺归属表「地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族 → ui」）
> 引入任务：T4
> 目录：include/UI/Window/render/（header-only）

## 1 这一族是什么

把 rviz 式 3D 视图拆成「**数据面 + 状态面 + 绘制面**」三层，三者都可独立使用：

| 层 | 文件 | 依赖 | 手册 |
|---|---|---|---|
| 状态面（图层开关） | [layer_state.h](layer_state.h) | 纯 CPU | [layer_state.md](layer_state.md) |
| 数据面（图层数据容器） | [view_scene_data.h](view_scene_data.h) | 纯 CPU | [view_scene_data.md](view_scene_data.md) |
| 绘制面（GL 绘制） | [view_renderer.h](view_renderer.h) | **OpenGL 4.6 + GLEW** | [view_renderer.md](view_renderer.md) |

九类图层（`view_layer` 枚举顺序即默认绘制顺序）：

| 图层 | 枚举 | 数据 | 画法 |
|---|---|---|---|
| 网格地面 | `grid` | `grid_extent/grid_step/grid_color` | GL_LINES，+X/+Y 轴高亮 |
| 地图 | `map` | `raster_layer map` | 伪彩 quad（z=0.00） |
| costmap | `costmap` | `raster_layer costmap` | 伪彩 quad 半透明（z=0.02） |
| 深度图 | `depth` | `raster_layer depth` | 伪彩 quad（z=0.04） |
| 路径 | `path` | `polyline_layer path` | GL_LINES 折线（z+0.03） |
| 激光 | `laser` | `point_set_layer laser` | GL_POINTS |
| 点云 | `pointcloud` | `point_set_layer cloud` | GL_POINTS |
| TF | `tf` | `tf_layer robot/home` | 三色坐标轴（X 红 / Y 绿 / Z 蓝） |
| 机器人 | `robot` | `mesh_layer robot_mesh` + `tf_layer robot` | 三角网格（按 yaw 旋转平移） |

## 2 依赖与边界

- 绘制面 `view_renderer.h` **header-only 引入 `GL/glew.h`**：只有链接了 OpenGL/GLEW 的目标才应包含它（ui_core 本体不引入，故不影响其它消费者的链接面）。
- 必须在 `opengl_window_adapter` 的 `begin_3d_scene() … end_3d_scene()` 段内调用（上下文已 make_current、深度测试已开）；**调用方要自行 `glClear(GL_DEPTH_BUFFER_BIT)`**（`begin_frame` 只清颜色）。
- 本族不产生 UI 批顶点，与 `uiCanvasBridge` 模式 A 契约（ui 批恒空）互不干扰。
- 不依赖 engine（相机在 `engine/core/orbit_camera.h`，由调用方持有并算出 mvp），也不依赖任何控件 —— 与取点工具（[../interaction/pick_tool.md](../interaction/pick_tool.md)）同属 ui 侧，但互不包含。

## 3 最小接线（示例见 examples/Robot Control/src/view/scene_view.h）

```cpp
#include "UI/Window/render/view_renderer.h"

ui::render::view_renderer r;
ui::render::view_scene_data data;   // 调用方填充（mock 或真实订阅）
ui::render::layer_state layers;     // 默认全开

// begin_3d_scene 段内：
glViewport(gx, gy, gw, gh);
glClear(GL_DEPTH_BUFFER_BIT);
if (!r.ready()) r.init();
const float mvp[16] = { /* 列主序 proj * view */ };
r.render(data, layers, mvp);
```

## 4 手册索引

- [layer_state.md](layer_state.md) —— 图层枚举与开关状态
- [view_scene_data.md](view_scene_data.md) —— 图层数据容器与伪彩口径
- [view_renderer.md](view_renderer.md) —— GL 绘制实现（API、绘制契约、坑）
