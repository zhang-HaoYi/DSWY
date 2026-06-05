#pragma once

#include "types.h"
#include <memory>
#include <unordered_map>
#include <functional>

namespace rhi {

    class context; // 前向声明

    /**
     * @brief 后端注册中心（单例）
     * 
     * 管理渲染后端的自动注册和创建。各后端（OpenGL、DX12 等）通过
     * backend_auto_register 的静态全局实例自动注册到此类中。
     * 
     * @warning clear() 方法会移除所有已注册的后端工厂，通常在进程退出
     * 时由静态析构调用。在运行时调用 clear() 将导致所有后端创建失败，
     * 除非重新注册。
     */
    class backend_registry {
    public:
        using context_creator = std::function<std::unique_ptr<context>()>;

        static backend_registry& instance() {
            static backend_registry registry;
            return registry;
        }

        void register_backend(backend_type type, context_creator creator) {
            if (m_creators.find(type) == m_creators.end()) {
                m_creators[type] = std::move(creator);
            }
        }

        bool is_backend_registered(backend_type type) const {
            return m_creators.find(type) != m_creators.end();
        }

        std::unique_ptr<context> create_context(backend_type type) {
            auto it = m_creators.find(type);
            if (it != m_creators.end()) {
                return it->second();
            }
            throw rhi_error("未注册的渲染后端类型");
        }

        std::vector<backend_type> get_registered_types() const {
            std::vector<backend_type> types;
            types.reserve(m_creators.size());
            for (const auto& pair : m_creators) {
                types.push_back(pair.first);
            }
            return types;
        }

        void clear() {
            m_creators.clear();
        }

    private:
        backend_registry() = default;
        ~backend_registry() = default;
        backend_registry(const backend_registry&) = delete;
        backend_registry& operator=(const backend_registry&) = delete;

        std::unordered_map<backend_type, context_creator> m_creators;
    };

    /**
     * @brief 后端自动注册辅助类
     * 
     * 使用静态全局实例实现后端的自动注册。在对应后端的源文件中定义
     * 全局实例即可在程序启动时完成注册：
     * 
     * @code
     * // gl_context.cpp
     * static backend_auto_register gl_reg(backend_type::opengl, 
     *     []() -> std::unique_ptr<context> { return std::make_unique<gl_context>(); });
     * @endcode
     */
    class backend_auto_register {
    public:
        backend_auto_register(backend_type type, backend_registry::context_creator creator) {
            backend_registry::instance().register_backend(type, std::move(creator));
        }
    };

}
