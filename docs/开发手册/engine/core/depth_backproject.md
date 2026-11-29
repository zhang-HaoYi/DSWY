# depth_backproject 模块手册

> 模块文件：include/engine/core/depth_backproject.h（header-only）
> 职责：深度图 → 点云反投影（相机内参数学）
> 交叉链接：[core/coordinate.md](coordinate.md)（坐标口径）、[../../../ui/Window/render/view_scene_data.md](../../../ui/Window/render/view_scene_data.md)（点云渲染数据面）
> 引入任务：T4（方案 §4.3 反哺归属表「深度→点云反投影（相机内参数学）→ engine」、§4.5「深度图经相机内参反投影成点云；渲染归 ui、内参反投影归 engine」）

## 1 模块定位

把单通道浮点深度图（每像素 = 距离，米）按针孔内参反投影成点云。**纯数学 + 纯数据**：不依赖窗口 / 事件 / ui / GL。

## 2 引入方式与依赖

```cpp
#include "engine/core/depth_backproject.h"   // 需要 glm 头路径
```

依赖 `<glm/glm.hpp>`、`<cmath>`、`<cstddef>`、`<vector>`。**header-only**。

## 3 类型定义

```cpp
namespace engine::core {
struct camera_intrinsics {
    float fx, fy;   // 焦距（像素）
    float cx, cy;   // 主点（像素）
    int   width, height;
    bool  valid() const;   // width>0 && height>0 && fx>0 && fy>0
};
}
```

**坐标口径（ROS 相机光学系，与 rviz 一致）**：`+X` 图像右、`+Y` 图像下、`+Z` 沿光轴向前；`u = cx + fx·X/Z`，`v = cy + fy·Y/Z`。点云落在光学系；放到 `map`/`base_link` 须由调用方再乘外参（本头不做）。

## 4 API 参考

| 函数 | 说明 |
|---|---|
| `glm::vec3 backproject_pixel(const camera_intrinsics& k, int u, int v, float z)` | 单像素：深度 `z`（米）→ 光学系点 |
| `std::vector<glm::vec3> backproject_depth(const camera_intrinsics& k, const float* depth, size_t count, float max_range = 0.f, int stride_px = 1)` | 整帧反投影 → 点云（行主序，取 `width*height` 个值） |

无效值一律跳过：`depth <= 0`、非有限值（NaN/Inf）、或 `max_range > 0 && z > max_range`。`stride_px > 1` 时隔点采样降密度（默认 1 = 全像素）。

## 5 行为详解

- `count < width*height` 时只处理到 `count` 为止，不会越界。
- 输出顺序为逐行扫描序（与输入一致），便于与 RGB 对齐。
- 不做畸变校正、不做双边滤波 —— 本模块只承担「内参反投影」这一件事。

## 6 最小示例

```cpp
#include "engine/core/depth_backproject.h"

engine::core::camera_intrinsics K{90.f, 90.f, 32.f, 24.f, 64, 48};
std::vector<float> depth(64 * 48, 3.0f);
auto cloud = engine::core::backproject_depth(K, depth.data(), depth.size(), 4.5f, 2);
```

实测（examples/Robot Control `--smoke`）：`src/view/view_data.h::build_point_cloud` 用本接口把 64×48 mock 深度图反投影成点云，再乘相机外参摆到世界系，截图中呈青色点簇（logs/t4_view.png）。

## 7 常见问题

**点云方向不对？** 光学系 +Y 向下、+Z 向前；机体系通常 +X 前 / +Y 左 / +Z 上，需 `bx = z, by = -x, bz = -y`（见示例 `build_point_cloud`）。

**点太密？** 调 `stride_px`（2 = 每 2 像素取 1），或加大 `max_range` 丢远端。
