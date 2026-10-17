/**
 * @file test_coordinate.cpp
 * @brief engine/core/coordinate.h 世界坐标约定测试（游戏引擎基建 r1）
 *
 * 覆盖验收项：
 *   1) 右手系叉积：x × y = z（并与坐标层常量互验）
 *   2) perspective(opengl) 与 glm::perspective 默认行为一致（容差 1e-5）；
 *      perspective(directx12) 投影 near/far 到 NDC 后深度为 0 → 1；
 *      ortho 同款：ortho(opengl) ≡ glm::ortho 默认、ortho(directx12) 0 → 1
 *   3) 投影往返：世界点 → clip → NDC → unproject 回到原点（两种 clip_space）；
 *      ortho 往返（directx12 分支）一并覆盖
 *   4) 相机默认前向 -Z、上方向 +Y（坐标层常量 + look_at 构造 view 矩阵验证）
 *   5) 符合性：rhi/scene/camera_node.h 的 view = inverse(world_transform)，
 *      且 glm::perspective 默认为右手系（深度 -1 → 1）——场景图为头文件层，
 *      仅需 glm 头即可编译链接，无需拉入 mylib_rhi 库 target
 * 附带：锁定欧拉角 YXZ 顺序（euler_yxz_to_matrix = Ry·Rx·Rz，非 ZYX）。
 *
 * 命名口径：套件名 / 用例名 / 辅助函数均 snake_case，断言沿用 debug::test
 * 框架既有宏族（DEBUG_TEST / DEBUG_EXPECT_*）。
 */

#include <engine/core/coordinate.h>

#include <debug/test.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>  // std::max（亦先行满足 rhi/scene 对 std::find_if 的顺序依赖）

// 符合性项：rhi 场景层相机（头文件层，含 GLM_ENABLE_EXPERIMENTAL 的自洽定义）
#include <rhi/scene/camera_node.h>

namespace {

constexpr float kTightEps = 1e-5f;      // 与 glm 数值一致性
// 逆矩阵往返容差：深度行反解会放大 NDC 误差（du/dndc ≈ (f-n)·u²/(2·f·n)，
// near=0.1、距离≈18 时 ≈ 1.6e3），float32 的 1e-7 级误差 → 1e-4~1e-3 世界单位
constexpr float kRoundTripEps = 1e-3f;

/// 两矩阵最大逐元素差（顺序锁定用的粗比较）
float max_abs_diff(const glm::mat4& a, const glm::mat4& b) {
    float worst = 0.0f;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            worst = std::max(worst, std::fabs(a[c][r] - b[c][r]));
        }
    }
    return worst;
}

/// 投影往返共用体（两种 clip_space 各跑一遍，断言落在当前用例上下文）
void run_projection_round_trip(engine::core::clip_space cs) {
    const float fovy = glm::radians(60.0f);
    const float aspect = 16.0f / 9.0f;
    const float znear = 0.1f;
    const float zfar = 200.0f;

    const glm::vec3 eye{3.0f, 2.0f, 8.0f};
    const glm::mat4 proj = engine::core::perspective(fovy, aspect, znear, zfar, cs);
    const glm::mat4 view = engine::core::look_at(eye, glm::vec3(0.0f, 0.5f, -1.0f),
                                                 engine::core::kUpAxis);
    const glm::mat4 view_proj = proj * view;
    const glm::mat4 inverse_view_proj = glm::inverse(view_proj);

    // 世界点 → clip → NDC → unproject
    const glm::vec3 world_point{1.3f, -0.6f, -9.7f};
    const glm::vec4 clip = view_proj * glm::vec4(world_point, 1.0f);
    DEBUG_EXPECT_GT(clip.w, 0.0f);  // 右手系：前向点 w > 0
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    const glm::vec3 back = engine::core::unproject(ndc, inverse_view_proj);
    DEBUG_EXPECT_FLOAT_EQ(back.x, world_point.x, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back.y, world_point.y, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back.z, world_point.z, kRoundTripEps);

    // 窗口深度 → NDC z 的换算口径（按 clip_space 区分）
    if (cs == engine::core::clip_space::opengl) {
        DEBUG_EXPECT_FLOAT_EQ(engine::core::ndc_z_from_window_depth(0.0f, cs), -1.0f, kTightEps);
        DEBUG_EXPECT_FLOAT_EQ(engine::core::ndc_z_from_window_depth(1.0f, cs), 1.0f, kTightEps);
    } else {
        DEBUG_EXPECT_FLOAT_EQ(engine::core::ndc_z_from_window_depth(0.0f, cs), 0.0f, kTightEps);
        DEBUG_EXPECT_FLOAT_EQ(engine::core::ndc_z_from_window_depth(1.0f, cs), 1.0f, kTightEps);
    }

    // 屏幕口径（左上原点视口）↔ NDC 往返：由真实 NDC 反算像素与窗口深度，
    // unproject_screen 应还原同一点（顺带验证 y 向下换算与深度映射）
    const glm::vec4 viewport{0.0f, 0.0f, 800.0f, 600.0f};
    const glm::vec3 screen_pos{
        viewport.x + (ndc.x + 1.0f) * 0.5f * viewport.z,
        viewport.y + (1.0f - ndc.y) * 0.5f * viewport.w,
        (cs == engine::core::clip_space::opengl) ? (ndc.z + 1.0f) * 0.5f : ndc.z,
    };
    const glm::vec3 back_screen =
        engine::core::unproject_screen(screen_pos, viewport, inverse_view_proj, cs);
    DEBUG_EXPECT_FLOAT_EQ(back_screen.x, world_point.x, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back_screen.y, world_point.y, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back_screen.z, world_point.z, kRoundTripEps);

    // 屏幕射线：方向归一化、指向场景深处（-Z 侧），原点落在视空间近平面上
    const engine::core::worldRay ray = engine::core::screen_to_ray(
        glm::vec2(viewport.z * 0.5f, viewport.w * 0.5f), viewport, inverse_view_proj, cs);
    DEBUG_EXPECT_FLOAT_EQ(glm::length(ray.direction), 1.0f, kTightEps);
    DEBUG_EXPECT_LT(ray.direction.z, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(glm::distance(ray.origin, eye), znear, 1e-3f);
}

} // namespace

// ── 1) 右手系基础：叉积 ──
DEBUG_TEST(coordinate_space, cross_product_x_cross_y_equals_z) {
    const glm::vec3 x_axis{1.0f, 0.0f, 0.0f};
    const glm::vec3 y_axis{0.0f, 1.0f, 0.0f};
    const glm::vec3 z_axis = glm::cross(x_axis, y_axis);

    DEBUG_EXPECT_FLOAT_EQ(z_axis.x, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(z_axis.y, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(z_axis.z, 1.0f, kTightEps);

    // 与坐标层常量互验：+Z 朝屏幕外 = 相机默认前向的反向
    const glm::vec3 expected{0.0f, 0.0f, 1.0f};
    DEBUG_EXPECT_FLOAT_EQ(z_axis.x, expected.x, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(z_axis.z, -engine::core::kForwardAxis.z, kTightEps);

    // 常量三向自洽：right × up = out
    const glm::vec3 out = glm::cross(engine::core::kRightAxis, engine::core::kUpAxis);
    DEBUG_EXPECT_FLOAT_EQ(out.z, 1.0f, kTightEps);
}

// ── 2) perspective(opengl) ≡ glm::perspective 默认行为 ──
DEBUG_TEST(projection_opengl, matches_glm_perspective_default) {
    const float fovy = glm::radians(60.0f);
    const float aspect = 16.0f / 9.0f;
    const float znear = 0.1f;
    const float zfar = 100.0f;

    const glm::mat4 mine =
        engine::core::perspective(fovy, aspect, znear, zfar, engine::core::clip_space::opengl);
    const glm::mat4 glm_default = glm::perspective(fovy, aspect, znear, zfar);

    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            DEBUG_EXPECT_FLOAT_EQ(mine[c][r], glm_default[c][r], kTightEps);
        }
    }

    // 深度端点对照：opengl 为 -1 → +1
    const glm::vec4 clip_near = mine * glm::vec4(0.0f, 0.0f, -znear, 1.0f);
    const glm::vec4 clip_far = mine * glm::vec4(0.0f, 0.0f, -zfar, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.z / clip_near.w, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_far.z / clip_far.w, 1.0f, kTightEps);
}

// ── 2) perspective(directx12)：深度范围 0 → 1 ──
DEBUG_TEST(projection_directx12, depth_range_zero_to_one) {
    const float fovy = glm::radians(60.0f);
    const float aspect = 16.0f / 9.0f;
    const float znear = 0.1f;
    const float zfar = 100.0f;

    const glm::mat4 proj =
        engine::core::perspective(fovy, aspect, znear, zfar, engine::core::clip_space::directx12);

    // 视空间前向点（z = -near / -far）投影到 NDC z ∈ {0, 1}
    const glm::vec4 clip_near = proj * glm::vec4(0.0f, 0.0f, -znear, 1.0f);
    const glm::vec4 clip_far = proj * glm::vec4(0.0f, 0.0f, -zfar, 1.0f);
    DEBUG_EXPECT_GT(clip_near.w, 0.0f);  // 右手系：w = -z_eye > 0
    DEBUG_EXPECT_GT(clip_far.w, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.z / clip_near.w, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_far.z / clip_far.w, 1.0f, kTightEps);

    // 中点深度应严格落在 (0, 1) 开区间
    const float mid_depth = 0.5f * (znear + zfar);
    const glm::vec4 clip_mid = proj * glm::vec4(0.0f, 0.0f, -mid_depth, 1.0f);
    const float ndc_mid = clip_mid.z / clip_mid.w;
    DEBUG_EXPECT_GT(ndc_mid, 0.0f);
    DEBUG_EXPECT_LT(ndc_mid, 1.0f);

    // 与 opengl 版本的差异只在深度行（x/y/w 行必须一致）
    const glm::mat4 gl_proj =
        engine::core::perspective(fovy, aspect, znear, zfar, engine::core::clip_space::opengl);
    DEBUG_EXPECT_FLOAT_EQ(proj[0][0], gl_proj[0][0], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[1][1], gl_proj[1][1], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[2][3], gl_proj[2][3], kTightEps);
    DEBUG_EXPECT_GT(max_abs_diff(proj, gl_proj), kTightEps);  // 深度行确有不同
}

// ── 2) ortho(opengl) ≡ glm::ortho 默认行为（GL 深度 -1 → 1）──
DEBUG_TEST(ortho_opengl, matches_glm_ortho_default) {
    const float left = -4.0f;
    const float right = 4.0f;
    const float bottom = -3.0f;
    const float top = 3.0f;
    const float znear = 0.5f;
    const float zfar = 50.0f;

    const glm::mat4 mine = engine::core::ortho(left, right, bottom, top, znear, zfar,
                                               engine::core::clip_space::opengl);
    const glm::mat4 glm_gl = glm::ortho(left, right, bottom, top, znear, zfar);

    // glm::ortho 默认 GL 深度口径（-1 → 1），应与坐标层 opengl 分支逐位一致
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            DEBUG_EXPECT_FLOAT_EQ(mine[c][r], glm_gl[c][r], kTightEps);
        }
    }

    // 深度端点对照：视空间前向点 z = -near / -far（ortho w 恒为 1）
    const glm::vec4 clip_near = mine * glm::vec4(0.0f, 0.0f, -znear, 1.0f);
    const glm::vec4 clip_far = mine * glm::vec4(0.0f, 0.0f, -zfar, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.w, 1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.z / clip_near.w, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_far.z / clip_far.w, 1.0f, kTightEps);

    // 裁剪盒映射：左下角 → NDC (-1,-1)，右上角 → NDC (+1,+1)
    const glm::vec4 clip_min = mine * glm::vec4(left, bottom, -znear, 1.0f);
    const glm::vec4 clip_max = mine * glm::vec4(right, top, -znear, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_min.x / clip_min.w, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_min.y / clip_min.w, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_max.x / clip_max.w, 1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_max.y / clip_max.w, 1.0f, kTightEps);
}

// ── 2) ortho(directx12)：深度范围 0 → 1（near → 0、far → 1、中点线性 0.5）──
DEBUG_TEST(ortho_directx12, depth_range_zero_to_one) {
    const float left = -4.0f;
    const float right = 4.0f;
    const float bottom = -3.0f;
    const float top = 3.0f;
    const float znear = 0.5f;
    const float zfar = 50.0f;

    const glm::mat4 proj = engine::core::ortho(left, right, bottom, top, znear, zfar,
                                               engine::core::clip_space::directx12);

    // 视空间前向点投影到 NDC z ∈ {0, 1}（DX12 深度 0 → 1）
    const glm::vec4 clip_near = proj * glm::vec4(0.0f, 0.0f, -znear, 1.0f);
    const glm::vec4 clip_far = proj * glm::vec4(0.0f, 0.0f, -zfar, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.w, 1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.z / clip_near.w, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_far.z / clip_far.w, 1.0f, kTightEps);

    // 中点按线性插值验证：ortho 深度行为仿射映射，中点必为 0.5
    const float mid_depth = 0.5f * (znear + zfar);
    const glm::vec4 clip_mid = proj * glm::vec4(0.0f, 0.0f, -mid_depth, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_mid.z / clip_mid.w, 0.5f, kTightEps);

    // 与 opengl 版本的差异只在深度行（x/y 行与平移、w 分量必须一致）
    const glm::mat4 gl_proj = engine::core::ortho(left, right, bottom, top, znear, zfar,
                                                  engine::core::clip_space::opengl);
    DEBUG_EXPECT_FLOAT_EQ(proj[0][0], gl_proj[0][0], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[1][1], gl_proj[1][1], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[3][0], gl_proj[3][0], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[3][1], gl_proj[3][1], kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(proj[3][3], gl_proj[3][3], kTightEps);
    DEBUG_EXPECT_GT(max_abs_diff(proj, gl_proj), kTightEps);  // 深度行确有不同
}

// ── 3) ortho 往返：已知点 → ortho → NDC → unproject 回原点（DX12 分支）──
DEBUG_TEST(ortho_round_trip, unproject_recovers_point_directx12) {
    const float left = -4.0f;
    const float right = 4.0f;
    const float bottom = -3.0f;
    const float top = 3.0f;
    const float znear = 0.1f;
    const float zfar = 50.0f;

    const glm::vec3 eye{0.0f, 1.0f, 6.0f};
    const glm::mat4 proj = engine::core::ortho(left, right, bottom, top, znear, zfar,
                                               engine::core::clip_space::directx12);
    const glm::mat4 view =
        engine::core::look_at(eye, glm::vec3(0.0f), engine::core::kUpAxis);
    const glm::mat4 view_proj = proj * view;
    const glm::mat4 inverse_view_proj = glm::inverse(view_proj);

    // 已知点（选在正交视锥内）→ clip → NDC → unproject 回原点
    const glm::vec3 world_point{1.25f, -0.75f, 2.0f};
    const glm::vec4 clip = view_proj * glm::vec4(world_point, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip.w, 1.0f, kTightEps);  // ortho：w 恒为 1，无透视除法损失
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;

    // NDC 落在视锥范围内：x/y ∈ [-1, 1]，DX12 深度 z ∈ [0, 1]
    DEBUG_EXPECT_GE(ndc.x, -1.0f);
    DEBUG_EXPECT_LE(ndc.x, 1.0f);
    DEBUG_EXPECT_GE(ndc.y, -1.0f);
    DEBUG_EXPECT_LE(ndc.y, 1.0f);
    DEBUG_EXPECT_GE(ndc.z, 0.0f);
    DEBUG_EXPECT_LE(ndc.z, 1.0f);

    const glm::vec3 back = engine::core::unproject(ndc, inverse_view_proj);
    DEBUG_EXPECT_FLOAT_EQ(back.x, world_point.x, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back.y, world_point.y, kRoundTripEps);
    DEBUG_EXPECT_FLOAT_EQ(back.z, world_point.z, kRoundTripEps);
}

// ── 3) 投影往返：clip → NDC → unproject（两种 clip_space 各一遍）──
DEBUG_TEST(projection_round_trip, unproject_recovers_point_opengl) {
    run_projection_round_trip(engine::core::clip_space::opengl);
}

DEBUG_TEST(projection_round_trip, unproject_recovers_point_directx12) {
    run_projection_round_trip(engine::core::clip_space::directx12);
}

// ── 4) 相机默认前向 -Z、上方向 +Y（常量 + view 矩阵构造验证）──
DEBUG_TEST(camera_default_axes, forward_is_negative_z_up_is_positive_y) {
    // 常量口径
    DEBUG_EXPECT_FLOAT_EQ(engine::core::kForwardAxis.x, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(engine::core::kForwardAxis.y, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(engine::core::kForwardAxis.z, -1.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(engine::core::kUpAxis.y, 1.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(engine::core::kRightAxis.x, 1.0f, 0.0f);

    // 位于原点朝 -Z 看（默认姿态）⇒ view = 单位阵
    const glm::mat4 view_default =
        engine::core::look_at(glm::vec3(0.0f), engine::core::kForwardAxis);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            const float expected = (c == r) ? 1.0f : 0.0f;
            DEBUG_EXPECT_FLOAT_EQ(view_default[c][r], expected, kTightEps);
        }
    }

    // 站在 (0,0,5) 朝原点看：正前方 1 米处 (0,0,4) → 视空间 z = -1
    const glm::mat4 view =
        engine::core::look_at(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f), engine::core::kUpAxis);
    const glm::vec4 front_point = view * glm::vec4(0.0f, 0.0f, 4.0f, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(front_point.x, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(front_point.y, 0.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(front_point.z, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(front_point.w, 1.0f, kTightEps);

    // 世界方向 → 视空间方向：前向保持 -Z，上方向保持 +Y
    const glm::vec3 view_forward = glm::vec3(view * glm::vec4(engine::core::kForwardAxis, 0.0f));
    const glm::vec3 view_up = glm::vec3(view * glm::vec4(engine::core::kUpAxis, 0.0f));
    DEBUG_EXPECT_FLOAT_EQ(view_forward.z, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(view_up.y, 1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(view_up.x, 0.0f, kTightEps);
}

// ── 附带）锁定欧拉角 YXZ 顺序（R = Ry·Rx·Rz，非 ZYX）──
DEBUG_TEST(euler_yxz_order, composes_yaw_pitch_roll) {
    const float yaw = 0.4f;
    const float pitch = -0.3f;
    const float roll = 0.7f;

    const glm::mat4 mine = engine::core::euler_yxz_to_matrix(yaw, pitch, roll);

    // 约定公式：R = R_y(yaw) · R_x(pitch) · R_z(roll)
    const glm::mat4 expected =
        glm::rotate(glm::mat4(1.0f), yaw, engine::core::kUpAxis) *
        glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f));
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            DEBUG_EXPECT_FLOAT_EQ(mine[c][r], expected[c][r], kTightEps);
        }
    }

    // 顺序可区分性：ZYX（roll 最先）的结果必须不同，防止顺序被改错
    const glm::mat4 wrong_order =
        glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f)) *
        glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), yaw, engine::core::kUpAxis);
    DEBUG_EXPECT_GT(max_abs_diff(mine, wrong_order), 1e-3f);

    // 零角退化为单位阵
    const glm::mat4 identity = engine::core::euler_yxz_to_matrix(0.0f, 0.0f, 0.0f);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            const float expected_element = (c == r) ? 1.0f : 0.0f;
            DEBUG_EXPECT_FLOAT_EQ(identity[c][r], expected_element, kTightEps);
        }
    }
}

// ── 5) 符合性：rhi 场景层 view = inverse(world_transform) ──
DEBUG_TEST(scene_camera_conformance, view_is_inverse_of_world_transform) {
    const rhi::scene::camera_node::ptr cam = rhi::scene::camera_node::create("conformance_cam");
    cam->set_position(glm::vec3(3.0f, 2.0f, 7.0f));
    cam->look_at_target(glm::vec3(0.0f));      // 附带旋转，避免纯平移侥幸成立
    cam->update_world_transform();             // 场景层脏标志：根节点需手动推进

    const glm::mat4 view = cam->get_view_matrix();
    const glm::mat4 world = cam->get_world_transform();
    const glm::mat4 inverse_world = glm::inverse(world);

    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            DEBUG_EXPECT_FLOAT_EQ(view[c][r], inverse_world[c][r], kTightEps);
        }
    }

    // view · world = 单位阵（语义等价校验）
    const glm::mat4 identity = view * world;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            const float expected_element = (c == r) ? 1.0f : 0.0f;
            DEBUG_EXPECT_FLOAT_EQ(identity[c][r], expected_element, 1e-4f);
        }
    }
}

// ── 5) 符合性：glm::perspective 默认右手系（-1 → 1），场景相机未改口径 ──
DEBUG_TEST(scene_camera_conformance, glm_perspective_defaults_right_handed) {
    const float fovy = glm::radians(45.0f);
    const float aspect = 16.0f / 9.0f;
    const float znear = 0.1f;
    const float zfar = 100.0f;

    const glm::mat4 proj = glm::perspective(fovy, aspect, znear, zfar);

    // 右手系判据：视空间前向（-Z）点投影后 w = -z_eye > 0
    const glm::vec4 clip_near = proj * glm::vec4(0.0f, 0.0f, -znear, 1.0f);
    const glm::vec4 clip_far = proj * glm::vec4(0.0f, 0.0f, -zfar, 1.0f);
    DEBUG_EXPECT_GT(clip_near.w, 0.0f);
    DEBUG_EXPECT_GT(clip_far.w, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(clip_near.z / clip_near.w, -1.0f, kTightEps);
    DEBUG_EXPECT_FLOAT_EQ(clip_far.z / clip_far.w, 1.0f, kTightEps);

    // camera_node 默认投影即 glm::perspective 口径（与坐标层 opengl 版本一致）
    const rhi::scene::camera_node::ptr cam = rhi::scene::camera_node::create("proj_cam");
    const glm::mat4 cam_proj = cam->get_projection_matrix();
    const glm::mat4 engine_gl_proj =
        engine::core::perspective(fovy, aspect, znear, zfar, engine::core::clip_space::opengl);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            DEBUG_EXPECT_FLOAT_EQ(cam_proj[c][r], engine_gl_proj[c][r], kTightEps);
        }
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
