#pragma once

// 图片控件
// 支持从文件加载、直接设置纹理指针，多种缩放模式

#include "../base.h"
#include "layout.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include "../../core/ui_types.h"   // ui_scale_mode
#include <string>
#include <memory>

namespace ui {
namespace control {

// 图片样式结构体
struct image_style : public style {
    color fallback_color = color::transparent(); // 默认取 theme.palette.surface_variant
    color tint_color = color::transparent();      // 默认无色（不染色）

    void apply_image_theme() {
        auto& pal = theme_manager::get().palette();
        if (fallback_color.a == 0) fallback_color = pal.surface_variant;
        if (bg_color.a == 0) bg_color = color::transparent();  // 使用 bg_color（继承自 style）
        if (border_color.a == 0) border_color = color::transparent();
        border_radius = theme_manager::get().metrics().border_radius_sm;
    }
};

class image : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::image;
    }

    static control_base* create() { return new image(); }

    image() = default;

    ~image() override = default;

    control_type get_type() const override {
        return control_type::image;
    }

    // ===== 图片源管理 =====
    // P2-1: 使用 shared_ptr 防止外部释放后悬垂
    void set_texture(std::shared_ptr<ui_texture> tex) {
        texture_ = std::move(tex);
        path_.clear();
    }

    // 兼容旧接口：接受裸指针（不获取所有权）
    void set_texture(ui_texture* tex) {
        texture_.reset();  // 释放旧的（如果有）
        raw_texture_ = tex;
    }

    ui_texture* get_texture() const {
        return texture_ ? texture_.get() : raw_texture_;
    }

    void load_from_file(const std::string& filepath) {
        path_ = filepath;
        texture_.reset();
        raw_texture_ = nullptr;
    }

    const std::string& path() const { return path_; }

    // ===== 缩放模式 =====
    void set_scale_mode(ui_scale_mode mode) { scale_mode_ = mode; }
    ui_scale_mode scale_mode() const { return scale_mode_; }

    // ===== 源区域（截取图片部分区域） =====
    void set_source_rect(const rect& src) { source_rect_ = src; }
    const rect& source_rect() const { return source_rect_; }
    bool has_source_rect() const { return has_source_rect_; }
    void clear_source_rect() { has_source_rect_ = false; }

    // ===== 样式设置 =====
    void set_style(const image_style& s) { style_ = s; }
    const image_style& get_style() const { return style_; }
    image_style& get_style() { return style_; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_image_theme();

        auto* tex = get_texture();

        // 如果没有纹理且没有路径，绘制占位背景
        if (!tex && path_.empty()) {
            renderer->draw_rounded_rect(bounds_, style_.border_radius, style_.fallback_color, style_.border_color, 1);
            return;
        }

        // 如果有路径但未加载纹理，尝试加载（需要通过 ui_device）
        // 注意：create_texture_from_file 不在 ui_renderer 接口中
        // 暂时跳过自动加载，显示占位
        if (!tex && !path_.empty()) {
            renderer->draw_rounded_rect(bounds_, style_.border_radius, style_.fallback_color, style_.border_color, 1);
            return;
        }

        if (!tex) return;

        // 根据缩放模式计算绘制目标区域
        rect dst = calc_dst_rect(tex);

        // 先绘制背景（圆角区域背景）
        renderer->draw_rounded_rect(bounds_, style_.border_radius, style_.bg_color, style_.border_color, style_.border_width > 0 ? 1 : 0);

        // 启用裁剪以保持圆角效果
        renderer->push_scissor(dst);

        // 使用 draw_image 替代 draw_texture（高层 API）
        renderer->draw_image(tex, dst, scale_mode_, 0.0f, style_.tint_color);

        renderer->pop_scissor();
    }

protected:
    // 计算目标绘制区域（保持宽高比或拉伸）
    rect calc_dst_rect(ui_texture* tex) {
        if (!tex) return bounds_;

        // 假设纹理尺寸与 bounds 相同（简化实现）
        int tex_w = bounds_.width;
        int tex_h = bounds_.height;
        if (tex_w <= 0 || tex_h <= 0) return bounds_;

        float tex_aspect = static_cast<float>(tex_w) / static_cast<float>(tex_h);
        int bw = bounds_.width;
        int bh = bounds_.height;

        switch (scale_mode_) {
        case ui_scale_mode::stretch:
            return bounds_;

        case ui_scale_mode::fit:
            if (tex_aspect > static_cast<float>(bw) / static_cast<float>(bh)) {
                int w = bw;
                int h = static_cast<int>(bw / tex_aspect);
                return rect(bounds_.x, bounds_.y + (bh - h) / 2, w, h);
            } else {
                int h = bh;
                int w = static_cast<int>(bh * tex_aspect);
                return rect(bounds_.x + (bw - w) / 2, bounds_.y, w, h);
            }

        case ui_scale_mode::fill:
            if (tex_aspect > static_cast<float>(bw) / static_cast<float>(bh)) {
                int h = bh;
                int w = static_cast<int>(bh * tex_aspect);
                return rect(bounds_.x + (bw - w) / 2, bounds_.y, w, h);
            } else {
                int w = bw;
                int h = static_cast<int>(bw / tex_aspect);
                return rect(bounds_.x, bounds_.y + (bh - h) / 2, w, h);
            }

        case ui_scale_mode::center:
        default:
            return rect(bounds_.x + (bw - tex_w) / 2,
                       bounds_.y + (bh - tex_h) / 2,
                       tex_w, tex_h);
        }
    }

    std::string path_;
    std::shared_ptr<ui_texture> texture_;  // P2-1: 共享所有权，防悬垂
    ui_texture* raw_texture_ = nullptr;     // 兼容旧接口（不拥有所有权）
    ui_scale_mode scale_mode_ = ui_scale_mode::fit;
    rect source_rect_;
    bool has_source_rect_ = false;
    image_style style_;
};

} // namespace control
} // namespace ui
