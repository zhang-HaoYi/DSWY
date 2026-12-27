#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file descriptor_set.h
 * @brief 描述符集抽象层
 *
 * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、
 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层。
 */

#include "types.h"
#include "resources.h"
#include "shader_reflection.h"
#include <memory>
#include <vector>
#include <unordered_map>
#include <string>
#include <variant>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    enum class descriptor_type {
        uniform_buffer,
        storage_buffer,
        combined_image_sampler,
        sampled_image,
        storage_image,
        uniform_texel_buffer,
        storage_texel_buffer,
        input_attachment
    };

    struct descriptor_binding {
        uint32_t binding;
        descriptor_type type;
        uint32_t count;
        uint32_t stage_flags;
    };

    struct descriptor_set_layout_create_info {
        std::vector<descriptor_binding> bindings;
        uint32_t set_index;
    };

    class descriptor_set_layout {
    public:
        descriptor_set_layout() = default;
        virtual ~descriptor_set_layout() = default;
        
        virtual const descriptor_set_layout_create_info& get_create_info() const = 0;
    };

    struct descriptor_write {
        descriptor_type type;
        uint32_t binding;
        uint32_t array_element;

        // 【设计说明】variant 包含 unique_ptr 和 shared_ptr 两种指针类型：
        // - unique_ptr*: 原有接口，适用于独占所有权的 buffer（如临时 dispatch buffer）
        // - shared_ptr*: 新增接口，适用于共享所有权的 buffer（如 forward/backward 共用的 GPU buffer）
        //   典型场景：forward_gpu_sequential 将 GPU buffer 保存到 fwd_output_gpu_cache_，
        //   backward_sequential 直接使用同一个 GPU buffer，避免 CPU↔GPU 双重传输
        std::variant<
            std::unique_ptr<buffer>*,
            std::shared_ptr<buffer>*,
            std::unique_ptr<texture>*,
            std::unique_ptr<sampler>*,
            std::nullptr_t
        > resource;

        // DX12: 创建 D3D12_BUFFER_UAV_FLAG_RAW 视图（供 RWByteAddressBuffer 按字节寻址的
        // 着色器使用，StructureByteStride=0、NumElements=字节数）；GL 后端忽略该标志
        //（SSBO 天然按字节寻址）。默认 false ⇒ 现有 RWStructuredBuffer<float> 调用点不受影响。
        bool raw = false;
    };

    struct descriptor_copy {
        uint32_t src_binding;
        uint32_t src_array_element;
        uint32_t dst_binding;
        uint32_t dst_array_element;
        uint32_t count;
    };

    class descriptor_set {
    public:
        descriptor_set() = default;
        virtual ~descriptor_set() = default;
        
        virtual void write(const std::vector<descriptor_write>& writes) = 0;
        virtual void copy_from(const descriptor_set& src, const std::vector<descriptor_copy>& copies) = 0;
        
        virtual descriptor_set_layout* get_layout() const = 0;
    };

    struct descriptor_pool_create_info {
        uint32_t max_sets;
        std::vector<std::pair<descriptor_type, uint32_t>> pool_sizes;
    };

    class descriptor_pool {
    public:
        descriptor_pool() = default;
        virtual ~descriptor_pool() = default;
        
        virtual std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) = 0;
        virtual void reset() = 0;
    };

    struct descriptor_binding_info {
        std::string name;
        uint32_t binding;
        descriptor_type type;
        uint32_t set;
        uint32_t count;
    };

    class descriptor_manager {
    public:
        descriptor_manager() = default;
        virtual ~descriptor_manager() = default;
        
        virtual void initialize(const shader_reflection_data& reflection) {
            m_bindings.clear();
            
            for (const auto& ubo : reflection.uniform_buffers) {
                descriptor_binding_info info;
                info.name = ubo.name;
                info.binding = ubo.binding;
                info.type = descriptor_type::uniform_buffer;
                info.set = ubo.set;
                info.count = 1;
                m_bindings[ubo.name] = info;
            }
            
            for (const auto& tex : reflection.textures) {
                descriptor_binding_info info;
                info.name = tex.name;
                info.binding = tex.binding;
                info.type = descriptor_type::combined_image_sampler;
                info.set = tex.set;
                info.count = tex.array_size;
                m_bindings[tex.name] = info;
            }
            
            for (const auto& img : reflection.images) {
                descriptor_binding_info info;
                info.name = img.name;
                info.binding = img.binding;
                info.type = descriptor_type::storage_image;
                info.set = img.set;
                info.count = img.array_size;
                m_bindings[img.name] = info;
            }
            
            for (const auto& ssbo : reflection.storage_buffers) {
                descriptor_binding_info info;
                info.name = ssbo.name;
                info.binding = ssbo.binding;
                info.type = descriptor_type::storage_buffer;
                info.set = ssbo.set;
                info.count = 1;
                m_bindings[ssbo.name] = info;
            }
        }
        
        const descriptor_binding_info* get_binding(const std::string& name) const {
            auto it = m_bindings.find(name);
            if (it != m_bindings.end()) {
                return &it->second;
            }
            return nullptr;
        }
        
        uint32_t get_binding_index(const std::string& name) const {
            auto* info = get_binding(name);
            return info ? info->binding : 0xFFFFFFFF;
        }
        
        const std::unordered_map<std::string, descriptor_binding_info>& get_all_bindings() const {
            return m_bindings;
        }
        
    protected:
        std::unordered_map<std::string, descriptor_binding_info> m_bindings;
    };

}
