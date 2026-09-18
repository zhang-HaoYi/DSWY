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
//        - 右下角原生 slider 控件  → 实时增减剑数（50~1200）
//   3. 性能架构：SoA 连续存储 + 无状态 system 管线 + 软件 framebuffer，
//      每帧仅一次纹理上传 + 一次 draw_texture，避免逐件即时绘制。
//      画面托管于内置 canvas 控件（模式 B 软件帧缓冲），动画/物理逻辑在
//      sword_painter 类（不再继承 control_base、不占用 custom 槽位）。
//   4. UI 架构（原生控件重做）：HUD 全部改用库原生控件——label（状态/标题/
//      提示/剑数）、button（炫彩/调色盘开关）、slider（剑数）、color_picker
//      （色相环+SV 选色，已下沉为原生控件），不再手绘 overlay 层。
//   5. 鱼群分离：均匀空间哈希网格做 O(n) 多邻居分离（替代原型「只比前一柄」），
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
#include <atomic>
#include <memory>
#include <map>
#include <mutex>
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
#include "UI/Window/control/model/color_picker.h"
#include "UI/Window/control/model/image_popup.h"
#include "CV/camera/rgb_camera.h"   // cv 模块 rgb 相机组件（摄像头预览）
#include "CV/algo/orb.h"            // ORB 特征检测
#include <opencv2/imgproc.hpp>      // cv::drawKeypoints
#include "thread/pool.hpp"                // 相机采集线程依赖线程池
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
// 一·五、手势规则检索引擎（ORB 关键点分布 → 手势模糊匹配 → 剑阵模式）
// ============================================================================
namespace {

/// 手势规则：名称 / 描述 / 对应剑阵模式 + 特征区间（模糊匹配用）。
/// 对齐大庚剑阵原型的手势表：
///   握拳→SHIELD 护盾护体；摇滚→DAGENG 大庚剑阵；
///   枪指/剑指→DRAGON 游龙随行；张掌→LOTUS 莲花现世
struct gesture_rule {
    const char* name;               // 手势名称（中文，状态打印用）
    const char* name_en;            // 手势名称（英文，预览标注用，cv::putText 不支持中文）
    const char* effect;             // 对应剑阵效果描述
    formation_mode mode;            // 对应剑阵模式
    int   fingers_lo, fingers_hi;   // 指簇数量区间（手部上半区分桶统计）
    float spread_lo, spread_hi;     // 指簇横向散布 0~1（摇滚 = 两簇远隔，枪指 = 两簇相邻）
    float compact_lo, compact_hi;   // 关键点紧凑度 0~1（握拳时全部聚在掌心，值高）
};

/// 手势匹配结果（cx/cy 为手部质心的像素坐标，由调用方归一化后映射到画布）
struct gesture_result {
    bool matched = false;
    const char* name = "";          // 手势名（中文）
    const char* name_en = "";       // 手势名（英文，预览标注用）
    const char* effect = "";
    formation_mode mode = formation_mode::LOTUS;
    float score = 0.0f;
    cv::Rect box;                   // 手部包围框（像素，预览标注用）
    float cx = 0.0f, cy = 0.0f;     // 手部质心（像素）
};

/// 模糊隶属度：v 落在 [lo,hi] 内为 1，越界按 fall 线性衰减到 0
inline float fuzzy_band(float v, float lo, float hi, float fall) {
    if (v >= lo && v <= hi) return 1.0f;
    float d = v < lo ? lo - v : v - hi;
    return std::max(0.0f, 1.0f - d / fall);
}

/// 规则检索引擎。ORB 特征点存在大量背景噪声，处理顺序：
///   1) 响应值过滤（仅保留强特征点，剔除背景残余）；
///   2) 粗网格密度聚类圈出手部区域（手部特征点远密于背景残余）；
///   3) 种子邻域收集手部点集，提取指簇数 / 散布 / 紧凑度特征；
///   4) 对规则表做模糊打分，取最高分且过阈值者；
///   5) 滞回：连续多帧一致才提交，短时丢失保持上次结果（消除抖动）。
struct gesture_rule_engine {
    std::vector<gesture_rule> rules = {
        {"握拳",  "Fist",  "剑盾护体", formation_mode::SHIELD, 0, 1, 0.00f, 0.30f, 0.70f, 1.01f},
        {"摇滚",  "Rock",  "大庚剑阵", formation_mode::DAGENG, 2, 2, 0.55f, 1.01f, 0.00f, 0.65f},
        {"枪/指", "Gun",   "游龙随行", formation_mode::DRAGON, 1, 2, 0.00f, 0.45f, 0.00f, 0.65f},
        {"剑指",  "Sword", "游龙随行", formation_mode::DRAGON, 1, 2, 0.00f, 0.45f, 0.00f, 0.65f},
        {"张掌",  "Palm",  "莲花现世", formation_mode::LOTUS,  4, 6, 0.30f, 1.01f, 0.00f, 0.65f},
    };

    // 滞回状态：连续 stable_need 帧同一手势才提交；连续 miss_need 帧无匹配才清除
    static constexpr int stable_need = 5;
    static constexpr int miss_need   = 20;
    const gesture_rule* pending = nullptr;    // 候选手势（待稳定）
    const gesture_rule* committed = nullptr;  // 已提交手势（丢失时短暂保持）
    int stable_cnt = 0;
    int miss_cnt = 0;
    cv::Rect last_box;                        // 最近一次提交的手部框/质心（丢失保持期复用）
    float last_cx = 0.0f, last_cy = 0.0f;

    gesture_result match(const std::vector<cv::KeyPoint>& kps) {
        gesture_result res;
        if (kps.size() < 12) { miss(); return hold(res); }

        // 1) 背景噪声抑制：仅保留响应值不低于中位数 0.8 倍的强特征点
        std::vector<float> resp;
        resp.reserve(kps.size());
        for (auto& k : kps) resp.push_back(k.response);
        auto mid = resp.begin() + static_cast<std::ptrdiff_t>(resp.size() / 2);
        std::nth_element(resp.begin(), mid, resp.end());
        float thr = *mid * 0.8f;
        std::vector<cv::KeyPoint> strong;
        strong.reserve(kps.size());
        for (auto& k : kps)
            if (k.response >= thr) strong.push_back(k);
        if (strong.size() < 10) { miss(); return hold(res); }

        // 2) 粗网格密度聚类：取最密格子做手掌种子（模糊匹配 —— 不要求精确位置）
        cv::Point2f mn(1e9f, 1e9f), mx(-1e9f, -1e9f);
        for (auto& k : strong) {
            mn.x = std::min(mn.x, k.pt.x); mn.y = std::min(mn.y, k.pt.y);
            mx.x = std::max(mx.x, k.pt.x); mx.y = std::max(mx.y, k.pt.y);
        }
        float cell = std::max(24.0f, std::max(mx.x - mn.x, mx.y - mn.y) / 10.0f);
        std::map<std::pair<int, int>, std::vector<const cv::KeyPoint*>> grid;
        for (auto& k : strong)
            grid[{int(k.pt.x / cell), int(k.pt.y / cell)}].push_back(&k);
        size_t best_n = 0;
        cv::Point2f seed(0, 0);
        for (auto& kv : grid) {
            if (kv.second.size() > best_n) {
                best_n = kv.second.size();
                cv::Point2f s(0, 0);
                for (auto* p : kv.second) s += p->pt;
                seed = s * (1.0f / static_cast<float>(kv.second.size()));
            }
        }

        // 3) 种子邻域（半径 1.6*cell）→ 手部点集；远处稀疏点视为背景残余丢弃
        float R = cell * 1.6f, R2 = R * R;
        std::vector<cv::Point2f> hp;
        hp.reserve(strong.size());
        for (auto& k : strong)
            if ((k.pt - seed).dot(k.pt - seed) <= R2) hp.push_back(k.pt);
        if (hp.size() < 8) { miss(); return hold(res); }

        // 4) 手部包围框、质心、紧凑度（掌心 0.6 内框占比：握拳高、张掌低）
        cv::Point2f bmn(1e9f, 1e9f), bmx(-1e9f, -1e9f), cen(0, 0);
        for (auto& p : hp) {
            bmn.x = std::min(bmn.x, p.x); bmn.y = std::min(bmn.y, p.y);
            bmx.x = std::max(bmx.x, p.x); bmx.y = std::max(bmx.y, p.y);
            cen += p;
        }
        cen *= 1.0f / static_cast<float>(hp.size());
        float bw = std::max(1.0f, bmx.x - bmn.x), bh = std::max(1.0f, bmx.y - bmn.y);
        int inner = 0;
        for (auto& p : hp)
            if (std::fabs(p.x - cen.x) <= bw * 0.3f && std::fabs(p.y - cen.y) <= bh * 0.3f) ++inner;
        float compact = static_cast<float>(inner) / static_cast<float>(hp.size());

        // 5) 指簇特征：手部上半区（指尖区域）按横向 8 桶统计有效簇数与散布
        constexpr int kBins = 8;
        int bins[kBins] = {0};
        float split_y = bmn.y + bh * 0.45f;
        for (auto& p : hp) {
            if (p.y > split_y) continue;
            int b = std::clamp(int((p.x - bmn.x) / bw * kBins), 0, kBins - 1);
            ++bins[b];
        }
        int bin_thr = std::max(2, int(hp.size() * 0.10f));
        int fingers = 0, first = -1, last = -1;
        for (int b = 0; b < kBins; ++b) {
            if (bins[b] >= bin_thr) {
                ++fingers;
                if (first < 0) first = b;
                last = b;
            }
        }
        float spread = fingers > 0
            ? static_cast<float>(last - first + 1) / kBins : 0.0f;

        // 6) 规则检索：模糊打分，取最高分（指簇 50% + 散布 25% + 紧凑度 25%）
        const gesture_rule* br = nullptr;
        float best_s = 0.0f;
        for (auto& r : rules) {
            float s = fuzzy_band(float(fingers), float(r.fingers_lo), float(r.fingers_hi), 1.0f) * 0.5f
                    + fuzzy_band(spread, r.spread_lo, r.spread_hi, 0.3f) * 0.25f
                    + fuzzy_band(compact, r.compact_lo, r.compact_hi, 0.3f) * 0.25f;
            if (s > best_s) { best_s = s; br = &r; }
        }
        if (!br || best_s < 0.55f) { miss(); return hold(res); }

        // 7) 滞回判定：连续 stable_need 帧一致才提交，消除单帧误识别
        if (pending == br) {
            if (stable_cnt < 1000) ++stable_cnt;
        } else {
            pending = br;
            stable_cnt = 1;
        }
        miss_cnt = 0;
        if (stable_cnt >= stable_need) committed = br;
        if (committed != br) return res;   // 尚未稳定，不判定（box 留空不标注）

        res.matched = true;
        res.name = br->name;
        res.name_en = br->name_en;
        res.effect = br->effect;
        res.mode = br->mode;
        res.score = best_s;
        res.box = cv::Rect(int(bmn.x), int(bmn.y), int(bw), int(bh));
        res.cx = cen.x;
        res.cy = cen.y;
        last_box = res.box; last_cx = cen.x; last_cy = cen.y;
        return res;
    }

    /// 无匹配时的滞回保持：短时丢失沿用上次提交结果，超过 miss_need 帧才清除
    gesture_result hold(gesture_result res) {
        if (committed && miss_cnt <= miss_need) {
            res.matched = true;
            res.name = committed->name;
            res.name_en = committed->name_en;
            res.effect = committed->effect;
            res.mode = committed->mode;
            res.box = last_box;
            res.cx = last_cx;
            res.cy = last_cy;
        }
        return res;
    }
    void miss() { ++miss_cnt; if (miss_cnt > miss_need) { pending = nullptr; committed = nullptr; stable_cnt = 0; } }

    /// 预览标注：手部包围框 + 英文手势名（cv::putText 不支持中文）
    static void annotate(cv::Mat& img, const gesture_result& g) {
        if (g.box.area() <= 0) return;
        cv::rectangle(img, g.box, g.matched ? cv::Scalar(0, 255, 255) : cv::Scalar(0, 160, 255), 2);
        std::string tag = std::string(g.name_en) + (g.matched ? " : " : " ? ");
        if (g.matched) tag += std::to_string(int(g.score * 100));
        cv::putText(img, tag, cv::Point(g.box.x, std::max(14, g.box.y - 6)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.55,
                    g.matched ? cv::Scalar(0, 255, 255) : cv::Scalar(0, 160, 255), 1);
    }
};

} // namespace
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
//   * update(dt)              —— 主循环每帧调用（原控件 update 语义）
//   * render(fb, content, dt) —— canvas 模式 B 软件帧缓冲回调
//                                （纹理创建/上传/上屏/scissor 均由 canvas 负责）
// HUD（状态文字/按钮/滑块/调色盘）不再由本类绘制，全部改用库原生控件
// （label/button/slider/color_picker），由 main 挂载到 scene 并联动回调。
class sword_painter {
public:
    /// 由 main 注入 content（画布区域 = 窗口减标题栏）：
    /// 挂载时设初始值，窗口 resize 时经 canvas::set_on_resize 持续同步
    void set_content(const ui::rect& r) { m_content = r; }

    // ===== 事件：由 window_manager 全局监听器转发，避免依赖控件命中测试 =====
    // UI 点击抑制：main 注入谓词（指针是否落在原生控件上），落在控件上的
    // 左键按下不再触发护盾阵（原手绘 UI 的「吞事件」逻辑等价物）
    void set_ui_hit_test(std::function<bool(int, int)> fn) { m_ui_hit_test = std::move(fn); }

    void on_mouse(int x, int y, bool inside) {
        m_mouse_x = x; m_mouse_y = y; m_mouse_inside = inside;
    }
    void on_button(int btn, bool down, int x, int y) {
        if (btn == 1) {
            // 左键落在原生控件（滑块/按钮/调色盘）上 → 不触发护盾
            if (down && m_ui_hit_test && m_ui_hit_test(x, y)) return;
            m_left = down;
        } else if (btn == 2) m_middle = down;
        else if (btn == 3) m_right = down;
    }
    void on_wheel(int wy) { m_formation_scale = clampf(m_formation_scale * (wy > 0 ? 1.1f : 0.9f), 0.4f, 3.0f); }

    // ===== 供原生控件回调的公共接口 =====
    formation_mode current_mode() const {
        if (m_gesture_active) return m_gesture_mode;   // 手势挂载时优先于鼠标
        if (m_right) return formation_mode::DAGENG;
        if (m_left)  return formation_mode::SHIELD;
        if (m_middle) return formation_mode::DRAGON;
        return formation_mode::LOTUS;
    }
    bool is_tracking() const { return m_gesture_active || m_mouse_inside; }

    // ===== 手势识别挂载态（规则检索引擎驱动，优先级高于鼠标）=====
    void set_gesture_active(bool on) { m_gesture_active = on; }
    bool gesture_active() const { return m_gesture_active; }
    /// 手势对应剑阵模式（规则检索引擎每帧写入）
    void set_gesture_mode(formation_mode m) { m_gesture_mode = m; }
    /// 手部质心 → 画布指针位置（等价鼠标窗口坐标，由 main 归一化映射后写入）
    void on_gesture_target(int x, int y) { m_gesture_x = x; m_gesture_y = y; }

    /// 剑数滑块（原生 slider on_change）→ 目标剑数
    void set_sword_target(int n) { m_sword_target = clampf(static_cast<float>(n), 50, 1200); }
    int sword_target() const { return m_sword_target; }

    /// 炫彩按钮（原生 button on_click）→ 彩虹灯效开关
    void set_rainbow(bool on) {
        m_rainbow_mode = on;
        if (on) m_use_custom_color = false;
        else if (m_has_custom_color) m_use_custom_color = true;  // 恢复曾选的自定义色
    }
    bool rainbow() const { return m_rainbow_mode; }

    /// 调色盘（原生 color_picker on_change）→ 自定义剑色
    void set_custom_color(float h, float s, float v) {
        m_hue = h; m_saturation = s; m_value = v;
        m_use_custom_color = true;
        m_has_custom_color = true;
    }

    // HSV → RGB 转换（与 color_picker 控件内实现一致，复用其静态工具）
    void hsv_to_rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b) const {
        ui::control::color_picker::hsv_to_rgb(h, s, v, r, g, b);
    }

    // 获取当前自定义颜色的 RGB
    void get_custom_color(uint8_t& r, uint8_t& g, uint8_t& b) const {
        hsv_to_rgb(m_hue, m_saturation, m_value, r, g, b);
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
        bool tracking = m_gesture_active || m_mouse_inside;

        // ---- 目标中心：指针（手势质心优先，其次鼠标）unproject 到 z=0 平面 ----
        if (tracking) {
            int px = m_gesture_active ? m_gesture_x : m_mouse_x;
            int py = m_gesture_active ? m_gesture_y : m_mouse_y;
            float lx = static_cast<float>(px - m_content.x);
            float ly = static_cast<float>(py - m_content.y);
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
        bool tracking = m_gesture_active || m_mouse_inside;

        draw_stars(fb);
        draw_spirits(fb);
        if (mode == formation_mode::SHIELD && tracking) draw_shield_orb(fb);
        if (mode == formation_mode::DAGENG && tracking) draw_magic_circle(fb);
        draw_swords(fb, mode);
        if (mode == formation_mode::DAGENG) draw_lightning(fb, mode, tracking);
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

    int m_sword_target = 500;         // 剑数目标（原生 slider on_change 写入）

    int m_mouse_x = 0, m_mouse_y = 0;
    bool m_mouse_inside = false;

    // 手势识别挂载态（规则检索引擎驱动；挂载时优先于鼠标输入）
    bool m_gesture_active = false;
    formation_mode m_gesture_mode = formation_mode::LOTUS;
    int m_gesture_x = 0, m_gesture_y = 0;
    bool m_left = false, m_middle = false, m_right = false;
    bool m_rainbow_mode = false;  // 炫彩剑阵模式

    // ===== 调色盘状态（原生 color_picker on_change 写入）=====
    float m_hue = 0.33f;              // 当前色相 (0~1)，默认绿色
    float m_saturation = 1.0f;        // 当前饱和度 (0~1)
    float m_value = 1.0f;             // 当前明度 (0~1)
    bool m_use_custom_color = false;  // 是否使用自定义颜色
    bool m_has_custom_color = false;  // 用户是否曾选择过自定义颜色

    // UI 命中谓词：main 注入（指针是否落在原生控件上），用于左键点击抑制
    std::function<bool(int, int)> m_ui_hit_test;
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

    // 挂载动画 canvas：所有权交 scene。
    // 注意：scene 按挂载顺序渲染（后挂载在上层），动画 canvas 必须先挂，
    // 其后的 HUD 原生控件才能绘制在画布之上
    cv->set_bounds(viewport);
    sc.add_control_model_ptr(std::move(model_canvas));

    // ---- HUD 层：库原生控件（label/button/slider/color_picker）----
    // 后挂载于动画 canvas → 渲染顺序在其上；不再手绘 overlay
    control::label* status_label = sc.add_control_model<control::label>();   // 左上状态（每帧刷新）
    control::label* hint_label   = sc.add_control_model<control::label>();   // 左上操作提示
    control::label* title_label  = sc.add_control_model<control::label>();   // 底部标题
    control::label* mode_label   = sc.add_control_model<control::label>();   // 底部阵型提示（每帧刷新）
    control::label* count_label  = sc.add_control_model<control::label>();   // 剑数数值（滑块联动）
    control::slider* sword_slider = sc.add_control_model<control::slider>();   // 剑数滑块
    control::button* rainbow_btn  = sc.add_control_model<control::button>();   // 炫彩开关
    control::button* picker_btn   = sc.add_control_model<control::button>();   // 调色盘开关
    control::color_picker* picker = sc.add_control_model<control::color_picker>(); // 选色面板

    status_label->set_font_size(16);
    status_label->set_color(color::from_hex(0xFF6666));
    hint_label->set_text("左键·护盾  右键·大庚  中键·游龙  松开·莲花  滚轮·缩放  ESC·退出");
    hint_label->set_font_size(14);
    hint_label->set_color(color::from_hex(0x88AACC));
    title_label->set_text("青竹蜂云剑");
    title_label->set_font_size(26);
    title_label->set_color(color::from_hex(0x00FF88));
    mode_label->set_font_size(14);
    mode_label->set_color(color::from_hex(0xCCCCCC));
    count_label->set_text("剑数: 500");
    count_label->set_font_size(14);
    count_label->set_color(color::from_hex(0xAADDCC));

    // HUD 文字可读性：阴影描边 + 半透明文本（text_color 支持 alpha 混合，
    // a>0 即按 alpha 与动画底层混合；bg_color 默认 transparent 不遮挡动画）
    status_label->set_shadow_color(color::from_rgba(0, 0, 0, 180));
    status_label->set_shadow_offset(1, 1);
    hint_label->set_color(color::from_rgba(0x88, 0xAA, 0xCC, 210));
    hint_label->set_shadow_color(color::from_rgba(0, 0, 0, 160));
    hint_label->set_shadow_offset(1, 1);
    title_label->set_shadow_color(color::from_rgba(0, 40, 20, 200));
    title_label->set_shadow_offset(2, 2);
    mode_label->set_color(color::from_rgba(0xCC, 0xCC, 0xCC, 220));
    mode_label->set_shadow_color(color::from_rgba(0, 0, 0, 160));
    mode_label->set_shadow_offset(1, 1);
    count_label->set_shadow_color(color::from_rgba(0, 0, 0, 160));
    count_label->set_shadow_offset(1, 1);

    // 剑数滑块：范围 50~1200，拖动实时改写 painter 目标剑数并刷新数值标签
    sword_slider->set_range(50, 1200);
    sword_slider->set_value(painter.sword_target());
    {
        auto& st = sword_slider->get_style();
        st.track_color  = color::from_hex(0x334455);
        st.active_color = color::from_hex(0x00FF88);
        st.thumb_color  = color::from_hex(0xFFDD44);
        st.thumb_border = color::from_hex(0x222222);
        st.track_height = 6;
        st.thumb_radius = 7;
        st.thumb_hover_scale = 9;
    }
    sword_slider->on_change([&painter, count_label](int v) {
        painter.set_sword_target(v);
        count_label->set_text("剑数: " + std::to_string(v));
    });

    // 炫彩开关：点击切换彩虹灯效，按钮配色随状态变化
    rainbow_btn->set_text("炫彩剑阵");
    rainbow_btn->set_font_size(14);
    auto sync_rainbow_btn = [rainbow_btn](bool on) {
        rainbow_btn->set_normal_bg(color::from_hex(on ? 0x442288 : 0x1A1A2E));
        rainbow_btn->set_hover_bg(color::from_hex(on ? 0x5533AA : 0x2A2A44));
        rainbow_btn->set_press_bg(color::from_hex(on ? 0x331166 : 0x151528));
        rainbow_btn->set_border_color(color::from_hex(on ? 0xFF44FF : 0x444466));
        rainbow_btn->set_border_width(1);
        rainbow_btn->set_text_color(color::from_hex(on ? 0xFFFFFF : 0x8888AA));
    };
    sync_rainbow_btn(false);
    rainbow_btn->on_click([&painter, sync_rainbow_btn] {
        bool on = !painter.rainbow();
        painter.set_rainbow(on);
        sync_rainbow_btn(on);
    });

    // 调色盘开关：点击展开/收起原生 color_picker 面板
    picker_btn->set_text("调色盘");
    picker_btn->set_font_size(14);
    auto sync_picker_btn = [picker_btn](bool open) {
        picker_btn->set_normal_bg(color::from_hex(open ? 0x224488 : 0x1A1A2E));
        picker_btn->set_hover_bg(color::from_hex(open ? 0x2F5BBB : 0x2A2A44));
        picker_btn->set_press_bg(color::from_hex(open ? 0x1A3366 : 0x151528));
        picker_btn->set_border_color(color::from_hex(open ? 0x44AAFF : 0x444466));
        picker_btn->set_border_width(1);
        picker_btn->set_text_color(color::from_hex(open ? 0xFFFFFF : 0x8888AA));
    };
    sync_picker_btn(false);
    picker_btn->on_click([picker, sync_picker_btn] {
        bool open = !picker->is_visible();
        picker->set_visible(open);
        sync_picker_btn(open);
    });

    // 选色面板：拖动色相环/SV 方块 → 实时改写剑色（painter 自定义色模式）
    picker->on_change([&painter](float h, float s, float v) {
        painter.set_custom_color(h, s, v);
    });
    picker->set_visible(false);   // 初始收起，由「调色盘」按钮展开

    // ---- 摄像机预览：cv 模块 rgb 相机组件 + image_popup 弹出图片控件 ----
    // 交互链：摄像机按钮 → 扫描设备并展开设备列表 → 点选设备 →
    //         RGB_Camera 采集线程启动 → ORB 特征检测 → image_popup 实时显示帧（BGR→RGB）
    if (!thread::get_pool().is_initialized()) thread::get_pool().init();

    control::button* cam_btn = sc.add_control_model<control::button>();   // 「摄像机」开关
    cam_btn->set_text("摄像机");
    cam_btn->set_font_size(14);
    cam_btn->set_normal_bg(color::from_hex(0x1A1A2E));
    cam_btn->set_hover_bg(color::from_hex(0x2A2A44));
    cam_btn->set_press_bg(color::from_hex(0x151528));
    cam_btn->set_border_color(color::from_hex(0x444466));
    cam_btn->set_border_width(1);
    cam_btn->set_text_color(color::from_hex(0x8888AA));

    // 设备列表按钮（预建 6 个，按扫描结果显示/隐藏与命名）
    // 设备号缓存：首次点击摄像机按钮时后台扫描，之后直接展示缓存，
    // 由列表中的「刷新」按钮触发重新扫描
    std::vector<int> cam_devices;                       // 扫描到的设备 ID（缓存）
    std::mutex cam_devices_mtx;                         // 扫描线程写 / 主线程读 保护
    std::atomic<bool> cam_scan_running{false};          // 后台扫描进行中（主循环轮询驱动动画）
    std::atomic<bool> cam_scan_done{false};             // 后台扫描已完成（结果已写入 cam_devices）
    bool cam_scanned_once = false;                      // 是否已建立过缓存
    std::vector<control::button*> cam_dev_btns;
    for (int i = 0; i < 6; ++i) {
        auto* b = sc.add_control_model<control::button>();
        b->set_font_size(13);
        b->set_normal_bg(color::from_hex(0x16162A));
        b->set_hover_bg(color::from_hex(0x2A3A5A));
        b->set_press_bg(color::from_hex(0x12122A));
        b->set_border_color(color::from_hex(0x334466));
        b->set_border_width(1);
        b->set_text_color(color::from_hex(0xAABBCC));
        b->set_visible(false);
        cam_dev_btns.push_back(b);
    }

    control::image_popup* cam_view = sc.add_control_model<control::image_popup>();   // 实时预览弹窗
    cam_view->set_title("摄像机预览");
    cam_view->set_visible(false);

    // 「刷新」按钮：重新扫描设备（避免每次点击都阻塞式扫描）
    control::button* cam_refresh_btn = sc.add_control_model<control::button>();
    cam_refresh_btn->set_text("刷新");
    cam_refresh_btn->set_font_size(13);
    cam_refresh_btn->set_normal_bg(color::from_hex(0x16162A));
    cam_refresh_btn->set_hover_bg(color::from_hex(0x2A3A5A));
    cam_refresh_btn->set_press_bg(color::from_hex(0x12122A));
    cam_refresh_btn->set_border_color(color::from_hex(0x334466));
    cam_refresh_btn->set_border_width(1);
    cam_refresh_btn->set_text_color(color::from_hex(0xAABBCC));
    cam_refresh_btn->set_visible(false);

    // 「挂载手势识别」按钮：与「摄像机」并排（其右侧），初次打开相机后
    // 才显示。挂载后复用现有相机逻辑（只允许一个相机实例：cam 为单实例，
    // 已打开则直接挂载，否则级联用户上次打开的相机设备），在主循环
    // ORB 检测之后插入规则检索引擎驱动剑阵；再次点击卸载
    control::button* gesture_btn = sc.add_control_model<control::button>();
    gesture_btn->set_text("挂载手势识别");
    gesture_btn->set_font_size(13);
    gesture_btn->set_normal_bg(color::from_hex(0x1A2E1A));
    gesture_btn->set_hover_bg(color::from_hex(0x2A442A));
    gesture_btn->set_press_bg(color::from_hex(0x152815));
    gesture_btn->set_border_color(color::from_hex(0x446644));
    gesture_btn->set_border_width(1);
    gesture_btn->set_text_color(color::from_hex(0x88CC88));
    gesture_btn->set_visible(false);   // 初次打开相机后才显示

    // 相机状态（主循环使用；采集在 RgbCamera 内部线程）
    std::unique_ptr<CV::RgbCamera> cam;
    int cam_index = -1;
    cv::Mat cam_frame_bgr, cam_frame_rgb;

    // 手势识别状态：挂载开关 + 规则检索引擎实例 + 当前窗口尺寸（质心映射用）
    bool gesture_mounted = false;
    gesture_rule_engine gesture_engine;
    int win_w = spec.width, win_h = spec.height;

    // 按扫描结果填充设备列表按钮（主线程调用，读 cam_devices 缓存）
    auto apply_cam_devices = [&cam_devices, &cam_devices_mtx, cam_dev_btns]() {
        std::lock_guard<std::mutex> lk(cam_devices_mtx);
        for (size_t j = 0; j < cam_dev_btns.size(); ++j) {
            if (j < cam_devices.size()) {
                cam_dev_btns[j]->set_text("摄像头 " + std::to_string(cam_devices[j]));
                cam_dev_btns[j]->set_visible(true);
            } else {
                cam_dev_btns[j]->set_visible(false);
            }
        }
        return !cam_devices.empty();
    };

    // 启动后台扫描：立即展开列表区域（不阻塞 UI），扫描任务投递到线程池，
    // 完成后由主循环轮询 cam_scan_done 应用结果
    auto start_cam_scan = [&cam_devices, &cam_devices_mtx, &cam_scan_running,
                           &cam_scan_done, cam_dev_btns, cam_refresh_btn, cam_btn]() {
        cam_scan_running = true;
        cam_scan_done = false;
        cam_btn->set_text("扫描中...");                  // 前台占位（主循环继续驱动动画）
        for (auto* b : cam_dev_btns) b->set_visible(false);   // 扫描期间隐藏旧列表
        cam_refresh_btn->set_visible(false);
        thread::get_pool().submit([&cam_devices, &cam_devices_mtx, &cam_scan_done]() {
            std::vector<int> found;                      // 探测 VideoCapture 0~5
            for (int i = 0; i < 6; ++i) {
                cv::VideoCapture probe(i);
                if (probe.isOpened()) found.push_back(i);
                probe.release();
            }
            {
                std::lock_guard<std::mutex> lk(cam_devices_mtx);
                cam_devices = std::move(found);
            }
            cam_scan_done = true;                        // 主循环轮询到后应用结果
        });
    };

    // 摄像机按钮：展开/收起设备列表（首次点击触发后台扫描，之后直接展示缓存）
    cam_btn->on_click([&cam_scanned_once, &start_cam_scan, &apply_cam_devices,
                       cam_dev_btns, cam_refresh_btn, cam_btn]() {
        bool open = cam_dev_btns[0] && cam_dev_btns[0]->is_visible();
        if (open) {                                      // 已展开 → 收起
            for (auto* b : cam_dev_btns) b->set_visible(false);
            cam_refresh_btn->set_visible(false);
            return;
        }
        cam_refresh_btn->set_visible(true);
        if (cam_scanned_once) {                          // 有缓存 → 直接展示
            bool has = apply_cam_devices();
            cam_btn->set_text(has ? "摄像机" : "无设备");
        } else {                                         // 无缓存 → 后台扫描
            start_cam_scan();
        }
    });

    // 刷新按钮：重新后台扫描设备
    cam_refresh_btn->on_click([&start_cam_scan]() {
        start_cam_scan();
    });

    // 打开指定相机（设备按钮与手势挂载共用的相机逻辑，保证任意时刻
    // 只有一个相机实例：先停旧再开新）
    auto open_camera = [&](int dev) -> bool {
        if (cam) { cam->stop(); cam.reset(); }
        cam = std::make_unique<CV::RgbCamera>();
        if (!cam->init(dev, 30, false)) {
            print(MES::_err, "<大庚剑阵> 摄像头 ", dev, " 打开失败");
            cam.reset();
            return false;
        }
        if (!cam->start()) {
            print(MES::_err, "<大庚剑阵> 摄像头 ", dev, " 采集线程启动失败");
            cam.reset();
            return false;
        }
        cam_index = dev;
        cam_view->set_title("摄像机 " + std::to_string(dev) + " 预览");
        return true;
    };

    // 设备按钮：打开对应相机并拉起预览弹窗
    for (size_t j = 0; j < cam_dev_btns.size(); ++j) {
        cam_dev_btns[j]->on_click([&cam_devices, &cam_devices_mtx, cam_dev_btns,
                                   cam_view, cam_refresh_btn, gesture_btn, open_camera, j]() {
            if (j >= cam_devices.size()) return;
            int dev;
            {
                std::lock_guard<std::mutex> lk(cam_devices_mtx);
                dev = cam_devices[j];
            }
            if (!open_camera(dev)) return;
            cam_view->set_visible(true);
            for (auto* b : cam_dev_btns) b->set_visible(false);   // 收起子目录
            cam_refresh_btn->set_visible(false);
            gesture_btn->set_visible(true);   // 初次打开相机后显示挂载手势识别
        });
    }

    // 预览弹窗关闭（X 按钮）→ 停止采集释放设备
    cam_view->on_close([&cam]() {
        if (cam) { cam->stop(); cam.reset(); }
    });

    // 挂载手势识别按钮：复用现有相机逻辑（只允许一个相机）。
    // 已有打开的相机 → 直接级联挂载；否则沿用用户上次打开的相机设备号
    // （不默认 0），无历史则取扫描缓存第一个设备；再次点击卸载
    // （相机保留，不影响预览）
    gesture_btn->on_click([&]() {
        if (gesture_mounted) {
            gesture_mounted = false;
            painter.set_gesture_active(false);
            gesture_btn->set_text("挂载手势识别");
            print(MES::_inf, "<大庚剑阵> 手势识别已卸载");
            return;
        }
        if (!cam || !cam->is_running()) {
            int dev = -1;
            if (cam_index >= 0) {
                dev = cam_index;                          // 级联用户上次打开的相机
            } else {
                std::lock_guard<std::mutex> lk(cam_devices_mtx);
                if (!cam_devices.empty()) dev = cam_devices[0];
            }
            if (dev < 0 || !open_camera(dev)) {
                print(MES::_war, "<大庚剑阵> 手势挂载失败：无可用相机，请先打开摄像机");
                return;
            }
        }
        gesture_mounted = true;
        gesture_btn->set_text("卸载手势识别");
        print(MES::_inf, "<大庚剑阵> 手势识别已挂载（相机 " + std::to_string(cam_index) +
              "）：握拳→护盾 / 摇滚→大庚 / 枪指·剑指→游龙 / 张掌→莲花");
    });

    // UI 命中谓词：指针落在任一原生控件上 → 左键不触发护盾阵
    painter.set_ui_hit_test([sword_slider, count_label, rainbow_btn, picker_btn, picker,
                             cam_btn, cam_refresh_btn, gesture_btn, cam_dev_btns, cam_view](int x, int y) {
        auto hit = [x, y](const control::control_base* c) {
            return c && c->is_visible() && c->hit_test(x, y);
        };
        if (hit(sword_slider) || hit(count_label) || hit(rainbow_btn) ||
            hit(picker_btn) || hit(picker) || hit(cam_btn) ||
            hit(cam_refresh_btn) || hit(gesture_btn) || hit(cam_view)) {
            return true;
        }
        for (auto* b : cam_dev_btns) {
            if (hit(b)) return true;
        }
        return false;
    });

    // ---- HUD 布局：按视口右/下边缘锚定（首帧 + 窗口 resize 时调用）----
    auto layout_hud = [&](int w, int h) {
        int ch = std::max(1, h - titlebar_h);            // 画布区高度（标题栏之下）
        int bottom = titlebar_h + ch;                    // 视口底边（绝对坐标）
        status_label->set_bounds(rect(14, titlebar_h + 10, 360, 24));
        hint_label->set_bounds(rect(14, titlebar_h + 36, 640, 20));
        title_label->set_bounds(rect(w / 2 - 120, bottom - 60, 240, 30));
        mode_label->set_bounds(rect(w / 2 - 120, bottom - 28, 240, 20));
        sword_slider->set_bounds(rect(w - 230, bottom - 56, 200, 28));
        count_label->set_bounds(rect(w - 230, bottom - 80, 200, 20));
        rainbow_btn->set_bounds(rect(14, bottom - 50, 100, 32));
        picker_btn->set_bounds(rect(14, bottom - 90, 100, 32));
        // 摄像机：按钮在提示文字下方，「刷新」同行右侧，「挂载手势识别」
        // 再右（初次打开相机后显示）；设备列表纵向展开，预览弹窗居中偏上
        cam_btn->set_bounds(rect(14, titlebar_h + 64, 100, 32));
        cam_refresh_btn->set_bounds(rect(120, titlebar_h + 64, 60, 32));
        gesture_btn->set_bounds(rect(186, titlebar_h + 64, 130, 32));
        for (size_t j = 0; j < cam_dev_btns.size(); ++j) {
            cam_dev_btns[j]->set_bounds(rect(14, titlebar_h + 100 + static_cast<int>(j) * 36, 140, 32));
        }
        int pv_w = 640, pv_h = 520;
        cam_view->set_bounds(rect(std::max(0, w / 2 - pv_w / 2), titlebar_h + 90,
                                  std::min(pv_w, w), std::min(pv_h, ch - 90)));
        picker->set_bounds(rect(128, bottom - 90 - static_cast<int>(picker->preferred_height()) + 32,
                                static_cast<int>(picker->preferred_width()),
                                static_cast<int>(picker->preferred_height())));
    };
    layout_hud(spec.width, spec.height);

    // 窗口 resize 跟随：画布视口 = 标题栏之下可用区域 + HUD 重排
    // （同步记录当前窗口尺寸，供手势质心 → 画布坐标映射使用）
    sc.add_declarative_relayout(&painter, [cv, layout_hud, titlebar_h,
                                           &win_w, &win_h](int w, int h) {
        win_w = w;
        win_h = h;
        ui::rect vr(0, titlebar_h, w, std::max(1, h - titlebar_h));
        if (cv) cv->set_bounds(vr);
        layout_hud(w, h);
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

        // 状态/阵型提示标签每帧刷新（原 draw_hud 的动态部分）
        {
            formation_mode mode = painter.current_mode();
            bool tracking = painter.is_tracking();
            if (tracking) {
                status_label->set_text(mode_name_cn(mode));
                uint32_t hex = 0xFFAA44;
                if (mode == formation_mode::SHIELD) hex = 0x88CCFF;
                if (mode == formation_mode::DRAGON) hex = 0x00FF88;
                if (mode == formation_mode::DAGENG) hex = 0xFFDD44;
                status_label->set_color(color::from_hex(hex));
            } else {
                status_label->set_text("移动鼠标以驱剑...");
                status_label->set_color(color::from_hex(0xFF6666));
            }
            mode_label->set_text(mode_hint(mode));
        }

        // 摄像头帧处理：复用现有采集逻辑 —— 取最新帧 → ORB 特征检测。
        // 挂载手势识别时在 ORB 之后插入规则检索引擎（手势 → 剑阵模式 +
        // 手部质心 → 剑阵目标）；预览窗口可见时才做关键点绘制与 RGB 上屏，
        // 二者共用同一次帧获取与 ORB 计算，互不冲突。
        // 节流：按相机帧率（~30fps）处理，避免主循环全速空跑 ORB 打满 CPU
        static auto last_cam_proc = std::chrono::steady_clock::now() - std::chrono::milliseconds(100);
        auto cam_now = std::chrono::steady_clock::now();
        bool cam_due = cam_now - last_cam_proc >= std::chrono::milliseconds(33);
        if (!cam || !cam->is_running()) {
            // 相机停止（如预览窗口被关闭）→ 立即交还控制权给鼠标
            painter.set_gesture_active(false);
        } else if (cam_due &&
                   cam->get_color_image(cam_frame_bgr) && !cam_frame_bgr.empty()) {
            last_cam_proc = cam_now;
            // ORB 特征检测（预览显示与手势引擎共用）
            auto orb_result = CV::algo::orb_detect_and_compute(cam_frame_bgr);
            cv::Mat display = cam_frame_bgr.clone();
            if (orb_result.ok() && orb_result.value().detected_count > 0) {
                cv::drawKeypoints(cam_frame_bgr, orb_result.value().key_points, display,
                                  cv::Scalar(0, 255, 0),
                                  cv::DrawMatchesFlags::DRAW_RICH_KEYPOINTS);
            }
            if (gesture_mounted) {
                // ORB 之后插入规则检索引擎：关键点分布 → 手势模糊匹配
                auto gr = gesture_engine.match(
                    orb_result.ok() ? orb_result.value().key_points
                                    : std::vector<cv::KeyPoint>{});
                gesture_engine.annotate(display, gr);
                if (gr.matched) {
                    // 手部质心（像素）→ 归一化 → 窗口坐标（标题栏之下画布区）
                    painter.set_gesture_mode(gr.mode);
                    painter.on_gesture_target(
                        static_cast<int>(gr.cx / std::max(1, cam_frame_bgr.cols) * win_w),
                        titlebar_h + static_cast<int>(
                            gr.cy / std::max(1, cam_frame_bgr.rows) * (win_h - titlebar_h)));
                    painter.set_gesture_active(true);
                } else {
                    painter.set_gesture_active(false);
                }
            } else {
                painter.set_gesture_active(false);
            }
            if (cam_view->is_visible()) {
                cv::cvtColor(display, cam_frame_rgb, cv::COLOR_BGR2RGB);
                cam_view->set_image_rgb(cam_frame_rgb.data,
                                        cam_frame_rgb.cols, cam_frame_rgb.rows);
            }
        }

        // 后台设备扫描轮询：进行中驱动按钮文字转圈动画；完成后应用结果（不阻塞 UI）
        if (cam_scan_running) {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            const char* dots[4] = {"扫描中", "扫描中.", "扫描中..", "扫描中..."};
            cam_btn->set_text(dots[(ms / 300) % 4]);     // 每 300ms 依次增长
            if (cam_scan_done) {
                cam_scan_running = false;
                cam_scanned_once = true;                 // 建立缓存
                bool has = apply_cam_devices();
                cam_btn->set_text(has ? "摄像机" : "无设备");
                cam_refresh_btn->set_visible(true);      // 扫描完成恢复刷新按钮
                if (has) {
                    print(MES::_inf, "<大庚剑阵> 摄像机扫描完成，共 ",
                          cam_devices.size(), " 个设备");
                } else {
                    print(MES::_war, "<大庚剑阵> 摄像机扫描完成，未发现设备");
                }
            }
        }

        wm.render_all();
        SDL_Delay(1);
    }

    wm.shutdown_all();
    return 0;
}
