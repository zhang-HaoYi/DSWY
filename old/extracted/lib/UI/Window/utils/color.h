#pragma once

// 颜色工具函数 - 兼容层
// color 类型已在 core/ui_types.h 中定义

#include "../core/ui_types.h"

namespace ui {

    // 颜色工具函数
    namespace color_utils {
        inline color lerp(const color& a, const color& b, float t) {
            return {
                static_cast<uint8_t>(a.r + (b.r - a.r) * t),
                static_cast<uint8_t>(a.g + (b.g - a.g) * t),
                static_cast<uint8_t>(a.b + (b.b - a.b) * t),
                static_cast<uint8_t>(a.a + (b.a - a.a) * t)
            };
        }

        inline uint32_t to_abgr(const color& c) {
            return (static_cast<uint32_t>(c.a) << 24) |
                   (static_cast<uint8_t>(c.b) << 16) |
                   (static_cast<uint8_t>(c.g) << 8) |
                   static_cast<uint8_t>(c.r);
        }

        inline color from_abgr(uint32_t abgr) {
            return {
                static_cast<uint8_t>(abgr & 0xFF),
                static_cast<uint8_t>((abgr >> 8) & 0xFF),
                static_cast<uint8_t>((abgr >> 16) & 0xFF),
                static_cast<uint8_t>((abgr >> 24) & 0xFF)
            };
        }
    }

}
