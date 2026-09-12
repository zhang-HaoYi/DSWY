#pragma once

#include "types.h"
#include <memory>
#include <string>

namespace rhi {

    // 前向声明
    class command_buffer;
    class render_pass;
    class framebuffer;

    // 缓冲区接口
    class buffer {
    public:
        buffer() = default;
        virtual ~buffer() = default;

        // 映射内存
        virtual void* map() = 0;
        virtual void unmap() = 0;

        // 获取大小
        virtual size_t get_size() const = 0;

        // 获取缓冲区类型
        virtual buffer_type get_type() const = 0;

        /// GPU→CPU 读回缓冲区内容
        /// @param dst    目标内存指针（由调用方分配）
        /// @param size   读回字节数
        /// @param offset 读回起始偏移
        /// @return true 成功
        /// OpenGL: glGetNamedBufferSubData 或 glMapNamedBufferRange(GL_MAP_READ_BIT)
        /// DX12:   Map READBACK heap → memcpy → Unmap
        virtual bool readback_data(void* dst, size_t size, size_t offset = 0) = 0;

        // ===== 显存溢出模式接口（VRAM 卸载）=====
        // 默认空实现（非池化后端 / 无溢出支持时安全退化，行为与原来完全一致）：
        // 溢出缓冲数据驻留主机内存（gpu_tensor.host_data），VRAM 仅在「使用期」
        // （upload→dispatch→download）分配；回池确认（GPU 已完成）后释放 VRAM。
        // 标记/查询溢出模式
        virtual void set_overflow(bool /*v*/) {}
        virtual bool is_overflow() const { return false; }
        // 确保 VRAM 已分配（存储被释放时重新分配）；失败（GL_OUT_OF_MEMORY）返回 false
        virtual bool ensure_storage() { return true; }
        // 释放 VRAM 但保留对象句柄（数据仍驻留主机内存，可后续 ensure_storage 重建）
        virtual void release_storage() {}
        // 查询存储是否已释放（VRAM 未分配）
        virtual bool is_storage_released() const { return false; }
    };

    // 纹理接口
    class texture {
    public:
        texture() = default;
        virtual ~texture() = default;

        // 获取纹理信息
        virtual texture_type get_type() const = 0;
        virtual texture_format get_format() const = 0;
        virtual extents3d get_extents() const = 0;
        virtual uint32_t get_mip_levels() const = 0;
        virtual uint32_t get_array_layers() const = 0;

        // 上传纹理数据（跨后端统一接口）
        virtual void upload_data(const void* data, uint32_t mip_level = 0) = 0;

        // 获取原生句柄（用于后端间桥接）
        // OpenGL: 返回 GLuint 纹理ID
        // DX12:   返回 ID3D12Resource*
        virtual void* get_native_handle() const = 0;

        /// GPU→CPU 纹理像素读回
        /// @param dst       目标内存（由调用方分配）
        /// @param fmt       目标像素格式
        /// @param x,y,w,h   读回区域（全范围传 0,0,extents.width,extents.height）
        /// @param mip_level 多级渐进层级
        /// @return true 成功
        /// OpenGL: glGetTextureImage
        /// DX12:   CopyTextureRegion → staging READBACK buffer → memcpy
        virtual bool readback_pixels(
            void* dst, texture_format fmt,
            uint32_t x, uint32_t y,
            uint32_t w, uint32_t h,
            uint32_t mip_level = 0
        ) = 0;
    };

    // 采样器接口
    class sampler {
    public:
        sampler() = default;
        virtual ~sampler() = default;
    };

    // 着色器接口
    class shader {
    public:
        shader() = default;
        virtual ~shader() = default;
    };

    class descriptor_set;

    // 管线布局接口
    class pipeline_layout {
    public:
        pipeline_layout() = default;
        virtual ~pipeline_layout() = default;

        virtual void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) = 0;
        virtual descriptor_set* get_descriptor_set(uint32_t set_index = 0) const = 0;
    };

    // 图形管线接口
    class graphics_pipeline {
    public:
        graphics_pipeline() = default;
        virtual ~graphics_pipeline() = default;
    };

    // 计算管线接口
    class compute_pipeline {
    public:
        compute_pipeline() = default;
        virtual ~compute_pipeline() = default;
    };

    // 命令池接口
    class command_pool {
    public:
        command_pool() = default;
        virtual ~command_pool() = default;

        // 创建命令缓冲区
        virtual std::unique_ptr<command_buffer> create_command_buffer() = 0;
    };

    // 命令缓冲区接口
    class command_buffer {
    public:
        command_buffer() = default;
        virtual ~command_buffer() = default;

        // 命令记录
        virtual void begin() = 0;
        virtual void end() = 0;

        // 资源屏障（基类接口，支持跨后端）
        virtual void resource_barrier() = 0;

        // UAV 写后内存可见性屏障（DX12 需要，其他后端默认空操作）
        virtual void uav_barrier(buffer& /*buf*/) {}

        // 资源状态转换（跨后端统一接口）
        virtual void transition_resource(
            texture& tex,
            resource_state old_state,
            resource_state new_state
        ) = 0;

        virtual void transition_resource(
            buffer& buf,
            resource_state old_state,
            resource_state new_state
        ) = 0;

        // 绘制命令
        virtual void draw(uint32_t vertex_count, uint32_t instance_count = 1) = 0;
        virtual void draw_indexed(uint32_t index_count, uint32_t instance_count = 1,
                                  uint32_t first_index = 0, int32_t vertex_offset = 0,
                                  uint32_t first_instance = 0) = 0;

        // 计算命令
        virtual void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) = 0;

        // ===== 新增：计算管线绑定（跨后端统一接口） =====

        // 绑定计算管线和管线布局
        // OpenGL: 记录 program + layout，dispatch 时 glUseProgram
        // DX12:   cmd_list->SetComputeRootSignature + SetPipelineState
        virtual void bind_compute_pipeline(
            compute_pipeline* pipeline,
            pipeline_layout* layout
        ) = 0;

        // 绑定描述符集（包含 UBO/SSBO/texture 等资源绑定）
        // OpenGL: 记录 set，dispatch 时绑定 UBO/SSBO 到 shader
        // DX12:   cmd_list->SetComputeRootDescriptorTable
        virtual void bind_compute_descriptor_set(
            descriptor_set* set,
            uint32_t set_index = 0
        ) = 0;

        // 推送常量 / 根常量
        // OpenGL: 记录，dispatch 时 glUniform* 或 glProgramUniform*
        // DX12:   cmd_list->SetComputeRoot32BitConstants
        virtual void set_compute_root_constants(
            uint32_t binding_index,
            uint32_t count,
            const void* data
        ) = 0;

        // 提交命令并等待 GPU 完成
        // OpenGL: glFinish()
        // DX12:   ExecuteCommandLists + fence wait
        virtual bool submit_and_wait() = 0;

        // 取走并清空后端记录的最近错误描述（如 GL 错误码 + 组数/绑定点/缓冲字节数等上下文细节）
        // 默认无记录（返回空串）；GL 后端覆写，用于把 dispatch/绑定阶段的错误细节
        // 传递给 compute_shader_dispatcher 的 result.error_message（DX12 挂起，暂用默认实现）
        virtual std::string take_last_error() { return {}; }

        // 复制命令
        virtual void copy_buffer(const buffer& src, const buffer& dst, size_t size) = 0;
        virtual void copy_buffer_to_texture(const buffer& src, texture& dst) = 0;

        // 清除命令
        virtual void clear_color(texture& texture, const clear_value& value) = 0;
        virtual void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) = 0;

        // 渲染命令
        virtual void begin_render_pass(const render_pass& render_pass, const framebuffer& framebuffer) = 0;
        virtual void end_render_pass() = 0;

        // ===== Phase 4c/d: 图形管线与缓冲区绑定（跨后端统一接口） =====

        /// 绑定图形管线
        virtual void bind_graphics_pipeline(graphics_pipeline* pipeline, pipeline_layout* layout = nullptr) = 0;

        /// 绑定顶点缓冲区
        virtual void bind_vertex_buffer(uint32_t binding, buffer& buf, size_t offset = 0, size_t stride = 0) = 0;

        /// 绑定索引缓冲区
        virtual void bind_index_buffer(buffer& buf, size_t offset = 0, index_type type = index_type::uint32) = 0;

        /// 设置视口
        virtual void set_viewport(float x, float y, float width, float height, float min_depth = 0.0f, float max_depth = 1.0f) = 0;

        /// 设置裁剪矩形
        virtual void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) = 0;

        // ===== UI 渲染所需方法（跨后端统一接口） =====

        /// 设置图形管线 uniform 4x4 矩阵
        /// OpenGL: glProgramUniformMatrix4fv
        /// DX12:   SetGraphicsRoot32BitConstants
        virtual void set_graphics_uniform_matrix4f(
            uint32_t location, const float* matrix
        ) = 0;

        /// 设置图形管线 uniform int
        /// OpenGL: glProgramUniform1i
        /// DX12:   SetGraphicsRoot32BitConstant
        virtual void set_graphics_uniform_int(
            uint32_t location, int value
        ) = 0;

        /// 绑定纹理到指定槽位
        /// OpenGL: glActiveTexture(GL_TEXTURE0 + slot) + glBindTexture
        /// DX12:   SetGraphicsRootDescriptorTable
        virtual void bind_graphics_texture(
            uint32_t slot, texture* tex
        ) = 0;

        /// 启用/禁用混合，设置混合因子
        /// OpenGL: glEnable(GL_BLEND) + glBlendFuncSeparate
        /// DX12:   在 PSO 中预设，此处仅开关
        virtual void set_blend_state(
            bool enabled,
            blend_factor src_color = blend_factor::src_alpha,
            blend_factor dst_color = blend_factor::one_minus_src_alpha,
            blend_factor src_alpha = blend_factor::one,
            blend_factor dst_alpha = blend_factor::one_minus_src_alpha
        ) = 0;

        /// 设置混合常量色
        /// OpenGL: glBlendColor
        /// DX12:   OMSetBlendFactor
        virtual void set_blend_color(
            float r, float g, float b, float a
        ) = 0;
    };

    // 同步对象接口
    class fence {
    public:
        fence() = default;
        virtual ~fence() = default;

        virtual void wait() = 0;
        virtual void reset() = 0;
        virtual bool is_signaled() = 0;
    };

    class semaphore {
    public:
        semaphore() = default;
        virtual ~semaphore() = default;
    };

    // 交换链接口
    class swapchain {
    public:
        swapchain() = default;
        virtual ~swapchain() = default;

        virtual uint32_t acquire_next_image() = 0;
        virtual void present(uint32_t image_index) = 0;
        virtual extents2d get_extents() const = 0;
        virtual uint32_t get_image_count() const = 0;
        virtual std::unique_ptr<texture> get_image(uint32_t index) = 0;
    };

    // 渲染通道接口
    class render_pass {
    public:
        render_pass() = default;
        virtual ~render_pass() = default;
    };

    // 帧缓冲区接口
    class framebuffer {
    public:
        framebuffer() = default;
        virtual ~framebuffer() = default;

        virtual extents2d get_extents() const = 0;
    };

}
