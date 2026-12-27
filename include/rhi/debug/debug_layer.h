#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// Whole-head #if DSWY_RHI_DEBUG_ENABLE wrap (R1b, plan section 6 R1 "C3 landing".)
// Closed state (DSWY_RHI_DEBUG_ENABLE == 0): this header contributes NO type, NO
// function and NO string -- the only shape that satisfies C3 zero-cost-when-off
// (R0 measured: sprinkling #if over individual print sites still left 669
// rhi::debug symbols in the closed-state obj).
// rhi_debug_config.h (macro layer) is included unconditionally BEFORE the #if:
// it is the single definition point of DSWY_RHI_DEBUG_ENABLE, and every header that
// writes RHI_TRACE must include it directly anyway (inclusion-order rule).
// Shape per plan section 6 R1 "C3 landing" (whole-head wrap overlay): #pragma once -> switch
// -> #if wrapping both the #include block and the namespace open/close. Wrapping
// only the inside of the namespaces unbalances the braces (C1075).
#include "rhi_debug_config.h"

#if DSWY_RHI_DEBUG_ENABLE // whole-head wrap: closed state => this header is empty

/**
 * @file debug_layer.h
 * @brief RHI调试层包装器
 * 
 * 提供统一的调试层创建接口，包装上下文和设备
 */

#include "debug_device.h"
#include "debug_resource.h"
#include "debug_macros.h"
#include "debug_exit_report.h"
#include "debug_hook.h"
#include "profiler.h"
#include "../context.h"
#include "../active_device.h"
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 调试上下文包装器
class debug_context : public context {
public:
    debug_context(std::unique_ptr<context> inner_context)
        : inner(std::move(inner_context)) {
        RHI_DEBUG_INFO("调试上下文已创建");
        // R2 任务 1：profiler 启停（编译期门控见整头 #if；此处只是启用态内的运行期动作）
        profiler::get_instance().initialize();
    }

    ~debug_context() override {
        // R2 任务 2（C6）：退出报告用直接 I/O 落地，幂等；显式 shutdown 已打过则空转。
        // 放在最前：此刻 inner 仍存活，资源计数与泄漏快照才是「关闭前」的真实值。
        // 本析构函数不调用任何 print / MES 入口（C6：历史 0xC0000409 / 0xC00005
        // 退出竞态）；profiler 的关闭走 quiet 形态（同样不打 message）。
        write_exit_report_once();
        profiler::get_instance().shutdown(/*quiet=*/true);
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

        // R2 任务 2（C6）：显式 shutdown 也输出一次退出报告（直接 I/O）；
        // 幂等闸门保证「shutdown + 析构」只打一份。
        write_exit_report_once();
        profiler::get_instance().shutdown(/*quiet=*/true);
        
        inner->shutdown();
        RHI_DEBUG_INFO("上下文已关闭");
    }

    std::unique_ptr<device> get_device() override {
        RHI_DEBUG_API_CALL("context::get_device");
        
        auto inner_device = inner->get_device();
        if (!inner_device) {
            return nullptr;
        }
        // C7（包装不破坏动态类型）：active device 恒指向 inner，不是 wrapper。
        // 否则 rhi::get_active_device() 拿到 debug_device*，下游
        // dynamic_cast<dx12_device*>（dx12_backend_register.cpp:36 的
        // resolve_active_dx12_target）一律失败 ⇒ perf_timeline 不可用。
        rhi::set_active_device(inner_device.get());
        if (!wrap_device_) {
            // 默认透明：不产生 debug_device。
            // 理由（实测约束）：debug_device 把 create_buffer/create_texture 的返回值
            // 换成 debug_buffer/debug_texture，而后端分派全靠 RTTI
            // （dx12_command.h:155 dynamic_cast<dx12_buffer*>、:746 <dx12_texture*>、
            //  dx12_descriptor_set.h:111/136、gl_command.h:277+），包装后这些 cast 全部
            // 返回 null ⇒ 抛 rhi_error("无效的缓冲区对象")。故包装必须显式开启
            // （set_device_wrapping(true)），默认走透明路径保住 C4。
            return inner_device;
        }
        return std::make_unique<debug_device>(std::move(inner_device));
    }

    backend_type get_backend_type() const override {
        return inner->get_backend_type();
    }

    bool is_valid() const override {
        return inner->is_valid();
    }

    context* get_inner() const { return inner.get(); }

    /// 解析出真正的（未被包装的）设备。
    ///
    /// C7：本包装器不参与 active device 解析——get_device() 在返回 wrapper 之前
    /// 就把 inner 设备登记为 active device（见该函数注释）。本函数是给「已持有
    /// debug_device 但需要拿回真实类型」的调用方用的逃生口：对 wrapper 做
    /// dynamic_cast<dx12_device*> 必然失败，应先 get_inner_device() 再转。
    static device* get_inner_device(device* maybe_wrapped) {
        if (auto* dbg = dynamic_cast<debug_device*>(maybe_wrapped)) {
            return dbg->get_inner();
        }
        return maybe_wrapped;
    }

    /// 开启/关闭设备包装（默认关闭 = 透明转发原生 device，见 get_device 注释）。
    /// 开启后 get_device() 返回 debug_device：API 调用追踪与资源登记生效，
    /// 但返回的资源对象也会被包装 ⇒ 后端 RTTI 分派会失效，仅适合调试用途。
    void set_device_wrapping(bool on) { wrap_device_ = on; }
    bool device_wrapping() const { return wrap_device_; }

private:
    std::unique_ptr<context> inner;
    bool wrap_device_ = false;
};

// 调试层工厂类
class debug_layer {
public:
    // 创建调试上下文
    static std::unique_ptr<context> create_debug_context(backend_type type) {
        RHI_DEBUG_INFO("创建调试上下文 - 后端类型: " + backend_type_to_string(type));
        
        auto inner_context = context_factory::create(type);
        if (!inner_context) return nullptr;
        return std::make_unique<debug_context>(std::move(inner_context));
    }

    // 包装现有上下文
    static std::unique_ptr<context> wrap_context(std::unique_ptr<context> ctx) {
        if (!ctx) return nullptr;
        RHI_DEBUG_INFO("包装现有上下文");
        return std::make_unique<debug_context>(std::move(ctx));
    }

    // 包装现有设备
    static std::unique_ptr<device> wrap_device(std::unique_ptr<device> dev) {
        if (!dev) return nullptr;
        RHI_DEBUG_INFO("包装现有设备");
        return std::make_unique<debug_device>(std::move(dev));
    }

    /// 开启调试层：把 debug_context 包装装到 context_factory::create 的收敛点上
    /// （方案 section 6 R2 任务 1）。幂等；返回此前是否已开启。
    /// 关闭态（DSWY_RHI_DEBUG_ENABLE == 0）本函数不存在（整头 #if），调用点须门控。
    static bool enable() {
        const bool was_on = (rhi::debug::get_context_wrapper() != nullptr);
        rhi::debug::install_context_wrapper(&debug_layer::wrap_context_raw);
        return was_on;
    }

    /// 关闭调试层（卸载包装，回原生创建路径）
    static void disable() {
        rhi::debug::install_context_wrapper(nullptr);
    }

    /// 当前是否已开启
    static bool enabled() {
        return rhi::debug::get_context_wrapper() != nullptr;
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
    // 与 context_wrap_fn 签名严格一致（函数指针类型必须精确匹配）
    static std::unique_ptr<context> wrap_context_raw(std::unique_ptr<context> ctx) {
        return debug_layer::wrap_context(std::move(ctx));
    }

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

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
