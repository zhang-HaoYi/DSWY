#pragma once

#include "../core/ui_types.h"
#include "../core/ui_context.h"
#include "../core/ui_device.h"
#include <memory>
#include <unordered_map>
#include <functional>
#include <vector>

namespace ui {

    // UI 后端注册器 - 用于解耦 UI 核心层与具体后端实现
    // 设计理念与 RHI 的 backend_registry 保持一致
    class ui_backend_registry {
    public:
        using context_creator = std::function<std::unique_ptr<ui_context>()>;
        using device_creator = std::function<std::unique_ptr<ui_device>()>;

        // 获取全局单例
        static ui_backend_registry& instance() {
            static ui_backend_registry registry;
            return registry;
        }

        // ===== 后端注册 =====

        // 注册后端（同时注册上下文和设备创建器）
        void register_backend(ui_backend_type type, 
                             context_creator ctx_creator,
                             device_creator dev_creator) {
            m_context_creators[type] = std::move(ctx_creator);
            m_device_creators[type] = std::move(dev_creator);
        }

        // 仅注册上下文创建器
        void register_context_creator(ui_backend_type type, context_creator creator) {
            m_context_creators[type] = std::move(creator);
        }

        // 仅注册设备创建器
        void register_device_creator(ui_backend_type type, device_creator creator) {
            m_device_creators[type] = std::move(creator);
        }

        // ===== 后端查询 =====

        // 检查后端是否已注册
        bool is_backend_registered(ui_backend_type type) const {
            return m_context_creators.find(type) != m_context_creators.end();
        }

        // 检查上下文创建器是否已注册
        bool is_context_creator_registered(ui_backend_type type) const {
            return m_context_creators.find(type) != m_context_creators.end();
        }

        // 检查设备创建器是否已注册
        bool is_device_creator_registered(ui_backend_type type) const {
            return m_device_creators.find(type) != m_device_creators.end();
        }

        // ===== 后端创建 =====

        // 创建后端上下文
        std::unique_ptr<ui_context> create_context(ui_backend_type type) {
            auto it = m_context_creators.find(type);
            if (it != m_context_creators.end()) {
                return it->second();
            }
            throw ui_error("未注册的 UI 后端类型: " + std::to_string(static_cast<int>(type)));
        }

        // 创建后端设备
        std::unique_ptr<ui_device> create_device(ui_backend_type type) {
            auto it = m_device_creators.find(type);
            if (it != m_device_creators.end()) {
                return it->second();
            }
            throw ui_error("未注册的 UI 设备类型: " + std::to_string(static_cast<int>(type)));
        }

        // ===== 后端列表 =====

        // 获取已注册的所有后端类型列表
        std::vector<ui_backend_type> get_registered_types() const {
            std::vector<ui_backend_type> types;
            types.reserve(m_context_creators.size());
            for (const auto& [type, _] : m_context_creators) {
                types.push_back(type);
            }
            return types;
        }

        // 获取已注册的后端数量
        size_t get_backend_count() const {
            return m_context_creators.size();
        }

        // ===== 清理 =====

        // 清除所有注册
        void clear() {
            m_context_creators.clear();
            m_device_creators.clear();
        }

        // 清除指定后端
        void unregister_backend(ui_backend_type type) {
            m_context_creators.erase(type);
            m_device_creators.erase(type);
        }

    private:
        ui_backend_registry() = default;
        ~ui_backend_registry() = default;
        ui_backend_registry(const ui_backend_registry&) = delete;
        ui_backend_registry& operator=(const ui_backend_registry&) = delete;

        std::unordered_map<ui_backend_type, context_creator> m_context_creators;
        std::unordered_map<ui_backend_type, device_creator> m_device_creators;
    };

    // 后端自动注册辅助类
    // 使用方式：
    // static ui_backend_auto_register sdl2_reg(
    //     ui_backend_type::sdl2,
    //     []() { return std::make_unique<sdl2_context>(); },
    //     []() { return std::make_unique<sdl2_device>(); }
    // );
    class ui_backend_auto_register {
    public:
        ui_backend_auto_register(ui_backend_type type,
                                ui_backend_registry::context_creator ctx_creator,
                                ui_backend_registry::device_creator dev_creator) {
            ui_backend_registry::instance().register_backend(type, 
                std::move(ctx_creator), 
                std::move(dev_creator));
        }
    };

    // 初始化所有可用后端
    inline void register_all_backends() {
        // SDL2 后端
        #if defined(UI_BACKEND_SDL2)
        // 由 sdl2_backend.cpp 中的静态注册器完成
        #endif

        // OpenGL 后端
        #if defined(UI_BACKEND_OPENGL)
        // 由 opengl_backend.cpp 中的静态注册器完成
        #endif

        // WebUI 后端
        #if defined(UI_BACKEND_WEBUI)
        // 由 webui_backend.cpp 中的静态注册器完成
        #endif
    }

    // 快速创建 UI 上下文的辅助函数（通过后端注册器）
    inline std::unique_ptr<ui_context> create_context(ui_backend_type type) {
        return ui_backend_registry::instance().create_context(type);
    }

}
