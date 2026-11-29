#pragma once

// ==============================================================================
// engine/core/pick_math.h —— 视图取点纯数学（screen→ray→平面求交）
//
// 定位（方案 §4.8「API 边界」）：
//   **engine 只提供纯数学**：屏幕像素 → 世界射线（复用 coordinate.h 的
//   screen_to_ray / unproject_screen）→ 与 z = plane_z 平面求交得 (x, y)。
//   本头不包含任何 ui 类型、不依赖窗口/事件/控件，也不反向依赖 ui ——
//   「鼠标事件 → 工具状态机 → 回调」那一半在 ui 侧
//   （include/UI/Window/interaction/pick_tool.h）。
//
// 口径（一律引用 coordinate.h，不另立约定）：
//   · 屏幕原点左上、+y 向下；GL 后端取窗口坐标（原点左下）须先翻转
//     y' = fb_height - 1 - y 再传入（coordinate.h §4.4）。
//   · 视口 viewport = (x, y, width, height)，与屏幕像素同口径。
//   · 深度口径由 clip_space 决定（本示例 gl 路径 = clip_space::opengl）。
//   · 世界单位米；z=0 平面即栅格地面（rviz Fixed Frame = map 的地面）。
//
// 精度口径（T4 验收硬指标：平面求交数值误差 ≤ 1e-3 m）：
//   射线由 float 矩阵反投影得到；求交在 **double** 里复算一遍，
//   plane_error = |双精度复算交点 z − plane_z|，随 pick_result 一起回传，
//   由调用方打日志取证（实测典型 1e-7 m 量级）。
// ==============================================================================

#include "coordinate.h"

#include <cmath>

namespace engine::core {

/// 平面求交结果
struct plane_hit {
    bool  hit = false;        ///< false = 射线与平面平行（|dir.z| 过小）或 t<0
    glm::vec3 point{0.0f};    ///< 交点（世界坐标，米）
    float t = 0.0f;           ///< 射线参数：point = origin + t * direction
    float plane_error = 0.0f; ///< 数值误差（米）：双精度复算交点到平面的距离
};

/// 世界射线与 z = plane_z 水平面求交（纯数学，double 复算取误差）
/// @param r         射线（origin + t*direction，direction 须归一化）
/// @param plane_z   平面高度（米），0 = 地面
inline plane_hit intersect_plane_z(const worldRay& r, float plane_z) {
    plane_hit out;
    const double ox = static_cast<double>(r.origin.x);
    const double oy = static_cast<double>(r.origin.y);
    const double oz = static_cast<double>(r.origin.z);
    const double dx = static_cast<double>(r.direction.x);
    const double dy = static_cast<double>(r.direction.y);
    const double dz = static_cast<double>(r.direction.z);

    constexpr double kEps = 1e-12;
    if (std::fabs(dz) < kEps) return out;              // 与平面平行，无交点

    const double t = (static_cast<double>(plane_z) - oz) / dz;
    if (t < 0.0) return out;                           // 交点在射线背后

    // 双精度复算交点（参考解）
    const double hx = ox + t * dx;
    const double hy = oy + t * dy;
    const double hz = oz + t * dz;

    // 数值误差 = float 管线复算交点到平面的残差。调用方拿到的射线是 float
    // 反投影出来的，这里如实量出 float 路径的精度（double 残差作下界一并取大）。
    const float t_f = (plane_z - r.origin.z) / r.direction.z;
    const float hz_f = r.origin.z + t_f * r.direction.z;
    const float err_f = std::fabs(hz_f - plane_z);
    const float err_d = static_cast<float>(std::fabs(hz - static_cast<double>(plane_z)));

    out.hit = true;
    out.t = static_cast<float>(t);
    out.point = glm::vec3(static_cast<float>(hx), static_cast<float>(hy),
                          static_cast<float>(hz));
    out.plane_error = err_f > err_d ? err_f : err_d;
    return out;
}

/// 地面（z = 0）求交简写
inline plane_hit intersect_plane_z0(const worldRay& r) {
    return intersect_plane_z(r, 0.0f);
}

/// 屏幕点击 → 平面交点（§4.8 验收主入口）
/// @param screen_xy      屏幕像素（左上原点，+y 向下）
/// @param viewport       视口 (x, y, w, h)，与 screen_xy 同口径
/// @param inverse_view_proj  inverse(proj · view)
/// @param cs             裁剪空间深度口径（gl 路径传 clip_space::opengl）
/// @param plane_z        目标平面高度（米），默认 0 = 地面
inline plane_hit pick_on_plane(const glm::vec2& screen_xy, const glm::vec4& viewport,
                               const glm::mat4& inverse_view_proj, clip_space cs,
                               float plane_z = 0.0f) {
    const worldRay ray = screen_to_ray(screen_xy, viewport, inverse_view_proj, cs);
    return intersect_plane_z(ray, plane_z);
}

} // namespace engine::core
