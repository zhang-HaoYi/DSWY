#pragma once

// ==============================================================================
// examples/Robot Control/src/view/camera_pose.h —— 3D 视图初始机位（T3）
//
// 用户裁定：17度俯角正常，相机初始不水平 → yaw=0、pitch=-1.26、roll=0；
// 启用 engine::core::orbit_camera 的地面约束（地面 z=0，eyez >= 0，
// 水平基准向上最多反转 90°，左右不限）。示例与单测共用本初值口径。
// ==============================================================================

#include "engine/core/orbit_camera.h"

namespace robot_control {

struct camera_pose_defaults {
    static constexpr float kYaw = 0.0f;
    static constexpr float kPitch = -1.26f;     ///< 约 17.8° 俯角（17° 俯角不变）
    static constexpr float kDistance = 12.0f;
    static constexpr float kGroundZ = 0.0f;

    static void apply(engine::core::orbit_camera& cam) {
        cam.yaw = kYaw;
        cam.pitch = kPitch;
        cam.distance = kDistance;
        cam.target = glm::vec3(0.0f);
        cam.ground_constraint = true;
        cam.ground_z = kGroundZ;
        cam.apply_ground_constraint();
    }
};

} // namespace robot_control
