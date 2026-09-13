#pragma once

#include "../device.h"
#include "../descriptor_set.h"
#include "../types.h"
#include "dx12_context.h"
#include "dx12_resources.h"
#include "dx12_shader.h"
#include "dx12_pipeline.h"
#include "dx12_command.h"
#include "dx12_descriptor_set.h"
#include "dx12_staging_buffer.h"
#include "../../message/print.hpp"
#include <memory>
#include <string>
#include <mutex>

namespace rhi {
namespace directx12 {

    class dx12_fence : public fence {
    public:
        dx12_fence(ID3D12Device* device, bool signaled = false) 
            : m_fence_value(signaled ? 1 : 0) {
            
            HRESULT hr = device->CreateFence(m_fence_value, D3D12_FENCE_FLAG_NONE, 
                                            IID_PPV_ARGS(&m_fence));
            dx12_utils::check_hresult(hr, "创建栅栏");

            m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (!m_fence_event) {
                throw rhi_error("创建栅栏事件失败");
            }

            print(MES::_log, "<DX12_Fence> 创建栅栏");
        }

        ~dx12_fence() override {
            if (m_fence_event) {
                CloseHandle(m_fence_event);
            }
            print(MES::_log, "<DX12_Fence> 销毁栅栏");
        }

        void wait() override {
            wait_for(INFINITE);
        }

        void wait_for(DWORD timeout_ms) {
            if (m_fence->GetCompletedValue() < m_fence_value) {
                m_fence->SetEventOnCompletion(m_fence_value, m_fence_event);
                DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms);
                if (ret != WAIT_OBJECT_0) {
                    print(MES::_err, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)");
                }
            }
        }

        void reset() override {
            m_fence_value++;
        }

        bool is_signaled() override {
            return m_fence->GetCompletedValue() >= m_fence_value;
        }

        ID3D12Fence* get_fence() const {
            return m_fence.Get();
        }

        UINT64 get_value() const {
            return m_fence_value;
        }

    private:
        ComPtr<ID3D12Fence> m_fence;
        UINT64 m_fence_value;
        HANDLE m_fence_event;
    };

    class dx12_semaphore : public semaphore {
    public:
        dx12_semaphore() {
            print(MES::_log, "<DX12_Semaphore> 创建信号量");
        }

        ~dx12_semaphore() override {
            print(MES::_log, "<DX12_Semaphore> 销毁信号量");
        }
    };

    class dx12_render_pass : public render_pass {
    public:
        dx12_render_pass(const render_pass_create_info& create_info = render_pass_create_info())
            : m_create_info(create_info) {
            print(MES::_log, "<DX12_Render_Pass> 创建渲染通道");
        }

        ~dx12_render_pass() override {
            print(MES::_log, "<DX12_Render_Pass> 销毁渲染通道");
        }

        const render_pass_create_info& get_create_info() const {
            return m_create_info;
        }

    private:
        render_pass_create_info m_create_info;
    };

    class dx12_framebuffer : public framebuffer {
    public:
        dx12_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents)
            : m_extents(extents) {
            print(MES::_log, "<DX12_Framebuffer> 创建帧缓冲区: 大小=" + 
                            std::to_string(extents.width) + "x" + std::to_string(extents.height));
        }

        ~dx12_framebuffer() override {
            print(MES::_log, "<DX12_Framebuffer> 销毁帧缓冲区");
        }

        extents2d get_extents() const override {
            return m_extents;
        }

    private:
        extents2d m_extents;
    };

    class dx12_swapchain : public swapchain {
    public:
        dx12_swapchain(dx12_context* context, void* window_handle, extents2d extents)
            : m_context(context), m_window_handle(window_handle), m_extents(extents) {
            
            print(MES::_log, "<DX12_Swapchain> 创建交换链: 大小=" + 
                            std::to_string(extents.width) + "x" + std::to_string(extents.height));
        }

        ~dx12_swapchain() override {
            print(MES::_log, "<DX12_Swapchain> 销毁交换链");
        }

        uint32_t acquire_next_image() override {
            return m_context->get_current_frame_index();
        }

        void present([[maybe_unused]] uint32_t image_index) override {
            m_context->present();
        }

        extents2d get_extents() const override {
            return m_extents;
        }

        uint32_t get_image_count() const override {
            return 2;
        }

        std::unique_ptr<texture> get_image(uint32_t index) override {
            class dx12_swapchain_texture : public texture {
            public:
                dx12_swapchain_texture(extents3d extents, uint32_t image_index)
                    : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), 
                      m_image_index(image_index) {
                    print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + 
                                    std::to_string(image_index));
                }

                ~dx12_swapchain_texture() override {
                    print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理");
                }

                texture_type get_type() const override { return texture_type::texture_2d; }
                texture_format get_format() const override { return m_format; }
                extents3d get_extents() const override { return m_extents; }
                uint32_t get_mip_levels() const override { return 1; }
                uint32_t get_array_layers() const override { return 1; }

                // 交换链纹理代理不支持数据上传和原生句柄获取
                void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {}
                void* get_native_handle() const override { return nullptr; }

                // 交换链纹理 readback 不支持（需通过 swapchain present 后读回）
                bool readback_pixels(
                    void* /*dst*/, texture_format /*fmt*/,
                    uint32_t /*x*/, uint32_t /*y*/,
                    uint32_t /*w*/, uint32_t /*h*/,
                    [[maybe_unused]] uint32_t /*mip_level*/ = 0
                ) override {
                    return false;
                }

                uint32_t get_image_index() const { return m_image_index; }
                bool is_swapchain_texture() const { return true; }

            private:
                extents3d m_extents;
                texture_format m_format;
                uint32_t m_image_index;
            };

            return std::make_unique<dx12_swapchain_texture>(
                extents3d{m_extents.width, m_extents.height, 1},
                index
            );
        }

    private:
        dx12_context* m_context;
        void* m_window_handle;
        extents2d m_extents;
    };

    class dx12_device : public device {
    public:
        dx12_device(dx12_context* context) : m_context(context) {
            print(MES::_log, "<DX12_Device> 创建设备");
        }

        ~dx12_device() override {
            print(MES::_log, "<DX12_Device> 销毁设备");
        }

        std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) override {
            return std::make_unique<dx12_buffer>(m_context->get_dx12_device(), size, type, usage, properties);
        }

        std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) override {
            // 传入 m_context：dx12_texture::upload_data 需要命令队列完成纹理上传
            return std::make_unique<dx12_texture>(m_context->get_dx12_device(), type, format, 
                                                  extents, mip_levels, array_layers, usage, m_context);
        }

        std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) override {
            return std::make_unique<dx12_sampler>(m_context->get_dx12_device(), mag_filter, min_filter,
                                                  address_u, address_v, address_w, compare_op);
        }

        std::unique_ptr<shader> create_shader(
            const std::string& shader_code,
            const std::string& entry_point
        ) override {
            return std::make_unique<dx12_shader>(shader_code, entry_point);
        }

        std::unique_ptr<pipeline_layout> create_pipeline_layout() override {
            return std::make_unique<dx12_pipeline_layout>(m_context->get_dx12_device());
        }

        std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& create_info,
            shader* vertex_shader,
            shader* fragment_shader,
            pipeline_layout* layout,
            render_pass* render_pass
        ) override {
            auto* dx12_vert = dynamic_cast<dx12_shader*>(vertex_shader);
            auto* dx12_frag = dynamic_cast<dx12_shader*>(fragment_shader);
            return std::make_unique<dx12_graphics_pipeline>(m_context->get_dx12_device(), 
                                                            layout, render_pass, create_info, dx12_vert, dx12_frag);
        }

        std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* compute_shader,
            pipeline_layout* layout
        ) override {
            print(MES::_log, "<DX12_Device> [DIAG] creating compute pipeline");
            auto* dx12_comp = dynamic_cast<dx12_shader*>(compute_shader);
            print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}",
                  dx12_comp ? "succeeded" : "FAILED (nullptr)");
            auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout);
            print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}",
                  dx12_layout ? "succeeded" : "FAILED (nullptr)");
            return std::make_unique<dx12_compute_pipeline>(m_context->get_dx12_device(), layout, dx12_comp);
        }

        std::unique_ptr<command_pool> create_command_pool() override {
            return std::make_unique<dx12_command_pool>(m_context->get_dx12_device(), m_context);
        }

        std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& create_info
        ) override {
            return std::make_unique<dx12_descriptor_pool>(m_context->get_dx12_device(), create_info);
        }

        std::unique_ptr<fence> create_fence(bool signaled = false) override {
            return std::make_unique<dx12_fence>(m_context->get_dx12_device(), signaled);
        }

        std::unique_ptr<semaphore> create_semaphore() override {
            return std::make_unique<dx12_semaphore>();
        }

        std::unique_ptr<swapchain> create_swapchain(
            void* window_handle,
            extents2d extents
        ) override {
            return std::make_unique<dx12_swapchain>(m_context, window_handle, extents);
        }

        std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& create_info
        ) override {
            return std::make_unique<dx12_render_pass>(create_info);
        }

        std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents
        ) override {
            return std::make_unique<dx12_framebuffer>(render_pass, extents);
        }

        backend_type get_backend_type() const override {
            return backend_type::directx12;
        }

        bool supports_feature(const std::string& feature) const override {
            if (feature == "compute_shader") {
                return true;
            }
            if (feature == "tessellation") {
                return true;
            }
            if (feature == "geometry_shader") {
                return true;
            }
            if (feature == "raytracing") {
                return true;
            }
            if (feature == "mesh_shader") {
                return true;
            }
            if (feature == "variable_rate_shading") {
                return true;
            }
            if (feature == "sampler_feedback") {
                return true;
            }
            return false;
        }

        // ===== 新增：设备信息查询 =====
        device_info get_device_info() const override {
            device_info info;
            
            if (m_context && m_context->get_dx12_device()) {
                ComPtr<ID3D12Device> device = m_context->get_dx12_device();
                
                D3D12_FEATURE_DATA_ARCHITECTURE arch = {};
                if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch, sizeof(arch)))) {
                    info.device_name = "DirectX 12 Device";
                }
            }
            
            info.max_compute_work_group_size = 1024;
            // DX12 真实限制查询暂挂起，填保守默认（与 GL Y/Z 上限对齐）
            info.max_compute_work_group_count[0] = 65535;
            info.max_compute_work_group_count[1] = 65535;
            info.max_compute_work_group_count[2] = 65535;
            info.max_storage_buffer_size = 0;  // 0 = 未知，调用方按兜底阈值处理

            return info;
        }

        // ===== 新增：纹理格式支持查询 =====
        bool supports_texture_format(texture_format format) const override {
            if (!m_context || !m_context->get_dx12_device()) return false;
            
            DXGI_FORMAT dxgi_format = dx12_utils::to_dxgi_format(format);
            if (dxgi_format == DXGI_FORMAT_UNKNOWN) return false;
            
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
            support.Format = dxgi_format;
            
            if (SUCCEEDED(m_context->get_dx12_device()->CheckFeatureSupport(
                D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) {
                return (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
            }
            
            return false;
        }

        // ===== 新增：暂存缓冲区创建 =====
        std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction direction = staging_direction::bidirectional
        ) override {
            staging_buffer_desc desc;
            desc.size = size;
            desc.type = type;
            desc.staging_type = static_cast<staging_buffer_type>(direction);
            
            auto staging = std::make_unique<dx12_staging_buffer>(m_context->get_dx12_device(), desc);
            return staging;
        }

        // ===== 新增：上传数据到 GPU（L2-A：改走 COPY 硬件队列） =====
        // 两段式（官方注水上传模式）：
        //   1. DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST
        //   2. COPY 队列仅 CopyBufferRegion（COPY 列表禁止 TRANSITION，见 dx12_staging_buffer.h）
        //   3. DIRECT 队列把 m_gpu_buffer 转回 UNORDERED_ACCESS
        // COPY 队列与计算派发（DIRECT/COMPUTE）分属不同硬件队列，具备与计算并行重叠机会。
        // 本阶段每次传输仍独立 wait（正确性优先），异步 fence 变体留作后续优化。
        bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) override {
            if (!staging || !data || !m_context) return false;
            auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging);
            if (!dx12_staging) return false;

            ensure_staging_pools();
            if (!m_upload_staging_pool) return false;

            // 从独立有界上传池取一块 UPLOAD 暂存（常驻映射），用完归还
            auto* up = m_upload_staging_pool->acquire(size);
            if (!up) {
                print(MES::_err, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size);
                return false;
            }
            std::memcpy(up->mapped, data, size);

            // 阶段1：DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST
            auto direct_pool = create_command_pool();
            auto direct_buf = direct_pool->create_command_buffer();
            auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
            if (!dx12_direct) { m_upload_staging_pool->release(up); return false; }
            dx12_direct->begin();
            dx12_staging->transition_upload(dx12_direct->get_command_list());
            dx12_direct->end();
            ID3D12CommandList* t_lists[] = { dx12_direct->get_command_list() };
            m_context->get_command_queue()->ExecuteCommandLists(1, t_lists);
            if (!m_context->wait_for_gpu(5000)) { m_upload_staging_pool->release(up); return false; }

            // 阶段2：COPY 队列仅搬数据（无 TRANSITION；从池暂存拷入计算 buffer）
            dx12_command_pool copy_pool(m_context->get_dx12_device(), m_context, D3D12_COMMAND_LIST_TYPE_COPY);
            auto copy_buf = copy_pool.create_command_buffer();
            auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
            bool ok = dx12_copy != nullptr;
            if (ok) {
                dx12_copy->begin();
                dx12_staging->copy_from_upload(dx12_copy->get_command_list(), up->res.Get());
                dx12_copy->end();
                ID3D12CommandList* c_lists[] = { dx12_copy->get_command_list() };
                m_context->get_copy_command_queue()->ExecuteCommandLists(1, c_lists);
                ok = m_context->wait_for_copy_gpu(5000);
            }

            // 阶段3：DIRECT 队列转回 UNORDERED_ACCESS
            auto back_pool = create_command_pool();
            auto back_buf = back_pool->create_command_buffer();
            auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
            if (ok && dx12_back) {
                dx12_back->begin();
                dx12_staging->transition_back_uav_from_copy_dest(dx12_back->get_command_list());
                dx12_back->end();
                ID3D12CommandList* b_lists[] = { dx12_back->get_command_list() };
                m_context->get_command_queue()->ExecuteCommandLists(1, b_lists);
                ok = m_context->wait_for_gpu(5000);
            }

            m_upload_staging_pool->release(up);
            return ok;
        }

        // ===== 新增：从 GPU 读回数据（L2-A：改走 COPY 硬件队列，两段式） =====
        bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) override {
            if (!staging || !out_data || !m_context) return false;
            auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging);
            if (!dx12_staging) return false;

            ensure_staging_pools();
            if (!m_readback_staging_pool) return false;

            // 从独立有界读回池取一块 READBACK 暂存（常驻映射），用完归还
            auto* rb = m_readback_staging_pool->acquire(size);
            if (!rb) {
                print(MES::_err, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败", size);
                return false;
            }

            // 阶段1：DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_SOURCE
            auto direct_pool = create_command_pool();
            auto direct_buf = direct_pool->create_command_buffer();
            auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get());
            if (!dx12_direct) { m_readback_staging_pool->release(rb); return false; }
            dx12_direct->begin();
            dx12_staging->transition_readback(dx12_direct->get_command_list());
            dx12_direct->end();
            ID3D12CommandList* t_lists[] = { dx12_direct->get_command_list() };
            m_context->get_command_queue()->ExecuteCommandLists(1, t_lists);
            if (!m_context->wait_for_gpu(5000)) { m_readback_staging_pool->release(rb); return false; }

            // 阶段2：COPY 队列仅搬数据（无 TRANSITION；计算 buffer 拷入池暂存）
            dx12_command_pool copy_pool(m_context->get_dx12_device(), m_context, D3D12_COMMAND_LIST_TYPE_COPY);
            auto copy_buf = copy_pool.create_command_buffer();
            auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get());
            bool ok = dx12_copy != nullptr;
            if (ok) {
                dx12_copy->begin();
                dx12_staging->copy_to_readback(dx12_copy->get_command_list(), rb->res.Get());
                dx12_copy->end();
                ID3D12CommandList* c_lists[] = { dx12_copy->get_command_list() };
                m_context->get_copy_command_queue()->ExecuteCommandLists(1, c_lists);
                ok = m_context->wait_for_copy_gpu(5000);
            }

            // 阶段3：DIRECT 队列转回 UNORDERED_ACCESS
            auto back_pool = create_command_pool();
            auto back_buf = back_pool->create_command_buffer();
            auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get());
            if (ok && dx12_back) {
                dx12_back->begin();
                dx12_staging->transition_back_uav_from_copy_source(dx12_back->get_command_list());
                dx12_back->end();
                ID3D12CommandList* b_lists[] = { dx12_back->get_command_list() };
                m_context->get_command_queue()->ExecuteCommandLists(1, b_lists);
                ok = m_context->wait_for_gpu(5000);
            }

            if (ok) {
                std::memcpy(out_data, rb->mapped, size);
            }
            m_readback_staging_pool->release(rb);
            return ok;
        }

        dx12_context* get_context() const {
            return m_context;
        }

        ID3D12Device* get_d3d12_device() const {
            return m_context ? m_context->get_dx12_device() : nullptr;
        }

        // ===== UI 出图链路：暴露当前帧回缓冲（里程碑A）=====
        ID3D12Resource* get_back_buffer() const {
            return m_context ? m_context->get_current_render_target() : nullptr;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_back_buffer_rtv() const {
            return m_context->get_current_rtv_handle();
        }

    private:
        // 独立有界暂存池（上传/读回），惰性初始化一次：计算 buffer 只持 DEFAULT 显存，
        // 上传/读回暂存不内建于 buffer，由这两个池按尺寸复接管。
        void ensure_staging_pools() {
            std::call_once(m_staging_pool_once, [this]() {
                auto* dev = m_context ? m_context->get_dx12_device() : nullptr;
                if (dev) {
                    m_upload_staging_pool =
                        std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_UPLOAD);
                    m_readback_staging_pool =
                        std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK);
                }
            });
        }

        dx12_context* m_context;
        std::unique_ptr<dx12_transfer_staging_pool> m_upload_staging_pool;
        std::unique_ptr<dx12_transfer_staging_pool> m_readback_staging_pool;
        std::once_flag m_staging_pool_once;
    };

    inline std::unique_ptr<device> dx12_context::get_device() {
        if (!m_initialized) {
            throw rhi_error("DirectX 12上下文未初始化");
        }
        auto dev = std::make_unique<dx12_device>(this);
        device* raw = dev.release();
        return std::unique_ptr<device>(raw);
    }

}
}
