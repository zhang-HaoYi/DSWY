#pragma once

// 几何工具函数 - 兼容层
// point, size, rect 类型已在 core/ui_types.h 中定义

#include "../core/ui_types.h"
#include <algorithm>

namespace ui {

    // 几何工具函数
    namespace geometry_utils {
        inline rect intersect_rect(const rect& a, const rect& b) {
            if (!a.intersects(b)) return {};
            int nx = (std::max)(a.x, b.x);
            int ny = (std::max)(a.y, b.y);
            int nw = (std::min)(a.x + a.width, b.x + b.width) - nx;
            int nh = (std::min)(a.y + a.height, b.y + b.height) - ny;
            return {nx, ny, nw, nh};
        }

        inline rect unite_rect(const rect& a, const rect& b) {
            if (a.width <= 0 || a.height <= 0) return b;
            if (b.width <= 0 || b.height <= 0) return a;
            int nx = (std::min)(a.x, b.x);
            int ny = (std::min)(a.y, b.y);
            int nw = (std::max)(a.x + a.width, b.x + b.width) - nx;
            int nh = (std::max)(a.y + a.height, b.y + b.height) - ny;
            return {nx, ny, nw, nh};
        }

        inline point clamp_point(const point& p, const rect& bounds) {
            return {
                (std::max)(bounds.x, (std::min)(p.x, bounds.x + bounds.width - 1)),
                (std::max)(bounds.y, (std::min)(p.y, bounds.y + bounds.height - 1))
            };
        }
    }

}
