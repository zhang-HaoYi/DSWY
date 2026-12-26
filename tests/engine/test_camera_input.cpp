/**
 * @file test_camera_input.cpp
 * @brief examples/Robot Control/src/view/camera_input.h T3 输入模式测试
 *
 * 覆盖验收项：
 *   1) 初始 yaw=0、pitch=-1.26、17° 俯角且画面水平（与 scene_view 共用 camera_pose_defaults）
 *   2) 左键拖动 = pan，滚轮 = zoom，Ctrl+左键拖动 = orbit
 *   3) 右键 down/move/up 对相机零副作用（留给后续功能绑定）
 *   4) 绕绿轴 / 绕红轴 / pan 下压 / 朝向光标缩放均不使 eye.z < 0，
 *      旋转不超过水平以上 90°
 *
 * 命名口径：套件名 / 用例名 / 辅助函数均 snake_case，断言沿用 debug::test。
 */

#include "view/camera_input.h"
#include "view/camera_pose.h"

#include <debug/test.hpp>
#include <glm/glm.hpp>

#include <cmath>

namespace {

constexpr float kEps = 1e-4f;

struct camera_fixture {
    engine::core::orbit_camera cam;
    robot_control::camera_input input{cam};

    camera_fixture() {
        robot_control::camera_pose_defaults::apply(cam);
        input.set_viewport(0, 0, 800, 600);
        input.set_mouse(0, 0);
    }

    bool state_eq(const engine::core::orbit_camera& other) const {
        return std::fabs(cam.yaw - other.yaw) < kEps &&
               std::fabs(cam.pitch - other.pitch) < kEps &&
               std::fabs(cam.distance - other.distance) < kEps &&
               glm::distance(cam.target, other.target) < kEps;
    }

    void drag(int button, int x0, int y0, int x1, int y1) {
        input.on_event(ui::ui_event::mouse_move(x0, y0));
        input.on_event(ui::ui_event::mouse_down(x0, y0, button));
        input.on_event(ui::ui_event::mouse_move(x1, y1));
        input.on_event(ui::ui_event::mouse_up(x1, y1, button));
    }
};

} // namespace

// ── 1) 初始机位水平摆正 ──
DEBUG_TEST(camera_input, initial_pose_level_and_17deg_depression) {
    DEBUG_EXPECT_FLOAT_EQ(robot_control::camera_pose_defaults::kYaw, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(robot_control::camera_pose_defaults::kPitch, -1.26f, kEps);

    camera_fixture f;
    DEBUG_EXPECT_TRUE(f.cam.ground_constraint);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.yaw, 0.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.pitch, -1.26f, kEps);
    DEBUG_EXPECT_GT(f.cam.eye().z, 0.0f);

    const glm::mat4 view = f.cam.view();
    const glm::vec3 right{view[0][0], view[1][0], view[2][0]};
    const glm::vec3 up{view[0][1], view[1][1], view[2][1]};
    DEBUG_EXPECT_FLOAT_EQ(right.x, 1.0f, kEps);
    DEBUG_EXPECT_FLOAT_EQ(up.x, 0.0f, kEps);
    DEBUG_EXPECT_GT(up.z, 0.9f);
    const float depression =
        std::atan2(f.cam.eye().z - f.cam.target.z,
                   std::sqrt(f.cam.eye().x * f.cam.eye().x +
                             f.cam.eye().y * f.cam.eye().y)) *
        180.0f / 3.14159265f;
    DEBUG_EXPECT_FLOAT_EQ(depression, 17.76f, 0.2f);
}

// ── 2) 左键拖动 = pan（yaw/pitch/distance 不变）──
DEBUG_TEST(camera_input, left_drag_pans_without_orbiting) {
    camera_fixture f;
    const engine::core::orbit_camera before = f.cam;
    f.drag(1, 400, 300, 460, 340);
    DEBUG_EXPECT_FALSE(f.input.panning());
    DEBUG_EXPECT_FALSE(f.input.orbiting());
    DEBUG_EXPECT_FLOAT_EQ(f.cam.yaw, before.yaw, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.pitch, before.pitch, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.distance, before.distance, kEps);
    DEBUG_EXPECT_LT(f.cam.target.x, before.target.x);   // 拖右 → 内容右移
    DEBUG_EXPECT_GT(f.cam.target.z, before.target.z);   // 拖下 → 内容下移
    DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);
}

// ── 3) 滚轮 = zoom ──
DEBUG_TEST(camera_input, wheel_zooms_toward_cursor) {
    camera_fixture f;
    const engine::core::orbit_camera before = f.cam;
    f.input.set_mouse(400, 300);
    DEBUG_EXPECT_TRUE(f.input.on_event(ui::ui_event::mouse_wheel(400, 300, 0, 2)));
    DEBUG_EXPECT_LT(f.cam.distance, before.distance);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.yaw, before.yaw, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.pitch, before.pitch, kEps);
    DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);

    const float zoomed = f.cam.distance;
    DEBUG_EXPECT_TRUE(f.input.on_event(ui::ui_event::mouse_wheel(400, 300, 0, -2)));
    DEBUG_EXPECT_GT(f.cam.distance, zoomed);
    DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);
}

// ── 4) Ctrl+左键拖动 = orbit ──
DEBUG_TEST(camera_input, ctrl_left_drag_orbits) {
    camera_fixture f;
    const engine::core::orbit_camera before = f.cam;
    f.input.on_event(ui::ui_event::key_down(ui::ui_key_code::left_control));
    DEBUG_EXPECT_TRUE(f.input.ctrl_down());
    f.drag(1, 400, 300, 480, 340);
    f.input.on_event(ui::ui_event::key_up(ui::ui_key_code::left_control));
    DEBUG_EXPECT_FALSE(f.input.ctrl_down());
    DEBUG_EXPECT_FALSE(f.input.orbiting());
    DEBUG_EXPECT_FALSE(f.input.panning());
    DEBUG_EXPECT_NE(f.cam.yaw, before.yaw);
    DEBUG_EXPECT_NE(f.cam.pitch, before.pitch);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.target.x, before.target.x, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.target.y, before.target.y, kEps);
    DEBUG_EXPECT_FLOAT_EQ(f.cam.target.z, before.target.z, kEps);
    DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);

    // SDL 原生 Ctrl 键码（SDLK_LCTRL=306）同样识别
    ui::ui_event sdl_ctrl(ui::ui_event_type::key_down);
    sdl_ctrl.data = ui::ui_key_data{306, 0, 0, false};
    f.input.on_event(sdl_ctrl);
    DEBUG_EXPECT_TRUE(f.input.ctrl_down());
}

// ── 5) 右键对相机零副作用 ──
DEBUG_TEST(camera_input, right_button_has_no_camera_side_effect) {
    camera_fixture f;
    const engine::core::orbit_camera before = f.cam;
    f.drag(3, 400, 300, 500, 420);
    DEBUG_EXPECT_FALSE(f.input.panning());
    DEBUG_EXPECT_FALSE(f.input.orbiting());
    DEBUG_EXPECT_TRUE(f.state_eq(before));

    // 右键按住期间移动不消费，抬起后状态仍不变
    f.input.on_event(ui::ui_event::mouse_down(400, 300, 3));
    DEBUG_EXPECT_FALSE(f.input.panning());
    DEBUG_EXPECT_FALSE(f.input.orbiting());
    f.input.on_event(ui::ui_event::mouse_move(460, 360));
    f.input.on_event(ui::ui_event::mouse_up(460, 360, 3));
    DEBUG_EXPECT_TRUE(f.state_eq(before));
}

// ── 6) 三种输入组合下的地面与 90° 上限约束 ──
DEBUG_TEST(camera_input, all_modes_respect_ground_and_90deg_limit) {
    camera_fixture f;
    f.input.on_event(ui::ui_event::key_down(ui::ui_key_code::left_control));
    for (int i = 0; i < 30; ++i) {
        // 绕绿轴（大 dx）+ 向上反转（大 dy）
        f.input.on_event(ui::ui_event::mouse_move(400, 300));
        f.input.on_event(ui::ui_event::mouse_down(400, 300, 1));
        f.input.on_event(ui::ui_event::mouse_move(400 + (i % 2 ? 700 : -700),
                                                  300 - 500));
        f.input.on_event(ui::ui_event::mouse_up(400, 300, 1));
        DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);
        DEBUG_EXPECT_LE(f.cam.to_ground_angles().elevation,
                        engine::core::orbit_camera::kHalfPi + kEps);
        DEBUG_EXPECT_LE((f.cam.target - f.cam.eye()).z, kEps);
    }
    f.input.on_event(ui::ui_event::key_up(ui::ui_key_code::left_control));

    // pan 下压 + 滚轮拉近，相机始终不低于地面
    for (int i = 0; i < 20; ++i) {
        f.drag(1, 400, 300, 420, 120);
        DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);
        f.input.on_event(ui::ui_event::mouse_wheel(400, 300, 0, 2));
        DEBUG_EXPECT_GE(f.cam.eye().z, 0.0f);
        DEBUG_EXPECT_LE(f.cam.to_ground_angles().elevation,
                        engine::core::orbit_camera::kHalfPi + kEps);
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
