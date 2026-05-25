#pragma once

#include "types.h"
#include "descriptor_set.h"
#include <memory>
#include <string>

namespace rhi {

    // 前向声明
    class buffer;
    class texture;
    class sampler;
    class shader;
    class pipeline_layout;
    class graphics_pipeline;
    class compute_pipeline;
    class command_pool;
    class command_buffer;
    class fence;
    class semaphore;
    class swapchain;
    class render_pass;
    class framebuffer;
    class descriptor_pool;

    // ===== 新增：设备信息结构 =====
    struct device_info {
        std::string device_name;
        uint32_t max_compute_work_group_size = 0;
        size_t dedicated_video_memory = 0;
        size_t dedicated_system_memory = 0;
    };

    // ===== 新增：暂存缓冲方向 =====
    enum class staging_direction {
        upload,       // CPU → GPU
        readback,     // GPU → CPU
        bidirectional
    };

    // 设备接口
    class device {
    public:
        device() = default;
        virtual ~device() = default;

        // 创建缓冲区
        virtual std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) = 0;

        // 创建纹理
        virtual std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) = 0;

        // 创建采样器
        virtual std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) = 0;

        // 创建着色器
        virtual std::unique_ptr<shader> create_shader(
            const std::string& shader_code,
            const std::string& entry_point
        ) = 0;

        // 创建管线布局
        virtual std::unique_ptr<pipeline_layout> create_pipeline_layout() = 0;

        // 创建图形管线（基类接口，支持跨后端）
        virtual std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& create_info,
            shader* vertex_shader,
            shader* fragment_shader,
            const std::unique_ptr<pipeline_layout>& layout,
            const std::unique_ptr<render_pass>& render_pass
        ) = 0;

        // 创建计算管线（基类接口，支持跨后端）
        virtual std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* compute_shader,
            const std::unique_ptr<pipeline_layout>& layout
        ) = 0;

        // 创建命令池
        virtual std::unique_ptr<command_pool> create_command_pool() = 0;

        // 创建描述符池
        virtual std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& create_info
        ) = 0;

        // 创建同步对象
        virtual std::unique_ptr<fence> create_fence(bool signaled = false) = 0;
        virtual std::unique_ptr<semaphore> create_semaphore() = 0;

        // 创建交换链
        virtual std::unique_ptr<swapchain> create_swapchain(
            void* window_handle,
            extents2d extents
        ) = 0;

        // 创建渲染通道（基类接口，支持跨后端）
        virtual std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& create_info
        ) = 0;

        // 创建帧缓冲区
        virtual std::unique_ptr<framebuffer> create_framebuffer(
            const std::unique_ptr<render_pass>& render_pass,
            extents2d extents
        ) = 0;

        // 获取设备特性
        virtual backend_type get_backend_type() const = 0;
        virtual bool supports_feature(const std::string& feature) const = 0;

        // ===== 新增：设备信息查询 =====
        virtual device_info get_device_info() const = 0;

        // ===== 新增：纹理格式支持查询 =====
        virtual bool supports_texture_format(texture_format format) const = 0;

        // ===== 新增：暂存缓冲区创建 =====
        virtual std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction direction = staging_direction::bidirectional
        ) = 0;

        // ===== 新增：暂存缓冲辅助操作 =====
        // 上传数据到 GPU（统一 upload_to_gpu 逻辑）
        // OpenGL: map → memcpy → unmap
        // DX12:   创建临时 command list → copy → ExecuteCommandLists → fence wait
        virtual bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) = 0;

        // 从 GPU 读回数据（统一 download_from_gpu 逻辑）
        // OpenGL: map → memcpy → unmap
        // DX12:   map READBACK buffer → memcpy → unmap
        virtual bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) = 0;
    };

}
