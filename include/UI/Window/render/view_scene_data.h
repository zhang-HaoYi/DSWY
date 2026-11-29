#pragma once

// ==============================================================================
// ui/render/view_scene_data.h —— 3D 视图图层的数据容器（渲染件族·数据面）
//
// 定位（方案 §4.3「地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族 → ui」）：
//       本头是该族的**纯数据结构**：栅格（地图 / costmap / 深度图）、折线（路径）、
//       点集（激光 / 点云）、TF 位姿、机器人网格。纯 CPU、无 GL 依赖，
//       view_renderer 只读它绘制；数据由调用方（示例的 mock 或 T5 真实订阅）填充。
//
// 约定：
//   · 世界单位米、右手系（+X 右、+Y 上、+Z 朝外），与 engine/core/coordinate.h 一致。
//   · 栅格 values 行主序、范围 [0,1]，-1 = 未知（灰）；origin 为左上角格子的世界坐标，
//     cell 为格边长（米），x 向右、y 向下递增（ROS map 车道口径）。
//   · 颜色用 0..1 浮点 RGBA；伪彩由 pseudo_color() 统一给定，避免各处各写一套。
// ==============================================================================

#include <cstdint>
#include <vector>

namespace ui {
namespace render {

/// RGBA（0..1）
struct rgba {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

/// 世界坐标点
struct vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

/// 通用伪彩：t ∈ [0,1] → 蓝→青→绿→黄→红（地图/costmap/深度图共用）
inline rgba pseudo_color(float t) {
    if (!(t > 0.0f)) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    // 五段线性插值
    static const rgba kStops[5] = {
        {0.10f, 0.15f, 0.55f, 1.0f},   // 深蓝
        {0.05f, 0.65f, 0.75f, 1.0f},   // 青
        {0.15f, 0.75f, 0.25f, 1.0f},   // 绿
        {0.95f, 0.85f, 0.15f, 1.0f},   // 黄
        {0.90f, 0.20f, 0.15f, 1.0f},   // 红
    };
    const float s = t * 4.0f;
    const int i = static_cast<int>(s) > 3 ? 3 : static_cast<int>(s);
    const float f = s - static_cast<float>(i);
    const rgba& a = kStops[i];
    const rgba& b = kStops[i + 1 > 4 ? 4 : i + 1];
    return rgba{a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f,
                a.b + (b.b - a.b) * f, 1.0f};
}

/// 栅格图层（地图 / costmap / 深度图共用结构）
struct raster_layer {
    int width = 0;              ///< 列数
    int height = 0;             ///< 行数
    float origin_x = 0.0f;      ///< 左上角格子中心的世界 x（米）
    float origin_y = 0.0f;      ///< 左上角格子中心的世界 y（米）
    float cell = 0.1f;          ///< 格边长（米）
    std::vector<float> values;  ///< 行主序 [0,1]，-1 = 未知（灰）
    rgba unknown{0.55f, 0.55f, 0.55f, 1.0f};
    float alpha = 1.0f;         ///< 整体透明度（costmap 用 0.6）
    bool empty() const { return width <= 0 || height <= 0 || values.empty(); }
};

/// 折线（路径）
struct polyline_layer {
    std::vector<vec3> points;
    rgba color{0.20f, 0.55f, 1.00f, 1.0f};
    bool empty() const { return points.size() < 2; }
};

/// 点集（激光 / 点云）
struct point_set_layer {
    std::vector<vec3> points;
    rgba color{1.00f, 0.60f, 0.10f, 1.0f};
    float size = 3.0f;          ///< gl_PointSize
    bool empty() const { return points.empty(); }
};

/// TF 位姿（机器人 / 返航点标记）
struct tf_layer {
    vec3 position;
    float yaw = 0.0f;           ///< 绕 +Z 偏航（弧度）
    float axis_len = 0.6f;      ///< 坐标轴长度（米）
    bool visible = true;
};

/// 三角网格（机器人 STL）
struct mesh_layer {
    std::vector<vec3> positions;      ///< 顶点（已按模型自身坐标）
    std::vector<uint32_t> indices;    ///< 三角形索引（3 个一组）
    rgba color{0.75f, 0.78f, 0.82f, 1.0f};
    bool empty() const { return indices.empty(); }
};

/// 一帧 3D 视图的全部图层数据（调用方持有，renderer 只读）
struct view_scene_data {
    // 网格地面
    float grid_extent = 10.0f;         ///< 半边长（米）
    float grid_step = 1.0f;            ///< 网格间距（米）
    rgba  grid_color{0.24f, 0.30f, 0.36f, 1.0f};
    rgba  grid_axis_x{0.75f, 0.30f, 0.30f, 1.0f};   ///< +X 轴高亮
    rgba  grid_axis_y{0.30f, 0.70f, 0.35f, 1.0f};   ///< +Y 轴高亮

    // 栅格图层
    raster_layer map;
    raster_layer costmap;
    raster_layer depth;

    // 折线 / 点集
    polyline_layer path;
    point_set_layer laser;
    point_set_layer cloud;

    // TF 与机器人
    tf_layer robot;
    tf_layer home;
    bool has_home = false;
    mesh_layer robot_mesh;
};

} // namespace render
} // namespace ui
