#pragma once

#include <cstdint>
#include <string>
#include <stdexcept>

namespace ui {

    // UI 后端类型枚举
    enum class ui_backend_type {
        none,
        sdl2,       // SDL2 渲染器后端
        opengl,     // OpenGL 渲染后端
        vulkan,     // Vulkan 渲染后端（预留）
        webui,      // WebUI 渲染后端
        directx12   // DirectX 12 渲染后端（经 RHI 抽象，原生 HLSL）
    };

    // 渲染原语类型
    enum class primitive_type {
        rect,
        rounded_rect,
        text,
        texture,
        line,
        circle,
        path,
        shadow,
        gradient_rect
    };

    // 渐变方向
    enum class gradient_direction {
        vertical,
        horizontal,
        diagonal_tl_br,
        diagonal_bl_tr
    };

    // 混合模式
    enum class blend_mode {
        none,
        alpha,
        additive,
        multiply
    };

    // 文本对齐
    enum class text_align {
        left,
        center,
        right,
        justify
    };

    // 布局方向
    enum class layout_direction {
        horizontal,
        vertical,
        grid
    };

    // 纹理格式
    enum class texture_format {
        rgba8,
        rgb8,
        rgba16f,
        rgba32f,
        r8
    };

    // 图片缩放模式
    enum class ui_scale_mode {
        stretch,    // 拉伸填充
        fit,        // 保持比例，适应容器
        fill,       // 保持比例，填满容器（可能裁剪）
        center      // 居中显示（不缩放）
    };

    // 布局拉伸模式 — 窗口 resize 时控件如何响应可用空间变化
    enum class stretch_mode : uint8_t {
        manual,     // 手动定位（默认，resize 时不变）
        fill,       // 填满可用区域（宽高均拉伸）
        fill_h,     // 仅水平填充（宽度拉伸，高度不变）
        fill_v,     // 仅垂直填充（高度拉伸，宽度不变）
        anchor      // 锚点定位（保持相对偏移，不改变尺寸）
    };

    // 控件类型
    enum class control_type {
        none,
        button,
        label,
        text_input,
        checkbox,
        slider,
        progress_bar,
        image,
        container,
        panel,
        scroll_view,
        list_view,
        dropdown,
        text_display,    // 文本显示控件（打字机效果）
        text_editor,     // 文本编辑器控件
        scroll_list,     // 滚动列表控件
        popup,           // 弹出控件
        popup_menu,      // 弹出菜单/弹窗
        toolbar,         // 工具栏
        context_menu,    // 右键菜单
        split_panel,     // 分割面板
        status_bar,      // 状态栏
        i18n_label,      // 国际化标签
        i18n_button,     // 国际化按钮
        sidebar,         // 侧边栏（多级嵌套导航）
        markdown_renderer,   // Markdown 渲染控件
        code_renderer,       // 代码语法高亮控件
        console_output,      // 控制台输出控件
        tree_view,           // 树形视图控件
        dock_system,         // 停靠系统
        dock_layout,         // 布局持久化
        canvas,              // 画布控件（调用者回调自行绘制；模式A直通 / 模式B软件帧缓冲）
        color_picker,        // 颜色选择器（色相环 + SV 方块，HSV 选色）
        image_popup,         // 弹出式图片窗口（标题栏+关闭按钮，图片等比缩放）
        property_grid,       // 属性表格控件（rviz 风格属性树：分组行+行内控件+底部按钮组）
        tooltip,             // 独立悬浮气泡提示控件（延时显示全文，移动即隐藏）
        custom               // 实验槽位（单槽位，谁注册谁独占；新代码请改用 canvas）
    };

    // 控件状态
    enum class control_state {
        normal,
        hovered,
        pressed,
        focused,
        disabled,
        hidden
    };

    // 点结构
    struct point {
        int x = 0;
        int y = 0;

        point() = default;
        point(int x, int y) : x(x), y(y) {}

        point operator+(const point& other) const { return {x + other.x, y + other.y}; }
        point operator-(const point& other) const { return {x - other.x, y - other.y}; }
        point operator*(int scalar) const { return {x * scalar, y * scalar}; }
        bool operator==(const point& other) const { return x == other.x && y == other.y; }
        bool operator!=(const point& other) const { return !(*this == other); }
    };

    // 尺寸结构
    struct size {
        int width = 0;
        int height = 0;

        size() = default;
        size(int w, int h) : width(w), height(h) {}

        bool operator==(const size& other) const { return width == other.width && height == other.height; }
        bool operator!=(const size& other) const { return !(*this == other); }
    };

    // 矩形结构
    struct rect {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;

        rect() = default;
        rect(int x, int y, int w, int h) : x(x), y(y), width(w), height(h) {}

        int get_left() const { return x; }
        int get_top() const { return y; }
        int get_right() const { return x + width; }
        int get_bottom() const { return y + height; }

        point get_position() const { return {x, y}; }
        size get_size() const { return {width, height}; }
        point get_center() const { return {x + width / 2, y + height / 2}; }

        bool contains(int px, int py) const {
            return px >= x && px < x + width && py >= y && py < y + height;
        }

        bool contains(const point& p) const {
            return contains(p.x, p.y);
        }

        bool intersects(const rect& other) const {
            return x < other.x + other.width && x + width > other.x &&
                   y < other.y + other.height && y + height > other.y;
        }

        rect intersect(const rect& other) const {
            int left = (std::max)(x, other.x);
            int top = (std::max)(y, other.y);
            int right = (std::min)(x + width, other.x + other.width);
            int bottom = (std::min)(y + height, other.y + other.height);

            if (left < right && top < bottom) {
                return {left, top, right - left, bottom - top};
            }
            return {};
        }

        rect offset(int ox, int oy) const {
            return {x + ox, y + oy, width, height};
        }

        rect inflate(int dx, int dy) const {
            return {x - dx, y - dy, width + dx * 2, height + dy * 2};
        }

        bool operator==(const rect& other) const {
            return x == other.x && y == other.y && width == other.width && height == other.height;
        }

        bool operator!=(const rect& other) const {
            return !(*this == other);
        }
    };

    // 颜色结构
    struct color {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
        uint8_t a = 255;

        color() = default;
        color(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
            : r(r), g(g), b(b), a(a) {}

        static color from_hex(uint32_t hex) {
            // 6-digit (0xRRGGBB, ≤0xFFFFFF) → RRGGBB, A=0xFF
            // 8-digit (0xRRGGBBAA, >0xFFFFFF) → RRGGBBAA
            if (hex > 0xFFFFFF) {
                return {
                    static_cast<uint8_t>((hex >> 24) & 0xFF),
                    static_cast<uint8_t>((hex >> 16) & 0xFF),
                    static_cast<uint8_t>((hex >> 8) & 0xFF),
                    static_cast<uint8_t>(hex & 0xFF)
                };
            } else {
                return {
                    static_cast<uint8_t>((hex >> 16) & 0xFF),
                    static_cast<uint8_t>((hex >> 8) & 0xFF),
                    static_cast<uint8_t>(hex & 0xFF),
                    0xFF
                };
            }
        }

        static color from_rgb(uint8_t r, uint8_t g, uint8_t b) {
            return {r, g, b, 255};
        }

        static color from_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            return {r, g, b, a};
        }

        static color from_float(float r, float g, float b, float a = 1.0f) {
            return {
                static_cast<uint8_t>(r * 255.0f),
                static_cast<uint8_t>(g * 255.0f),
                static_cast<uint8_t>(b * 255.0f),
                static_cast<uint8_t>(a * 255.0f)
            };
        }

        static color transparent() { return {0, 0, 0, 0}; }
        static color white() { return {255, 255, 255, 255}; }
        static color black() { return {0, 0, 0, 255}; }
        static color red() { return {255, 0, 0, 255}; }
        static color green() { return {0, 255, 0, 255}; }
        static color blue() { return {0, 0, 255, 255}; }
        static color yellow() { return {255, 255, 0, 255}; }
        static color cyan() { return {0, 255, 255, 255}; }
        static color magenta() { return {255, 0, 255, 255}; }
        static color gray() { return {128, 128, 128, 255}; }
        static color light_gray() { return {192, 192, 192, 255}; }
        static color dark_gray() { return {64, 64, 64, 255}; }

        color with_alpha(uint8_t new_alpha) const {
            return {r, g, b, new_alpha};
        }

        color lighter(float factor = 0.3f) const {
            return {
                static_cast<uint8_t>((std::min)(255, static_cast<int>(r + (255 - r) * factor))),
                static_cast<uint8_t>((std::min)(255, static_cast<int>(g + (255 - g) * factor))),
                static_cast<uint8_t>((std::min)(255, static_cast<int>(b + (255 - b) * factor))),
                a
            };
        }

        color darker(float factor = 0.3f) const {
            return {
                static_cast<uint8_t>(r * (1.0f - factor)),
                static_cast<uint8_t>(g * (1.0f - factor)),
                static_cast<uint8_t>(b * (1.0f - factor)),
                a
            };
        }

        bool operator==(const color& other) const {
            return r == other.r && g == other.g && b == other.b && a == other.a;
        }

        bool operator!=(const color& other) const {
            return !(*this == other);
        }
    };

    // UI 异常类
    class ui_error : public std::runtime_error {
    public:
        explicit ui_error(const std::string& message)
            : std::runtime_error(message) {}
    };

    // UI 配置结构
    struct ui_config {
        std::string title = "WindowUI Application";
        int width = 800;
        int height = 600;
        bool resizable = true;
        bool vsync = true;
        bool high_dpi = true;
        int target_fps = 60;
        color clear_color = color::from_hex(0x1E1E1E);

        // === Phase 1 新增：窗口位置 ===
        int x = -1;         // -1 = 窗口系统居中
        int y = -1;

        // === Phase 1 新增：尺寸约束 ===
        int min_width = 0;
        int min_height = 0;
        int max_width = 0;
        int max_height = 0;

        // === Phase 1 新增：窗口样式 ===
        bool borderless = true;      // 阶段B：默认无边框
        bool fullscreen = false;
        bool always_on_top = false;
        float opacity = 1.0f;
        bool transparent_bg = false;

        // === Phase 1 新增：自绘标题栏 ===
        bool custom_titlebar = true; // 阶段B：默认自绘标题栏

        // === 渲染后端选择 ===
        // window_manager::create_window 据此选择适配器：sdl2（默认，全功能）/
        // opengl（RHI GL）等。缺省保持历史行为不变。
        ui_backend_type render_backend = ui_backend_type::sdl2;
    };

}
