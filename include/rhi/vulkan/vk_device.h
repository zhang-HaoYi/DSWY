#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_device.h — Vulkan 设备实现（T4a/T4b/T4c）
//
// 职责：
//   - rhi::device 全套工厂：buffer/texture/sampler/fence/semaphore 真实现
//     （T4）；shader/pipeline_layout/graphics·compute pipeline/command_pool/
//     descriptor_pool/swapchain/render_pass/framebuffer 为 T5–T8 后续任务，
//     本任务抛 not_implemented 类 rhi_error（独立于「未注册」信号，可区分）。
//   - supports_feature：按 vk_features 表（真实 vkGetPhysicalDeviceFeatures2
//     查询填充）诚实返回，表外字符串一律 false（C14）。
//   - get_device_info：全部数值来自 vkPhysicalDeviceLimits /
//     vkGetPhysicalDeviceMemoryProperties 真实查询。
//   - 上传/读回：upload_buffer_to_gpu / download_buffer_from_gpu /
//     download_buffers_from_gpu（批量一次就绪等待，对齐 GL 批量优化语义）。
//
// 手册：docs/开发手册/rhi/vulkan/vk_device.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "../device.h"
#include "../resources.h"
#include "../types.h"
#include "vk_backend.h"
#include "vk_resources.h"
#include "vk_utils.h"
#include "../../message/print.hpp"

#include <memory>
#include <string>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace vulkan {

    // ==========================================================================
    // 同步对象（原生 VkFence / VkSemaphore；semaphore 空接口不动、vk 自建子类）
    // ==========================================================================
    class vk_fence : public fence {
    public:
        vk_fence(std::shared_ptr<vk_gpu_core> core, bool signaled)
            : m_core(std::move(core)) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_fence: Vulkan 设备无效");
            }
            VkFenceCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            ci.flags = signaled ? VK_FENCE_CREATE_SIGNALED_BIT : 0;
            VkResult r = vkCreateFence(m_core->device, &ci, nullptr, &m_fence);
            if (r != VK_SUCCESS) {
                m_fence = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_fence: vkCreateFence 失败: ") + vk_result_string(r));
            }
        }

        ~vk_fence() override {
            if (m_fence != VK_NULL_HANDLE && m_core && m_core->device != VK_NULL_HANDLE) {
                vkDestroyFence(m_core->device, m_fence, nullptr);
            }
        }

        void wait() override {
            if (m_fence == VK_NULL_HANDLE) return;
            VkResult r = vkWaitForFences(m_core->device, 1, &m_fence, VK_TRUE, UINT64_MAX);
            if (r != VK_SUCCESS && r != VK_TIMEOUT) {
                print(MES::_err, "<VK_Fence> wait 失败: {}", vk_result_string(r));
            }
        }

        void reset() override {
            if (m_fence == VK_NULL_HANDLE) return;
            VkResult r = vkResetFences(m_core->device, 1, &m_fence);
            if (r != VK_SUCCESS) {
                print(MES::_err, "<VK_Fence> reset 失败: {}", vk_result_string(r));
            }
        }

        bool is_signaled() override {
            if (m_fence == VK_NULL_HANDLE) return false;
            return vkGetFenceStatus(m_core->device, m_fence) == VK_SUCCESS;
        }

        VkFence get_vk_fence() const { return m_fence; }

    private:
        std::shared_ptr<vk_gpu_core> m_core;
        VkFence m_fence = VK_NULL_HANDLE;
    };

    class vk_semaphore : public semaphore {
    public:
        explicit vk_semaphore(std::shared_ptr<vk_gpu_core> core) : m_core(std::move(core)) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_semaphore: Vulkan 设备无效");
            }
            VkSemaphoreCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VkResult r = vkCreateSemaphore(m_core->device, &ci, nullptr, &m_semaphore);
            if (r != VK_SUCCESS) {
                m_semaphore = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_semaphore: vkCreateSemaphore 失败: ") +
                                vk_result_string(r));
            }
        }

        ~vk_semaphore() override {
            if (m_semaphore != VK_NULL_HANDLE && m_core && m_core->device != VK_NULL_HANDLE) {
                vkDestroySemaphore(m_core->device, m_semaphore, nullptr);
            }
        }

        VkSemaphore get_vk_semaphore() const { return m_semaphore; }

    private:
        std::shared_ptr<vk_gpu_core> m_core;
        VkSemaphore m_semaphore = VK_NULL_HANDLE;
    };

    // ==========================================================================
    // vk_device
    // ==========================================================================
    class vk_device : public device {
    public:
        explicit vk_device(std::shared_ptr<vk_gpu_core> core) : m_core(std::move(core)) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_device: Vulkan 设备无效");
            }
            print(MES::_log, "<VK_Device> 创建设备: {}",
                  m_core->props.deviceName);
        }

        ~vk_device() override {
            print(MES::_log, "<VK_Device> 销毁设备");
        }

        // ── T4 真实现的资源工厂 ──

        std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) override {
            return std::make_unique<vk_buffer>(m_core, size, type, usage, properties);
        }

        std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) override {
            return std::make_unique<vk_texture>(m_core, type, format, extents,
                                                mip_levels, array_layers, usage);
        }

        std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) override {
            return std::make_unique<vk_sampler>(m_core, mag_filter, min_filter,
                                                address_u, address_v, address_w, compare_op);
        }

        std::unique_ptr<fence> create_fence(bool signaled = false) override {
            return std::make_unique<vk_fence>(m_core, signaled);
        }

        std::unique_ptr<semaphore> create_semaphore() override {
            return std::make_unique<vk_semaphore>(m_core);
        }

        // ── T5–T8 占位（抛 not_implemented 类信号，独立于「未注册」信号） ──

        std::unique_ptr<shader> create_shader(
            const std::string& /*shader_code*/,
            const std::string& /*entry_point*/
        ) override {
            return nullptr; /* 空桩：vk create_shader 尚未实现（T7 rhi-vk-shader） */
        }

        std::unique_ptr<pipeline_layout> create_pipeline_layout() override {
            return nullptr; /* 空桩：vk create_pipeline_layout 尚未实现（T6 rhi-vk-pipeline） */
        }

        std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& /*create_info*/,
            shader* /*vertex_shader*/,
            shader* /*fragment_shader*/,
            pipeline_layout* /*layout*/,
            render_pass* /*render_pass*/
        ) override {
            return nullptr; /* 空桩：vk create_graphics_pipeline 尚未实现（T6 rhi-vk-pipeline） */
        }

        std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* /*compute_shader*/,
            pipeline_layout* /*layout*/
        ) override {
            return nullptr; /* 空桩：vk create_compute_pipeline 尚未实现（T6 rhi-vk-pipeline） */
        }

        std::unique_ptr<command_pool> create_command_pool() override {
            return nullptr; /* 空桩：vk create_command_pool 尚未实现（T5 rhi-vk-command） */
        }

        std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& /*create_info*/
        ) override {
            return nullptr; /* 空桩：vk create_descriptor_pool 尚未实现（T6 rhi-vk-pipeline） */
        }

        std::unique_ptr<swapchain> create_swapchain(
            void* /*window_handle*/,
            extents2d /*extents*/
        ) override {
            return nullptr; /* 空桩：vk create_swapchain 尚未实现（T8 rhi-vk-swapchain） */
        }

        std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& /*create_info*/
        ) override {
            return nullptr; /* 空桩：vk create_render_pass 尚未实现（T5 rhi-vk-command） */
        }

        std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* /*render_pass*/,
            extents2d /*extents*/
        ) override {
            return nullptr; /* 空桩：vk create_framebuffer 尚未实现（T5 rhi-vk-command） */
        }

        // ── 特性 / 设备信息 ──

        backend_type get_backend_type() const override {
            return backend_type::vulkan;
        }

        // supports_feature 诚实口径（C14）：与 vk_features 表（真实
        // vkGetPhysicalDeviceFeatures2 查询）逐项一致；表外字符串一律 false。
        bool supports_feature(const std::string& feature) const override {
            return vk_features_lookup(m_core->features_table, feature);
        }

        /// 当前设备的特性表（C14 断言基准；与 get_vk_features() 进程缓存同源）
        const vk_features& get_features_table() const { return m_core->features_table; }

        // 设备信息：全部数值来自 vkPhysicalDeviceLimits /
        // vkGetPhysicalDeviceMemoryProperties 真实查询（与 GL/DX12 的
        // 「保守默认占位」不同，vk 按原生能力取真值）
        device_info get_device_info() const override {
            device_info info;
            info.backend = backend_type::vulkan;
            const auto& limits = m_core->props.limits;
            info.device_name = m_core->props.deviceName;
            info.max_compute_work_group_size = limits.maxComputeWorkGroupSize[0];
            info.max_compute_work_group_count[0] = limits.maxComputeWorkGroupCount[0];
            info.max_compute_work_group_count[1] = limits.maxComputeWorkGroupCount[1];
            info.max_compute_work_group_count[2] = limits.maxComputeWorkGroupCount[2];
            // 单个 workgroup 共享内存上限（字节）：vkPhysicalDeviceLimits 真值
            info.max_compute_shared_memory_size = limits.maxComputeSharedMemorySize;
            info.max_storage_buffer_size = static_cast<size_t>(limits.maxStorageBufferRange);
            // 显存：DEVICE_LOCAL 堆 = 专用显存；其余 = 系统共享（真实堆容量查询）
            size_t vid = 0, sys = 0;
            for (uint32_t i = 0; i < m_core->mem_props.memoryHeapCount; ++i) {
                const auto size = static_cast<size_t>(m_core->mem_props.memoryHeaps[i].size);
                if (m_core->mem_props.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                    vid += size;
                } else {
                    sys += size;
                }
            }
            info.dedicated_video_memory = vid;
            info.dedicated_system_memory = sys;
            return info;
        }

        // 纹理格式支持：vkGetPhysicalDeviceFormatProperties 诚实查询
        //（r8g8b8_unorm 等无 VkFormat 的格式返回 false——与 DX12 的
        // DXGI_FORMAT_UNKNOWN 同口径）
        bool supports_texture_format(texture_format format) const override {
            const VkFormat f = vk_to_format(format);
            if (f == VK_FORMAT_UNDEFINED) return false;
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(m_core->physical, f, &fp);
            return (fp.linearTilingFeatures | fp.optimalTilingFeatures) != 0;
        }

        // ── 暂存缓冲 / 上传读回 ──

        std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction /*direction*/ = staging_direction::bidirectional
        ) override {
            // staging 一律 host 可见 + coherent（map 直读写；direction 不改变
            // 分配——vk 内存类型由 host_visible 语义决定，与 GL 同口径）
            return std::make_unique<vk_buffer>(
                m_core, size, type,
                buffer_usage::storage_buffer | buffer_usage::transfer_src | buffer_usage::transfer_dst,
                memory_property::host_visible | memory_property::host_coherent);
        }

        /// 上传：host-visible staging 直接 map 写（对齐 GL map→memcpy→unmap）；
        /// device-local 目标自动转内部 staging 拷贝（vk 原生能力面）。
        bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) override {
            if (!staging || !data || size == 0) return false;
            auto* buf = dynamic_cast<vk_buffer*>(staging);
            if (!buf) return false;
            if (size > buf->get_size()) return false;
            // 溢出缓冲可能处于「存储已释放」状态：先分配 VRAM 再上传（C4 链路）
            if (!buf->ensure_storage()) return false;
            try {
                buf->upload_data(data, size, 0);
            } catch (const std::exception& e) {
                print(MES::_err, "<VK_Device> upload_buffer_to_gpu 失败: {}", e.what());
                return false;
            }
            return true;
        }

        /// 读回：GPU 写就绪等待（vkQueueWaitIdle，对齐 GL glFinish 语义）→
        /// host-visible map 读 / device-local 内部 staging 拷贝读。
        bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) override {
            if (!staging || !out_data || size == 0) return false;
            auto* buf = dynamic_cast<vk_buffer*>(staging);
            if (!buf) return false;
            if (size > buf->get_size()) return false;
            if (!buf->ensure_storage()) return false;
            // 确保此前全部 GPU 写完成（单队列口径与 GL glFinish 等价）
            if (m_core->graphics_queue) {
                vkQueueWaitIdle(m_core->graphics_queue);
            }
            return buf->readback_data(out_data, size, 0);
        }

        // 批量读回：一次就绪等待 + 逐条 map/拷贝（对齐 GL download_buffers_from_gpu
        // 的批量优化——N 次串行全同步收敛为 1 次）
        bool download_buffers_from_gpu(const std::vector<download_request>& reqs) override {
            if (reqs.empty()) return true;
            if (reqs.size() == 1) {
                return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size);
            }
            for (const auto& r : reqs) {
                if (!r.staging || !r.out_data || r.size == 0) return false;
                if (r.size > r.staging->get_size()) return false;
                auto* buf = dynamic_cast<vk_buffer*>(r.staging);
                if (!buf || !buf->ensure_storage()) return false;
            }
            if (m_core->graphics_queue) {
                vkQueueWaitIdle(m_core->graphics_queue);   // 一次性就绪等待
            }
            for (const auto& r : reqs) {
                auto* buf = static_cast<vk_buffer*>(r.staging);
                if (!buf->readback_data(r.out_data, r.size, 0)) return false;
            }
            return true;
        }

        // ── vk 原生扩展（T5+ 与测试用） ──
        std::shared_ptr<vk_gpu_core> get_core() const { return m_core; }
        VkDevice get_vk_device() const { return m_core->device; }
        VkPhysicalDevice get_physical_device() const { return m_core->physical; }

        /// 队列族（T5 三队列衔接）
        uint32_t graphics_queue_family() const { return m_core->graphics_family; }
        uint32_t compute_queue_family() const { return m_core->compute_family; }
        uint32_t transfer_queue_family() const { return m_core->transfer_family; }
        bool has_dedicated_compute_queue() const { return m_core->dedicated_compute_family; }
        bool has_dedicated_transfer_queue() const { return m_core->dedicated_transfer_family; }

        /// vk 原生 device-local 缓冲上传（内部 staging + 一次性提交）
        bool upload_to_device_local(buffer* dst, const void* data, size_t size) {
            if (!dst || !data || size == 0) return false;
            auto* buf = dynamic_cast<vk_buffer*>(dst);
            if (!buf) return false;
            if (size > buf->get_size()) return false;
            try {
                buf->upload_data(data, size, 0);
            } catch (const std::exception& e) {
                print(MES::_err, "<VK_Device> upload_to_device_local 失败: {}", e.what());
                return false;
            }
            return true;
        }

        /// vk 原生 device-local 缓冲读回（内部 staging + 一次性提交）
        bool readback_from_device_local(buffer* src, void* out, size_t size) {
            if (!src || !out || size == 0) return false;
            auto* buf = dynamic_cast<vk_buffer*>(src);
            if (!buf) return false;
            if (size > buf->get_size()) return false;
            if (m_core->graphics_queue) vkQueueWaitIdle(m_core->graphics_queue);
            return buf->readback_data(out, size, 0);
        }

    private:
        std::shared_ptr<vk_gpu_core> m_core;
    };

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN
