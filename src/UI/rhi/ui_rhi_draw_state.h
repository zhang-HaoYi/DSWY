// ui_rhi_draw_state.h - rhi_ui_renderer 的纯绘制状态逻辑（无 GL / RHI 依赖）
//
// 职责：
// - 裁剪栈的**记录期**语义：嵌套 push 与父级求交（只能更小，不得放大）
// - 批次与裁剪的交互约束判定：裁剪切换时在途顶点是否必须先冲刷
// - 圆角矩形的正确几何：不相交的 5 块瓦片 + 4 个角圆盘，以及点覆盖判定
// - 角弧分段数：按弦高误差（sagitta）自适应，不低于修复前的 8 段
//
// 为什么单独抽出来：这些是缺陷 A（攒批 + flush 时套 scissor）与缺陷 B（圆角填充）
// 的判定核心，抽成无图形依赖的纯函数后可在 tests/rhi 里做确定性单测（不需要显卡），
// 生产路径与测试共用同一份实现，避免"测试另写一套逻辑"的假绿。
//
// 存储约定：本文件只依赖 include/UI/Window/core/ui_types.h，不引入任何 GL/RHI 头。

#pragma once

#include "../../../include/UI/Window/core/ui_types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {
namespace rhi_detail {

    // ==========================================================================
    // 一、裁剪栈（记录期语义）
    // ==========================================================================

    // 嵌套裁剪求交：父级为 nullptr 表示栈空（无裁剪，等价于视口）。
    // 语义：子裁剪只能比父级更小。旧实现里 push 直接覆盖、pop 直接回退，
    // 于是"某个控件 push 了比父级更大的矩形"会放大裁剪区，越界内容漏出。
    inline rect nested_scissor(const rect* parent, const rect& r) {
        if (!parent) return r;
        return parent->intersect(r);
    }

    // 当前有效裁剪：栈空 ⇒ 视口矩形
    inline rect effective_scissor(const rect* top, const rect& viewport) {
        return top ? *top : viewport;
    }

    // 裁剪切换前是否必须先冲刷在途顶点。
    //
    // 这是缺陷 A 的判定点：渲染器把顶点攒批、flush 时才把「当前」裁剪套到
    // 整批上。若在 push_scissor 之前已累积了本应画到更大区域的顶点
    // （典型：面板背景 quad），它们会随之后的 draw_text 一起被新裁剪切掉。
    // 约束：只要在途顶点非空且新裁剪与在途顶点所属裁剪不同，就必须先冲刷。
    inline bool needs_flush_before_scissor_switch(bool has_pending_vertices,
                                                 const rect& pending_scissor,
                                                 const rect& next_scissor) {
        if (!has_pending_vertices) return false;
        return !(pending_scissor == next_scissor);
    }

    // 把一条记录期绘制记为「归属某个裁剪」的批次分组（供回归测试索引）。
    struct batch_group {
        rect     scissor;                 // 该组顶点在**记录期**的有效裁剪
        uint32_t vertex_begin = 0;
        uint32_t vertex_count = 0;
    };

    // ==========================================================================
    // 二、圆角矩形几何
    // ==========================================================================

    // 圆角矩形的不相交瓦片分解：
    //   ┌───┬───────┬───┐
    //   │ ╭─┤  top  ├─╮ │   left / right 为左右竖条，center 为中央大块，
    //   ├───┼───────┼───┤   top / bottom 为上下横条，四角各是一个 1/4 圆盘，
    //   │ ╰─┤bottom ├─╯ │   圆心与半径由 corner_centers[i] / radius 给出。
    //   └───┴───────┴───┘
    // 5 块矩形两两不相交，且它们与 4 个 1/4 圆盘的并集**恰好**是圆角矩形，
    // 既不漏（并集恰好覆盖；2026-11-29 证伪「旧实现扇缝缺墨」说——缺墨真因
    // 是 SDF 覆盖率方向，非几何缝隙）也不重（旧实现顶部横条与中央竖条重复
    // 叠加，半透明填充会被画两遍）。
    struct rounded_tiles {
        int   radius = 0;          // 实际生效半径（已按 min(w,h)/2 夹取）
        rect  center;              // 中央块
        rect  top;                 // 顶部横条
        rect  bottom;              // 底部横条
        rect  left;                // 左侧竖条
        rect  right;               // 右侧竖条
        point corner_centers[4];   // 0=左上 1=右上 2=右下 3=左下
        bool  valid = false;
    };

    inline rounded_tiles make_rounded_tiles(const rect& r, int radius) {
        rounded_tiles t;
        if (r.width <= 0 || r.height <= 0) return t;

        const int max_r = (std::min)(r.width, r.height) / 2;
        int rad = radius;
        if (rad > max_r) rad = max_r;
        if (rad < 0) rad = 0;

        t.radius = rad;
        const int x = r.x, y = r.y, w = r.width, h = r.height;
        t.center = rect(x + rad, y + rad, w - 2 * rad, h - 2 * rad);
        t.top    = rect(x + rad, y, w - 2 * rad, rad);
        t.bottom = rect(x + rad, y + h - rad, w - 2 * rad, rad);
        t.left   = rect(x, y + rad, rad, h - 2 * rad);
        t.right  = rect(x + w - rad, y + rad, rad, h - 2 * rad);
        t.corner_centers[0] = point(x + rad, y + rad);
        t.corner_centers[1] = point(x + w - rad, y + rad);
        t.corner_centers[2] = point(x + w - rad, y + h - rad);
        t.corner_centers[3] = point(x + rad, y + h - rad);
        t.valid = true;
        return t;
    }

    // 点覆盖判定（屏幕坐标系，y 向下）。
    // 先做矩形快速排除，再对四个角做圆判定：落在角部正方形内且到圆心距离
    // 超过半径 ⇒ 不在形状内。这是圆角填充的**正确**覆盖判定，取代旧实现
    // 只靠图元拼接、边界处既漏又重的做法。
    inline bool rounded_rect_contains(const rect& r, int radius, float px, float py) {
        if (r.width <= 0 || r.height <= 0) return false;
        if (px < static_cast<float>(r.x) || px > static_cast<float>(r.x + r.width)) return false;
        if (py < static_cast<float>(r.y) || py > static_cast<float>(r.y + r.height)) return false;

        const int max_r = (std::min)(r.width, r.height) / 2;
        int rad = radius;
        if (rad > max_r) rad = max_r;
        if (rad <= 0) return true;

        const float fx0 = static_cast<float>(r.x);
        const float fy0 = static_cast<float>(r.y);
        const float fx1 = static_cast<float>(r.x + r.width);
        const float fy1 = static_cast<float>(r.y + r.height);
        const float fr = static_cast<float>(rad);

        // 左上角
        if (px >= fx0 && px < fx0 + fr && py >= fy0 && py < fy0 + fr) {
            const float dx = px - (fx0 + fr);
            const float dy = py - (fy0 + fr);
            return dx * dx + dy * dy <= fr * fr;
        }
        // 右上角
        if (px > fx1 - fr && px <= fx1 && py >= fy0 && py < fy0 + fr) {
            const float dx = px - (fx1 - fr);
            const float dy = py - (fy0 + fr);
            return dx * dx + dy * dy <= fr * fr;
        }
        // 右下角
        if (px > fx1 - fr && px <= fx1 && py > fy1 - fr && py <= fy1) {
            const float dx = px - (fx1 - fr);
            const float dy = py - (fy1 - fr);
            return dx * dx + dy * dy <= fr * fr;
        }
        // 左下角
        if (px >= fx0 && px < fx0 + fr && py > fy1 - fr && py <= fy1) {
            const float dx = px - (fx0 + fr);
            const float dy = py - (fy1 - fr);
            return dx * dx + dy * dy <= fr * fr;
        }
        return true;   // 落在 5 块矩形瓦片内
    }

    // 圆角矩形的解析面积（用于覆盖率单测的对照真值）
    //   area = w*h - (4 - pi) * r^2
    inline double rounded_rect_area(const rect& r, int radius) {
        if (r.width <= 0 || r.height <= 0) return 0.0;
        const int max_r = (std::min)(r.width, r.height) / 2;
        int rad = radius;
        if (rad > max_r) rad = max_r;
        if (rad < 0) rad = 0;
        const double pi = 3.14159265358979323846;
        return static_cast<double>(r.width) * static_cast<double>(r.height)
             - (4.0 - pi) * static_cast<double>(rad) * static_cast<double>(rad);
    }

    // 角弧分段数：按最大弦高误差 0.25px 自适应，区间 [8, 24]。
    // 下限 8 = 修复前固定值，保证观感不回退；上限 24 防止超大半径把批次撑爆。
    inline int corner_segment_count(int radius) {
        if (radius <= 0) return 8;
        const double sagitta = 0.25;                       // 允许的最大弦高误差
        const double ratio = 1.0 - sagitta / static_cast<double>(radius);
        if (ratio <= -1.0) return 8;
        const double half_angle = std::acos(ratio > 1.0 ? 1.0 : ratio);
        if (half_angle <= 1e-6) return 24;
        const double n = (3.14159265358979323846 / 2.0) / (2.0 * half_angle);
        int seg = static_cast<int>(std::ceil(n));
        if (seg < 8) seg = 8;
        if (seg > 24) seg = 24;
        return seg;
    }

} // namespace rhi_detail
} // namespace ui
