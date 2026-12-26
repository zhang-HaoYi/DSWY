#pragma once

// ==============================================================================
// engine/core/orbit_camera.h —— orbit 相机控制器（反哺：方案 §4.3 归属表）
//
// 能力：orbit（绕目标点旋转）/ zoom（滚轮缩放）/ pan（平移目标点）/ reset，
//       并产出 view / projection / view_proj 矩阵供渲染与拾取共用。
//
// 口径（全部引用 coordinate.h，不另立约定）：
//   · 右手系，世界上方向 kUpAxis = +Y；单位米；角度内部弧度。
//   · 视图矩阵 look_at(eye, target, kUpAxis)；投影 perspective(..., opengl)。
//   · yaw 绕 +Y、pitch 绕相机右轴，pitch 夹在 (-π/2, π/2) 内避免翻越天顶。
//
// 可选地面约束（默认关闭，保持库通用 +Y 语义；由 z=0 地面场景启用）：
//   · ground_constraint = true 时，eyez 不得低于 ground_z，相机相对 target
//     的水平仰角夹在 [kMinElevation, π/2]（以水平为基准，最多向上反转 90°），
//     绕地面竖直轴 +Z 的方位角左右不限；orbit/pan/zoom/zoom_toward 均受约束。
//   · 示例场景地面为 z=0（ROS 口径），启用方式与初值见
//     examples/Robot Control/src/view/camera_pose.h。
//
// 纯数学、无窗口/事件/控件依赖：鼠标事件 → 本控制器的 orbit/zoom/pan 调用
// 由调用方（ui 或示例）负责，engine 不反向依赖 ui。
// ==============================================================================

#include "coordinate.h"

#include <algorithm>
#include <cmath>

namespace engine::core {

class orbit_camera {
public:
    // ===================== 状态（可直接读，写走接口）=====================
    float yaw = 0.785f;                 ///< 绕 +Y 偏航（弧度）
    float pitch = 0.785f;               ///< 俯仰（弧度，夹紧在 ±kPitchLimit）
    float distance = 12.0f;             ///< 目标点到相机的距离（米）
    glm::vec3 target{0.0f, 0.0f, 0.0f}; ///< 观察目标点（世界坐标，米）
    float fov_y_rad = 0.9f;             ///< 垂直视场角（弧度，约 51.6°）
    float znear = 0.05f;                ///< 近裁剪面（米）
    float zfar = 500.0f;                ///< 远裁剪面（米）

    bool ground_constraint = false;     ///< 是否启用 z=ground_z 地面与仰角约束
    float ground_z = 0.0f;              ///< 地面高度（世界 z，米）

    static constexpr float kPitchLimit = 1.55334f;   ///< ≈ 89°
    static constexpr float kMinDistance = 0.2f;
    static constexpr float kMaxDistance = 500.0f;
    static constexpr float kHalfPi = 1.57079633f;    ///< π/2，水平基准向上反转上限
    static constexpr float kMinElevation = 0.01f;    ///< ≈0.57°，避水平视线与 +Y 平行奇异
    static constexpr glm::vec3 kGroundUpAxis{0.0f, 0.0f, 1.0f}; ///< 地面场景竖直向上 +Z

    // ===================== 矩阵 =====================
    /// 相机眼位：target + 距离沿 (yaw, pitch) 方向
    glm::vec3 eye() const {
        const float cp = std::cos(pitch);
        return target + glm::vec3(distance * cp * std::sin(yaw),
                                  distance * std::sin(pitch),
                                  distance * cp * std::cos(yaw));
    }

    glm::mat4 view() const {
        return look_at(eye(), target, kUpAxis);
    }

    glm::mat4 projection(float aspect) const {
        return perspective(fov_y_rad, aspect, znear, zfar, clip_space::opengl);
    }

    /// 正向链 proj · view（拾取时取 inverse）
    glm::mat4 view_proj(float aspect) const {
        return projection(aspect) * view();
    }

    // ===================== 地面坐标系换算（可选约束用）=====================
    /// 地面系视角：azimuth 绕 +Z（左右不限），elevation 为眼位相对 target 的水平仰角
    struct ground_angles {
        float azimuth = 0.0f;   ///< 绕 +Z 方位角（弧度，归一到 (-π, π]）
        float elevation = 0.0f; ///< 眼位高于 target 的仰角（0 = 水平基准，π/2 = 正上方）
    };

    /// 把当前 eye - target 换算为地面系 (azimuth, elevation)，不改动状态
    ground_angles to_ground_angles() const {
        const glm::vec3 off = eye() - target;
        const float r_xy = std::sqrt(off.x * off.x + off.y * off.y);
        ground_angles out;
        out.azimuth = normalize_angle(std::atan2(off.y, off.x));
        out.elevation = std::atan2(off.z, r_xy);
        return out;
    }

    /// 由地面系 (azimuth, elevation) 反解 yaw/pitch，保持 eye() 几何一致
    /// elevation 夹在 [kMinElevation, π/2]；azimuth 不限（仅归一到 (-π, π]）
    void from_ground_angles(float azimuth, float elevation) {
        const float e = std::clamp(elevation, kMinElevation, kHalfPi);
        const float ce = std::cos(e);
        const float se = std::sin(e);
        const float ox = distance * ce * std::cos(azimuth);
        const float oy = distance * ce * std::sin(azimuth);
        const float oz = distance * se;
        const float sp = std::clamp(oy / distance, -1.0f, 1.0f);
        pitch = std::asin(sp);
        const float cp = std::sqrt(std::max(0.0f, 1.0f - sp * sp));
        if (cp > 1e-5f) {
            yaw = normalize_angle(std::atan2(ox / (distance * cp),
                                             oz / (distance * cp)));
        }
        // cp≈0 时 yaw 无几何意义，保留原值（eye/target 已唯一决定姿态）
    }

    /// 夹紧到地面约束允许集：target.z >= ground_z、eye.z >= ground_z、
    /// 仰角 ∈ [kMinElevation, π/2]；不改 azimuth（左右不限）
    void apply_ground_constraint() {
        if (!ground_constraint) return;
        distance = std::clamp(distance, kMinDistance, kMaxDistance);
        if (target.z < ground_z) target.z = ground_z;
        ground_angles a = to_ground_angles();
        from_ground_angles(a.azimuth, a.elevation);
        const float ez = eye().z;
        if (ez < ground_z) {
            target.z += (ground_z - ez) + 1e-4f;
        }
    }

    /// 角度归一到 (-π, π]，供 yaw 与 azimuth 共用
    static float normalize_angle(float a) {
        constexpr float kPi = 3.14159265f;
        constexpr float kTwoPi = 6.2831853f;
        while (a > kPi) a -= kTwoPi;
        while (a < -kPi) a += kTwoPi;
        return a;
    }

    // ===================== 交互 =====================
    /// 旋转：dx/dy 为像素位移（右/下为正），转成弧度增量
    /// 方向口径（修复轮 2 · 人工验收③「视角移动反人类」重做）：
    ///   画面内容跟手（Blender/rviz/FBX 查看器的直接操纵习惯）——
    ///   右键平移里 target 已按「拖右 → 内容右移（相机左移）」接线，
    ///   旋转必须同向：拖右 = 相机绕目标左转 → yaw 减小；拖下 = 相机抬升
    ///   （近处地面内容下移跟手）→ pitch 增大。此前 yaw 随 dx 增大，
    ///   画面与平移反向，两个拖拽手感互相矛盾。
    /// 地面约束启用时改用地面系 (azimuth, elevation)：拖右方位角减小、
    /// 拖下仰角增大（最多到 π/2），eyez 永不低于 ground_z。
    void orbit(float dx_pixels, float dy_pixels,
               float pixels_per_radian = 300.0f) {
        if (pixels_per_radian <= 0.0f) pixels_per_radian = 300.0f;
        if (ground_constraint) {
            ground_angles a = to_ground_angles();
            a.azimuth = normalize_angle(a.azimuth - dx_pixels / pixels_per_radian);
            a.elevation = std::clamp(a.elevation + dy_pixels / pixels_per_radian,
                                     kMinElevation, kHalfPi);
            from_ground_angles(a.azimuth, a.elevation);
            apply_ground_constraint();
            return;
        }
        yaw -= dx_pixels / pixels_per_radian;
        pitch += dy_pixels / pixels_per_radian;
        pitch = std::clamp(pitch, -kPitchLimit, kPitchLimit);
        yaw = normalize_angle(yaw);
    }

    /// 缩放：steps > 0 拉近、< 0 拉远（滚轮一格 ≈ 1 step，几何级步进）
    void zoom(float steps) {
        distance *= std::pow(0.88f, steps);
        distance = std::clamp(distance, kMinDistance, kMaxDistance);
        apply_ground_constraint();
    }

    /// 缩放并保持光标下的世界点不动（zoom toward cursor，修复轮 2 · ③）
    /// ray_dir = 世界系单位射线方向（光标 → 场景；由 engine::core::screen_to_ray
    /// 反投影得到，调用方负责换算，本类保持纯数学）。保持 yaw/pitch 不变，
    /// 只改 distance 与 target：光标射线与「过 target 且垂直视轴」平面的交点
    /// 在缩放前后落到同一屏幕像素（中心光标时退化为原地缩放，target 不变）。
    /// @param steps    缩放步数（>0 拉近）
    /// @param ray_dir  光标世界射线方向（须归一化）
    void zoom_toward(float steps, const glm::vec3& ray_dir) {
        const float nd = std::clamp(distance * std::pow(0.88f, steps),
                                    kMinDistance, kMaxDistance);
        const float denom = glm::dot(ray_dir, glm::normalize(eye() - target));
        const float t0 = (std::fabs(denom) > 1e-5f) ? (-distance / denom) : -1.0f;
        if (steps == 0.0f || nd == distance || t0 <= 0.0f) {
            zoom(steps);                      // 射线退化（背向/平行）→ 中心缩放兜底
            return;
        }
        const glm::vec3 E = eye();
        const glm::vec3 D = glm::normalize(E - target);   // target → eye
        const float lam = -nd / denom;                    // 新眼位到同一点的射线距离
        const glm::vec3 E2 = E + (t0 - lam) * ray_dir;
        target = E2 - D * nd;
        distance = nd;
        apply_ground_constraint();
    }

    /// 平移目标点：像素位移沿相机右轴/世界上方向（屏幕右 = 目标右移）
    /// 地面约束启用时以 +Z 为地面竖直向上（与 scene_view 的 z=0 地面一致），
    /// 并夹紧 eye.z >= ground_z；俯视/仰视奇异方向回退到 +Y 求右轴。
    void pan(float dx_pixels, float dy_pixels, int viewport_w, int viewport_h) {
        if (viewport_w <= 0 || viewport_h <= 0) return;
        const float scale = 2.0f * distance * std::tan(fov_y_rad * 0.5f) /
                            static_cast<float>(viewport_h);
        const glm::vec3 fwd = glm::normalize(target - eye());
        glm::vec3 right;
        if (ground_constraint) {
            const glm::vec3 r = glm::cross(fwd, kGroundUpAxis);
            right = glm::length(r) > 1e-4f ? glm::normalize(r)
                  : glm::normalize(glm::cross(fwd, kUpAxis));
        } else {
            right = glm::normalize(glm::cross(fwd, kUpAxis));
        }
        const glm::vec3 up = glm::normalize(glm::cross(right, fwd));
        target += right * (-dx_pixels * scale) + up * (dy_pixels * scale);
        apply_ground_constraint();
    }

    /// 回到库默认机位（yaw/pitch 0.785、distance 12、target 原点）
    /// 地面约束场景的专用初值由调用方设置（见 camera_pose.h）并调用
    /// apply_ground_constraint()；本接口保持库通用语义不变。
    void reset() {
        yaw = 0.785f;
        pitch = 0.785f;
        distance = 12.0f;
        target = glm::vec3(0.0f);
        apply_ground_constraint();
    }
};

} // namespace engine::core
