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
 * @file debug_device.h
 * @brief RHI调试设备实现
 * 
 * 包装设备接口，提供API调用追踪和资源创建统计
 */

#include "debug_resource.h"
#include "../device.h"
#include <sstream>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 调试设备包装器
class debug_device : public device {
public:
    debug_device(std::unique_ptr<device> inner_device)
        : inner(std::move(inner_device)) {
        RHI_DEBUG_INFO("调试设备已创建");
    }

    ~debug_device() override {
        RHI_DEBUG_INFO("调试设备已销毁");
        // 在销毁前检查资源泄漏
        resource_tracker::get_instance().check_leaks();
    }

    // 创建缓冲区
    std::unique_ptr<buffer> create_buffer(
        size_t size,
        buffer_type type,
        buffer_usage usage,
        memory_property properties
    ) override {
        RHI_DEBUG_API_CALL("device::create_buffer");
        
        std::ostringstream oss;
        oss << "创建缓冲区 - 大小: " << size 
            << ", 类型: " << static_cast<int>(type)
            << ", 用法: " << static_cast<int>(usage);
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_buffer = inner->create_buffer(size, type, usage, properties);
            return std::make_unique<debug_buffer>(std::move(inner_buffer));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建缓冲区失败: ") + e.what());
            throw;
        }
    }

    // 创建纹理
    std::unique_ptr<texture> create_texture(
        texture_type type,
        texture_format format,
        extents3d extents,
        uint32_t mip_levels,
        uint32_t array_layers,
        texture_usage usage
    ) override {
        RHI_DEBUG_API_CALL("device::create_texture");
        
        std::ostringstream oss;
        oss << "创建纹理 - 类型: " << static_cast<int>(type)
            << ", 格式: " << static_cast<int>(format)
            << ", 尺寸: " << extents.width << "x" << extents.height << "x" << extents.depth
            << ", Mip层级: " << mip_levels
            << ", 数组层: " << array_layers;
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_texture = inner->create_texture(type, format, extents, mip_levels, array_layers, usage);
            return std::make_unique<debug_texture>(std::move(inner_texture));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建纹理失败: ") + e.what());
            throw;
        }
    }

    // 创建采样器
    std::unique_ptr<sampler> create_sampler(
        filter_mode mag_filter,
        filter_mode min_filter,
        address_mode address_u,
        address_mode address_v,
        address_mode address_w,
        compare_op compare_op = compare_op::never
    ) override {
        RHI_DEBUG_API_CALL("device::create_sampler");
        
        std::ostringstream oss;
        oss << "创建采样器 - 放大过滤: " << static_cast<int>(mag_filter)
            << ", 缩小过滤: " << static_cast<int>(min_filter);
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_sampler = inner->create_sampler(mag_filter, min_filter, address_u, address_v, address_w, compare_op);
            return std::make_unique<debug_sampler>(std::move(inner_sampler));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建采样器失败: ") + e.what());
            throw;
        }
    }

    // 创建着色器
    std::unique_ptr<shader> create_shader(
        const std::string& shader_code,
        const std::string& entry_point
    ) override {
        RHI_DEBUG_API_CALL("device::create_shader");
        
        RHI_DEBUG_VERBOSE("创建着色器 - 入口点: " + entry_point);
        
        try {
            auto inner_shader = inner->create_shader(shader_code, entry_point);
            return std::make_unique<debug_shader>(std::move(inner_shader));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建着色器失败: ") + e.what());
            throw;
        }
    }

    // 创建管线布局
    std::unique_ptr<pipeline_layout> create_pipeline_layout() override {
        RHI_DEBUG_API_CALL("device::create_pipeline_layout");
        
        try {
            auto inner_layout = inner->create_pipeline_layout();
            return std::make_unique<debug_pipeline_layout>(std::move(inner_layout));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建管线布局失败: ") + e.what());
            throw;
        }
    }

    // 创建图形管线
    std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
        const graphics_pipeline_create_info& create_info,
        shader* vertex_shader,
        shader* fragment_shader,
        pipeline_layout* layout,
        render_pass* render_pass
    ) override {
        RHI_DEBUG_API_CALL("device::create_graphics_pipeline");
        
        RHI_DEBUG_VERBOSE("创建图形管线: " + create_info.name);
        
        try {
            auto inner_pipeline = inner->create_graphics_pipeline(create_info, vertex_shader, fragment_shader, layout, render_pass);
            return std::make_unique<debug_graphics_pipeline>(std::move(inner_pipeline));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建图形管线失败: ") + e.what());
            throw;
        }
    }

    // 创建计算管线
    std::unique_ptr<compute_pipeline> create_compute_pipeline(
        shader* compute_shader,
        pipeline_layout* layout
    ) override {
        RHI_DEBUG_API_CALL("device::create_compute_pipeline");
        
        RHI_DEBUG_VERBOSE("创建计算管线");
        
        try {
            auto inner_pipeline = inner->create_compute_pipeline(compute_shader, layout);
            return std::make_unique<debug_compute_pipeline>(std::move(inner_pipeline));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建计算管线失败: ") + e.what());
            throw;
        }
    }

    // 创建命令池
    std::unique_ptr<command_pool> create_command_pool() override {
        RHI_DEBUG_API_CALL("device::create_command_pool");
        
        try {
            auto inner_pool = inner->create_command_pool();
            return std::make_unique<debug_command_pool>(std::move(inner_pool));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建命令池失败: ") + e.what());
            throw;
        }
    }

    // 创建描述符池
    std::unique_ptr<descriptor_pool> create_descriptor_pool(
        const descriptor_pool_create_info& create_info
    ) override {
        RHI_DEBUG_API_CALL("device::create_descriptor_pool");

        try {
            auto inner_pool = inner->create_descriptor_pool(create_info);
            return std::make_unique<debug_descriptor_pool>(std::move(inner_pool));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建描述符池失败: ") + e.what());
            throw;
        }
    }

    // 创建围栏
    std::unique_ptr<fence> create_fence(bool signaled = false) override {
        RHI_DEBUG_API_CALL("device::create_fence");
        
        std::ostringstream oss;
        oss << "创建围栏 - 初始状态: " << (signaled ? "已触发" : "未触发");
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_fence = inner->create_fence(signaled);
            return std::make_unique<debug_fence>(std::move(inner_fence));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建围栏失败: ") + e.what());
            throw;
        }
    }

    // 创建信号量
    std::unique_ptr<semaphore> create_semaphore() override {
        RHI_DEBUG_API_CALL("device::create_semaphore");
        
        try {
            auto inner_semaphore = inner->create_semaphore();
            return std::make_unique<debug_semaphore>(std::move(inner_semaphore));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建信号量失败: ") + e.what());
            throw;
        }
    }

    // 创建交换链
    std::unique_ptr<swapchain> create_swapchain(
        void* window_handle,
        extents2d extents
    ) override {
        RHI_DEBUG_API_CALL("device::create_swapchain");
        
        std::ostringstream oss;
        oss << "创建交换链 - 尺寸: " << extents.width << "x" << extents.height;
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_swapchain = inner->create_swapchain(window_handle, extents);
            return std::make_unique<debug_swapchain>(std::move(inner_swapchain));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建交换链失败: ") + e.what());
            throw;
        }
    }

    // 创建渲染通道
    std::unique_ptr<render_pass> create_render_pass(
        const render_pass_create_info& create_info
    ) override {
        RHI_DEBUG_API_CALL("device::create_render_pass");
        
        try {
            auto inner_render_pass = inner->create_render_pass(create_info);
            return std::make_unique<debug_render_pass>(std::move(inner_render_pass));
        } catch (const std::exception& e) {
            (void)e;
            RHI_DEBUG_ERROR(std::string("创建渲染通道失败: ") + e.what());
            throw;
        }
    }

    // 创建帧缓冲区
    std::unique_ptr<framebuffer> create_framebuffer(
        render_pass* render_pass,
        extents2d extents
    ) override {
        RHI_DEBUG_API_CALL("device::create_framebuffer");
        
        std::ostringstream oss;
        oss << "创建帧缓冲区 - 尺寸: " << extents.width << "x" << extents.height;
        RHI_DEBUG_VERBOSE(oss.str());
        
        try {
            auto inner_framebuffer = inner->create_framebuffer(render_pass, extents);
            return std::make_unique<debug_framebuffer>(std::move(inner_framebuffer));
        } catch (const std::exception& e) {
            (void)e; // 避免未使用变量警告
            RHI_DEBUG_ERROR(std::string("创建帧缓冲区失败: ") + e.what());
            throw;
        }
    }

    // 获取设备特性
    backend_type get_backend_type() const override {
        return inner->get_backend_type();
    }

    bool supports_feature(const std::string& feature) const override {
        return inner->supports_feature(feature);
    }

    // 获取内部设备
    device* get_inner() const { return inner.get(); }

    device_info get_device_info() const override {
        return inner->get_device_info();
    }

    bool supports_texture_format(texture_format format) const override {
        return inner->supports_texture_format(format);
    }

    std::unique_ptr<buffer> create_staging_buffer(
        size_t size,
        buffer_type type = buffer_type::storage,
        staging_direction direction = staging_direction::bidirectional
    ) override {
        RHI_DEBUG_API_CALL("device::create_staging_buffer");
        return inner->create_staging_buffer(size, type, direction);
    }

    bool upload_buffer_to_gpu(buffer* staging, const void* data, size_t size) override {
        RHI_DEBUG_API_CALL("device::upload_buffer_to_gpu");
        return inner->upload_buffer_to_gpu(staging, data, size);
    }

    bool download_buffer_from_gpu(buffer* staging, void* out_data, size_t size) override {
        RHI_DEBUG_API_CALL("device::download_buffer_from_gpu");
        return inner->download_buffer_from_gpu(staging, out_data, size);
    }

private:
    std::unique_ptr<device> inner;
};

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
