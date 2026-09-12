#pragma once

// 软件帧缓冲 - 公共绘图工具 v1.0
// 纯 CPU RGBA 像素缓冲 + 基础绘图原语（直线/圆环/圆盘/alpha 与加色混合）。
// 设计来源：examples/大庚剑阵 的 sw_framebuffer（提炼为通用工具，供 canvas
// 控件的软件绘制模式 B 及其它自定义绘图场景复用）。
//
// 特性：
// - 纯 CPU、后端无关（SDL2 / GL / DX 上屏均由 ui_renderer::draw_texture 完成）
// - 像素布局为 RGBA（小端内存 0xAABBGGRR，对齐 SDL_PIXELFORMAT_RGBA32）
// - 默认填充不透明黑，可直接 clear/blend/add 绘制
//
// 坐标语义：像素坐标（逻辑像素 1:1），由使用方（canvas）负责与
// ui_renderer 逻辑坐标系对齐。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ui {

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

    /// 加色混合画点（模拟 AdditiveBlending 的光晕 / 天雷效果）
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
              uint8_t r, uint8_t g, uint8_t b, uint8_t a, int width = 1) {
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

    /// 加色实心圆（剑尖光晕、法阵符文点），边缘衰减形成柔光
    void disc_add(int cx, int cy, int radius,
                  uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (radius <= 0) { add(cx, cy, r, g, b, a); return; }
        for (int y = -radius; y <= radius; ++y) {
            for (int x = -radius; x <= radius; ++x) {
                if (x * x + y * y > radius * radius) continue;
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

} // namespace ui
