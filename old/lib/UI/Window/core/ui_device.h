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

    // 设备创建器
    class ui_device_factory {
    public:
        using device_creator = std::function<std::unique_ptr<ui_device>()>;

        // 注册设备创建器
        static void register_device(ui_backend_type type, device_creator creator) {
            get_creators()[type] = std::move(creator);
        }

        // 创建设备
        static std::unique_ptr<ui_device> create_device(ui_backend_type type) {
            auto it = get_creators().find(type);
            if (it != get_creators().end()) {
                return it->second();
            }
            throw ui_error("未注册的 UI 设备类型: " + std::to_string(static_cast<int>(type)));
        }

        // 检查设备是否已注册
        static bool is_device_registered(ui_backend_type type) {
            return get_creators().find(type) != get_creators().end();
        }

    private:
        static std::unordered_map<ui_backend_type, device_creator>& get_creators() {
            static std::unordered_map<ui_backend_type, device_creator> creators;
            return creators;
        }
    };

}
