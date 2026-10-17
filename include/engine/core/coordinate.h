#pragma once

// ==============================================================================
// engine/core/coordinate.h — 世界坐标约定权威（游戏引擎基建 r1 定稿）
//
// 本文件是引擎内世界坐标 / 旋转 / 投影口径的唯一权威。任何模块需要轴向常量、
// 欧拉角顺序、裁剪空间深度范围时，一律引用本文件，不得各自定义；也禁止用
// GLM_FORCE_DEPTH_ZERO_TO_ONE / GLM_FORCE_LEFT_HANDED 之类全局宏改变口径
// （宏会污染所有包含 glm 的编译单元，属禁止项）。
//
// ── 坐标系（右手系，采纳后不可含糊）────────────────────────────────────
//   · 右手坐标系：+X 向右，+Y 向上（kUpAxis），+Z 朝屏幕外（观察者方向）。
//   · 相机默认朝 -Z（kForwardAxis）：站在原点面向屏幕内观察场景。
//   · 叉积按右手定则：kRightAxis × kUpAxis = +Z（恰与 kForwardAxis 相反）。
//   · 单位为米（m）；角度接口在调用处注明度/弧度，内部计算一律弧度。
//
// ── 旋转 ────────────────────────────────────────────────────────────────
//   · 正方向按右手定则：从轴正方向看向原点，逆时针为正。
//     与相机语义互验：绕 +Y 正偏航从 +Y 俯视为逆时针 ⇒ 相机朝 -Z 时正偏航
//     把视线转向 -X（向左）；绕 +X 正俯仰从 +X 正视为逆时针 ⇒ 正俯仰向上看。
//   · 欧拉角顺序固定 YXZ（内禀/随动轴）：先偏航 yaw 绕局部 Y，再俯仰 pitch
//     绕随动 X，最后滚转 roll 绕随动 Z。对列向量 v：
//         v' = R_y(yaw) · R_x(pitch) · R_z(roll) · v
//     即姿态矩阵 R = R_y · R_x · R_z（最先施加的旋转在最左）。唯一换算入口
//     为 euler_yxz_to_matrix()，禁止在业务代码里散写矩阵连乘。
//     已知偏差（r1 仅记录、不改动 rhi）：rhi/scene/transform_node.h 的
//     set_rotation_euler / get_euler_angles 采用「正偏航 = 向右转」的游戏
//     惯例并对 yaw 分量取反，与本约定相反；场景层迁入引擎时由适配层统一。
//   · 视图矩阵：view = inverse(camera_world)；相机默认姿态 = 前向 kForwardAxis
//     + 上方向 kUpAxis（构造入口见 look_at）。
// ==============================================================================

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace engine::core {

// ==============================================================================
// 轴与基准常量（右手系）
// ==============================================================================

/// 世界上方向：+Y（重力反方向）
inline constexpr glm::vec3 kUpAxis{0.0f, 1.0f, 0.0f};

/// 相机/物体默认前向：-Z（面向屏幕内）；+Z 朝屏幕外
inline constexpr glm::vec3 kForwardAxis{0.0f, 0.0f, -1.0f};

/// 世界右方向：+X；恒有 kRightAxis × kUpAxis = -kForwardAxis = +Z
inline constexpr glm::vec3 kRightAxis{1.0f, 0.0f, 0.0f};

// ==============================================================================
// 裁剪空间（clip space）— 后端差异的唯一注入点
//
// 共同语义：clip = proj · view · world_pos；NDC = clip.xyz / clip.w。
// 差异只在 NDC 的 z 深度范围（及未来 Vulkan 的 y 方向），全部收敛在本节
// 手写的矩阵元素里，绝不借助全局宏：
//   opengl    ：z ∈ [-1, +1]（GL/GLFW 默认，等价 glm::perspective 默认行为）
//   directx12 ：z ∈ [0, +1]（D3D12 视口深度 0=近、1=远）
//   vulkan    ：预留（未启用）——深度同 [0, 1] 但 NDC y 向下（+y 指向屏幕
//               下方），接入时新增枚举值并在矩阵中做 Y 翻转/负视口，
//               不得直接复用 directx12。
//
// x/y 口径：两种后端 NDC 均为 x, y ∈ [-1, 1] 且 +y 指向屏幕上方，投影矩阵
// 不做 Y 翻转。依据：D3D11/12 视口变换 y_top = vp.y + (1 - ndc.y) * vp.h / 2
// （ndc.y = +1 → 视口顶部），与 GL「ndc.y = +1 → 窗口顶」视觉方向一致；
// GL 与 D3D 的真实差异在窗口/纹素行序（GL 原点左下、D3D 原点左上），属
// 上屏/读回阶段职责，不在投影矩阵处理。Vulkan 才是 NDC 层面的 y 反向。
// ==============================================================================

/// 后端裁剪空间深度范围（投影/反投影必须显式选择，无默认值）
enum class clip_space {
    opengl,      ///< OpenGL 系：NDC z ∈ [-1, +1]
    directx12    ///< DirectX12 系：NDC z ∈ [0, +1]（Vulkan 深度同款但 y 反向，预留）
};

/// 透视投影（右手系）
/// @param fovy_rad 垂直视场角（弧度）
/// @param aspect   宽高比（宽 / 高）
/// @param znear    近平面距离（> 0）
/// @param zfar     远平面距离（> znear）
/// @param cs       目标后端裁剪空间（决定 NDC z 范围，唯一注入点）
/// 视空间相机朝 -Z，故 clip.w = -z_eye：前向点 w > 0（右手系判据）。
/// 元素手写、与 glm::perspective 默认（RH + [-1,1]）逐位对齐，深度行按 cs 分支。
inline glm::mat4 perspective(float fovy_rad, float aspect, float znear, float zfar,
                             clip_space cs) {
    const float tan_half_fovy = std::tan(fovy_rad * 0.5f);

    glm::mat4 m(0.0f);
    m[0][0] = 1.0f / (aspect * tan_half_fovy);   // x 缩放（含宽高比）
    m[1][1] = 1.0f / tan_half_fovy;              // y 缩放
    m[2][3] = -1.0f;                             // clip.w = -z_eye（右手系）

    switch (cs) {
        case clip_space::opengl:
            // 深度 [-1, +1]：near → -1，far → +1
            m[2][2] = -(zfar + znear) / (zfar - znear);
            m[3][2] = -(2.0f * zfar * znear) / (zfar - znear);
            break;
        case clip_space::directx12:
            // 深度 [0, +1]：near → 0，far → 1
            m[2][2] = zfar / (znear - zfar);
            m[3][2] = -(zfar * znear) / (zfar - znear);
            break;
    }
    return m;
}

/// 正交投影（右手系，视空间相机朝 -Z）
/// @param left/right/bottom/top 视空间裁剪面
/// @param znear/zfar            近/远平面距离（> 0，far > near；沿 -Z 观察）
/// @param cs                    目标后端裁剪空间
/// 深度行按 cs 分支：opengl near → -1 / far → +1；directx12 near → 0 / far → 1。
inline glm::mat4 ortho(float left, float right, float bottom, float top,
                       float znear, float zfar, clip_space cs) {
    glm::mat4 m(1.0f);
    m[0][0] = 2.0f / (right - left);
    m[1][1] = 2.0f / (top - bottom);
    m[3][0] = -(right + left) / (right - left);
    m[3][1] = -(top + bottom) / (top - bottom);

    switch (cs) {
        case clip_space::opengl:
            m[2][2] = -2.0f / (zfar - znear);
            m[3][2] = -(zfar + znear) / (zfar - znear);
            break;
        case clip_space::directx12:
            m[2][2] = -1.0f / (zfar - znear);
            m[3][2] = -znear / (zfar - znear);
            break;
    }
    return m;
}

// ==============================================================================
// 视图矩阵与欧拉角（约定的可执行形式）
// ==============================================================================

/// 相机视图矩阵：从 eye 看向 target，世界上方向 up（默认 kUpAxis）
/// 语义 = inverse(camera_world)，与 rhi 场景层 view = inverse(world_transform)
/// 同款；右手系构造：右 = 前 × 上，视空间前向为 -Z（eye 处 z = 0，正前方 z < 0）。
inline glm::mat4 look_at(const glm::vec3& eye, const glm::vec3& target,
                         const glm::vec3& up = kUpAxis) {
    const glm::vec3 f = glm::normalize(target - eye);          // 世界前向
    const glm::vec3 s = glm::normalize(glm::cross(f, up));     // 世界右向（右手系）
    const glm::vec3 u = glm::cross(s, f);                      // 修正后的上方向

    glm::mat4 m(1.0f);
    m[0][0] = s.x;  m[1][0] = s.y;  m[2][0] = s.z;
    m[0][1] = u.x;  m[1][1] = u.y;  m[2][1] = u.z;
    m[0][2] = -f.x; m[1][2] = -f.y; m[2][2] = -f.z;
    m[3][0] = -glm::dot(s, eye);
    m[3][1] = -glm::dot(u, eye);
    m[3][2] = glm::dot(f, eye);
    return m;
}

/// 欧拉角 → 旋转矩阵，顺序固定 YXZ（见文件头约定）：
/// R = R_y(yaw) · R_x(pitch) · R_z(roll)，yaw/pitch/roll 单位弧度。
inline glm::mat4 euler_yxz_to_matrix(float yaw, float pitch, float roll) {
    const glm::mat4 r_y = glm::rotate(glm::mat4(1.0f), yaw, kUpAxis);
    const glm::mat4 r_x = glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::mat4 r_z = glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f));
    return r_y * r_x * r_z;
}

// ==============================================================================
// 逆变换 / 拾取（unproject）
//
// 正向链：world --view--> eye --proj--> clip --÷w--> NDC --视口--> 屏幕像素
// 反变换需要正向链的逆矩阵 inverse(proj · view)（或等价的逆矩阵乘积），
// 由调用方计算后传入（与 camera_node::get_inverse_view_projection_matrix 同款），
// 本头文件不缓存任何矩阵状态、保持自包含。
// 深度口径差异经 ndc_z_from_window_depth 换算：窗口/帧缓冲深度 d ∈ [0,1]
//   opengl    ：ndc_z = 2d - 1（d=0 → -1，d=1 → +1）
//   directx12 ：ndc_z = d      （d=0 → 0，d=1 → 1）
// ==============================================================================

/// 窗口深度 [0, 1] → NDC z（按 clip_space 的唯一换算入口）
inline float ndc_z_from_window_depth(float window_depth, clip_space cs) {
    return cs == clip_space::opengl ? (window_depth * 2.0f - 1.0f) : window_depth;
}

/// NDC → 世界坐标（unproject 核心）
/// @param ndc                裁剪空间归一化坐标，z 须已在 cs 对应范围内
/// @param inverse_view_proj  正向链 inverse(proj · view)，由调用方传入
inline glm::vec3 unproject(const glm::vec3& ndc, const glm::mat4& inverse_view_proj) {
    const glm::vec4 world = inverse_view_proj * glm::vec4(ndc, 1.0f);
    return glm::vec3(world) / world.w;
}

/// 屏幕像素 + 窗口深度 → 世界坐标（拾取入口）
/// @param screen_pos         x,y = 像素；z = 窗口深度 [0,1]。屏幕约定：
///                           原点左上、+y 向下（与窗口系统 / sw_framebuffer
///                           像素口径一致）。GL 后端取窗口坐标（原点左下）时
///                           须先翻转 y（fb_height - 1 - y）再传入。
/// @param viewport           视口 (x, y, width, height)，与 screen_pos 同口径
///                           （左上原点）；全屏视口即 (0, 0, w, h)
/// @param inverse_view_proj  inverse(proj · view)，由调用方传入
/// @param cs                 决定窗口深度 → NDC z 的换算
inline glm::vec3 unproject_screen(const glm::vec3& screen_pos, const glm::vec4& viewport,
                                  const glm::mat4& inverse_view_proj, clip_space cs) {
    const float ndc_x = (screen_pos.x - viewport.x) / viewport.z * 2.0f - 1.0f;
    const float ndc_y = 1.0f - (screen_pos.y - viewport.y) / viewport.w * 2.0f;
    const float ndc_z = ndc_z_from_window_depth(screen_pos.z, cs);
    return unproject(glm::vec3(ndc_x, ndc_y, ndc_z), inverse_view_proj);
}

/// 世界空间射线（拾取结果：近平面原点 + 归一化方向）
struct worldRay {
    glm::vec3 origin;     ///< 射线起点（近平面交点）
    glm::vec3 direction;  ///< 归一化方向（指向远平面）
};

/// 屏幕像素 → 世界射线（近/远平面各取一点连线）
/// 参数口径同 unproject_screen；深度取 0（近）与 1（远）。
inline worldRay screen_to_ray(const glm::vec2& screen_xy, const glm::vec4& viewport,
                              const glm::mat4& inverse_view_proj, clip_space cs) {
    const glm::vec3 near_point =
        unproject_screen(glm::vec3(screen_xy, 0.0f), viewport, inverse_view_proj, cs);
    const glm::vec3 far_point =
        unproject_screen(glm::vec3(screen_xy, 1.0f), viewport, inverse_view_proj, cs);
    return {near_point, glm::normalize(far_point - near_point)};
}

} // namespace engine::core
