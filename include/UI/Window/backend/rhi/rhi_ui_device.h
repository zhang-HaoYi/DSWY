#pragma once

#include "../../core/ui_device.h"
#include "../../core/ui_renderer.h"
#include "rhi_ui_texture_impl.h"
#include "rhi_ui_font_impl.h"
#include "../../../../message/print.hpp"
#include <memory>
#include <unordered_map>
#include <string>
#include <mutex>

namespace ui {

    /**
     * @class rhi_ui_device
     * @brief RHI UI 后端设备实现
     * 
     * 继承自 ui_device，基于 OpenGL 管理 UI 渲染所需的 GPU 资源，包括：
     * - 纹理（rhi_ui_texture）：加载、创建、内存统计
     * - 字体（rhi_ui_font_impl）：从文件加载或创建默认字体
     * 
     * 线程安全：纹理和字体的计数器操作均受互斥锁保护。
     */
    class rhi_ui_device : public ui_device {
    public:
        rhi_ui_device() : m_renderer(nullptr) {
            print(MES::_inf, "<RHI_Device> 设备初始化完成");
        }

        ~rhi_ui_device() override = default;

        // ===== ui_device 接口实现 =====

        /**
         * @brief 创建指定尺寸和格式的空白纹理
         * @param width  纹理宽度（像素），必须 > 0
         * @param height 纹理高度（像素），必须 > 0
         * @param format 纹理像素格式
         * @return 成功返回纹理对象指针，失败返回 nullptr
         */
        std::unique_ptr<ui_texture> create_texture(int width, int height, texture_format format) override {
            if (width <= 0 || height <= 0) {
                print(MES::_err, "<RHI_Device> 创建纹理失败: 无效参数");
                return nullptr;
            }

            auto tex = std::make_unique<rhi_ui_texture>(width, height, format);
            if (!tex->is_valid()) return nullptr;

            std::lock_guard lock(m_texture_mutex);
            m_texture_count++;
            m_total_memory += tex->get_memory_size();
            return std::move(tex);
        }

        /**
         * @brief 从文件路径加载纹理
         * @param path 纹理文件路径（支持常见图片格式）
         * @return 成功返回纹理对象指针，加载失败返回 nullptr
         */
        std::unique_ptr<ui_texture> load_texture(const std::string& path) override {
            auto tex = std::make_unique<rhi_ui_texture>(path);
            if (!tex->is_valid()) return nullptr;

            std::lock_guard lock(m_texture_mutex);
            m_texture_count++;
            m_total_memory += tex->get_memory_size();
            return std::move(tex);
        }

        /**
         * @brief 从字体文件创建指定字号的字体
         * @param path 字体文件路径（如 .ttf / .otf）
         * @param size 字体大小（像素）
         * @return 成功返回字体对象指针，加载失败返回 nullptr
         */
        std::unique_ptr<ui_font> create_font(const std::string& path, int size) override {
            auto font = std::make_unique<rhi_ui_font_impl>();
            if (!font->load(path, size)) {
                return nullptr;
            }
            std::lock_guard lock(m_font_mutex);
            m_font_count++;
            return font;
        }

        /**
         * @brief 创建默认字体的指定字号实例
         * @param size 字体大小（像素）
         * @return 成功返回字体对象指针，失败返回 nullptr
         */
        std::unique_ptr<ui_font> create_default_font(int size) override {
            auto font = std::make_unique<rhi_ui_font_impl>();
            if (!font->load("", size)) {
                return nullptr;
            }
            std::lock_guard lock(m_font_mutex);
            m_font_count++;
            return std::move(font);
        }

        ui_renderer* get_renderer() override {
            return m_renderer;
        }

        ui_font* get_default_font() override {
            if (!m_default_font_loaded) {
                m_default_font.load("", 16);
                m_default_font_loaded = true;
            }
            return &m_default_font;
        }

        size_t get_texture_count() const override {
            std::lock_guard lock(m_texture_mutex);
            return m_texture_count;
        }

        size_t get_font_count() const override {
            std::lock_guard lock(m_font_mutex);
            return m_font_count;
        }

        size_t get_memory_usage() const override {
            std::lock_guard lock(m_texture_mutex);
            return m_total_memory;
        }

        std::string get_device_name() const override {
            return m_device_name;
        }

        ui_backend_type get_backend_type() const override {
            return ui_backend_type::opengl;
        }

        bool is_feature_supported(const std::string& feature) const override {
            if (feature == "texture_2d") return true;
            if (feature == "font_rendering") return true;
            if (feature == "image_loading") return true;
            if (feature == "alpha_blending") return true;
            return false;
        }

        // ===== 扩展方法 =====

        /**
         * @brief 关联渲染器实例
         * @param renderer 指向 rhi_ui_renderer 的裸指针，设备不拥有其所有权
         */
        void set_renderer(ui_renderer* renderer) {
            m_renderer = renderer;
        }

        /**
         * @brief 获取默认字体的原始实现指针
         * @return 指向内部 rhi_ui_font_impl 的指针，用于需要直接访问实现细节的场景
         */
        rhi_ui_font_impl* get_default_font_impl() {
            return &m_default_font;
        }

    private:
        ui_renderer* m_renderer;
        rhi_ui_font_impl m_default_font;
        bool m_default_font_loaded = false;
        std::string m_device_name = "RHI UI Device";

        mutable std::mutex m_texture_mutex;
        size_t m_texture_count = 0;
        size_t m_total_memory = 0;

        mutable std::mutex m_font_mutex;
        size_t m_font_count = 0;
    };

}
