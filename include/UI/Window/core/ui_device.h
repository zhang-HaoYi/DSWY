#pragma once

#include "ui_types.h"
#include "ui_renderer.h"
#include <memory>

namespace ui {

    // UI 设备抽象接口
    class ui_device {
    public:
        virtual ~ui_device() = default;

        // ===== 资源创建 =====

        // 创建纹理
        virtual std::unique_ptr<ui_texture> create_texture(int width, int height, texture_format format) = 0;

        // 从文件加载纹理
        virtual std::unique_ptr<ui_texture> load_texture(const std::string& path) = 0;

        // 创建字体
        virtual std::unique_ptr<ui_font> create_font(const std::string& path, int size) = 0;

        // 创建默认字体
        virtual std::unique_ptr<ui_font> create_default_font(int size) = 0;

        // 获取默认字体（不拥有所有权）
        virtual ui_font* get_default_font() { return nullptr; }

        // ===== 渲染器访问 =====

        // 获取渲染器
        virtual ui_renderer* get_renderer() = 0;

        // ===== 资源统计 =====

        // 获取纹理数量
        virtual size_t get_texture_count() const = 0;

        // 获取字体数量
        virtual size_t get_font_count() const = 0;

        // 获取内存使用量（字节）
        virtual size_t get_memory_usage() const = 0;

        // ===== 设备信息 =====

        // 获取设备名称
        virtual std::string get_device_name() const = 0;

        // 获取后端类型
        virtual ui_backend_type get_backend_type() const = 0;

        // 检查功能支持
        virtual bool is_feature_supported(const std::string& feature) const = 0;
    };

    // 设备创建器类型（保留用于向后兼容）
    using ui_device_creator = std::function<std::unique_ptr<ui_device>()>;

}
