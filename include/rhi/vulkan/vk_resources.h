#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// include/rhi/vulkan/vk_resources.h — Vulkan 原生资源实现（T4b）
//
// C3：全部直接消费 VkBuffer / VkImage / VkSampler / VkDeviceMemory，不为对齐
// DX12/GL 引中间层。
//
//   vk_buffer   —— VkBuffer + VkDeviceMemory；map/unmap（vkMapMemory，非
//                  coherent 内存按规范 flush/invalidate）、host-visible 直读写
//                  与 device-local 内部 staging 拷贝双路径、C4 溢出三接口
//                  （set_overflow/is_overflow/ensure_storage/release_storage/
//                  is_storage_released：释放 VRAM 保留 C++ 对象身份，ensure 时
//                  重建 VkBuffer/VkDeviceMemory——池化「对象句柄」语义）。
//   vk_texture  —— VkImage + VkDeviceMemory + VkImageView；layout 状态机
//                  （UNDEFINED→TRANSFER→SHADER_READ，杜绝冗余转换）、内部
//                  staging 上传/读回（immediate submit + 屏障）。
//   vk_sampler  —— VkSampler（filter/address/compare 映射）。
//
// 手册：docs/开发手册/rhi/vulkan/vk_resources.md（C12 同批产出）
// ============================================================================

#if defined(DSWY_RHI_HAS_VULKAN)

#include "../resources.h"
#include "../types.h"
#include "vk_utils.h"
#include "../../message/print.hpp"

#include <cstring>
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
namespace vulkan {

    // ==========================================================================
    // vk_buffer
    // ==========================================================================
    class vk_buffer : public buffer {
    public:
        /// @param initial_storage_released true = 构造后即不分配 VRAM（溢出模式
        ///   新建缓冲用：免「先分配再释放」churn，观察终态与 GL 路径一致）
        vk_buffer(std::shared_ptr<vk_gpu_core> core, size_t size, buffer_type type,
                  buffer_usage usage, memory_property properties,
                  bool initial_storage_released = false)
            : m_core(std::move(core)), m_size(size), m_type(type),
              m_usage(usage), m_properties(properties) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_buffer: Vulkan 设备无效");
            }
            if (size == 0) {
                throw rhi_error("vk_buffer: size 不能为 0");
            }
            if (initial_storage_released) {
                m_storage_released = true;   // 溢出模式：延迟到 ensure_storage 再分配
            } else if (!create_storage()) {
                throw rhi_error("vk_buffer: 创建 VkBuffer/分配显存失败");
            }
        }

        ~vk_buffer() override {
            destroy_storage();
        }

        // ── buffer 抽象接口 ──

        void* map() override {
            if (m_mapped) return m_mapped;
            if (!ensure_storage()) {
                throw rhi_error("vk_buffer: 显存重新分配失败（VK_ERROR_OUT_OF_DEVICE_MEMORY），无法映射");
            }
            void* p = nullptr;
            VkResult r = vkMapMemory(m_core->device, m_memory, 0, VK_WHOLE_SIZE, 0, &p);
            if (r != VK_SUCCESS || !p) {
                throw rhi_error(std::string("vk_buffer: vkMapMemory 失败: ") + vk_result_string(r));
            }
            // 非 coherent：读前失效（把设备侧最新写拉进来；host 写入不受影响）
            if (m_non_coherent) {
                VkMappedMemoryRange range{};
                range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory = m_memory;
                range.offset = 0;
                range.size = VK_WHOLE_SIZE;
                vkInvalidateMappedMemoryRanges(m_core->device, 1, &range);
            }
            m_mapped = p;
            return p;
        }

        void unmap() override {
            if (!m_mapped) return;
            if (m_non_coherent) {
                // 非 coherent：写后刷新（host 写对设备可见）
                VkMappedMemoryRange range{};
                range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory = m_memory;
                range.offset = 0;
                range.size = VK_WHOLE_SIZE;
                vkFlushMappedMemoryRanges(m_core->device, 1, &range);
            }
            vkUnmapMemory(m_core->device, m_memory);
            m_mapped = nullptr;
        }

        size_t get_size() const override { return m_size; }
        buffer_type get_type() const override { return m_type; }

        bool readback_data(void* dst, size_t size, size_t offset = 0) override {
            if (!dst || size == 0 || offset + size > m_size) return false;
            if (!ensure_storage()) return false;
            if (m_host_visible) {
                try {
                    void* p = map();
                    if (!p) return false;
                    std::memcpy(dst, static_cast<const char*>(p) + offset, size);
                    unmap();
                } catch (const std::exception&) {
                    return false;   // map 失败按接口约定返回 false（不抛）
                }
                return true;
            }
            // device-local：内部 staging 拷贝（C3 原生一次性提交）
            return vk_copy_buffer_to_host(m_core.get(), m_buffer, offset, dst, size);
        }

        // ── vk 原生扩展（非抽象面，供 device/测试/T5 使用） ──

        /// 上传数据（host-visible 直写；device-local 走内部 staging 拷贝）
        void upload_data(const void* data, size_t size, size_t offset = 0) {
            if (!data || size == 0 || offset + size > m_size) {
                throw rhi_error("vk_buffer: upload_data 参数越界");
            }
            if (!ensure_storage()) {
                throw rhi_error("vk_buffer: 显存重新分配失败，无法上传");
            }
            if (m_host_visible) {
                void* p = map();
                std::memcpy(static_cast<char*>(p) + offset, data, size);
                unmap();
                return;
            }
            if (!vk_copy_host_to_buffer(m_core.get(), m_buffer, offset, data, size)) {
                throw rhi_error("vk_buffer: device-local 上传拷贝失败");
            }
        }

        void* get_native_handle() const {
            // VkBuffer 为可调度句柄（指针）：直接按指针宽度返回，与 GL 的
            // GLuint 装箱 / DX12 的 COM 指针同一「原生句柄」语义
            //（rhi::buffer 基类无 get_native_handle 纯虚，故非 override）
            return static_cast<void*>(m_buffer);
        }

        VkBuffer get_vk_buffer() const { return m_buffer; }
        VkDeviceMemory get_vk_memory() const { return m_memory; }
        bool is_host_visible() const { return m_host_visible; }
        bool is_valid_handle() const { return m_buffer != VK_NULL_HANDLE; }
        memory_property get_memory_property() const { return m_properties; }

        // ── C4：显存溢出模式接口（覆写 resources.h:44-51 默认空实现） ──
        // 语义对齐 GL gl_resources.h:167-225：溢出缓冲数据驻留主机内存
        // （gpu_tensor.host_data），VRAM 仅在使用期分配；回池确认后释放。
        // vk 落地：release = 销毁 VkBuffer+VkDeviceMemory（保留 C++ 对象身份
        // ——池的 free/pending 表指针不变），ensure = 按原创建参数重建。

        void set_overflow(bool v) override { m_overflow = v; }
        bool is_overflow() const override { return m_overflow; }

        bool ensure_storage() override {
            if (!m_storage_released) return true;
            if (m_core->device == VK_NULL_HANDLE) return false;
            if (!create_storage()) {
                print(MES::_err, "<VK_Buffer> 显存重新分配失败: VK_ERROR_OUT_OF_DEVICE_MEMORY (大小={} 字节)",
                      m_size);
                return false;
            }
            return true;
        }

        void release_storage() override {
            if (m_storage_released) return;   // 幂等（对齐 GL）
            destroy_storage();
        }

        bool is_storage_released() const override { return m_storage_released; }

    private:
        /// 创建 VkBuffer + 分配并绑定显存；失败返回 false（不抛——ensure 路径
        /// 需要 false 语义，构造路径据此转 rhi_error）
        bool create_storage() {
            VkBufferCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            ci.size = m_size;
            ci.usage = vk_to_buffer_usage(m_type, m_usage);
            ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            VkResult r = vkCreateBuffer(m_core->device, &ci, nullptr, &m_buffer);
            if (r != VK_SUCCESS) {
                m_buffer = VK_NULL_HANDLE;
                print(MES::_err, "<VK_Buffer> vkCreateBuffer 失败: {} (大小={} 字节)",
                      vk_result_string(r), m_size);
                return false;
            }

            VkMemoryRequirements reqs{};
            vkGetBufferMemoryRequirements(m_core->device, m_buffer, &reqs);

            // 内存类型：显式 host_visible / device_local 优先按声明；均未声明时
            // 默认 DEVICE_LOCAL（GPU 侧缓冲），声明 host_visible 时取
            // HOST_VISIBLE + 尽量 HOST_COHERENT（无 coherent 则非 coherent 走
            // flush/invalidate 规范路径）
            const auto props_v = static_cast<int>(m_properties);
            const bool want_host = (props_v & static_cast<int>(memory_property::host_visible)) != 0;
            const bool want_local = (props_v & static_cast<int>(memory_property::device_local)) != 0;
            VkMemoryPropertyFlags required = 0;
            VkMemoryPropertyFlags preferred = 0;
            if (want_host) {
                required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
                preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            } else if (want_local) {
                required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            } else {
                required = 0;
                preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            }

            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkDeviceSize allocated = 0;
            uint32_t type_index = 0;
            r = m_core->allocate_memory(reqs, required | preferred, memory, allocated,
                                        &type_index);
            // allocate_memory 按 required|preferred 精确选型；preferred 位可能无
            // 匹配 ⇒ 退化为只求 required（非 coherent 走规范 flush/invalidate）
            if (r != VK_SUCCESS && preferred != required) {
                r = m_core->allocate_memory(reqs, required, memory, allocated, &type_index);
            }
            if (r != VK_SUCCESS) {
                vkDestroyBuffer(m_core->device, m_buffer, nullptr);
                m_buffer = VK_NULL_HANDLE;
                print(MES::_err, "<VK_Buffer> 显存分配失败: {} (大小={} 字节)",
                      vk_result_string(r), m_size);
                return false;
            }

            r = vkBindBufferMemory(m_core->device, m_buffer, memory, 0);
            if (r != VK_SUCCESS) {
                m_core->free_memory(memory);
                vkDestroyBuffer(m_core->device, m_buffer, nullptr);
                m_buffer = VK_NULL_HANDLE;
                print(MES::_err, "<VK_Buffer> vkBindBufferMemory 失败: {}", vk_result_string(r));
                return false;
            }

            m_memory = memory;
            m_allocated_size = allocated;
            // 可见性/一致性：按实际选中类型的 flags 判定（与分配同口径）
            {
                VkPhysicalDeviceMemoryProperties mem_props{};
                vkGetPhysicalDeviceMemoryProperties(m_core->physical, &mem_props);
                const VkMemoryPropertyFlags flags =
                    (type_index < mem_props.memoryTypeCount)
                        ? mem_props.memoryTypes[type_index].propertyFlags : 0;
                m_host_visible = (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
                m_non_coherent = m_host_visible &&
                                 ((flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0);
            }
            m_storage_released = false;
            return true;
        }

        /// 销毁 VkBuffer + 释放显存，置「存储已释放」（对象身份保留——C++ 对象
        /// 仍在，池表指针不变；ensure_storage 可重建）
        void destroy_storage() {
            if (m_mapped && m_memory != VK_NULL_HANDLE) {
                vkUnmapMemory(m_core->device, m_memory);
                m_mapped = nullptr;
            }
            if (m_buffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(m_core->device, m_buffer, nullptr);
                m_buffer = VK_NULL_HANDLE;
            }
            if (m_memory != VK_NULL_HANDLE) {
                m_core->free_memory(m_memory);
                m_memory = VK_NULL_HANDLE;
            }
            m_allocated_size = 0;
            m_host_visible = false;
            m_non_coherent = false;
            m_storage_released = true;
        }

        std::shared_ptr<vk_gpu_core> m_core;
        size_t m_size;
        buffer_type m_type;
        buffer_usage m_usage;
        memory_property m_properties;

        VkBuffer m_buffer = VK_NULL_HANDLE;
        VkDeviceMemory m_memory = VK_NULL_HANDLE;
        VkDeviceSize m_allocated_size = 0;
        void* m_mapped = nullptr;
        bool m_host_visible = false;
        bool m_non_coherent = false;
        bool m_overflow = false;           // 溢出模式标记（C4）
        bool m_storage_released = false;   // VRAM 是否已释放（C4）
    };

    // ==========================================================================
    // vk_texture
    // ==========================================================================
    class vk_texture : public texture {
    public:
        vk_texture(std::shared_ptr<vk_gpu_core> core, texture_type type, texture_format format,
                   extents3d extents, uint32_t mip_levels, uint32_t array_layers,
                   texture_usage usage)
            : m_core(std::move(core)), m_type(type), m_format(format), m_extents(extents),
              m_mip_levels(mip_levels == 0 ? 1 : mip_levels), m_array_layers(array_layers == 0 ? 1 : array_layers),
              m_usage(usage) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_texture: Vulkan 设备无效");
            }
            m_vk_format = vk_to_format(m_format);
            if (m_vk_format == VK_FORMAT_UNDEFINED) {
                throw rhi_error("vk_texture: 该纹理格式无对应 VkFormat（supports_texture_format 为 false 的格式不可创建）");
            }
            if (m_extents.width == 0 || m_extents.height == 0) {
                throw rhi_error("vk_texture: 尺寸非法（0）");
            }
            if (m_type == texture_type::texture_cube && m_array_layers != 6) {
                throw rhi_error("vk_texture: cube 纹理要求 array_layers == 6");
            }
            if (m_type == texture_type::texture_3d && m_array_layers != 1) {
                throw rhi_error("vk_texture: 3D 纹理要求 array_layers == 1");
            }
            // mip 上限校验（超出 = validation 必报错，改为显式失败）
            const uint32_t max_dim = m_type == texture_type::texture_3d
                ? (m_extents.width > m_extents.height ? m_extents.width : m_extents.height)
                : (m_extents.width > m_extents.height ? m_extents.width : m_extents.height);
            uint32_t max_mips = 1;
            while ((max_dim >> max_mips) > 0) ++max_mips;
            if (m_mip_levels > max_mips) {
                throw rhi_error("vk_texture: mip_levels 超过尺寸上限（" + std::to_string(m_mip_levels) +
                                " > " + std::to_string(max_mips) + "）");
            }
            create_image();
            create_view();
        }

        ~vk_texture() override {
            if (!m_core || m_core->device == VK_NULL_HANDLE) return;
            if (m_view != VK_NULL_HANDLE) vkDestroyImageView(m_core->device, m_view, nullptr);
            if (m_image != VK_NULL_HANDLE) vkDestroyImage(m_core->device, m_image, nullptr);
            if (m_memory != VK_NULL_HANDLE) m_core->free_memory(m_memory);
        }

        // ── texture 抽象接口 ──
        texture_type get_type() const override { return m_type; }
        texture_format get_format() const override { return m_format; }
        extents3d get_extents() const override { return m_extents; }
        uint32_t get_mip_levels() const override { return m_mip_levels; }
        uint32_t get_array_layers() const override { return m_array_layers; }

        /// 上传纹理数据（第 0 层、指定 mip；与 GL glTexSubImage 同口径）。
        /// 内部：staging → 一次性提交（layout 迁移 + vkCmdCopyBufferToImage）→
        /// 迁移到 SHADER_READ_ONLY_OPTIMAL 并记录 layout 状态机。
        void upload_data(const void* data, uint32_t mip_level = 0) override {
            if (!data) throw rhi_error("vk_texture: upload_data 空指针");
            if (mip_level >= m_mip_levels) throw rhi_error("vk_texture: mip_level 越界");

            const uint32_t w = mip_extent(mip_level).width;
            const uint32_t h = mip_extent(mip_level).height;
            const uint32_t d = mip_extent(mip_level).depth;
            const size_t texel = vk_format_texel_size(m_vk_format);
            if (texel == 0) throw rhi_error("vk_texture: 该格式不支持 T4 上传路径（压缩格式待 T9+）");
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * d * texel;

            std::string err;
            vk_temp_host_buffer tmp;
            if (!vk_create_temp_host_buffer(m_core.get(), bytes, tmp, err)) {
                throw rhi_error("vk_texture: 上传 staging 创建失败: " + err);
            }
            void* mapped = nullptr;
            VkResult r = vkMapMemory(m_core->device, tmp.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
            if (r != VK_SUCCESS) {
                vk_destroy_temp_host_buffer(m_core.get(), tmp);
                throw rhi_error(std::string("vk_texture: staging map 失败: ") + vk_result_string(r));
            }
            std::memcpy(mapped, data, static_cast<size_t>(bytes));
            vkUnmapMemory(m_core->device, tmp.memory);

            const VkImageLayout old_layout = m_layout;
            bool ok = m_core->immediate_submit([&](VkCommandBuffer cmd) {
                // ① 当前 layout → TRANSFER_DST
                image_barrier(cmd, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
                // ② 拷贝（第 0 层）
                VkBufferImageCopy region{};
                region.bufferOffset = 0;
                region.bufferRowLength = 0;    // 紧凑排布
                region.bufferImageHeight = 0;
                region.imageSubresource.aspectMask = vk_format_aspect(m_vk_format);
                region.imageSubresource.mipLevel = mip_level;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;
                region.imageOffset = {0, 0, 0};
                region.imageExtent = {w, h, d};
                vkCmdCopyBufferToImage(cmd, tmp.buffer, m_image,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                // ③ TRANSFER_DST → SHADER_READ_ONLY（默认采样终态；dst 用全命令
                //    覆盖后续任意读用法）
                image_barrier(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT);
            }, &err);
            vk_destroy_temp_host_buffer(m_core.get(), tmp);
            if (!ok) throw rhi_error("vk_texture: 上传提交失败: " + err);
            m_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }

        bool readback_pixels(void* dst, texture_format fmt,
                             uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                             uint32_t mip_level = 0) override {
            if (!dst || w == 0 || h == 0) return false;
            if (mip_level >= m_mip_levels) return false;
            if (m_layout == VK_IMAGE_LAYOUT_UNDEFINED) return false;  // 无内容可读

            const VkFormat read_fmt = (fmt == texture_format::none)
                ? m_vk_format : vk_to_format(fmt);
            const size_t texel = vk_format_texel_size(read_fmt);
            if (texel == 0) return false;
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * texel;

            std::string err;
            vk_temp_host_buffer tmp;
            if (!vk_create_temp_host_buffer(m_core.get(), bytes, tmp, err)) {
                print(MES::_err, "<VK_Texture> 读回 staging 创建失败: {}", err);
                return false;
            }

            const VkImageLayout old_layout = m_layout;
            bool ok = m_core->immediate_submit([&](VkCommandBuffer cmd) {
                // ① 当前 layout → TRANSFER_SRC（全命令保守 src，覆盖未知前序用法）
                image_barrier(cmd, old_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                // ② 拷贝到 staging（行紧凑：bufferRowLength=0）
                VkBufferImageCopy region{};
                region.bufferOffset = 0;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;
                region.imageSubresource.aspectMask = vk_format_aspect(read_fmt);
                region.imageSubresource.mipLevel = mip_level;
                region.imageSubresource.baseArrayLayer = 0;
                region.imageSubresource.layerCount = 1;
                region.imageOffset = {static_cast<int32_t>(x), static_cast<int32_t>(y), 0};
                region.imageExtent = {w, h, 1};
                vkCmdCopyImageToBuffer(cmd, m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       tmp.buffer, 1, &region);
                // ③ 还原 layout（dst 用全命令覆盖后续任意用法）
                image_barrier(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, old_layout,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
            }, &err);
            if (!ok) {
                print(MES::_err, "<VK_Texture> 读回提交失败: {}", err);
                vk_destroy_temp_host_buffer(m_core.get(), tmp);
                return false;
            }

            void* mapped = nullptr;
            VkResult r = vkMapMemory(m_core->device, tmp.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
            if (r != VK_SUCCESS) {
                vk_destroy_temp_host_buffer(m_core.get(), tmp);
                return false;
            }
            std::memcpy(dst, mapped, static_cast<size_t>(bytes));
            vkUnmapMemory(m_core->device, tmp.memory);
            vk_destroy_temp_host_buffer(m_core.get(), tmp);
            return true;
        }

        void* get_native_handle() const override {
            return static_cast<void*>(m_image);   // VkImage 原生句柄
        }

        // ── vk 原生扩展（T5 layout 状态机 / 描述符绑定用） ──
        VkImage get_vk_image() const { return m_image; }
        VkImageView get_vk_view() const { return m_view; }
        VkFormat get_vk_format() const { return m_vk_format; }
        VkImageLayout get_layout() const { return m_layout; }
        /// T5 及内部路径写入已知 layout（外部状态机接管后使用）
        void set_layout(VkImageLayout l) { m_layout = l; }

    private:
        extents3d mip_extent(uint32_t mip) const {
            extents3d e{
                m_extents.width >> mip,
                m_extents.height >> mip,
                (m_type == texture_type::texture_3d) ? (m_extents.depth >> mip) : 1u
            };
            if (e.width == 0) e.width = 1;
            if (e.height == 0) e.height = 1;
            if (e.depth == 0) e.depth = 1;
            return e;
        }

        /// 屏障助手：aspect 取本纹理格式（depth/stencil/color 自动）。
        /// old==UNDEFINED 时 src 强制 TOP_OF_PIPE/0（内容丢弃语义，规范写法）；
        /// 其余 src/dst 由调用方给（前序用法未知时用全命令保守掩码，不制造 hazard，
        /// 代价是偏保守——T5 落地真实 layout 状态机后收敛为精确 stage/access）。
        void image_barrier(VkCommandBuffer cmd, VkImageLayout old_layout,
                           VkImageLayout new_layout,
                           VkPipelineStageFlags src_stage, VkAccessFlags src_access,
                           VkPipelineStageFlags dst_stage, VkAccessFlags dst_access) const {
            if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED) {
                src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                src_access = 0;
            }
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout = old_layout;
            barrier.newLayout = new_layout;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = m_image;
            barrier.srcAccessMask = src_access;
            barrier.dstAccessMask = dst_access;
            barrier.subresourceRange.aspectMask = vk_format_aspect(m_vk_format);
            barrier.subresourceRange.baseMipLevel = 0;
            barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
            vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }

        void create_image() {
            VkImageCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            if (m_type == texture_type::texture_cube) {
                ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
            }
            ci.imageType = vk_to_image_type(m_type);
            ci.format = m_vk_format;
            ci.extent = {m_extents.width, m_extents.height,
                         m_type == texture_type::texture_3d ? m_extents.depth : 1u};
            ci.mipLevels = m_mip_levels;
            ci.arrayLayers = m_type == texture_type::texture_3d ? 1u : m_array_layers;
            ci.samples = VK_SAMPLE_COUNT_1_BIT;
            ci.tiling = VK_IMAGE_TILING_OPTIMAL;
            ci.usage = vk_to_image_usage(m_usage);
            ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            VkResult r = vkCreateImage(m_core->device, &ci, nullptr, &m_image);
            if (r != VK_SUCCESS) {
                m_image = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_texture: vkCreateImage 失败: ") + vk_result_string(r));
            }

            VkMemoryRequirements reqs{};
            vkGetImageMemoryRequirements(m_core->device, m_image, &reqs);
            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkDeviceSize allocated = 0;
            r = m_core->allocate_memory(reqs, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory, allocated);
            if (r != VK_SUCCESS) {
                vkDestroyImage(m_core->device, m_image, nullptr);
                m_image = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_texture: 显存分配失败: ") + vk_result_string(r));
            }
            r = vkBindImageMemory(m_core->device, m_image, memory, 0);
            if (r != VK_SUCCESS) {
                m_core->free_memory(memory);
                vkDestroyImage(m_core->device, m_image, nullptr);
                m_image = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_texture: vkBindImageMemory 失败: ") + vk_result_string(r));
            }
            m_memory = memory;
            m_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }

        void create_view() {
            VkImageViewCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ci.image = m_image;
            ci.viewType = vk_to_image_view_type(m_type, m_array_layers);
            ci.format = m_vk_format;
            ci.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                             VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
            ci.subresourceRange.aspectMask = vk_format_aspect(m_vk_format);
            ci.subresourceRange.baseMipLevel = 0;
            ci.subresourceRange.levelCount = m_mip_levels;
            ci.subresourceRange.baseArrayLayer = 0;
            ci.subresourceRange.layerCount = m_type == texture_type::texture_3d ? 1u : m_array_layers;
            VkResult r = vkCreateImageView(m_core->device, &ci, nullptr, &m_view);
            if (r != VK_SUCCESS) {
                m_view = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_texture: vkCreateImageView 失败: ") + vk_result_string(r));
            }
        }

        std::shared_ptr<vk_gpu_core> m_core;
        texture_type m_type;
        texture_format m_format;
        extents3d m_extents;
        uint32_t m_mip_levels;
        uint32_t m_array_layers;
        texture_usage m_usage;

        VkFormat m_vk_format = VK_FORMAT_UNDEFINED;
        VkImage m_image = VK_NULL_HANDLE;
        VkImageView m_view = VK_NULL_HANDLE;
        VkDeviceMemory m_memory = VK_NULL_HANDLE;
        VkImageLayout m_layout = VK_IMAGE_LAYOUT_UNDEFINED;   // layout 状态机（T5 复用）
    };

    // ==========================================================================
    // vk_sampler
    // ==========================================================================
    class vk_sampler : public sampler {
    public:
        vk_sampler(std::shared_ptr<vk_gpu_core> core, filter_mode mag_filter, filter_mode min_filter,
                   address_mode address_u, address_mode address_v, address_mode address_w,
                   compare_op compare_op)
            : m_core(std::move(core)) {
            if (!m_core || m_core->device == VK_NULL_HANDLE) {
                throw rhi_error("vk_sampler: Vulkan 设备无效");
            }
            VkSamplerCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            ci.magFilter = vk_to_filter(mag_filter);
            ci.minFilter = vk_to_filter(min_filter);
            ci.mipmapMode = (min_filter == filter_mode::linear)
                ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
            ci.addressModeU = vk_to_address_mode(address_u);
            ci.addressModeV = vk_to_address_mode(address_v);
            ci.addressModeW = vk_to_address_mode(address_w);
            ci.mipLodBias = 0.0f;
            ci.anisotropyEnable = VK_FALSE;   // 需 samplerAnisotropy 特性，T4 不启用
            ci.maxAnisotropy = 1.0f;
            ci.compareEnable = (compare_op != rhi::compare_op::never) ? VK_TRUE : VK_FALSE;
            ci.compareOp = vk_to_compare_op(compare_op);
            ci.minLod = 0.0f;
            ci.maxLod = 16.0f;                // 允许全 mip 链采样
            ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
            ci.unnormalizedCoordinates = VK_FALSE;
            VkResult r = vkCreateSampler(m_core->device, &ci, nullptr, &m_sampler);
            if (r != VK_SUCCESS) {
                m_sampler = VK_NULL_HANDLE;
                throw rhi_error(std::string("vk_sampler: vkCreateSampler 失败: ") + vk_result_string(r));
            }
        }

        ~vk_sampler() override {
            if (m_sampler != VK_NULL_HANDLE && m_core && m_core->device != VK_NULL_HANDLE) {
                vkDestroySampler(m_core->device, m_sampler, nullptr);
            }
        }

        VkSampler get_vk_sampler() const { return m_sampler; }
        void* get_native_handle() const { return static_cast<void*>(m_sampler); }

    private:
        std::shared_ptr<vk_gpu_core> m_core;
        VkSampler m_sampler = VK_NULL_HANDLE;
    };

} // namespace vulkan
} // namespace rhi

#endif // DSWY_RHI_HAS_VULKAN
