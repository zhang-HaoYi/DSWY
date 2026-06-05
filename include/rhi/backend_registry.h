#pragma once

/**
 * @file backend_registry.h
 * @brief 渲染后端自动注册与工厂模式
 *
 * 实现基于单例的渲染后端注册中心（backend_registry），
 * 以及通过静态全局对象自动注册后端的辅助类（backend_auto_register）。
 *
 * ## 工作流程
 *
 * 1. 各后端在各自的 .cpp 源文件中定义静态 backend_auto_register 全局实例
 * 2. 程序启动时，静态初始化阶段自动调用注册函数
 * 3. context_factory 通过 backend_registry 查询并创建对应后端的 context 实例
 *
 * 此机制使得新增后端只需添加源文件，无需修改注册中心代码。
 *
 * @see rhi::backend_registry
 * @see rhi::backend_auto_register
 * @see rhi::context_factory
 */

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

        /**
         * @brief 注册一个渲染后端工厂
         * @param type    后端类型（opengl、dx12、vulkan 等）
         * @param creator 该后端的 context 工厂函数
         *
         * 同一后端类型只能注册一次，重复注册将被忽略。
         * 通常由 backend_auto_register 的静态全局实例自动调用。
         */
        void register_backend(backend_type type, context_creator creator) {
            if (m_creators.find(type) == m_creators.end()) {
                m_creators[type] = std::move(creator);
            }
        }

        /**
         * @brief 检查指定后端是否已注册
         * @param type 后端类型
         * @return true 已注册；false 未注册
         */
        bool is_backend_registered(backend_type type) const {
            return m_creators.find(type) != m_creators.end();
        }

        /**
         * @brief 创建指定后端的渲染上下文
         * @param type 后端类型
         * @return 新创建的 context 实例
         * @throws rhi_error 若指定后端未注册
         */
        std::unique_ptr<context> create_context(backend_type type) {
            auto it = m_creators.find(type);
            if (it != m_creators.end()) {
                return it->second();
            }
            throw rhi_error("未注册的渲染后端类型");
        }

        /**
         * @brief 获取所有已注册的后端类型列表
         * @return 包含所有已注册后端类型的 vector
         */
        std::vector<backend_type> get_registered_types() const {
            std::vector<backend_type> types;
            types.reserve(m_creators.size());
            for (const auto& pair : m_creators) {
                types.push_back(pair.first);
            }
            return types;
        }

        /**
         * @brief 清空所有已注册的后端工厂
         * @warning 此操作会销毁所有已注册的后端工厂，此后所有
         *          create_context() 调用将抛异常，除非重新注册。
         *          通常在进程退出时由静态析构调用，不建议在运行时调用。
         */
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
