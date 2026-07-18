#pragma once

/**
 * @file types.h
 * @brief 终端UI库基础类型定义
 * 
 * 定义画布坐标、尺寸、矩形等基础数据结构
 */

#include <cstdint>
#include <algorithm>

namespace ui {
namespace terminal {

/**
 * @brief 二维坐标点
 */
struct point {
    int x = 0;
    int y = 0;

    constexpr point() = default;
    constexpr point(int x, int y) : x(x), y(y) {}

    constexpr point operator+(const point& other) const {
        return point{x + other.x, y + other.y};
    }

    constexpr point operator-(const point& other) const {
        return point{x - other.x, y - other.y};
    }

    constexpr point& operator+=(const point& other) {
        x += other.x;
        y += other.y;
        return *this;
    }

    constexpr point& operator-=(const point& other) {
        x -= other.x;
        y -= other.y;
        return *this;
    }

    constexpr bool operator==(const point& other) const {
        return x == other.x && y == other.y;
    }

    constexpr bool operator!=(const point& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 尺寸结构
 */
struct size {
    int width = 0;
    int height = 0;

    constexpr size() = default;
    constexpr size(int w, int h) : width(w), height(h) {}

    constexpr bool is_empty() const {
        return width <= 0 || height <= 0;
    }

    constexpr int area() const {
        return width * height;
    }

    constexpr bool operator==(const size& other) const {
        return width == other.width && height == other.height;
    }

    constexpr bool operator!=(const size& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 矩形区域
 */
struct rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    constexpr rect() = default;
    constexpr rect(int x, int y, int w, int h) : x(x), y(y), width(w), height(h) {}
    constexpr rect(const point& pos, const terminal::size& sz) 
        : x(pos.x), y(pos.y), width(sz.width), height(sz.height) {}

    constexpr point position() const { return point{x, y}; }
    constexpr terminal::size dimensions() const { return terminal::size{width, height}; }
    
    constexpr int left() const { return x; }
    constexpr int top() const { return y; }
    constexpr int right() const { return x + width - 1; }
    constexpr int bottom() const { return y + height - 1; }

    constexpr bool is_empty() const {
        return width <= 0 || height <= 0;
    }

    constexpr bool contains(const point& p) const {
        return p.x >= x && p.x < x + width && p.y >= y && p.y < y + height;
    }

    constexpr bool contains(int px, int py) const {
        return contains(point{px, py});
    }

    constexpr bool intersects(const rect& other) const {
        return !(other.x >= x + width || other.x + other.width <= x ||
                 other.y >= y + height || other.y + other.height <= y);
    }

    constexpr rect intersected(const rect& other) const {
        if (!intersects(other)) return rect{};
        int nx = (std::max)(x, other.x);
        int ny = (std::max)(y, other.y);
        int nw = (std::min)(x + width, other.x + other.width) - nx;
        int nh = (std::min)(y + height, other.y + other.height) - ny;
        return rect{nx, ny, nw, nh};
    }

    constexpr rect translated(int dx, int dy) const {
        return rect{x + dx, y + dy, width, height};
    }

    constexpr rect operator+(const point& offset) const {
        return translated(offset.x, offset.y);
    }

    constexpr bool operator==(const rect& other) const {
        return x == other.x && y == other.y && 
               width == other.width && height == other.height;
    }

    constexpr bool operator!=(const rect& other) const {
        return !(*this == other);
    }
};

/**
 * @brief 单元格属性标志
 */
enum class cell_flags : uint8_t {
    none = 0,
    bold = 1 << 0,
    dim = 1 << 1,
    italic = 1 << 2,
    underline = 1 << 3,
    blink = 1 << 4,
    reverse = 1 << 5,
    hidden = 1 << 6,
    strikethrough = 1 << 7
};

constexpr cell_flags operator|(cell_flags a, cell_flags b) {
    return static_cast<cell_flags>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}

constexpr cell_flags operator&(cell_flags a, cell_flags b) {
    return static_cast<cell_flags>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}

constexpr cell_flags operator~(cell_flags a) {
    return static_cast<cell_flags>(~static_cast<uint8_t>(a));
}

constexpr bool has_flag(cell_flags flags, cell_flags flag) {
    return (static_cast<uint8_t>(flags) & static_cast<uint8_t>(flag)) != 0;
}

/**
 * @brief 水平对齐方式
 */
enum class horizontal_align {
    left,
    center,
    right
};

/**
 * @brief 垂直对齐方式
 */
enum class vertical_align {
    top,
    center,
    bottom
};

/**
 * @brief 边框样式
 */
enum class border_style {
    none,
    single,
    double_line,
    rounded,
    thick,
    ascii
};

/**
 * @brief 线条方向
 */
enum class direction {
    horizontal,
    vertical
};

/**
 * @brief 填充模式
 */
enum class fill_mode {
    outline,
    filled
};
}

}
