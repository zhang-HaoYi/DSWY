// class_palette.cpp - 按类别条目数派生确定性调色板实现
//
// 对接口见 include/AI/neural_network/models/class_palette.h。

#include "AI/neural_network/models/class_palette.h"

namespace AI::neural_network {
namespace {

// 整数 HSV 转 RGB（hue 单位度 [0,360)，sat/val 0..255）
ClassColor hsv_to_class_color(int hue, int sat, int val) {
    const int h = ((hue % 360) + 360) % 360;
    const int region = h / 60;
    const int rem = h % 60;
    const int v = val;
    const int s = sat;
    const int p = (v * (255 - s)) / 255;
    const int q = (v * (255 - (s * rem) / 60)) / 255;
    const int t = (v * (255 - (s * (60 - rem)) / 60)) / 255;
    ClassColor c;
    switch (region) {
        case 0: c.r = static_cast<std::uint8_t>(v); c.g = static_cast<std::uint8_t>(t); c.b = static_cast<std::uint8_t>(p); break;
        case 1: c.r = static_cast<std::uint8_t>(q); c.g = static_cast<std::uint8_t>(v); c.b = static_cast<std::uint8_t>(p); break;
        case 2: c.r = static_cast<std::uint8_t>(p); c.g = static_cast<std::uint8_t>(v); c.b = static_cast<std::uint8_t>(t); break;
        case 3: c.r = static_cast<std::uint8_t>(p); c.g = static_cast<std::uint8_t>(q); c.b = static_cast<std::uint8_t>(v); break;
        case 4: c.r = static_cast<std::uint8_t>(t); c.g = static_cast<std::uint8_t>(p); c.b = static_cast<std::uint8_t>(v); break;
        default: c.r = static_cast<std::uint8_t>(v); c.g = static_cast<std::uint8_t>(p); c.b = static_cast<std::uint8_t>(q); break;
    }
    return c;
}

bool palette_contains(const std::vector<ClassColor>& palette, const ClassColor& color) {
    for (const auto& c : palette) {
        if (c == color) return true;
    }
    return false;
}

}  // namespace

std::vector<ClassColor> make_class_palette(std::size_t count) {
    std::vector<ClassColor> palette;
    palette.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (i < kClassPaletteBaseCount) {
            palette.push_back(kClassPaletteBase[i]);
            continue;
        }
        // 第 11 色起：按索引固定黄金角步进，饱和度/明度按尝试次序确定性变化，遇重色顺延
        ClassColor chosen{};
        int attempt = 0;
        for (;; ++attempt) {
            const int hue = static_cast<int>((i * 137 + static_cast<std::size_t>(attempt) * 29 + 17) % 360);
            const int sat = 180 + (attempt % 3) * 24;
            const int val = 220 - (attempt % 2) * 36;
            chosen = hsv_to_class_color(hue, sat, val);
            if (!palette_contains(palette, chosen)) break;
            if (attempt > 4096) break;
        }
        palette.push_back(chosen);
    }
    return palette;
}

ClassColor class_color_at(std::size_t class_id, std::size_t count) {
    if (count > class_id) {
        const std::vector<ClassColor> palette = make_class_palette(count);
        return palette[class_id];
    }
    const std::vector<ClassColor> palette = make_class_palette(class_id + 1);
    return palette[class_id];
}

}  // namespace AI::neural_network
