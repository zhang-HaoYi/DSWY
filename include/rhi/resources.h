#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "types.h"
#include <functional>
#include <memory>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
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
        // 溢出缓冲数据驻留主机内存（调用方主机镜像），VRAM 仅在「使用期」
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

        /// 查询命名 uniform 的后端位置（T4 反哺）
        /// OpenGL: glGetUniformLocation；DX12: b0 根常量块内的 32 位浮点偏移；
        /// 未找到返回 -1。Vulkan 本轮暂不实现（默认 -1）。
        virtual int get_uniform_location(const std::string& /*name*/) const { return -1; }

        /// 查询着色器编译/链接日志（T4 反哺）
        /// OpenGL: 各阶段编译日志与程序链接日志；DX12: D3DCompile 错误日志；
        /// 无日志返回空串。Vulkan 本轮暂不实现（默认空串）。
        virtual std::string get_compile_log() const { return {}; }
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

    // ===== T2-A：延迟提交句柄（提交不等待） =====
    // 句柄由各后端 submit_deferred 产生、wait_deferred 消费（一次性）：
    //   0              —— 无效句柄（提交失败 / 未提交）
    //   其他非哨兵值   —— 后端可等待句柄（DX12 = DIRECT 队列 fence 值 / GL = GLsync 指针位）
    //   ~0ull 哨兵    —— 无 GPU 工作可等（不支持异步的后端走同步兜底、或同步兜底已 glFinish）
    constexpr uint64_t k_deferred_invalid_token = 0;
    constexpr uint64_t k_deferred_completed_token = ~0ull;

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

        // ===== T2-A B2：发射 + 登记 fence（不等待）=====
        // 供「发射闭包在执行线程、等待提升到投递方」的拆分路径使用：
        // 执行线程侧只做 glFenceSync + 登记到执行器 fence 表，返回 token；
        // 投递方调用 wait_fence_token(token) 等待完成。缺省实现退化为 submit_and_wait
        // + completed 哨兵（无执行线程的后端行为不变）。
        virtual bool submit_and_register_fence(uint64_t& /*out_token*/) {
            bool ok = submit_and_wait();
            return ok;
        }
        virtual bool wait_fence_token(uint64_t /*token*/) { return true; }

        // ===== T2-A：延迟提交（提交不等待）——批尾同步收窄(T5)/亚批流水(T13)基建 =====
        // 提交命令但不阻塞等 GPU：DX12 = ExecuteCommandLists + Signal（返回 DIRECT 队列
        // fence 值，wait 只等该值 = 提交时刻前缀，非整卡 wait）；GL = glFenceSync 登记
        // 完成点（真异步；sync 对象创建失败时兜底立即 glFinish 并返回 completed 哨兵）。
        // out_token：成功返回可等待句柄；失败置 k_deferred_invalid_token。
        virtual bool submit_deferred(uint64_t& out_token) {
            // 默认兜底：无异步提交概念的后端（WebUI 等）直接同步完成——语义退化为
            // submit_and_wait，返回 completed 哨兵表示「无 GPU 工作可等」
            out_token = k_deferred_invalid_token;
            bool ok = submit_and_wait();
            out_token = ok ? k_deferred_completed_token : k_deferred_invalid_token;
            return ok;
        }

        // 等待 submit_deferred 返回的句柄至 GPU 完成（超时/失败返回 false）。
        // 「一次性」指成功才消费句柄：成功后二次 wait 同一 token → 明确失败；
        // 超时/失败不消费句柄，两后端均可原 token 重试——GL 保留 sync 对象
        // （compute_shader.h:1131 契约；DX12 fence 值重复等待天然有效，语义不变）。
        // completed 哨兵与 0 一律视为「无事可等」直接成功（调用方已做过滤时防御性放行）。
        virtual bool wait_deferred(uint64_t token) {
            (void)token;
            return true;
        }

        // 取走并清空后端记录的最近错误描述（如 GL 错误码 + 组数/绑定点/缓冲字节数等上下文细节）
        // 默认无记录（返回空串）；GL 后端覆写，用于把 dispatch/绑定阶段的错误细节
        // 传递给 compute_shader_dispatcher 的 result.error_message（DX12 挂起，暂用默认实现）
        virtual std::string take_last_error() { return {}; }

        // ===== 后端唯一执行线程（GL 提交执行器）接入 =====
        // GL 上下文同一时刻只绑一个线程，跨线程的命令发射必须投递到该执行线程；
        // DX12/VK/WebUI 等后端无此约束，保持缺省（无执行线程概念、原地执行）。
        // has_submit_executor      ：本后端是否存在可投递的执行线程（缺省 false）
        // is_executor_thread       ：当前线程是否即执行线程（缺省 true = 无需投递）
        // run_on_submit_executor   ：把发射段投递到执行线程执行并等待其完成，
        //                            返回 false 表示投递失败（未登记执行线程）
        virtual bool has_submit_executor() const { return false; }
        virtual bool is_executor_thread() const { return true; }
        virtual bool run_on_submit_executor(const std::function<void()>& fn) {
            if (fn) fn();
            return true;
        }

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
        /// DX12:   SetGraphicsRoot32BitConstants(根参数0, 1, &value, location)
        virtual void set_graphics_uniform_int(
            uint32_t location, int value
        ) = 0;

        /// 设置图形管线 uniform float（T4 反哺，与 matrix4f/int 同族）
        /// OpenGL: glProgramUniform1f(program, location, value)
        /// DX12:   SetGraphicsRoot32BitConstants(根参数0, 1, &value, location)
        /// 非纯虚：Vulkan/WebUI 本轮暂不实现（默认空操作，仍可编译）。
        virtual void set_graphics_uniform_float(uint32_t /*location*/, float /*value*/) {}

        /// 设置图形管线 uniform vec4（T4 反哺）
        /// OpenGL: glProgramUniform4fv(program, location, 1, values)
        /// DX12:   SetGraphicsRoot32BitConstants(根参数0, 4, values, location)
        /// 非纯虚：Vulkan/WebUI 本轮暂不实现（默认空操作，仍可编译）。
        virtual void set_graphics_uniform_vec4(uint32_t /*location*/, const float* /*values*/) {}

        /// 绑定纹理到指定槽位
        /// OpenGL: glActiveTexture(GL_TEXTURE0 + slot) + glBindTexture
        /// DX12:   SetGraphicsRootDescriptorTable
        virtual void bind_graphics_texture(
            uint32_t slot, texture* tex
        ) = 0;

        /// 一次绑定多张贴图到连续槽位（多贴图材质：base / sphere / toon 三槽）
        ///
        /// 默认实现（非纯虚，只增不改）：循环调用 bind_graphics_texture，即
        /// 旧接口逐槽位绑定的等价展开 —— 未覆写的后端（GL / WebUI / 调试包装）
        /// 行为与逐次调用旧接口逐位一致，无需任何改动。
        ///
        /// @param first_slot 起始槽位（着色器纹理寄存器号，t0 起）
        /// @param textures   纹理指针数组（可为 nullptr 元素，交由各后端按旧口径处理）
        /// @param count      数组元素个数（0 表示无操作）
        ///
        /// 槽位契约（两后端一致）：textures[i] 落到 first_slot + i 槽。非零
        /// first_slot 是受支持的用法，不是保留值；DX12 覆写同样按 first_slot + i
        /// 落槽（见 dx12_command.h 的表堆实现），同一调用在 GL 与 DX12 上落到
        /// 同一组槽位。
        ///
        /// 差异边界（DX12 描述符表结构决定，不是静默错位）：默认实现完全不触碰
        /// first_slot 之前的槽位；DX12 覆写因描述符表从 0 号寄存器起整体映射，
        /// 会把 t0 到 t(first_slot - 1) 这些低位槽位填成本批第一个有效 SRV 的
        /// 占位描述符。因此需要保留低位槽位既有绑定时，必须从 t0 起一次绑全
        /// （把要保留的贴图一并放进本次数组）；在 DX12 上分批绑定（先绑低位再
        /// 绑高位）会让第二批的低位占位覆盖第一批已绑的贴图，不能用来保留。
        ///
        /// DX12 覆写为设备级共享 SRV 表堆 + 一次描述符表绑定（见 dx12_command.h）。
        virtual void bind_graphics_texture_table(
            uint32_t first_slot, texture* const* textures, uint32_t count
        ) {
            if (!textures) return;
            for (uint32_t i = 0; i < count; ++i) {
                bind_graphics_texture(first_slot + i, textures[i]);
            }
        }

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

        /// 清除附件化帧缓冲区的指定颜色附件（T4 反哺）
        /// OpenGL: glClearBufferfv；DX12: ClearRenderTargetView；
        /// Vulkan 本轮暂不实现（默认空操作）。
        virtual void clear_framebuffer_attachment(const framebuffer& /*fb*/,
                                                  uint32_t /*attachment*/,
                                                  const clear_value& /*value*/) {}

        /// 设置混合常量色
        /// OpenGL: glBlendColor
        /// DX12:   OMSetBlendFactor
        virtual void set_blend_color(
            float r, float g, float b, float a
        ) = 0;

        // ===== T4 反哺：动态图形状态 / 拓扑 / 采样器 / 帧边界（跨后端统一接口） =====

        /// 设置动态图元拓扑（覆盖管线创建信息中的静态拓扑）
        /// OpenGL: draw 时采用本拓扑；DX12: IASetPrimitiveTopology（PSO 拓扑类型需匹配）；
        /// Vulkan 本轮暂不实现（默认空操作）。
        virtual void set_primitive_topology(primitive_topology /*topology*/) {}

        /// 动态覆盖深度/剔除/模板/多边形模式/线宽/点大小状态
        /// OpenGL: 逐字段映射到 glDepthFunc/glCullFace/glLineWidth/glPointSize 等；
        /// DX12: 合并到当前管线创建信息并切换缓存 PSO；
        /// Vulkan 本轮暂不实现（默认空操作）。
        virtual void set_dynamic_graphics_state(const dynamic_graphics_state& /*state*/) {}

        /// 绑定采样器到指定纹理槽位（与 bind_graphics_texture 配对使用）
        /// OpenGL: glBindSampler(slot, sampler)；DX12: 采样器描述符表（s0）；
        /// 传 nullptr 解绑/恢复默认采样器。Vulkan 本轮暂不实现（默认空操作）。
        virtual void bind_graphics_sampler(uint32_t /*slot*/, sampler* /*samp*/) {}

        /// 开始默认渲染目标（回缓冲/默认帧缓冲）的渲染通道
        /// OpenGL: 绑定默认帧缓冲 0 并按 clear 清色；
        /// DX12: 回缓冲 COMMON→RENDER_TARGET + ClearRenderTargetView + OMSetRenderTargets；
        /// 返回 false 表示默认目标不可用。Vulkan 本轮暂不实现（默认 false）。
        virtual bool begin_default_render_pass(const float* /*clear_color*/, bool /*clear*/,
                                               bool /*use_depth*/ = false) { return false; }

        /// 结束默认渲染目标的渲染通道（DX12 负责 RENDER_TARGET→PRESENT）
        virtual bool end_default_render_pass() { return false; }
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

        /// 调整交换链尺寸（与窗口尺寸同步重建回缓冲）
        /// 默认实现返回 false（不支持由交换链承载 resize 的后端，如 GL 走窗口 swap_buffers）
        virtual bool resize(uint32_t /*width*/, uint32_t /*height*/) { return false; }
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
