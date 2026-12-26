/**
 * @file test_orbit_camera.cpp
 * @brief engine/core/orbit_camera.h T3 地面约束与通用语义测试
 *
 * 覆盖验收项：
 *   1) 库默认 reset 口径与 ground_constraint=false 的通用语义保持不变
 *   2) 示例初值 yaw=0、pitch=-1.26、eyez>0、17° 俯角且画面水平无滚转
 *   3) 绕绿轴（地面 +Z 方位）左右不限、不使 eye.z < 0
 *   4) 绕红轴（仰角）以水平为基准最多向上反转 90°，不越天顶、不穿地
 *   5) pan 下压与 zoom_toward 均保持 eye.z >= 0
 *
 * 命名口径：套件名 / 用例名 / 辅助函数均 snake_case，断言沿用 debug::test。
 */

#include <engine/core/orbit_camera.h>

#include <debug/test.hpp>
#include <glm/glm.hpp>

#include <cmath>

namespace {

constexpr float kEps = 1e-4f;
constexpr float kPi = 3.14159265f;

engine::core::orbit_camera make_scene_camera() {
    engine::core::orbit_camera cam;
    cam.yaw = 0.0f;
    cam.pitch = -1.26f;
    cam.distance = 12.0f;
    cam.target = glm::vec3(0.0f);
    cam.ground_constraint = true;
    cam.ground_z = 0.0f;
    cam.apply_ground_constraint();
    return cam;
}

float elevation_deg(const engine::core::orbit_camera& cam) {
    return cam.to_ground_angles().elevation * 180.0f / kPi;
}

} // namespace

// ── 1) 库通用语义不变 ──
DEBUG_TEST(orbit_camera, generic_defaults_and_reset_unchanged) {
    engine::core::orbit_camera cam;
    DEBUG_EXPECT_FALSE(cam.ground_constraint);
    DEBUG_EXPECT_FLOAT_EQ(cam.yaw, 0.785f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.pitch, 0.785f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.distance, 12.0f, kEps);

    cam.orbit(90.0f, 30.0f);
    cam.pan(20.0f, -10.0f, 800, 600);
    cam.zoom(2.0f);
    cam.reset();
    DEBUG_EXPECT_FLOAT_EQ(cam.yaw, 0.785f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.pitch, 0.785f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.distance, 12.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.target.x, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.target.y, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.target.z, 0.0f, kEps);
}

// ── 2) 示例初值：yaw=0、17° 俯角、水平无滚转 ──
DEBUG_TEST(orbit_camera, scene_initial_pose_is_level_with_17deg_depression) {
    const engine::core::orbit_camera cam = make_scene_camera();
    DEBUG_EXPECT_FLOAT_EQ(cam.yaw, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.pitch, -1.26f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(cam.ground_z, 0.0f, kEps);
    DEBUG_EXPECT_GT(cam.eye().z, 0.0f);

    // 17° 俯角：眼位高于目标约 17.8°，视线向下
    DEBUG_EXPECT_FLOAT_EQ(elevation_deg(cam), 17.76f, 0.2f);
    DEBUG_EXPECT_LT((cam.target - cam.eye()).z, 0.0f);

    // 水平无滚转：屏幕右轴 = +X，屏幕上轴无 X 分量且主要朝 +Z
    const glm::mat4 view = cam.view();
    const glm::vec3 right{view[0][0], view[1][0], view[2][0]};
    const glm::vec3 up{view[0][1], view[1][1], view[2][1]};
    DEBUG_EXPECT_FLOAT_EQ(right.x, 1.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(right.y, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(right.z, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(up.x, 0.0f, kEps);
    DEBUG_EXPECT_GT(up.z, 0.9f);
}

// ── 3) 绕绿轴（左右不限）不穿地 ──
DEBUG_TEST(orbit_camera, green_axis_rotation_unlimited_and_above_ground) {
    engine::core::orbit_camera cam = make_scene_camera();
    const float start_elev = elevation_deg(cam);
    bool crossed_positive_x = false;
    bool crossed_negative_x = false;
    for (int i = 0; i < 40; ++i) {
        cam.orbit(150.0f, 0.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(elevation_deg(cam), start_elev, 0.2f);
        const float az = cam.to_ground_angles().azimuth;
        if (std::fabs(az) < 0.6f) crossed_positive_x = true;
        if (std::fabs(std::fabs(az) - kPi) < 0.6f) crossed_negative_x = true;
    }
    // 6000 px / 300 px per rad ≈ 20 rad > 3 圈：方位角左右不限
    DEBUG_EXPECT_TRUE(crossed_positive_x);
    DEBUG_EXPECT_TRUE(crossed_negative_x);
    DEBUG_EXPECT_GE(cam.eye().z, 0.0f);

    // 反向同样不穿地
    for (int i = 0; i < 40; ++i) {
        cam.orbit(-150.0f, 0.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
    }
}

// ── 4) 绕红轴（仰角）：水平基准向上最多 90° ──
DEBUG_TEST(orbit_camera, red_axis_elevation_capped_at_90_degrees) {
    engine::core::orbit_camera cam = make_scene_camera();
    for (int i = 0; i < 20; ++i) {
        cam.orbit(0.0f, 120.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
        DEBUG_EXPECT_LE(cam.to_ground_angles().elevation,
                        engine::core::orbit_camera::kHalfPi + kEps);
        DEBUG_EXPECT_LE(cam.eye().z, cam.distance + cam.target.z + kEps);
        DEBUG_EXPECT_LE((cam.target - cam.eye()).z, kEps);
    }
    DEBUG_EXPECT_FLOAT_EQ(elevation_deg(cam), 90.0f, 0.2f);

    // 反向压到水平基准之上，仍不低于地面
    for (int i = 0; i < 20; ++i) {
        cam.orbit(0.0f, -120.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
        DEBUG_EXPECT_GE(cam.to_ground_angles().elevation,
                        engine::core::orbit_camera::kMinElevation - kEps);
        DEBUG_EXPECT_LE(cam.to_ground_angles().elevation,
                        engine::core::orbit_camera::kHalfPi + kEps);
    }
    DEBUG_EXPECT_GE(elevation_deg(cam), 0.0f);
}

// ── 5) pan 下压与 zoom_toward 不穿地 ──
DEBUG_TEST(orbit_camera, pan_down_and_zoom_toward_never_below_ground) {
    engine::core::orbit_camera cam = make_scene_camera();
    for (int i = 0; i < 20; ++i) {
        cam.pan(40.0f, -180.0f, 800, 600);
        DEBUG_EXPECT_GE(cam.target.z, 0.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
    }
    cam.pan(-100.0f, 180.0f, 800, 600);
    DEBUG_EXPECT_GE(cam.eye().z, 0.0f);

    const glm::vec3 down_ray = glm::normalize(glm::vec3(0.1f, -0.1f, -1.0f));
    for (float step : {3.0f, 3.0f, -5.0f, 5.0f}) {
        cam.zoom_toward(step, down_ray);
        DEBUG_EXPECT_GE(cam.target.z, 0.0f);
        DEBUG_EXPECT_GE(cam.eye().z, 0.0f);
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
