#ifndef MYLIB_UI_WINDOW_THEME_H
#define MYLIB_UI_WINDOW_THEME_H

#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include "utils/color.h"
#include "window_theme.h"

namespace ui {

    // ============================================================
    // 设计语言品牌
    // ============================================================
    enum class theme_brand {
        fluent,     // Microsoft Fluent Design
        material    // Google Material Design
    };

    // ============================================================
    // 主题类型
    // ============================================================
    enum class theme_type {
        light,
        dark,
        high_contrast,
        custom
    };

    // ============================================================
    // 主题调色板 —— 设计令牌体系
    // ============================================================
    struct theme_palette {
        // === 主色 ===
        color primary;          // 主色 (#0078D4 Fluent / #6200EE Material)
        color on_primary;       // 主色上的文字/图标 (一般为 white)
        color primary_container;   // 主色容器色（浅色variant）
        color on_primary_container;

        // === 次要色 ===
        color secondary;
        color on_secondary;
        color secondary_container;
        color on_secondary_container;

        // === 背景/表面 ===
        color background;        // 窗口背景
        color on_background;     // 背景上的文字
        color surface;           // 面板/卡片表面色
        color on_surface;        // 表面文字
        color surface_variant;   // 表面变体（hover行、次要面板）
        color on_surface_variant;

        // === 边框/分隔 ===
        color outline;           // 边框/分隔线色
        color outline_variant;   // 更淡的边框

        // === 错误 ===
        color error;
        color on_error;

        // === 阴影 ===
        color shadow;            // 阴影基色 (带alpha)

        // === 辅助 ===
        color scrim;             // 遮罩层 (带alpha)
    };

    // ============================================================
    // 排版体系
    // ============================================================
    struct theme_typography {
        int headline_size = 20;
        int headline_weight = 700;     // Bold
        int subtitle_size = 16;
        int subtitle_weight = 600;     // SemiBold
        int body_size = 14;
        int body_weight = 400;         // Regular
        int caption_size = 12;
        int caption_weight = 400;
        int button_size = 14;
        int button_weight = 500;       // Medium
    };

    // ============================================================
    // 度量体系
    // ============================================================
    struct theme_metrics {
        int spacing_unit = 4;          // 基础网格 4px

        // 圆角
        int border_radius_sm = 4;      // 小圆角
        int border_radius_md = 8;      // 中圆角
        int border_radius_lg = 12;     // 大圆角

        // Material Design 风格阴影层级（偏移量 px）
        int elevation_offset[6] = { 0, 1, 2, 3, 4, 6 };
        // 各层级系数 (用于 multiply shadow alpha)
        float elevation_opacity[6] = { 0.0f, 0.12f, 0.16f, 0.20f, 0.24f, 0.28f };
    };

    // ============================================================
    // 完整主题
    // ============================================================
    struct theme {
        std::string name;            // 主题名称
        theme_brand brand;           // 设计语言
        theme_type type;             // 深浅
        theme_palette palette;
        theme_typography typography;
        theme_metrics metrics;
    };

    // ============================================================
    // 内置主题 Factory
    // ============================================================
    namespace builtin_themes {

        inline theme make_fluent_light() {
            theme t;
            t.name = "Fluent Light";
            t.brand = theme_brand::fluent;
            t.type = theme_type::light;

            t.palette.primary              = color::from_hex(0x0078D4);
            t.palette.on_primary           = color::from_hex(0xFFFFFF);
            t.palette.primary_container    = color::from_hex(0xDEECF9);
            t.palette.on_primary_container = color::from_hex(0x001F33);

            t.palette.secondary        = color::from_hex(0x605B71);
            t.palette.on_secondary     = color::from_hex(0xFFFFFF);
            t.palette.secondary_container = color::from_hex(0xE8DEF8);
            t.palette.on_secondary_container = color::from_hex(0x1D192B);

            t.palette.background    = color::from_hex(0xF5F5F5);
            t.palette.on_background = color::from_hex(0x1A1A1A);
            t.palette.surface       = color::from_hex(0xFFFFFF);
            t.palette.on_surface    = color::from_hex(0x1A1A1A);
            t.palette.surface_variant = color::from_hex(0xE8E8E8);
            t.palette.on_surface_variant = color::from_hex(0x4A4A4A);

            t.palette.outline         = color::from_hex(0xC0C0C0);
            t.palette.outline_variant = color::from_hex(0xE0E0E0);

            t.palette.error    = color::from_hex(0xD32F2F);
            t.palette.on_error = color::from_hex(0xFFFFFF);

            t.palette.shadow = color::from_hex(0x00000028);
            t.palette.scrim  = color::from_hex(0x00000066);

            t.typography = {};
            t.metrics = {};
            t.metrics.border_radius_sm = 2;   // Fluent 更锐利
            t.metrics.border_radius_md = 4;
            t.metrics.border_radius_lg = 8;
            return t;
        }

        inline theme make_fluent_dark() {
            theme t = make_fluent_light();
            t.name = "Fluent Dark";
            t.type = theme_type::dark;

            t.palette.primary              = color::from_hex(0x60CDFF);
            t.palette.on_primary           = color::from_hex(0x001F33);
            t.palette.primary_container    = color::from_hex(0x004D7A);
            t.palette.on_primary_container = color::from_hex(0xDEECF9);

            t.palette.secondary        = color::from_hex(0xCEC4DB);
            t.palette.on_secondary     = color::from_hex(0x332D41);
            t.palette.secondary_container = color::from_hex(0x4A4458);
            t.palette.on_secondary_container = color::from_hex(0xE8DEF8);

            t.palette.background    = color::from_hex(0x1E1E1E);
            t.palette.on_background = color::from_hex(0xE0E0E0);
            t.palette.surface       = color::from_hex(0x2D2D30);
            t.palette.on_surface    = color::from_hex(0xE0E0E0);
            t.palette.surface_variant = color::from_hex(0x3C3C3C);
            t.palette.on_surface_variant = color::from_hex(0xAAAAAA);

            t.palette.outline         = color::from_hex(0x4A4A4A);
            t.palette.outline_variant = color::from_hex(0x3A3A3A);

            t.palette.error    = color::from_hex(0xEF5350);
            t.palette.on_error = color::from_hex(0x601410);

            t.palette.shadow = color::from_hex(0x00000066);
            t.palette.scrim  = color::from_hex(0x000000AA);
            return t;
        }

        inline theme make_material_light() {
            theme t;
            t.name = "Material Light";
            t.brand = theme_brand::material;
            t.type = theme_type::light;

            t.palette.primary              = color::from_hex(0x6200EE);
            t.palette.on_primary           = color::from_hex(0xFFFFFF);
            t.palette.primary_container    = color::from_hex(0xEADDFF);
            t.palette.on_primary_container = color::from_hex(0x21005E);

            t.palette.secondary        = color::from_hex(0x625B71);
            t.palette.on_secondary     = color::from_hex(0xFFFFFF);
            t.palette.secondary_container = color::from_hex(0xE8DEF8);
            t.palette.on_secondary_container = color::from_hex(0x1D192B);

            t.palette.background    = color::from_hex(0xFAFAFA);
            t.palette.on_background = color::from_hex(0x1C1B1F);
            t.palette.surface       = color::from_hex(0xFFFFFF);
            t.palette.on_surface    = color::from_hex(0x1C1B1F);
            t.palette.surface_variant = color::from_hex(0xE7E0EC);
            t.palette.on_surface_variant = color::from_hex(0x49454F);

            t.palette.outline         = color::from_hex(0xCAC4D0);
            t.palette.outline_variant = color::from_hex(0xE7E0EC);

            t.palette.error    = color::from_hex(0xB3261E);
            t.palette.on_error = color::from_hex(0xFFFFFF);

            t.palette.shadow = color::from_hex(0x00000030);
            t.palette.scrim  = color::from_hex(0x00000080);

            t.metrics.border_radius_sm = 4;
            t.metrics.border_radius_md = 8;
            t.metrics.border_radius_lg = 12;
            return t;
        }

        inline theme make_material_dark() {
            theme t = make_material_light();
            t.name = "Material Dark";
            t.type = theme_type::dark;

            t.palette.primary              = color::from_hex(0xBB86FC);
            t.palette.on_primary           = color::from_hex(0x381E72);
            t.palette.primary_container    = color::from_hex(0x4F378B);
            t.palette.on_primary_container = color::from_hex(0xEADDFF);

            t.palette.secondary        = color::from_hex(0xCCC2DC);
            t.palette.on_secondary     = color::from_hex(0x332D41);
            t.palette.secondary_container = color::from_hex(0x4A4458);
            t.palette.on_secondary_container = color::from_hex(0xE8DEF8);

            t.palette.background    = color::from_hex(0x121212);
            t.palette.on_background = color::from_hex(0xE6E1E5);
            t.palette.surface       = color::from_hex(0x1E1E1E);
            t.palette.on_surface    = color::from_hex(0xE6E1E5);
            t.palette.surface_variant = color::from_hex(0x2D2D2D);
            t.palette.on_surface_variant = color::from_hex(0xCAC4D0);

            t.palette.outline         = color::from_hex(0x49454F);
            t.palette.outline_variant = color::from_hex(0x2D2D2D);

            t.palette.error    = color::from_hex(0xCF6679);
            t.palette.on_error = color::from_hex(0x601410);

            t.palette.shadow = color::from_hex(0x00000080);
            t.palette.scrim  = color::from_hex(0x000000CC);
            return t;
        }

    } // namespace builtin_themes

    // ============================================================
    // 主题管理器（单例）
    // ============================================================
    class theme_manager {
    public:
        using change_callback = std::function<void(const theme&)>;

        static theme_manager& get() {
            static theme_manager instance;
            return instance;
        }

        // 注册/设置主题
        void register_theme(const std::string& name, const theme& t) {
            // 替换已有或新增
            for (auto& [n, th] : m_themes) {
                if (n == name) { th = t; return; }
            }
            m_themes.emplace_back(name, t);
        }

        // 激活主题（Phase 4 集成窗口主题）
        bool set_active(const std::string& name) {
            for (const auto& [n, t] : m_themes) {
                if (n == name) {
                    m_active = &t;
                    // 根据主题类型自动选择窗口主题
                    if (t.type == theme_type::dark) {
                        m_window_theme = window_theme_manager::fluent_dark();
                    } else {
                        m_window_theme = window_theme_manager::fluent_light();
                    }
                    notify();
                    return true;
                }
            }
            return false;
        }

        const window_theme& active_window_theme() const { return m_window_theme; }
        void set_window_theme(const window_theme& wt) { m_window_theme = wt; }

        const theme& active() const {
            return m_active ? *m_active : m_themes[0].second;
        }

        const theme_palette& palette() const { return active().palette; }
        const theme_typography& typography() const { return active().typography; }
        const theme_metrics& metrics() const { return active().metrics; }

        // 主题列表
        const std::vector<std::pair<std::string, theme>>& themes() const { return m_themes; }

        // 切换回调
        void on_changed(change_callback cb) { m_callbacks.push_back(std::move(cb)); }

        // 内置主题快速激活
        bool set_fluent_light() { return set_active("Fluent Light"); }
        bool set_fluent_dark()  { return set_active("Fluent Dark"); }
        bool set_material_light() { return set_active("Material Light"); }
        bool set_material_dark()  { return set_active("Material Dark"); }

        // 切换明暗（在同品牌内切换）
        void toggle_light_dark() {
            const auto& cur = active();
            if (cur.type == theme_type::light) {
                if (cur.brand == theme_brand::fluent) set_fluent_dark();
                else set_material_dark();
            } else {
                if (cur.brand == theme_brand::fluent) set_fluent_light();
                else set_material_light();
            }
        }

        // 初始化（注册内置主题）
        void init() {
            if (!m_themes.empty()) return;
            register_theme("Fluent Light", builtin_themes::make_fluent_light());
            register_theme("Fluent Dark", builtin_themes::make_fluent_dark());
            register_theme("Material Light", builtin_themes::make_material_light());
            register_theme("Material Dark", builtin_themes::make_material_dark());
            set_active("Fluent Light"); // 默认 Fluent Light（同时初始化 m_window_theme）
        }

    private:
        theme_manager() = default;
        ~theme_manager() = default;
        theme_manager(const theme_manager&) = delete;
        theme_manager& operator=(const theme_manager&) = delete;

        void notify() {
            for (auto& cb : m_callbacks) {
                if (cb) cb(active());
            }
        }

        std::vector<std::pair<std::string, theme>> m_themes;
        const theme* m_active = nullptr;
        std::vector<change_callback> m_callbacks;
        ui::window_theme m_window_theme;
    };

} // namespace ui

#endif // MYLIB_UI_WINDOW_THEME_H
