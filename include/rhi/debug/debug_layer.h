#pragma once

/**
 * @file debug_layer.h
 * @brief RHI调试层包装器
 * 
 * 提供统一的调试层创建接口，包装上下文和设备
 */

#include "debug_device.h"
#include "debug_resource.h"
#include "debug_macros.h"
#include "../context.h"
#include <memory>

namespace rhi {
namespace debug {

// 调试上下文包装器
class debug_context : public context {
public:
    debug_context(std::unique_ptr<context> inner_context)
        : inner(std::move(inner_context)) {
        RHI_DEBUG_INFO("调试上下文已创建");
    }

    ~debug_context() override {
        RHI_DEBUG_INFO("调试上下文已销毁");
    }

    bool initialize() override {
        RHI_DEBUG_API_CALL("context::initialize");
        
        try {
            bool result = inner->initialize();
            if (result) {
                RHI_DEBUG_INFO("上下文初始化成功");
            } else {
                RHI_DEBUG_ERROR("上下文初始化失败");
            }
            return result;
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("上下文初始化异常: ") + e.what());
            throw;
        }
    }

    void shutdown() override {
        RHI_DEBUG_API_CALL("context::shutdown");
        
        // 在关闭前检查资源泄漏
        RHI_DEBUG_INFO("检查资源泄漏...");
        resource_tracker::get_instance().check_leaks();
        
        inner->shutdown();
        RHI_DEBUG_INFO("上下文已关闭");
    }

    std::unique_ptr<device> get_device() override {
        RHI_DEBUG_API_CALL("context::get_device");
        
        auto inner_device = inner->get_device();
        return std::make_unique<debug_device>(std::move(inner_device));
    }

    backend_type get_backend_type() const override {
        return inner->get_backend_type();
    }

    bool is_valid() const override {
        return inner->is_valid();
    }

    context* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<context> inner;
};

// 调试层工厂类
class debug_layer {
public:
    // 创建调试上下文
    static std::unique_ptr<context> create_debug_context(backend_type type) {
        RHI_DEBUG_INFO("创建调试上下文 - 后端类型: " + backend_type_to_string(type));
        
        auto inner_context = context_factory::create(type);
        return std::make_unique<debug_context>(std::move(inner_context));
    }

    // 包装现有上下文
    static std::unique_ptr<context> wrap_context(std::unique_ptr<context> ctx) {
        RHI_DEBUG_INFO("包装现有上下文");
        return std::make_unique<debug_context>(std::move(ctx));
    }

    // 包装现有设备
    static std::unique_ptr<device> wrap_device(std::unique_ptr<device> dev) {
        RHI_DEBUG_INFO("包装现有设备");
        return std::make_unique<debug_device>(std::move(dev));
    }

    // 获取资源追踪器
    static resource_tracker& get_resource_tracker() {
        return resource_tracker::get_instance();
    }

    // 检查资源泄漏
    static void check_resource_leaks() {
        resource_tracker::get_instance().check_leaks();
    }

    // 获取资源统计信息
    static resource_tracker::resource_statistics get_resource_statistics() {
        return resource_tracker::get_instance().get_statistics();
    }

    // 清空资源追踪记录
    static void clear_resource_tracking() {
        resource_tracker::get_instance().clear();
    }

    // 设置调试级别
    static void set_debug_level(debug_level level) {
        rhi::debug::set_debug_level(level);
    }

    // 获取调试级别
    static debug_level get_debug_level() {
        return rhi::debug::get_debug_level();
    }

    // 检查调试模式是否启用
    static bool is_debug_enabled() {
        return rhi::debug::is_debug_enabled();
    }

private:
    // 后端类型转字符串
    static std::string backend_type_to_string(backend_type type) {
        switch (type) {
            case backend_type::opengl: return "OpenGL";
            case backend_type::vulkan: return "Vulkan";
            case backend_type::directx12: return "DirectX12";
            case backend_type::metal: return "Metal";
            case backend_type::webui: return "WebUI";
            default: return "Unknown";
        }
    }
};

// 全局便捷函数
inline std::unique_ptr<context> create_debug_context(backend_type type) {
    return debug_layer::create_debug_context(type);
}

inline void check_rhi_resource_leaks() {
    debug_layer::check_resource_leaks();
}

inline resource_tracker::resource_statistics get_rhi_resource_statistics() {
    return debug_layer::get_resource_statistics();
}

inline void set_rhi_debug_level(debug_level level) {
    debug_layer::set_debug_level(level);
}

inline debug_level get_rhi_debug_level() {
    return debug_layer::get_debug_level();
}

} // namespace debug
} // namespace rhi
