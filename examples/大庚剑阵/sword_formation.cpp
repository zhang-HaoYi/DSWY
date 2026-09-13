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
//      画面托管于内置 canvas 控件（模式 B 软件帧缓冲），动画/物理逻辑在
//      sword_painter 类（不再继承 control_base、不占用 custom 槽位）。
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
#include "UI/Window/control/canvas.h"          // 内置画布控件（模式 B：软件帧缓冲上屏）
#include "UI/Window/control/sw_framebuffer.h"  // 公共软件帧缓冲工具（自私有实现提炼）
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

/// HSL 色相 (0~1) → RGB (0~255)：RGB 灯效用
inline void rainbow_hue_to_rgb(float hue, uint8_t& r, uint8_t& g, uint8_t& b) {
    float h = hue * 6.0f;
    int sector = static_cast<int>(std::floor(h)) % 6;
    float frac = h - std::floor(h);
    uint8_t lo = 0, hi = 255, mid = static_cast<uint8_t>(255 * (1.0f - frac));
    uint8_t mid2 = static_cast<uint8_t>(255 * frac);
    switch (sector) {
        case 0: r = hi; g = mid2; b = lo; break;
        case 1: r = mid; g = hi;  b = lo; break;
        case 2: r = lo;  g = hi;  b = mid2; break;
        case 3: r = lo;  g = mid; b = hi; break;
        case 4: r = mid2; g = lo; b = hi; break;
        default: r = hi; g = lo;  b = mid; break;
    }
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
// 三、软件 framebuffer
// ============================================================================
// 原文件私有的 sw_framebuffer 已提炼为公共组件 ui::sw_framebuffer
// （include/UI/Window/control/sw_framebuffer.h，内置 canvas 控件的模式 B
//  同样基于它）。本文件直接使用公共版本，方法签名与原实现兼容
// （仅 line 的 width 参数改为带默认值 = 1）。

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
// 六、剑阵绘制逻辑类：承载整个动画的 update / render
// ============================================================================
namespace {

// 原 sword_canvas 控件已重构为普通逻辑类 sword_painter：不再继承
// control_base、不再注册 control_type::custom 工厂（把槽位还给框架）。
// 动画状态（星空/粒子/飞剑/天雷/法阵）与物理推进全部保留，改由内置
// canvas 控件驱动：
//   * update(dt)                  —— 主循环每帧调用（原控件 update 语义）
//   * render(fb, content, dt)     —— canvas 模式 B 软件帧缓冲回调
//                                    （纹理创建/上传/上屏/scissor 均由 canvas 负责）
//   * render_overlay(rd, content) —— HUD/滑块文字层，经第二个 canvas
//                                    模式 A 直通 ui_renderer（文字需 TTF，不进 framebuffer）
class sword_painter {
public:
    /// 由 main 注入 content（画布区域 = 窗口减标题栏）：
    /// 挂载时设初始值，窗口 resize 时经 canvas::set_on_resize 持续同步
    void set_content(const ui::rect& r) { m_content = r; }

    // ===== 事件：由 window_manager 全局监听器转发，避免依赖控件命中测试 =====
    void on_mouse(int x, int y, bool inside) {
        m_mouse_x = x; m_mouse_y = y; m_mouse_inside = inside;
        if (m_drag_slider) set_slider_from_mouse(x);
        if (m_drag_hue_ring) update_hue_from_mouse(x, y);
        if (m_drag_sv_square) update_sv_from_mouse(x, y);
    }
    void on_button(int btn, bool down, int x, int y) {
        if (btn == 1) {
            // 左键落在调色盘按钮上 → 切换面板展开
            if (down && picker_button_hit(x, y)) {
                m_picker_open = !m_picker_open;
            }
            // 左键落在炫彩按钮上 → 切换彩虹模式
            else if (down && rainbow_button_hit(x, y)) {
                m_rainbow_mode = !m_rainbow_mode;
                if (m_rainbow_mode) {
                    // 进入炫彩模式：关闭自定义色
                    m_use_custom_color = false;
                } else {
                    // 退出炫彩模式：如果用户曾选过自定义颜色，恢复它
                    if (m_has_custom_color) m_use_custom_color = true;
                }
            }
            // 左键落在色相环上 → 开始拖动色相
            else if (down && m_picker_open && hue_ring_hit(x, y)) {
                m_drag_hue_ring = true;
                update_hue_from_mouse(x, y);
            }
            // 左键落在 SV 方块上 → 开始拖动饱和度/明度
            else if (down && m_picker_open && sv_square_hit(x, y)) {
                m_drag_sv_square = true;
                update_sv_from_mouse(x, y);
            }
            // 左键落在调色盘面板上 → 吞掉事件，不触发护盾
            else if (down && m_picker_open && picker_panel_hit(x, y)) {
                // 点击面板空白处，不做操作
            }
            // 左键落在滑块上 → 拖动改剑数，不触发护盾
            else if (down && slider_hit(x, y)) { m_drag_slider = true; set_slider_from_mouse(x); }
            else {
                m_left = down;
                if (!down) {
                    m_drag_slider = false;
                    m_drag_hue_ring = false;
                    m_drag_sv_square = false;
                }
            }
        } else if (btn == 2) m_middle = down;
        else if (btn == 3) m_right = down;
    }
    void on_wheel(int wy) { m_formation_scale = clampf(m_formation_scale * (wy > 0 ? 1.1f : 0.9f), 0.4f, 3.0f); }

    // ===== 右下角剑数滑块几何与交互 =====
    ui::rect slider_track() const {
        int x1 = m_content.x + m_content.width - 24;
        int x0 = x1 - 200;
        int y = m_content.get_bottom() - 40;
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

    // ===== 左下角调色盘按钮（在炫彩按钮上方） =====
    ui::rect picker_button_rect() const {
        int bw = 100, bh = 32;
        int bx = m_content.x + 14;
        int by = m_content.get_bottom() - 90;  // 炫彩按钮上方
        return ui::rect(bx, by, bw, bh);
    }
    bool picker_button_hit(int x, int y) const {
        ui::rect r = picker_button_rect();
        return x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height;
    }

    // ===== 左下角炫彩按钮 =====
    ui::rect rainbow_button_rect() const {
        int bw = 100, bh = 32;
        int bx = m_content.x + 14;
        int by = m_content.get_bottom() - 50;
        return ui::rect(bx, by, bw, bh);
    }
    bool rainbow_button_hit(int x, int y) const {
        ui::rect r = rainbow_button_rect();
        return x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height;
    }

    // ===== 调色盘面板几何 =====
    // 色相环：外半径 60，内半径 45
    static constexpr float kHueRingOuter = 60.0f;
    static constexpr float kHueRingInner = 45.0f;
    // SV 方块：边长 70，位于色相环右侧
    static constexpr float kSVSquareSize = 70.0f;

    ui::rect picker_panel_rect() const {
        // 面板位置：调色盘按钮右侧展开，向上偏移
        ui::rect btn = picker_button_rect();
        int px = btn.x + btn.width + 10;
        int py = btn.y - 120;  // 向上偏移更多
        int pw = static_cast<int>(kHueRingOuter * 2 + kSVSquareSize + 30);
        int ph = static_cast<int>(kHueRingOuter * 2 + 20);
        return ui::rect(px, py, pw, ph);
    }

    // 色相环中心
    ui::point hue_ring_center() const {
        ui::rect panel = picker_panel_rect();
        return ui::point(panel.x + static_cast<int>(kHueRingOuter) + 10,
                         panel.y + static_cast<int>(kHueRingOuter) + 10);
    }

    // SV 方块左上角
    ui::point sv_square_origin() const {
        ui::point hc = hue_ring_center();
        return ui::point(hc.x + static_cast<int>(kHueRingOuter) + 15,
                         hc.y - static_cast<int>(kSVSquareSize / 2));
    }

    bool picker_panel_hit(int x, int y) const {
        ui::rect r = picker_panel_rect();
        return x >= r.x && x <= r.x + r.width && y >= r.y && y <= r.y + r.height;
    }

    bool hue_ring_hit(int x, int y) const {
        ui::point c = hue_ring_center();
        float dx = static_cast<float>(x - c.x);
        float dy = static_cast<float>(y - c.y);
        float dist = std::sqrt(dx * dx + dy * dy);
        return dist >= kHueRingInner && dist <= kHueRingOuter;
    }

    bool sv_square_hit(int x, int y) const {
        ui::point o = sv_square_origin();
        return x >= o.x && x <= o.x + static_cast<int>(kSVSquareSize) &&
               y >= o.y && y <= o.y + static_cast<int>(kSVSquareSize);
    }

    // 从鼠标位置更新色相
    void update_hue_from_mouse(int x, int y) {
        ui::point c = hue_ring_center();
        float dx = static_cast<float>(x - c.x);
        float dy = static_cast<float>(y - c.y);
        // 与色相环绘制一致：y 向下为正
        // atan2 返回 -PI ~ PI，需要映射到 0 ~ 1
        // 右边=0°=红色(hue=0)，下方=90°=绿色(hue=0.25)
        float angle = std::atan2(dy, dx);  // -PI ~ PI
        m_hue = std::fmod(angle + 2.0f * kPi, 2.0f * kPi) / (2.0f * kPi);  // 0 ~ 1
        m_use_custom_color = true;
        m_has_custom_color = true;
    }

    // 从鼠标位置更新饱和度/明度
    void update_sv_from_mouse(int x, int y) {
        ui::point o = sv_square_origin();
        float fx = clampf((static_cast<float>(x - o.x)) / kSVSquareSize, 0.0f, 1.0f);
        float fy = clampf((static_cast<float>(y - o.y)) / kSVSquareSize, 0.0f, 1.0f);
        m_saturation = fx;   // 左→右：饱和度 0→1
        m_value = 1.0f - fy; // 上→下：明度 1→0
        m_use_custom_color = true;
        m_has_custom_color = true;
    }

    // HSV → RGB 转换
    void hsv_to_rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b) const {
        float c = v * s;
        float x = c * (1.0f - std::abs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
        float m = v - c;
        float r1, g1, b1;
        int sector = static_cast<int>(std::floor(h * 6.0f)) % 6;
        switch (sector) {
            case 0: r1 = c; g1 = x; b1 = 0; break;
            case 1: r1 = x; g1 = c; b1 = 0; break;
            case 2: r1 = 0; g1 = c; b1 = x; break;
            case 3: r1 = 0; g1 = x; b1 = c; break;
            case 4: r1 = x; g1 = 0; b1 = c; break;
            default: r1 = c; g1 = 0; b1 = x; break;
        }
        r = static_cast<uint8_t>((r1 + m) * 255.0f);
        g = static_cast<uint8_t>((g1 + m) * 255.0f);
        b = static_cast<uint8_t>((b1 + m) * 255.0f);
    }

    // 获取当前自定义颜色的 RGB
    void get_custom_color(uint8_t& r, uint8_t& g, uint8_t& b) const {
        hsv_to_rgb(m_hue, m_saturation, m_value, r, g, b);
    }

    formation_mode current_mode() const {
        if (m_right) return formation_mode::DAGENG;
        if (m_left)  return formation_mode::SHIELD;
        if (m_middle) return formation_mode::DRAGON;
        return formation_mode::LOTUS;
    }

    // ===== 生命周期：物理/动画推进（由主循环每帧驱动，节奏与原控件 update 一致）=====
    void update(float dt) {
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
        // （content 即动画视口：标题栏之下区域，titlebar 偏移已由挂载方折算进去）
        m_cam.vp_x = 0;
        m_cam.vp_y = 0;
        m_cam.vp_w = std::max(1, m_content.width);
        m_cam.vp_h = std::max(1, m_content.height);
        m_cam.aspect = static_cast<float>(m_cam.vp_w) / static_cast<float>(m_cam.vp_h);

        formation_mode mode = current_mode();
        bool tracking = m_mouse_inside;

        // ---- 目标中心：鼠标 unproject 到 z=0 平面（等价手部关键点）----
        if (tracking) {
            float lx = static_cast<float>(m_mouse_x - m_content.x);
            float ly = static_cast<float>(m_mouse_y - m_content.y);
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

    // ===== 渲染（canvas 模式 B 软件帧缓冲回调）：CPU 写 framebuffer， =====
    // 纹理创建/尺寸重建/脏标记上传/draw_texture 上屏全部由 canvas 负责
    void render(ui::sw_framebuffer& fb, const ui::rect& content, float /*dt*/) {
        int w = std::max(1, content.width);
        int h = std::max(1, content.height);

        // 背景：深空蓝黑（原型 #030810）
        fb.clear(0x03, 0x08, 0x10);

        m_cam.vp_x = 0; m_cam.vp_y = 0; m_cam.vp_w = w; m_cam.vp_h = h;
        m_cam.aspect = static_cast<float>(w) / static_cast<float>(h);

        formation_mode mode = current_mode();
        bool tracking = m_mouse_inside;

        draw_stars(fb);
        draw_spirits(fb);
        if (mode == formation_mode::SHIELD && tracking) draw_shield_orb(fb);
        if (mode == formation_mode::DAGENG && tracking) draw_magic_circle(fb);
        draw_swords(fb, mode);
        if (mode == formation_mode::DAGENG) draw_lightning(fb, mode, tracking);
    }

    // ===== HUD/滑块渲染（canvas 模式 A 直通回调）：文字需 TTF 渲染， =====
    // 不进 framebuffer，画在动画画布之上
    void render_overlay(ui::ui_renderer* rd, const ui::rect& content) {
        formation_mode mode = current_mode();
        bool tracking = m_mouse_inside;
        draw_hud(rd, content, mode, tracking);
        draw_slider(rd, content);
        draw_color_picker_button(rd, content);
        draw_rainbow_button(rd, content);
        if (m_picker_open) draw_color_picker_panel(rd, content);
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
    void draw_stars(ui::sw_framebuffer& fb) {
        float c = std::cos(m_stars.rot), s = std::sin(m_stars.rot);
        for (size_t i = 0; i < m_stars.x.size(); ++i) {
            float x = m_stars.x[i] * c + m_stars.z[i] * s;
            float z = -m_stars.x[i] * s + m_stars.z[i] * c;
            float sx, sy, d;
            if (!m_cam.project(vec3{x, m_stars.y[i], z}, sx, sy, d)) continue;
            if (sx < 0 || sy < 0 || sx >= fb.width() || sy >= fb.height()) continue;
            uint8_t b = static_cast<uint8_t>(m_stars.br[i] * 200);
            fb.blend(static_cast<int>(sx), static_cast<int>(sy), b, b,
                     static_cast<uint8_t>(std::min(255, b + 50)), 200);
        }
    }

    // ---- 灵光粒子：200 点上浮（绿色加色）----
    void draw_spirits(ui::sw_framebuffer& fb) {
        for (size_t i = 0; i < m_spirits.x.size(); ++i) {
            float sx, sy, d;
            if (!m_cam.project(vec3{m_spirits.x[i], m_spirits.y[i], m_spirits.z[i]}, sx, sy, d)) continue;
            uint8_t a = fog_alpha(d, 128);
            if (a == 0) continue;
            fb.add(static_cast<int>(sx), static_cast<int>(sy), 0x88, 0xFF, 0xAA, a);
        }
    }

    // ---- 护盾球壳：以中心为球心的半透明轮廓 ----
    void draw_shield_orb(ui::sw_framebuffer& fb) {
        float sx, sy, d;
        if (!m_cam.project(m_center, sx, sy, d)) return;
        float f = m_cam.proj_f();
        int rp = static_cast<int>(g_cfg.shield_radius * f / std::max(d, 1.0f) *
                                 fb.height() * 0.5f);
        if (rp <= 0) return;
        uint8_t a = 40;
        fb.ring(static_cast<int>(sx), static_cast<int>(sy), rp, 0x88, 0xCC, 0xFF, a);
        fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(rp * 1.1f),
                0x44, 0x88, 0xFF, a / 2);
    }

    // ---- 飞剑本体：剑身线段 + 剑尖点 + 金色光晕 ----
    void draw_swords(ui::sw_framebuffer& fb, formation_mode mode) {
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

            // 主剑（大庚 0 号）用亮金，其余青竹绿；炫彩模式下全彩虹；自定义色模式下用调色盘颜色
            bool main_sword = (mode == formation_mode::DAGENG && i == 0);
            uint8_t r, g, b;
            if (m_rainbow_mode) {
                // RGB 灯效：每把剑按位置+时间偏移色相，形成流动彩虹
                float hue = std::fmod(i * 0.382f + m_time * 2.0f, 1.0f);  // 黄金角分址 + 时间旋转
                rainbow_hue_to_rgb(hue, r, g, b);
            } else if (m_use_custom_color) {
                // 自定义颜色模式：所有剑使用调色盘选择的颜色
                get_custom_color(r, g, b);
            } else {
                r = main_sword ? 0xFF : 0x00;
                g = main_sword ? 0xEE : 0xFF;
                b = main_sword ? 0x88 : 0x88;
            }

            int lw = main_sword ? 3 : (sc > 1.2f ? 2 : 1);
            fb.line(static_cast<int>(hx), static_cast<int>(hy),
                    static_cast<int>(tx), static_cast<int>(ty), r, g, b, a, lw);

            // 剑尖光晕（原型 aura：加色金色，闪烁）
            float blink = std::sin(m_time * 20.0f + i * 0.7f);
            bool active = (mode == formation_mode::SHIELD)
                              ? (std::sin(m_time * 30.0f + i * 0.5f) > 0.0f)
                              : (blink > 0.3f);
            if (active || main_sword) {
                int gr = main_sword ? 10 : (sc > 1.2f ? 4 : 2);
                uint8_t ga = static_cast<uint8_t>(active ? 150 : 90);
                fb.disc_add(static_cast<int>(tx), static_cast<int>(ty), gr, 0xFF, 0xDD, 0x44, ga);
            }
            // 剑尖亮点
            fb.add(static_cast<int>(tx), static_cast<int>(ty), 0xCC, 0xFF, 0xEE, a);
        }
    }

    // ---- 天雷：大庚模式下近邻飞剑间的随机电弧 ----
    void draw_lightning(ui::sw_framebuffer& fb, formation_mode mode, bool tracking) {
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
            fb.line_add(static_cast<int>(ax), static_cast<int>(ay),
                        static_cast<int>(bx), static_cast<int>(by), 0xFF, 0xDD, 0x44, a8);
        }
    }

    // ---- 法阵：大庚模式下主剑上方的旋转符文环 ----
    void draw_magic_circle(ui::sw_framebuffer& fb) {
        if (m_circle_opacity < 0.02f) return;
        vec3 cpos = m_center + vec3{0, 15.0f, 0};
        float sx, sy, d;
        if (!m_cam.project(cpos, sx, sy, d)) return;

        float f = m_cam.proj_f();
        float k = f / std::max(d, 1.0f) * fb.height() * 0.5f;
        uint8_t a = static_cast<uint8_t>(200 * m_circle_opacity);
        float rot = m_time * 0.1f;

        // 双环（原型 ring1/ring2）
        fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(20.0f * k),
                0xFF, 0xE6, 0x66, a);
        fb.ring(static_cast<int>(sx), static_cast<int>(sy), static_cast<int>(17.0f * k),
                0xFF, 0xE6, 0x66, a);
        // 旋转符文点（原型 runes：sin(angle*10+time)）
        for (int t = 0; t < 10; ++t) {
            float ang = rot + t * (2.0f * kPi / 10.0f);
            float rune = std::sin(ang * 10.0f + m_time) * 0.5f + 0.5f;
            if (rune < 0.5f) continue;
            float rr = 18.5f * k;
            fb.disc_add(static_cast<int>(sx + std::cos(ang) * rr),
                        static_cast<int>(sy + std::sin(ang) * rr * 0.35f),
                        3, 0xFF, 0xE6, 0x66, static_cast<uint8_t>(a * rune));
        }
    }

    // ---- HUD：状态指示 + 底部标题（对应 StatusIndicator / UI）----
    // 坐标改用 content（画布区域，标题栏之下），与原 bounds_+titlebar 偏移等价
    void draw_hud(ui::ui_renderer* rd, const ui::rect& content,
                  formation_mode mode, bool tracking) {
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
        rd->draw_text(status, ui::point(content.x + 14, content.y + 10), font, c);

        // 底部标题与操作提示
        rd->draw_text("青竹蜂云剑", ui::point(content.x + content.width / 2 - 78,
                                              content.get_bottom() - 56), font_big,
                      ui::color::from_hex(0x00FF88));
        rd->draw_text(mode_hint(mode), ui::point(content.x + content.width / 2 - 78,
                                                 content.get_bottom() - 26), font,
                      ui::color::from_hex(0xCCCCCC));
        rd->draw_text("左键·护盾  右键·大庚  中键·游龙  松开·莲花  滚轮·缩放  ESC·退出",
                      ui::point(content.x + 14, content.y + 34), font,
                      ui::color::from_hex(0x88AACC));
    }

    // ---- 右下角剑数滑块 ----
    void draw_slider(ui::ui_renderer* rd, const ui::rect& /*content*/) {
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

    // ---- 左下角炫彩剑阵按钮 ----
    void draw_rainbow_button(ui::ui_renderer* rd, const ui::rect& /*content*/) {
        if (!rd) return;
        auto* font = ui::font_manager::instance().get_font("default", 14);
        ui::rect r = rainbow_button_rect();
        // 按钮背景：开启时用彩虹渐变暗示，关闭时暗色
        uint32_t bg = m_rainbow_mode ? 0x442288 : 0x1A1A2E;
        uint32_t border = m_rainbow_mode ? 0xFF44FF : 0x444466;
        rd->draw_rect(ui::rect(r.x - 1, r.y - 1, r.width + 2, r.height + 2),
                      ui::color::from_rgba(0, 0, 0, 140), ui::color::from_hex(border), 1);
        rd->draw_rect(r, ui::color::from_hex(bg));
        // 文字
        uint32_t text_color = m_rainbow_mode ? 0xFFFFFF : 0x8888AA;
        rd->draw_text("炫彩剑阵", ui::point(r.x + 14, r.y + 8), font,
                      ui::color::from_hex(text_color));
        // 开启时在按钮右侧画一个小彩虹点
        if (m_rainbow_mode) {
            uint8_t rr, gg, bb;
            rainbow_hue_to_rgb(std::fmod(m_time * 3.0f, 1.0f), rr, gg, bb);
            rd->draw_circle(ui::point(r.x + r.width - 14, r.y + r.height / 2), 5,
                            ui::color::from_rgba(rr, gg, bb, 255));
        }
    }

    // ---- 左下角调色盘按钮 ----
    void draw_color_picker_button(ui::ui_renderer* rd, const ui::rect& /*content*/) {
        if (!rd) return;
        auto* font = ui::font_manager::instance().get_font("default", 14);
        ui::rect r = picker_button_rect();
        // 按钮背景：展开时高亮，关闭时暗色
        uint32_t bg = m_picker_open ? 0x224488 : 0x1A1A2E;
        uint32_t border = m_picker_open ? 0x44AAFF : 0x444466;
        rd->draw_rect(ui::rect(r.x - 1, r.y - 1, r.width + 2, r.height + 2),
                      ui::color::from_rgba(0, 0, 0, 140), ui::color::from_hex(border), 1);
        rd->draw_rect(r, ui::color::from_hex(bg));
        // 文字
        uint32_t text_color = m_picker_open ? 0xFFFFFF : 0x8888AA;
        rd->draw_text("调色盘", ui::point(r.x + 14, r.y + 8), font,
                      ui::color::from_hex(text_color));
        // 按钮右侧显示当前选择的颜色小圆点
        uint8_t cr, cg, cb;
        get_custom_color(cr, cg, cb);
        rd->draw_circle(ui::point(r.x + r.width - 14, r.y + r.height / 2), 5,
                        ui::color::from_rgba(cr, cg, cb, 255));
    }

    // ---- 调色盘面板：色相环 + SV 方块 ----
    void draw_color_picker_panel(ui::ui_renderer* rd, const ui::rect& /*content*/) {
        if (!rd) return;
        auto* font = ui::font_manager::instance().get_font("default", 12);

        // 面板背景
        ui::rect panel = picker_panel_rect();
        rd->draw_rect(ui::rect(panel.x - 2, panel.y - 2, panel.width + 4, panel.height + 4),
                      ui::color::from_rgba(10, 15, 30, 230),
                      ui::color::from_hex(0x334466), 1);

        // ---- 1. 绘制色相环 ----
        ui::point hc = hue_ring_center();
        int cx = hc.x, cy = hc.y;
        int outer_r = static_cast<int>(kHueRingOuter);
        int inner_r = static_cast<int>(kHueRingInner);

        // 用扇形填充色相环（每度一个扇形）
        for (int deg = 0; deg < 360; ++deg) {
            float h = deg / 360.0f;
            uint8_t hr, hg, hb;
            hsv_to_rgb(h, 1.0f, 1.0f, hr, hg, hb);
            // 用线段近似扇形环
            float rad = deg * kPi / 180.0f;
            float rad_next = (deg + 1) * kPi / 180.0f;
            int x1 = cx + static_cast<int>(std::cos(rad) * inner_r);
            int y1 = cy + static_cast<int>(std::sin(rad) * inner_r);
            int x2 = cx + static_cast<int>(std::cos(rad) * outer_r);
            int y2 = cy + static_cast<int>(std::sin(rad) * outer_r);
            int x3 = cx + static_cast<int>(std::cos(rad_next) * outer_r);
            int y3 = cy + static_cast<int>(std::sin(rad_next) * outer_r);
            int x4 = cx + static_cast<int>(std::cos(rad_next) * inner_r);
            int y4 = cy + static_cast<int>(std::sin(rad_next) * inner_r);
            // 用 fill_rect 模拟扇形（简化：用粗线）
            rd->draw_line(ui::point(x1, y1), ui::point(x2, y2),
                          ui::color::from_rgba(hr, hg, hb, 255), 2);
            rd->draw_line(ui::point(x2, y2), ui::point(x3, y3),
                          ui::color::from_rgba(hr, hg, hb, 255), 2);
            rd->draw_line(ui::point(x3, y3), ui::point(x4, y4),
                          ui::color::from_rgba(hr, hg, hb, 255), 2);
            rd->draw_line(ui::point(x4, y4), ui::point(x1, y1),
                          ui::color::from_rgba(hr, hg, hb, 255), 2);
        }

        // 色相环指示器：当前色相位置的小圆圈
        {
            float rad = m_hue * 2.0f * kPi;
            // 与色相环绘制保持一致：y 向下为正
            int ix = cx + static_cast<int>(std::cos(rad) * (kHueRingInner + kHueRingOuter) * 0.5f);
            int iy = cy + static_cast<int>(std::sin(rad) * (kHueRingInner + kHueRingOuter) * 0.5f);
            uint8_t hr, hg, hb;
            hsv_to_rgb(m_hue, 1.0f, 1.0f, hr, hg, hb);
            rd->draw_circle(ui::point(ix, iy), 6,
                            ui::color::from_rgba(hr, hg, hb, 255),
                            ui::color::from_hex(0xFFFFFF));
        }

        // ---- 2. 绘制 SV 方块 ----
        ui::point so = sv_square_origin();
        int sv_size = static_cast<int>(kSVSquareSize);

        // 背景：当前色相的纯色（饱和度=1，明度=1）
        {
            uint8_t br, bg, bb;
            hsv_to_rgb(m_hue, 1.0f, 1.0f, br, bg, bb);
            rd->draw_rect(ui::rect(so.x, so.y, sv_size, sv_size),
                          ui::color::from_rgba(br, bg, bb, 255));
        }

        // 叠加白色→透明渐变（从左到右：白→纯色）
        for (int x = 0; x < sv_size; ++x) {
            float t = static_cast<float>(x) / sv_size;
            uint8_t a = static_cast<uint8_t>(255 * (1.0f - t));
            rd->draw_line(
                ui::point(so.x + x, so.y),
                ui::point(so.x + x, so.y + sv_size),
                ui::color::from_rgba(255, 255, 255, a));
        }

        // 叠加黑色→透明渐变（从下到上：黑→纯色）
        for (int y = 0; y < sv_size; ++y) {
            float t = static_cast<float>(y) / sv_size;
            uint8_t a = static_cast<uint8_t>(255 * t);  // 底部黑色，顶部透明
            rd->draw_line(
                ui::point(so.x, so.y + y),
                ui::point(so.x + sv_size, so.y + y),
                ui::color::from_rgba(0, 0, 0, a));
        }

        // SV 指示器：当前饱和度/明度位置的小圆圈
        {
            int sx = so.x + static_cast<int>(m_saturation * sv_size);
            int sy = so.y + static_cast<int>((1.0f - m_value) * sv_size);
            uint8_t sr, sg, sb;
            get_custom_color(sr, sg, sb);
            rd->draw_circle(ui::point(sx, sy), 5,
                            ui::color::from_rgba(sr, sg, sb, 255),
                            ui::color::from_hex(0xFFFFFF));
        }

        // ---- 3. 预览与标签 ----
        // 当前颜色预览块
        {
            uint8_t pr, pg, pb;
            get_custom_color(pr, pg, pb);
            rd->draw_rect(ui::rect(so.x, so.y + sv_size + 8, sv_size, 16),
                          ui::color::from_rgba(pr, pg, pb, 255),
                          ui::color::from_hex(0x444466), 1);
        }
        // "当前颜色" 标签
        rd->draw_text("当前颜色", ui::point(so.x, so.y + sv_size + 28), font,
                      ui::color::from_hex(0x8888AA));
    }

    // ===== 状态 =====
    // framebuffer 与纹理由内置 canvas（模式 B）持有，painter 只做纯绘制；
    // content 即动画视口（窗口减标题栏），挂载时注入、resize 回调持续同步
    ui::rect m_content{0, 0, 0, 0};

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
    bool m_rainbow_mode = false;  // 炫彩剑阵模式

    // ===== 调色盘状态 =====
    bool m_picker_open = false;        // 调色盘面板是否展开
    bool m_drag_hue_ring = false;      // 正在拖动色相环
    bool m_drag_sv_square = false;     // 正在拖动饱和度/明度方块
    float m_hue = 0.33f;              // 当前色相 (0~1)，默认绿色
    float m_saturation = 1.0f;        // 当前饱和度 (0~1)
    float m_value = 1.0f;             // 当前明度 (0~1)
    bool m_use_custom_color = false;  // 是否使用自定义颜色
    bool m_has_custom_color = false;  // 用户是否曾选择过自定义颜色
};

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

    // ============================================================================
    // 挂载内置 canvas 控件（重构：不再继承 control_base / 不再占用
    // control_type::custom 槽位，动画逻辑迁入 sword_painter）
    // ============================================================================

    // 注册内置控件工厂（含 canvas；std::call_once 语义，重复调用安全）
    control::ensure_builtin_controls();

    // 画布逻辑类：物理/动画状态与绘制逻辑都在这里，控件层只负责托管回调
    sword_painter painter;
    ui::rect viewport(0, titlebar_h, spec.width, std::max(1, spec.height - titlebar_h));
    painter.set_content(viewport);   // 首帧 update 之前就拿到正确视口

    // ---- 动画层：canvas 模式 B（软件帧缓冲），framebuffer/纹理生命周期由 canvas 托管 ----
    auto model_canvas = std::make_unique<control::model>();
    model_canvas->load(control_type::canvas);
    auto* cv = model_canvas->get<ui::control::canvas>();
    if (!cv) {
        SDL_Log("canvas 控件创建失败");
        wm.shutdown_all();
        return 1;
    }
    cv->set_device(ctx.adapter()->get_ui_context()->get_device());   // 模式 B 建纹理用
    cv->enable_software_buffer();
    cv->set_software_paint([&painter](ui::sw_framebuffer& fb, const ui::rect& r, float dt) {
        painter.render(fb, r, dt);   // 每帧：CPU 写 framebuffer，canvas 负责上传上屏
    });
    // content 变化（窗口 resize）→ 同步给 painter 的相机视口
    cv->set_on_resize([&painter](ui::control::canvas*, const ui::rect&, const ui::rect& now) {
        painter.set_content(now);
    });

    // ---- HUD 层：第二个 canvas 走模式 A（renderer 直通画文字/滑块，透明不遮挡）----
    // 文字需 TTF 渲染、无法进 framebuffer，与动画层分属两个 canvas（software/renderer 两模式互斥）
    auto model_hud = std::make_unique<control::model>();
    model_hud->load(control_type::canvas);
    auto* cv_hud = model_hud->get<ui::control::canvas>();
    if (!cv_hud) {
        SDL_Log("HUD canvas 控件创建失败");
        wm.shutdown_all();
        return 1;
    }
    cv_hud->set_paint([&painter](ui::ui_renderer* rd, const ui::rect& r, float /*dt*/) {
        painter.render_overlay(rd, r);
    });

    // 挂载：所有权交 scene（与原 add_control_model_ptr 方式一致）；
    // HUD 层后挂 → 渲染顺序在动画层之上
    cv->set_bounds(viewport);
    cv_hud->set_bounds(viewport);
    sc.add_control_model_ptr(std::move(model_canvas));
    sc.add_control_model_ptr(std::move(model_hud));

    // 窗口 resize 跟随：画布视口 = 标题栏之下可用区域
    // （等价原来的 fill 拉伸 + painter 内部 titlebar 偏移，行为不变）
    sc.add_declarative_relayout(&painter, [cv, cv_hud, titlebar_h](int w, int h) {
        ui::rect vr(0, titlebar_h, w, std::max(1, h - titlebar_h));
        if (cv) cv->set_bounds(vr);
        if (cv_hud) cv_hud->set_bounds(vr);
    });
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
                        painter.on_mouse(m->x, m->y, inside);
                    }
                    return false;
                }
                case ui_event_type::mouse_button_down:
                case ui_event_type::mouse_button_up: {
                    auto* m = e.mouse();
                    if (m) painter.on_button(m->button, e.type == ui_event_type::mouse_button_down,
                                             m->x, m->y);
                    return false;
                }
                case ui_event_type::mouse_wheel: {
                    auto* m = e.mouse();
                    if (m) painter.on_wheel(m->wheel_y);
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
        painter.update(dt);   // 剑阵物理/动画推进（原由 scene 驱动控件 update，现挂主循环，驱动节奏不变）
        wm.render_all();
        SDL_Delay(1);
    }

    wm.shutdown_all();
    return 0;
}
