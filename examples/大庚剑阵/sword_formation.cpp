// ============================================================================
// @file sword_formation.cpp
// @brief 「大庚剑阵」飞剑粒子群动画 —— 基于 my-lib 的 WindowUI(SDL2) 复刻
// ----------------------------------------------------------------------------
// 原型：examples/大庚剑阵/index.html（three.js + React + MediaPipe 手势）
// 复刻要点：
//   1. 保留原型的四种剑阵形态与全部物理参数（游龙 / 护盾 / 莲花 / 大庚）。
//   2. 交互替换：MediaPipe 手势识别 → 鼠标跟随 + 按住键切换阵型。
//        - 鼠标在画布内移动        → 剑阵中心跟随（等价于手部关键点 unproject）
//        - 松开所有鼠标键          → LOTUS  莲花阵（默认）
//        - 按住鼠标左键            → SHIELD 护盾阵
//        - 按住鼠标右键            → DAGENG 大庚剑阵（含天雷 + 法阵）
//        - 按住鼠标中键            → DRAGON 游龙阵（沿鼠标轨迹成龙身）
//        - 滚轮                    → 阵型整体缩放（跨阵型保持，不被相机推拉抵消）
//        - 右下角滑块（左键拖动）  → 实时增减剑数（50~1200）
//   3. 性能架构：SoA 连续存储 + 无状态 system 管线 + 软件 framebuffer，
//      每帧仅一次纹理上传 + 一次 draw_texture，避免逐件即时绘制。
//   4. 鱼群分离：均匀空间哈希网格做 O(n) 多邻居分离（替代原型「只比前一柄」），
//      剑群移动时保持体积、不坍缩成一条线。
//
// 运行：cmake --build build --target example_dageng_sword_formation
//       build/bin/Release/examples/大庚剑阵/example_dageng_sword_formation.exe
// ============================================================================

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "UI/Window/window_manager.h"
#include "UI/Window/window_context.h"
#include "UI/Window/scene.h"
#include "UI/Window/theme.h"
#include "UI/Window/core/ui_types.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/core/ui_renderer.h"
#include "UI/Window/core/ui_device.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/control/model.h"
#include "UI/Window/control/base.h"
#include "UI/declarative/frameless_window.h"   // 高级封装：create_frameless_window

// ============================================================================
// 一、数学工具（轻量 vec3 + 标量辅助）
// ============================================================================
namespace {

constexpr float kPi = 3.14159265358979f;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

/// 三维向量：SoA 中虽拆开存放，但个别辅助计算仍需向量语义
struct vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;

    vec3 operator+(const vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    vec3 operator-(const vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    vec3& operator+=(const vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }

    float length() const { return std::sqrt(x * x + y * y + z * z); }
    vec3 normalized() const {
        float l = length();
        return l > 1e-6f ? vec3{x / l, y / l, z / l} : vec3{0, 0, 0};
    }
    void clamp_length(float max_len) {
        float l = length();
        if (l > max_len && l > 1e-6f) { *this = *this * (max_len / l); }
    }
};

inline vec3 cross(const vec3& a, const vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float dot(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

/// 原型中的「简化版 Simplex Noise」——照抄其三角函数近似，保持运动质感一致
inline float noise3d(float x, float y, float z) {
    return std::sin(x * 1.2f + y * 0.8f) * std::cos(y * 1.1f + z * 0.9f) *
           std::sin(z * 0.7f + x * 1.3f);
}

// ============================================================================
// 二、配置（与原型 CONFIG 逐项对齐，桌面端 500 把剑）
// ============================================================================
struct config {
    int   sword_count          = 500;
    int   path_history_length  = 300;
    float max_speed            = 25.0f;
    float sprint_speed         = 50.0f;
    float steer_force          = 28.0f;
    float separation_dist      = 3.0f;
    float separation_force     = 10.0f;
    float noise_scale          = 0.3f;
    float noise_strength       = 1.0f;
    // 护盾
    float shield_radius        = 18.0f;
    float shield_orbit_speed   = 2.5f;
    // 莲花
    float lotus_radius         = 24.0f;
    float lotus_rotate_speed   = 2.5f;
    // 大庚
    float dageng_radius        = 30.0f;
    float dageng_height        = 20.0f;
    float dageng_rotate_speed  = 0.2f;
};

config g_cfg;

/// 阵型模式（对应原型 GestureMode）
enum class formation_mode { LOTUS, SHIELD, DRAGON, DAGENG };

const char* mode_hint(formation_mode m) {
    switch (m) {
        case formation_mode::SHIELD: return "握剑诀 · 剑盾护体";
        case formation_mode::DAGENG: return "结印 · 大庚剑阵";
        case formation_mode::DRAGON: return "剑指 · 游龙随行";
        default:                     return "张掌 · 莲花现世";
    }
}
const char* mode_name_cn(formation_mode m) {
    switch (m) {
        case formation_mode::SHIELD: return "护盾阵型";
        case formation_mode::DAGENG: return "大庚剑阵";
        case formation_mode::DRAGON: return "游龙阵型";
        default:                     return "莲花阵型";
    }
}

} // namespace

// ============================================================================
// 三、软件 framebuffer：CPU 写入 RGBA，整帧一次上传纹理
//     像素布局对齐 SDL_PIXELFORMAT_RGBA32（小端下为 0xAABBGGRR）
// ============================================================================
namespace {

class sw_framebuffer {
public:
    int width() const { return m_w; }
    int height() const { return m_h; }
    const uint32_t* data() const { return m_px.data(); }

    void resize(int w, int h) {
        if (w <= 0 || h <= 0) return;
        if (w == m_w && h == m_h) return;
        m_w = w; m_h = h;
        m_px.assign(static_cast<size_t>(w) * h, 0xFF000000u);
    }

    /// 清屏为不透明背景色（r,g,b 为 0-255）
    void clear(uint8_t r, uint8_t g, uint8_t b) {
        uint32_t v = pack(r, g, b, 255);
        std::fill(m_px.begin(), m_px.end(), v);
    }

    /// Alpha 混合画点（src 带 alpha）
    void blend(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || y < 0 || x >= m_w || y >= m_h || a == 0) return;
        uint32_t& dst = m_px[static_cast<size_t>(y) * m_w + x];
        if (a == 255) { dst = pack(r, g, b, 255); return; }
        uint8_t dr = dst & 0xFF, dg = (dst >> 8) & 0xFF, db = (dst >> 16) & 0xFF;
        uint32_t na = a;
        uint8_t nr = static_cast<uint8_t>((r * na + dr * (255 - na)) / 255);
        uint8_t ng = static_cast<uint8_t>((g * na + dg * (255 - na)) / 255);
        uint8_t nb = static_cast<uint8_t>((b * na + db * (255 - na)) / 255);
        dst = pack(nr, ng, nb, 255);
    }

    /// 加色混合画点（模拟原型的 AdditiveBlending 光晕 / 天雷）
    void add(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || y < 0 || x >= m_w || y >= m_h || a == 0) return;
        uint32_t& dst = m_px[static_cast<size_t>(y) * m_w + x];
        uint8_t dr = dst & 0xFF, dg = (dst >> 8) & 0xFF, db = (dst >> 16) & 0xFF;
        auto sat_add = [](int d, int s) { int v = d + s; return static_cast<uint8_t>(v > 255 ? 255 : v); };
        // 按 alpha 衰减叠加强度
        int sr = (r * a) / 255, sg = (g * a) / 255, sb = (b * a) / 255;
        dst = pack(sat_add(dr, sr), sat_add(dg, sg), sat_add(db, sb), 255);
    }

    /// 带宽度的 alpha 直线（Bresenham，宽度沿垂直方向铺开）
    void line(int x0, int y0, int x1, int y1,
              uint8_t r, uint8_t g, uint8_t b, uint8_t a, int width) {
        if (width <= 1) { line_core(x0, y0, x1, y1, r, g, b, a, false); return; }
        int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
        int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        // 预计算垂直偏移（沿宽度方向平移）。用栈上定长数组，避免热循环堆分配。
        float len = std::sqrt(static_cast<float>(dx * dx + dy * dy));
        float nx = 0, ny = 0;
        if (len > 1e-3f) { nx = -(dy) / len; ny = dx / len; }
        int half = std::min(width / 2, 4);
        std::array<int, 9> ox{}, oy{};
        int no = 0;
        for (int o = -half; o <= half; ++o) {
            ox[no] = static_cast<int>(std::lround(nx * o));
            oy[no] = static_cast<int>(std::lround(ny * o));
            ++no;
        }
        for (;;) {
            for (int k = 0; k < no; ++k) blend(x0 + ox[k], y0 + oy[k], r, g, b, a);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }

    /// 加色直线（天雷、光晕边缘）
    void line_add(int x0, int y0, int x1, int y1,
                  uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        line_core(x0, y0, x1, y1, r, g, b, a, true);
    }

    /// 加色实心圆（剑尖光晕、法阵符文点）
    void disc_add(int cx, int cy, int radius,
                  uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (radius <= 0) { add(cx, cy, r, g, b, a); return; }
        for (int y = -radius; y <= radius; ++y) {
            for (int x = -radius; x <= radius; ++x) {
                if (x * x + y * y > radius * radius) continue;
                // 边缘衰减，形成柔光
                int d2 = x * x + y * y;
                int fall = 255 - (d2 * 255) / (radius * radius + 1);
                add(cx + x, cy + y, r, g, b, static_cast<uint8_t>((a * std::max(fall, 40)) / 255));
            }
        }
    }

    /// Alpha 实心圆
    void disc(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x)
                if (x * x + y * y <= radius * radius) blend(cx + x, cy + y, r, g, b, a);
    }

    /// 圆环（描边圆，法阵用）
    void ring(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        int x = radius, y = 0, err = 1 - radius;
        while (x >= y) {
            add(cx + x, cy + y, r, g, b, a); add(cx - x, cy + y, r, g, b, a);
            add(cx + x, cy - y, r, g, b, a); add(cx - x, cy - y, r, g, b, a);
            add(cx + y, cy + x, r, g, b, a); add(cx - y, cy + x, r, g, b, a);
            add(cx + y, cy - x, r, g, b, a); add(cx - y, cy - x, r, g, b, a);
            ++y;
            if (err < 0) err += 2 * y + 1;
            else { --x; err += 2 * (y - x) + 1; }
        }
    }

private:
    static uint32_t pack(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) |
               (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(r);
    }

    void line_core(int x0, int y0, int x1, int y1,
                   uint8_t r, uint8_t g, uint8_t b, uint8_t a, bool additive) {
        int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
        int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            if (additive) add(x0, y0, r, g, b, a);
            else blend(x0, y0, r, g, b, a);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }

    int m_w = 0, m_h = 0;
    std::vector<uint32_t> m_px;
};

} // namespace

// ============================================================================
// 四、SoA 剑群数据 + 无状态 system 管线
// ============================================================================
namespace {

/// 剑群全部状态以 SoA 连续数组存放（零指针追逐，热循环无分支）
struct swarm_data {
    int n = 0;
    std::vector<float> px, py, pz;   // 位置
    std::vector<float> vx, vy, vz;   // 速度
    std::vector<float> fx, fy, fz;   // 朝向（剑身轴向）
    std::vector<float> scale;        // 当前缩放（含 lerp 过渡）

    void init(int count) {
        n = count;
        px.resize(count); py.resize(count); pz.resize(count);
        vx.assign(count, 0.0f); vy.assign(count, 0.0f); vz.assign(count, 0.0f);
        fx.assign(count, 0.0f); fy.assign(count, 0.0f); fz.assign(count, -1.0f);
        scale.assign(count, 1.0f);
        // 与原型一致的初始散布
        for (int i = 0; i < count; ++i) {
            px[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 20.0f;
            py[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 15.0f;
            pz[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 10.0f - 5.0f;
        }
    }

    /// 运行时增减剑数（滑块控制）：新增剑围绕现有质量随机散布，缩减则直接截断
    void set_count(int n_new) {
        if (n_new == n || n_new < 1) return;
        float cx = 0, cy = 0, cz = 0;
        if (n > 0) {
            for (int i = 0; i < n; ++i) { cx += px[i]; cy += py[i]; cz += pz[i]; }
            cx /= n; cy /= n; cz /= n;
        }
        px.resize(n_new); py.resize(n_new); pz.resize(n_new);
        vx.resize(n_new); vy.resize(n_new); vz.resize(n_new);
        fx.resize(n_new); fy.resize(n_new); fz.resize(n_new);
        scale.resize(n_new);
        for (int i = n; i < n_new; ++i) {
            float a = (std::rand() / (float)RAND_MAX) * 2.0f * kPi;
            float r = 8.0f + (std::rand() / (float)RAND_MAX) * 18.0f;
            px[i] = cx + std::cos(a) * r;
            py[i] = cy + std::sin(a) * r;
            pz[i] = cz + (std::rand() / (float)RAND_MAX - 0.5f) * 10.0f;
            vx[i] = vy[i] = vz[i] = 0.0f;
            fx[i] = fy[i] = 0.0f; fz[i] = -1.0f;
            scale[i] = 1.0f;
        }
        n = n_new;
    }
};

/// 鼠标轨迹历史（游龙模式的龙身骨架），对应原型 pathHistory
struct path_history {
    std::vector<vec3> pts;
    vec3 last_dir{0, 0, 0};

    void init(int len) { pts.assign(len, vec3{0, 0, 0}); }

    /// 对应原型 updatePath：位移足够大才入栈
    void update(const vec3& pos) {
        vec3 diff = pos - pts[0];
        float dist = diff.length();
        if (dist > 0.1f) {
            last_dir = diff.normalized();
            pts.pop_back();
            pts.insert(pts.begin(), pos);
        }
    }

    /// 对应原型 extendPath：无手部输入时沿最后方向续接
    void extend() {
        if (last_dir.length() < 0.01f) return;
        vec3 np = pts[0] + last_dir * 0.3f;
        pts.pop_back();
        pts.insert(pts.begin(), np);
    }
};

/// 相机与投影状态（对应原型 CameraController）
struct camera_state {
    vec3 smooth_target{0, 0, 0};
    float smooth_zoom = 30.0f;
    vec3 cam_pos{0, 5, 35};
    vec3 look_at{0, 0, 0};
    // 视图基向量
    vec3 fwd{0, 0, -1}, right{1, 0, 0}, up{0, 1, 0};
    float fov = 60.0f, aspect = 1.6f;
    int vp_x = 0, vp_y = 0, vp_w = 1, vp_h = 1;

    float proj_f() const { return 1.0f / std::tan(fov * 0.5f * kPi / 180.0f); }

    void build_basis() {
        fwd = (look_at - cam_pos).normalized();
        right = cross(fwd, vec3{0, 1, 0}).normalized();
        up = cross(right, fwd);
    }

    /// 世界点 → 屏幕点；返回 false 表示在相机背后（裁剪）
    bool project(const vec3& w, float& sx, float& sy, float& depth) const {
        vec3 d = w - cam_pos;
        float z = dot(d, fwd);
        if (z <= 0.15f) return false;
        float f = proj_f();
        float ndc_x = (dot(d, right) / z) * f / aspect;
        float ndc_y = (dot(d, up) / z) * f;
        sx = vp_x + (ndc_x * 0.5f + 0.5f) * vp_w;
        sy = vp_y + (0.5f - ndc_y * 0.5f) * vp_h;
        depth = z;
        return true;
    }

    /// 屏幕点 → 世界 z=0 平面（对应原型 unproject + 求交）
    vec3 unproject_to_z0(float sx, float sy) const {
        float ndc_x = ((sx - vp_x) / vp_w) * 2.0f - 1.0f;
        float ndc_y = 1.0f - ((sy - vp_y) / vp_h) * 2.0f;
        float f = proj_f();
        vec3 dir = right * (ndc_x * aspect / f) + up * (ndc_y / f) + fwd;
        dir = dir.normalized();
        if (std::abs(dir.z) < 1e-5f) return vec3{0, 0, 0};
        float t = -cam_pos.z / dir.z;
        return cam_pos + dir * t;
    }
};

/// 位置访问桥接：formation_system 的游龙噪声分支需要读取当前剑位置，
/// 为避免把整个 swarm_data 传透进签名，这里用一个「本帧活跃 swarm」指针桥接。
swarm_data* g_active_swarm = nullptr;
inline float px_of(int i) { return g_active_swarm->px[i]; }
inline float py_of(int i) { return g_active_swarm->py[i]; }
inline float pz_of(int i) { return g_active_swarm->pz[i]; }

/// 【System 1】阵型目标点计算 —— 忠实复刻原型 SwordSwarm 的四条分支
/// 只输出目标位置；剑身朝向统一由 steering_system 决定
/// count：当前剑数（滑块可改，分布归一化用它而非固定 CONFIG）
/// scale：阵型整体缩放系数（滚轮控制，作用于相对中心的偏移，跨阵型保持）
void formation_system(int i, formation_mode mode,
                      bool tracking, float time, const vec3& center,
                      const path_history& hist, int count, float scale, vec3& target) {
    const config& C = g_cfg;
    int n = std::max(1, count);

    if (mode == formation_mode::SHIELD && tracking) {
        // ===== 护盾：斐波那契球面轨道 =====
        float phi = std::acos(1.0f - 2.0f * (i + 0.5f) / n);
        float theta = kPi * (1.0f + std::sqrt(5.0f)) * i;
        float orbit_x = C.shield_radius * std::sin(phi) * std::cos(theta + time * C.shield_orbit_speed);
        float orbit_y = C.shield_radius * std::sin(phi) * std::sin(theta + time * C.shield_orbit_speed);
        float orbit_z = C.shield_radius * std::cos(phi);
        float rx = orbit_x * std::cos(time * 0.3f) - orbit_z * std::sin(time * 0.3f);
        float rz = orbit_x * std::sin(time * 0.3f) + orbit_z * std::cos(time * 0.3f);
        target = {center.x + rx, center.y + orbit_y, center.z + rz};
        target.x += std::sin(time * 3.0f + i) * 0.2f;
        target.y += std::cos(time * 3.0f + i * 0.7f) * 0.2f;

    } else if (mode == formation_mode::LOTUS) {
        // ===== 莲花：黄金角螺旋 + 呼吸 + 差速旋转 =====
        float golden = kPi * (3.0f - std::sqrt(5.0f));
        float max_r = C.lotus_radius, min_r = 6.0f;
        float t = i / static_cast<float>(std::max(1, n - 1));
        float r = min_r + (max_r - min_r) * std::sqrt(t);
        float ang = i * golden + time * C.lotus_rotate_speed;
        float breathe = 1.0f + std::sin(time * 2.0f) * 0.05f;
        float cr = r * breathe;
        target = {center.x + cr * std::cos(ang),
                  center.y + cr * std::sin(ang),
                  center.z + std::sin(time * 2.0f + i * 0.1f) * 0.2f};

    } else if (mode == formation_mode::DAGENG && tracking) {
        // ===== 大庚剑阵：主剑 + 多层同心圆环（剑尖朝下）=====
        if (i == 0) {
            target = {center.x, center.y + 5.0f, center.z};
        } else {
            int eff_i = i - 1;
            int eff_n = std::max(1, n - 1);
            const int layer_count = 10;
            int per_layer = std::max(1, eff_n / layer_count);
            int layer = eff_i / per_layer;
            int in_layer = eff_i % per_layer;
            float radius = C.dageng_radius + layer * 1.5f + 2.0f;
            float dir = (layer % 2 == 0) ? 1.0f : -1.0f;
            float ang = (in_layer / static_cast<float>(per_layer)) * 2.0f * kPi +
                        time * C.dageng_rotate_speed * dir;
            float h_center = center.y - 10.0f;
            float h_rand = std::sin(eff_i * 13.1f) * 0.5f + 0.5f;
            float height = h_center + (h_rand - 0.5f) * C.dageng_height;
            target = {center.x + std::cos(ang) * radius, height,
                      center.z + std::sin(ang) * radius};
        }

    } else {
        // ===== 游龙：龙头跟随目标，龙身沿轨迹历史插值 =====
        if (i < 5) {
            target = center;
            target.x += std::sin(time * 8.0f + i) * 0.3f;
            target.y += std::cos(time * 8.0f + i) * 0.3f;
        } else {
            float path_idx = i * 0.8f;
            int ia = std::min(static_cast<int>(std::floor(path_idx)),
                              static_cast<int>(hist.pts.size()) - 1);
            int ib = std::min(ia + 1, static_cast<int>(hist.pts.size()) - 1);
            float alpha = path_idx - std::floor(path_idx);
            target = hist.pts[ia] + (hist.pts[ib] - hist.pts[ia]) * alpha;
            target.x += std::sin(time * 10.0f + i * 0.5f) * 0.2f;
            target.y += std::cos(time * 10.0f + i * 0.5f) * 0.2f;
            float ns = C.noise_scale;
            float na = C.noise_strength * (0.8f + std::sin(time * 2.0f + i * 0.05f) * 0.4f);
            target.x += noise3d(px_of(i) * ns, py_of(i) * ns, time) * na;
            target.y += noise3d(py_of(i) * ns, pz_of(i) * ns, time + 100.0f) * na;
            target.z += noise3d(pz_of(i) * ns, px_of(i) * ns, time + 200.0f) * na;
        }
    }

    // 阵型整体缩放（滚轮控制）：仅作用于「绕中心排布」的阵型；游龙沿鼠标轨迹成形，不缩放
    if (mode != formation_mode::DRAGON && scale != 1.0f) {
        target = center + (target - center) * scale;
    }
}

/// 均匀空间哈希网格：为鱼群分离提供 O(n) 邻居查询（替代原型「只比较前一柄剑」）
/// 每帧重建一次，分离时只查相邻 27 格，避免剑群移动时坍缩成一条线。
struct spatial_grid {
    float cell = 3.0f;
    std::unordered_map<int64_t, std::vector<int>> buckets;

    static int64_t key(int x, int y, int z) {
        uint64_t ux = static_cast<uint32_t>(x), uy = static_cast<uint32_t>(y), uz = static_cast<uint32_t>(z);
        return static_cast<int64_t>((ux << 42) ^ (uy << 21) ^ uz);
    }
    int cell_of(float v) const { return static_cast<int>(std::floor(v / cell)); }

    void build(const swarm_data& s, float c) {
        cell = std::max(0.5f, c);
        buckets.clear();
        for (int i = 0; i < s.n; ++i)
            buckets[key(cell_of(s.px[i]), cell_of(s.py[i]), cell_of(s.pz[i]))].push_back(i);
    }

    /// 累加分离力：对半径 dist 内的每个邻居，按「越近越强」反向推开
    void separation(const swarm_data& s, int i, float dist, vec3& out) const {
        int gx = cell_of(s.px[i]), gy = cell_of(s.py[i]), gz = cell_of(s.pz[i]);
        for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
        for (int dz = -1; dz <= 1; ++dz) {
            auto it = buckets.find(key(gx + dx, gy + dy, gz + dz));
            if (it == buckets.end()) continue;
            for (int j : it->second) {
                if (j == i) continue;
                vec3 diff{s.px[i] - s.px[j], s.py[i] - s.py[j], s.pz[i] - s.pz[j]};
                float d = diff.length();
                if (d < dist && d > 0.01f)
                    out += diff * ((dist - d) / (dist * d));   // 权重：近处强、远处弱
            }
        }
    }
};

/// 【System 2】转向 + 鱼群分离 + 积分（对应原型 useFrame 后半段物理，分离升级为网格多邻居）
void steering_system(swarm_data& s, int i, formation_mode mode, bool tracking,
                     const vec3& target, const vec3& center, float delta,
                     const spatial_grid& grid) {
    const config& C = g_cfg;
    vec3 pos{s.px[i], s.py[i], s.pz[i]};
    vec3 vel{s.vx[i], s.vy[i], s.vz[i]};
    vec3 tgt = target;

    float dist_to_target = (tgt - pos).length();

    // 动态速度
    float speed = (mode == formation_mode::SHIELD) ? C.sprint_speed : C.max_speed;
    if (dist_to_target > 4.0f) speed = C.sprint_speed;
    else if (dist_to_target < 1.0f) speed = dist_to_target * C.max_speed;

    // 期望速度（arrival：近距离线性减速）
    vec3 desired = tgt - pos;
    float d = desired.length();
    if (d > 0.0f) {
        desired = desired.normalized();
        desired = desired * (d < 10.0f ? speed * (d / 10.0f) : speed);
    }

    // 转向力（护盾/莲花控制力 ×3）
    vec3 steer = desired - vel;
    float steer_factor = (mode == formation_mode::SHIELD || mode == formation_mode::LOTUS) ? 3.0f : 1.0f;
    steer.clamp_length(C.steer_force * delta * steer_factor);
    vel += steer;

    // 鱼群分离：网格多邻居推开（护盾除外——球面轨道自身已均匀分布，无需额外撑开）。
    // 阵型收敛到位后邻居稀疏，此力自然趋零；仅在移动/堆叠时生效，防止坍缩成线。
    if (mode != formation_mode::SHIELD) {
        vec3 sep{0, 0, 0};
        grid.separation(s, i, C.separation_dist, sep);
        vel += sep * (C.separation_force * delta);
    }

    pos += vel * delta;
    s.px[i] = pos.x; s.py[i] = pos.y; s.pz[i] = pos.z;
    s.vx[i] = vel.x; s.vy[i] = vel.y; s.vz[i] = vel.z;

    // ---- 朝向（对应原型 lookTarget 分支）----
    vec3 fwd;
    if (mode == formation_mode::SHIELD && tracking) {
        if (vel.length() > 0.1f) fwd = vel.normalized();
        else {
            vec3 rel = pos - center;
            fwd = vec3{-rel.z, 0, rel.x}.normalized();
        }
    } else if (mode == formation_mode::LOTUS) {
        fwd = (pos - center).normalized();      // 剑尖朝外
    } else if (mode == formation_mode::DAGENG && tracking) {
        fwd = vec3{0, -1, 0};
    } else {
        fwd = vel.length() > 0.1f ? vel.normalized() : vec3{0, 0, -1};
    }
    if (fwd.length() > 1e-5f) {
        fwd = fwd.normalized();
        s.fx[i] = fwd.x; s.fy[i] = fwd.y; s.fz[i] = fwd.z;
    }

    // ---- 缩放（大庚：主剑 6×，其余 1.5×；其余模式 1×）----
    float target_scale = 1.0f;
    if (mode == formation_mode::DAGENG && tracking)
        target_scale = (i == 0) ? 6.0f : 1.5f;
    float lerp_speed = (i == 0 && mode == formation_mode::DAGENG) ? 0.01f : 0.02f;
    s.scale[i] = lerpf(s.scale[i], target_scale, lerp_speed);
}

} // namespace

// ============================================================================
// 五、背景层数据（星空 / 灵光粒子）
// ============================================================================
namespace {

struct star_field {
    std::vector<float> x, y, z;
    std::vector<float> br;   // 亮度
    float rot = 0.0f;

    void init(int count) {
        x.resize(count); y.resize(count); z.resize(count); br.resize(count);
        for (int i = 0; i < count; ++i) {
            float theta = (std::rand() / (float)RAND_MAX) * 2.0f * kPi;
            float phi = std::acos(2.0f * (std::rand() / (float)RAND_MAX) - 1.0f);
            float r = 80.0f + (std::rand() / (float)RAND_MAX) * 40.0f;
            x[i] = r * std::sin(phi) * std::cos(theta);
            y[i] = r * std::sin(phi) * std::sin(theta);
            z[i] = r * std::cos(phi);
            br[i] = 0.5f + (std::rand() / (float)RAND_MAX) * 0.5f;
        }
    }
};

struct spirit_particles {
    std::vector<float> x, y, z;

    void init(int count) {
        x.resize(count); y.resize(count); z.resize(count);
        for (int i = 0; i < count; ++i) {
            x[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 60.0f;
            y[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 40.0f;
            z[i] = (std::rand() / (float)RAND_MAX - 0.5f) * 40.0f;
        }
    }

    /// 对应原型：缓慢上浮 + 越过 20 后回绕到 -20
    void update(float time, float dt) {
        for (size_t i = 0; i < y.size(); ++i) {
            y[i] += std::sin(time + i) * 0.6f * dt;
            if (y[i] > 20.0f) y[i] = -20.0f;
        }
    }
};

} // namespace

// ============================================================================
// 六、自定义绘制控件：承载整个动画的 update / render
// ============================================================================
namespace {

class sword_canvas : public ui::control::control_base {
public:
    static ui::control_type get_static_type() { return ui::control_type::custom; }
    ui::control_type get_type() const override { return ui::control_type::custom; }

    /// 由 main 注入：设备（建纹理）+ 标题栏高度（画布下移）
    void setup(ui::ui_device* device, int titlebar_h) {
        m_device = device;
        m_titlebar_h = titlebar_h;
    }

    // ===== 事件：由 window_manager 全局监听器转发，避免依赖控件命中测试 =====
    void on_mouse(int x, int y, bool inside) {
        m_mouse_x = x; m_mouse_y = y; m_mouse_inside = inside;
        if (m_drag_slider) set_slider_from_mouse(x);
    }
    void on_button(int btn, bool down, int x, int y) {
        if (btn == 1) {
            // 左键落在滑块上 → 拖动改剑数，不触发护盾
            if (down && slider_hit(x, y)) { m_drag_slider = true; set_slider_from_mouse(x); }
            else { m_left = down; if (!down) m_drag_slider = false; }
        } else if (btn == 2) m_middle = down;
        else if (btn == 3) m_right = down;
    }
    void on_wheel(int wy) { m_formation_scale = clampf(m_formation_scale * (wy > 0 ? 1.1f : 0.9f), 0.4f, 3.0f); }

    // ===== 右下角剑数滑块几何与交互 =====
    ui::rect slider_track() const {
        int x1 = bounds_.x + bounds_.width - 24;
        int x0 = x1 - 200;
        int y = bounds_.get_bottom() - 40;
        return ui::rect(x0, y, 200, 6);
    }
    bool slider_hit(int x, int y) const {
        ui::rect t = slider_track();
        return x >= t.x - 8 && x <= t.x + t.width + 8 && y >= t.y - 14 && y <= t.y + 14;
    }
    void set_slider_from_mouse(int x) {
        ui::rect t = slider_track();
        float v = clampf((x - t.x) / static_cast<float>(t.width), 0.0f, 1.0f);
        m_sword_target = 50 + static_cast<int>(std::lround(v * 1150.0f));
    }

    formation_mode current_mode() const {
        if (m_right) return formation_mode::DAGENG;
        if (m_left)  return formation_mode::SHIELD;
        if (m_middle) return formation_mode::DRAGON;
        return formation_mode::LOTUS;
    }

    // ===== 生命周期 =====
    void update(float dt) override {
        if (m_time < 0.0f) {   // 首帧初始化
            m_time = 0.0f;
            std::srand(20260910);
            g_active_swarm = &m_swarm;
            m_swarm.init(g_cfg.sword_count);
            m_hist.init(g_cfg.path_history_length);
            m_stars.init(2000);
            m_spirits.init(200);
        }
        m_time += dt;
        float delta = clampf(dt, 0.001f, 0.05f);

        // 滑块改变剑数：每帧同步一次
        if (m_sword_target != m_swarm.n) m_swarm.set_count(m_sword_target);

        // 视口先行：update 内的 unproject 与 render 内的 project 共用同一套参数
        m_cam.vp_x = 0;
        m_cam.vp_y = 0;
        m_cam.vp_w = std::max(1, bounds_.width);
        m_cam.vp_h = std::max(1, bounds_.height - m_titlebar_h);
        m_cam.aspect = static_cast<float>(m_cam.vp_w) / static_cast<float>(m_cam.vp_h);

        formation_mode mode = current_mode();
        bool tracking = m_mouse_inside;

        // ---- 目标中心：鼠标 unproject 到 z=0 平面（等价手部关键点）----
        if (tracking) {
            float lx = static_cast<float>(m_mouse_x - bounds_.x);
            float ly = static_cast<float>(m_mouse_y - bounds_.y - m_titlebar_h);
            m_target = m_cam.unproject_to_z0(lx, ly);
            // 限制在合理范围，避免剑阵飞出天际
            m_target.x = clampf(m_target.x, -60.0f, 60.0f);
            m_target.y = clampf(m_target.y, -40.0f, 40.0f);
            m_target.z = 0.0f;
        } else {
            // 无输入：中心缓慢自转盘旋（原型 !isTracking 分支）
            m_target = vec3{0, 0, 0};
        }
        // 平滑逼近目标中心，消除抖动
        m_center.x = lerpf(m_center.x, m_target.x, 0.12f);
        m_center.y = lerpf(m_center.y, m_target.y, 0.12f);
        m_center.z = lerpf(m_center.z, m_target.z, 0.12f);

        // ---- 轨迹历史 ----
        if (!tracking) {
            m_hist.pts.pop_back();
            m_hist.pts.insert(m_hist.pts.begin(), m_center);
        } else if (mode == formation_mode::DRAGON) {
            m_hist.update(m_center);
            m_hist.extend();
        }

        // ---- System 管线：建网格 → 逐剑 目标点 → 转向积分（含鱼群分离）----
        m_grid.build(m_swarm, g_cfg.separation_dist);
        for (int i = 0; i < m_swarm.n; ++i) {
            vec3 target;
            formation_system(i, mode, tracking, m_time, m_center, m_hist,
                             m_swarm.n, m_formation_scale, target);
            steering_system(m_swarm, i, mode, tracking, target, m_center, delta, m_grid);
        }

        // ---- 背景层 ----
        m_stars.rot = m_time * 0.01f;
        m_spirits.update(m_time, delta);

        // ---- 法阵透明度渐入渐出（对应原型 opacityRef）----
        float circle_target = (mode == formation_mode::DAGENG && tracking) ? 1.0f : 0.0f;
        m_circle_opacity = lerpf(m_circle_opacity, circle_target, 0.05f);

        // ---- 相机（CameraController 复刻）----
        update_camera(mode, delta);
    }

    // ===== 渲染：软件 framebuffer → 一次纹理上传 → 一次 blit =====
    void render(ui::ui_renderer* renderer) override {
        if (!renderer || !m_device) return;

        int w = std::max(1, bounds_.width);
        int h = std::max(1, bounds_.height - m_titlebar_h);
        if (w != m_fb.width() || h != m_fb.height()) {
            m_fb.resize(w, h);
            m_tex.reset();
        }
        if (!m_tex) {
            m_tex = m_device->create_texture(w, h, ui::texture_format::rgba8);
            if (!m_tex) return;
        }

        // 背景：深空蓝黑（原型 #030810）
        m_fb.clear(0x03, 0x08, 0x10);

        m_cam.vp_x = 0; m_cam.vp_y = 0; m_cam.vp_w = w; m_cam.vp_h = h;
        m_cam.aspect = static_cast<float>(w) / static_cast<float>(h);

        formation_mode mode = current_mode();
        bool tracking = m_mouse_inside;

        draw_stars();
        draw_spirits();
        if (mode == formation_mode::SHIELD && tracking) draw_shield_orb();
        if (mode == formation_mode::DAGENG && tracking) draw_magic_circle();
        draw_swords(mode);
        if (mode == formation_mode::DAGENG) draw_lightning(mode, tracking);

        // 上传并一次性 blit 到窗口
        m_tex->update_data(m_fb.data(), w, h, ui::texture_format::rgba8);
        renderer->draw_texture(m_tex.get(), ui::rect(bounds_.x, bounds_.y + m_titlebar_h, w, h));

        // HUD 直接走 ui_renderer（文字需 TTF 渲染，不进 framebuffer），绘制在画面之上
        draw_hud(renderer, mode, tracking);
        draw_slider(renderer);
    }

private:
    // ---- 相机更新：包围盒驱动的推拉 + 平滑跟随 ----
    void update_camera(formation_mode mode, float /*dt*/) {
        float min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
        float sum_x = 0, sum_y = 0, sum_z = 0;
        for (int i = 0; i < m_swarm.n; ++i) {
            min_x = std::min(min_x, m_swarm.px[i]); max_x = std::max(max_x, m_swarm.px[i]);
            min_y = std::min(min_y, m_swarm.py[i]); max_y = std::max(max_y, m_swarm.py[i]);
            sum_x += m_swarm.px[i]; sum_y += m_swarm.py[i]; sum_z += m_swarm.pz[i];
        }
        vec3 fc{sum_x / m_swarm.n, sum_y / m_swarm.n, sum_z / m_swarm.n};
        // 用「未缩放的本征尺寸」驱动相机：m_formation_scale 只改变屏幕上的视觉大小，
        // 不会被相机自动推拉抵消（修复滚轮放大不明显的问题）。
        float formation_size = std::max(max_x - min_x, max_y - min_y) / std::max(m_formation_scale, 0.01f);

        float zoom_cap = (mode == formation_mode::DAGENG) ? 55.0f : 75.0f;
        // 与原型一致：按阵型本征包围盒推拉，并 clamp 到上限（避免距离过远被雾完全吞没）
        float target_zoom = clampf(formation_size * 1.2f + 18.0f, 22.0f, zoom_cap);
        m_cam.smooth_zoom = lerpf(m_cam.smooth_zoom, target_zoom, 0.02f);

        vec3 follow = m_mouse_inside ? fc
                    : vec3{std::sin(m_time * 0.5f) * 6.0f, std::cos(m_time * 0.4f) * 4.0f, 0};
        m_cam.smooth_target = m_cam.smooth_target + (follow - m_cam.smooth_target) * 0.02f;

        vec3 desired_pos{m_cam.smooth_target.x * 0.25f,
                         m_cam.smooth_target.y * 0.15f + 3.0f,
                         m_cam.smooth_zoom};
        m_cam.cam_pos = m_cam.cam_pos + (desired_pos - m_cam.cam_pos) * 0.02f;

        vec3 desired_look{m_cam.smooth_target.x * 0.4f, m_cam.smooth_target.y * 0.25f, 4.0f};
        m_cam.look_at = m_cam.look_at + (desired_look - m_cam.look_at) * 0.02f;
        m_cam.build_basis();
    }

    /// 深度雾（原型 fog 30~100）：越远越淡
    uint8_t fog_alpha(float depth, uint8_t base) const {
        float f = clampf((100.0f - depth) / 70.0f, 0.0f, 1.0f);
        return static_cast<uint8_t>(base * f);
    }

    // ---- 星空：2000 点，绕 Y 轴缓旋 ----
    void draw_stars() {
        float c = std::cos(m_stars.rot), s = std::sin(m_stars.rot);
        for (size_t i = 0; i < m_stars.x.size(); ++i) {
            float x = m_stars.x[i] * c + m_stars.z[i] * s;
            float z = -m_stars.x[i] * s + m_stars.z[i] * c;
            float sx, sy, d;
            if (!m_cam.project(vec3{x, m_stars.y[i], z}, sx, sy, d)) continue;
            if (sx < 0 || sy < 0 || sx >= m_fb.width() || sy >= m_fb.height()) continue;
            uint8_t b = static_cast<uint8_t>(m_stars.br[i] * 200);
            m_fb.blend(static_cast<int>(sx), static_cast<int>(sy), b, b,
                       static_cast<uint8_t>(std::min(255, b + 50)), 200);
        }
    }

    // ---- 灵光粒子：200 点上浮（绿色加色）----
    void draw_spirits() {
        for (size_t i = 0; i < m_spirits.x.size(); ++i) {
            float sx, sy, d;
            if (!m_cam.project(vec3{m_spirits.x[i], m_spirits.y[i], m_spirits.z[i]}, sx, sy, d)) continue;
            uint8_t a = fog_alpha(d, 128);
            if (a == 0) continue;
            m_fb.add(static_cast<int>(sx), static_cast<int>(sy), 0x88, 0xFF, 0xAA, a);
        }
    }

    // ---- 护盾球壳：以中心为球心的半透明轮廓 ----
    void draw_shield_orb() {
        float sx, sy, d;
        if (!m_cam.project(m_center, sx, sy, d)) return;
        float f = m_cam.proj_f();
        int rp = static_cast<int>(g_cfg.shield_radius * f / std::max(d, 1.0f) *
                                 m_fb.height() * 0.5f);
        if (rp <= 0) return;
        uint8_t a = 40;
        m_fb.ring(static_cast<int>(sx), static_cast<int>(sy), rp, 0x88, 0xCC, 0xFF, a);
        m_fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(rp * 1.1f),
                  0x44, 0x88, 0xFF, a / 2);
    }

    // ---- 飞剑本体：剑身线段 + 剑尖点 + 金色光晕 ----
    void draw_swords(formation_mode mode) {
        const int n = m_swarm.n;
        for (int i = 0; i < n; ++i) {
            vec3 pos{m_swarm.px[i], m_swarm.py[i], m_swarm.pz[i]};
            vec3 fwd{m_swarm.fx[i], m_swarm.fy[i], m_swarm.fz[i]};
            if (fwd.length() < 1e-5f) fwd = vec3{0, 0, -1};
            fwd = fwd.normalized();

            float sc = m_swarm.scale[i];
            float blade = 2.5f * sc;              // 原型 blade 长 2.5
            vec3 tip  = pos + fwd * (blade * 0.6f);
            vec3 tail = pos - fwd * (blade * 0.4f);

            float tx, ty, hx, hy, d1, d2;
            bool ok_t = m_cam.project(tip, tx, ty, d1);
            bool ok_h = m_cam.project(tail, hx, hy, d2);
            if (!ok_t && !ok_h) continue;
            if (!ok_t) { tx = hx; ty = hy; d1 = d2; }
            if (!ok_h) { hx = tx; hy = ty; d2 = d1; }

            float depth = (d1 + d2) * 0.5f;
            uint8_t a = fog_alpha(depth, 230);
            if (a == 0) continue;

            // 主剑（大庚 0 号）用亮金，其余青竹绿
            bool main_sword = (mode == formation_mode::DAGENG && i == 0);
            uint8_t r = main_sword ? 0xFF : 0x00;
            uint8_t g = main_sword ? 0xEE : 0xFF;
            uint8_t b = main_sword ? 0x88 : 0x88;

            int lw = main_sword ? 3 : (sc > 1.2f ? 2 : 1);
            m_fb.line(static_cast<int>(hx), static_cast<int>(hy),
                      static_cast<int>(tx), static_cast<int>(ty), r, g, b, a, lw);

            // 剑尖光晕（原型 aura：加色金色，闪烁）
            float blink = std::sin(m_time * 20.0f + i * 0.7f);
            bool active = (mode == formation_mode::SHIELD)
                              ? (std::sin(m_time * 30.0f + i * 0.5f) > 0.0f)
                              : (blink > 0.3f);
            if (active || main_sword) {
                int gr = main_sword ? 10 : (sc > 1.2f ? 4 : 2);
                uint8_t ga = static_cast<uint8_t>(active ? 150 : 90);
                m_fb.disc_add(static_cast<int>(tx), static_cast<int>(ty), gr, 0xFF, 0xDD, 0x44, ga);
            }
            // 剑尖亮点
            m_fb.add(static_cast<int>(tx), static_cast<int>(ty), 0xCC, 0xFF, 0xEE, a);
        }
    }

    // ---- 天雷：大庚模式下近邻飞剑间的随机电弧 ----
    void draw_lightning(formation_mode mode, bool tracking) {
        // 强度 lerp（原型 intensityRef 0.02）
        float target_i = (mode == formation_mode::DAGENG) ? 1.0f : 0.0f;
        m_lightning_intensity = lerpf(m_lightning_intensity, target_i, 0.02f);
        if (m_lightning_intensity < 0.02f || !tracking) return;

        float intensity = m_lightning_intensity;
        float flash_speed = 15.0f + intensity * 10.0f;
        float threshold = 0.7f - intensity * 0.3f;
        bool flash = std::sin(m_time * flash_speed) > threshold;
        if (!flash) return;

        int count = static_cast<int>(30 + intensity * 70);
        float max_dist = 5.0f + intensity * 20.0f;
        float jitter = 0.2f + intensity * 0.3f;
        const int n = m_swarm.n;

        for (int k = 0; k < count; ++k) {
            int a = std::rand() % n, b = std::rand() % n;
            vec3 pa{m_swarm.px[a] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter,
                    m_swarm.py[a] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter,
                    m_swarm.pz[a] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter};
            vec3 pb{m_swarm.px[b] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter,
                    m_swarm.py[b] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter,
                    m_swarm.pz[b] + (std::rand() / (float)RAND_MAX - 0.5f) * jitter};
            if ((pa - pb).length() >= max_dist) continue;
            float ax, ay, bx, by, d1, d2;
            if (!m_cam.project(pa, ax, ay, d1)) continue;
            if (!m_cam.project(pb, bx, by, d2)) continue;
            uint8_t a8 = fog_alpha((d1 + d2) * 0.5f, 200);
            m_fb.line_add(static_cast<int>(ax), static_cast<int>(ay),
                          static_cast<int>(bx), static_cast<int>(by), 0xFF, 0xDD, 0x44, a8);
        }
    }

    // ---- 法阵：大庚模式下主剑上方的旋转符文环 ----
    void draw_magic_circle() {
        if (m_circle_opacity < 0.02f) return;
        vec3 cpos = m_center + vec3{0, 15.0f, 0};
        float sx, sy, d;
        if (!m_cam.project(cpos, sx, sy, d)) return;

        float f = m_cam.proj_f();
        float k = f / std::max(d, 1.0f) * m_fb.height() * 0.5f;
        uint8_t a = static_cast<uint8_t>(200 * m_circle_opacity);
        float rot = m_time * 0.1f;

        // 双环（原型 ring1/ring2）
        m_fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(20.0f * k),
                  0xFF, 0xE6, 0x66, a);
        m_fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(17.0f * k),
                  0xFF, 0xE6, 0x66, a);
        // 旋转符文点（原型 runes：sin(angle*10+time)）
        for (int t = 0; t < 10; ++t) {
            float ang = rot + t * (2.0f * kPi / 10.0f);
            float rune = std::sin(ang * 10.0f + m_time) * 0.5f + 0.5f;
            if (rune < 0.5f) continue;
            float rr = 18.5f * k;
            m_fb.disc_add(static_cast<int>(sx + std::cos(ang) * rr),
                          static_cast<int>(sy + std::sin(ang) * rr * 0.35f),
                          3, 0xFF, 0xE6, 0x66, static_cast<uint8_t>(a * rune));
        }
    }

    // ---- HUD：状态指示 + 底部标题（对应 StatusIndicator / UI）----
    void draw_hud(ui::ui_renderer* rd, formation_mode mode, bool tracking) {
        auto* font = ui::font_manager::instance().get_font("default", 16);
        auto* font_big = ui::font_manager::instance().get_font("default", 26);
        if (!rd) return;

        // 左上状态
        std::string status = tracking ? mode_name_cn(mode) : "移动鼠标以驱剑...";
        uint32_t hex = tracking ? 0xFFAA44 : 0xFF6666;
        if (tracking && mode == formation_mode::SHIELD) hex = 0x88CCFF;
        if (tracking && mode == formation_mode::DRAGON) hex = 0x00FF88;
        if (tracking && mode == formation_mode::DAGENG) hex = 0xFFDD44;
        ui::color c = ui::color::from_hex(hex);
        rd->draw_text(status, ui::point(bounds_.x + 14, bounds_.y + m_titlebar_h + 10), font, c);

        // 底部标题与操作提示
        rd->draw_text("青竹蜂云剑", ui::point(bounds_.x + bounds_.width / 2 - 78,
                                              bounds_.get_bottom() - 56), font_big,
                      ui::color::from_hex(0x00FF88));
        rd->draw_text(mode_hint(mode), ui::point(bounds_.x + bounds_.width / 2 - 78,
                                                 bounds_.get_bottom() - 26), font,
                      ui::color::from_hex(0xCCCCCC));
        rd->draw_text("左键·护盾  右键·大庚  中键·游龙  松开·莲花  滚轮·缩放  ESC·退出",
                      ui::point(bounds_.x + 14, bounds_.y + m_titlebar_h + 34), font,
                      ui::color::from_hex(0x88AACC));
    }

    // ---- 右下角剑数滑块 ----
    void draw_slider(ui::ui_renderer* rd) {
        if (!rd) return;
        auto* font = ui::font_manager::instance().get_font("default", 14);
        ui::rect t = slider_track();
        // 轨道底 + 已填充段
        rd->draw_rect(ui::rect(t.x - 1, t.y - 1, t.width + 2, t.height + 2),
                      ui::color::from_rgba(0, 0, 0, 140), ui::color::from_hex(0x334455), 1);
        float v = (m_sword_target - 50) / 1150.0f;
        int fill = static_cast<int>(v * t.width);
        rd->draw_rect(ui::rect(t.x, t.y, fill, t.height), ui::color::from_hex(0x00FF88));
        // 滑块手柄
        int hx = t.x + fill;
        rd->draw_circle(ui::point(hx, t.y + t.height / 2), 7,
                        ui::color::from_hex(0xFFDD44), ui::color::from_hex(0x222222));
        // 数值标签
        std::string label = "剑数: " + std::to_string(m_sword_target);
        rd->draw_text(label, ui::point(t.x, t.y - 22), font, ui::color::from_hex(0xAADDCC));
    }

    // ===== 状态 =====
    ui::ui_device* m_device = nullptr;
    int m_titlebar_h = 32;
    std::unique_ptr<ui::ui_texture> m_tex;
    sw_framebuffer m_fb;

    swarm_data m_swarm;
    spatial_grid m_grid;
    path_history m_hist;
    camera_state m_cam;
    star_field m_stars;
    spirit_particles m_spirits;

    float m_time = -1.0f;
    vec3 m_center{0, 0, 0};
    vec3 m_target{0, 0, 0};
    float m_formation_scale = 1.0f;   // 滚轮控制的阵型缩放（跨阵型保持）
    float m_lightning_intensity = 0.0f;
    float m_circle_opacity = 0.0f;

    int m_sword_target = 500;         // 滑块目标剑数
    bool m_drag_slider = false;

    int m_mouse_x = 0, m_mouse_y = 0;
    bool m_mouse_inside = false;
    bool m_left = false, m_middle = false, m_right = false;
};

/// custom 类型工厂（注册后 scene::add_control 才能创建）
class sword_canvas_factory : public ui::control::factory {
public:
    ui::control::control_base* create() override { return new sword_canvas(); }
    ui::control_type get_type() const override { return ui::control_type::custom; }
} g_sword_canvas_factory;

} // namespace

// ============================================================================
// 七、入口
// ============================================================================
// 签名必须为 (int, char**)：SDL.h 会把 main 宏改写为 extern "C" 的 SDL_main，
// 只有参数匹配才会得到 C linkage 符号，供 SDL2main.lib 解析。
int main(int argc, char* argv[]) {
    using namespace ui;

    theme_manager::get().init();
    theme_manager::get().set_fluent_dark();

    auto& wm = window_manager::get();

    // ---- 高级封装：一次声明创建「无边框 + 自绘标题栏」窗口 ----
    // declarative::create_frameless_window 内部完成 spec→ui_config 映射、
    // spec→window_theme 的 RAII 临时切换（使标题栏按本 spec 构建），再走
    // window_manager::create_window。无需手动拼 borderless/custom_titlebar 等字段。
    declarative::frameless_spec spec;
    spec.title  = "大庚剑阵 · 青竹蜂云剑";
    spec.width  = 1280;
    spec.height = 800;
    spec.resizable = true;
    spec.titlebar.height = 32;
    spec.titlebar.background = ui::color::from_hex(0x0A1628);   // 深空蓝，贴合剑阵氛围
    spec.titlebar.text_color = ui::color::from_hex(0x00FF88);   // 青竹绿

    // ---- 渲染后端选择：命令行 --gl 切 OpenGL（RHI），缺省 SDL2 ----
    // 画布渲染完全走 ui_device/ui_texture/ui_renderer 抽象（CPU framebuffer
    // 逐帧 update_data 上传），与后端无关；切换仅影响窗口适配器。
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--gl" || std::string(argv[i]) == "--opengl") {
            spec.render_backend = ui_backend_type::opengl;
            spec.title += " [OpenGL]";
        }
    }

    window_id wid = declarative::create_frameless_window(spec);
    if (!wid.is_valid()) {
        SDL_Log("窗口创建失败：请确认处于可用图形会话");
        return 1;
    }

    auto& ctx = wm.get_window(wid);
    auto& sc = ctx.get_scene();

    // 标题栏高度（画布需下移让出）
    int titlebar_h = spec.titlebar.height;

    // 注册 custom 控件工厂并挂载画布
    control::factory_registry::instance().register_factory(
        control_type::custom, &g_sword_canvas_factory);

    auto model = std::make_unique<control::model>();
    model->load(control_type::custom);
    auto* canvas = model->get<sword_canvas>();
    if (!canvas) {
        SDL_Log("sword_canvas 创建失败");
        wm.shutdown_all();
        return 1;
    }
    canvas->set_bounds(ui::rect(0, 0, spec.width, spec.height));
    canvas->set_stretch_mode(ui::stretch_mode::fill);   // 随窗口 resize 自动铺满
    canvas->setup(ctx.adapter()->get_ui_context()->get_device(), titlebar_h);
    sc.add_control_model_ptr(std::move(model));
    sc.on_enter();

    // ---- 事件：全局监听器直接驱动画布，返回 false 让标题栏继续处理拖拽 ----
    bool running = true;
    uint32_t native_id = ctx.adapter()->get_ui_context()->get_native_window_id();
    wm.add_global_event_listener(
        [&](window_id, const ui_event& e) -> bool {
            if (e.source_window_id != native_id) return false;
            switch (e.type) {
                case ui_event_type::mouse_motion: {
                    auto* m = e.mouse();
                    if (m) {
                        bool inside = m->y >= titlebar_h;
                        canvas->on_mouse(m->x, m->y, inside);
                    }
                    return false;
                }
                case ui_event_type::mouse_button_down:
                case ui_event_type::mouse_button_up: {
                    auto* m = e.mouse();
                    if (m) canvas->on_button(m->button, e.type == ui_event_type::mouse_button_down,
                                             m->x, m->y);
                    return false;
                }
                case ui_event_type::mouse_wheel: {
                    auto* m = e.mouse();
                    if (m) canvas->on_wheel(m->wheel_y);
                    return false;
                }
                case ui_event_type::key_down: {
                    auto* k = e.key();
                    if (k && static_cast<ui_key_code>(k->key_code) == ui_key_code::escape)
                        running = false;
                    return false;
                }
                default:
                    return false;
            }
        });

    // ---- 主循环 ----
    auto last = std::chrono::high_resolution_clock::now();
    while (running) {
        wm.process_events();
        if (wm.window_count() == 0) break;

        auto now = std::chrono::high_resolution_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;

        wm.update(dt);
        wm.render_all();
        SDL_Delay(1);
    }

    wm.shutdown_all();
    return 0;
}
