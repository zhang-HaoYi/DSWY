#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "web_rhi_bridge.h"
#include "../../message/print.hpp"
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

class webui_buffer : public buffer {
public:
    webui_buffer(uint32_t id, size_t size, buffer_type type, WebRHIBridge* bridge)
        : id_(id)
        , size_(size)
        , type_(type)
        , bridge_(bridge)
        , mapped_data_(nullptr) {
        print(MES::_log, "<WebUI_Buffer> 创建缓冲区: " + std::to_string(id));
    }

    ~webui_buffer() override {
        if (bridge_) {
            bridge_->unregister_resource(id_);
        }
        delete[] mapped_data_;
        mapped_data_ = nullptr;
        print(MES::_log, "<WebUI_Buffer> 销毁缓冲区: " + std::to_string(id_));
    }

    void* map() override {
        if (!mapped_data_) {
            mapped_data_ = new uint8_t[size_];
        }
        return mapped_data_;
    }

    void unmap() override {
        if (mapped_data_ && bridge_) {
            std::vector<uint8_t> data(mapped_data_, mapped_data_ + size_);
            std::string target = "ARRAY_BUFFER";
            if (type_ == buffer_type::index) {
                target = "ELEMENT_ARRAY_BUFFER";
            }
            auto cmd = bridge_->buffer_data_command(id_, target, data, "STATIC_DRAW");
            bridge_->send_command(cmd);
        }
    }

    size_t get_size() const override {
        return size_;
    }

    buffer_type get_type() const override {
        return type_;
    }

    bool readback_data(void* dst, size_t size, size_t offset = 0) override {
        if (!dst || !mapped_data_ || offset > size_ || size > size_ - offset) return false;
        std::memcpy(dst, mapped_data_ + offset, size);
        return true;
    }

    uint32_t get_id() const {
        return id_;
    }

private:
    uint32_t id_;
    size_t size_;
    buffer_type type_;
    WebRHIBridge* bridge_;
    uint8_t* mapped_data_;
};

class webui_texture : public texture {
public:
    webui_texture(uint32_t id, texture_type type, texture_format format, 
                  extents3d extents, uint32_t mip_levels, uint32_t array_layers, 
                  WebRHIBridge* bridge)
        : id_(id)
        , type_(type)
        , format_(format)
        , extents_(extents)
        , mip_levels_(mip_levels)
        , array_layers_(array_layers)
        , bridge_(bridge) {
        print(MES::_log, "<WebUI_Texture> 创建纹理: " + std::to_string(id));
    }

    ~webui_texture() override {
        if (bridge_) {
            bridge_->unregister_resource(id_);
        }
        print(MES::_log, "<WebUI_Texture> 销毁纹理: " + std::to_string(id_));
    }

    texture_type get_type() const override {
        return type_;
    }

    texture_format get_format() const override {
        return format_;
    }

    extents3d get_extents() const override {
        return extents_;
    }

    uint32_t get_mip_levels() const override {
        return mip_levels_;
    }

    uint32_t get_array_layers() const override {
        return array_layers_;
    }

    // webui 纹理通过 JSON 协议上传，本地直接操作为空实现
    void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {
        print(MES::_war, "<WebUI_Texture> upload_data: webui 纹理需通过桥接协议上传数据");
    }

    void* get_native_handle() const override {
        return reinterpret_cast<void*>(static_cast<uintptr_t>(id_));
    }

    bool readback_pixels(void* dst, texture_format fmt, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h, uint32_t mip_level = 0) override {
        (void)dst; (void)fmt; (void)x; (void)y; (void)w; (void)h; (void)mip_level;
        // webui 纹理像素由浏览器端 GPU 持有，CPU 读回属于不支持路径（可预期软失败）
        return false;
    }

    uint32_t get_id() const {
        return id_;
    }

private:
    uint32_t id_;
    texture_type type_;
    texture_format format_;
    extents3d extents_;
    uint32_t mip_levels_;
    uint32_t array_layers_;
    WebRHIBridge* bridge_;
};

class webui_sampler : public sampler {
public:
    webui_sampler(filter_mode mag_filter, filter_mode min_filter,
                  address_mode address_u, address_mode address_v, 
                  address_mode address_w, compare_op compare_op)
        : mag_filter_(mag_filter)
        , min_filter_(min_filter)
        , address_u_(address_u)
        , address_v_(address_v)
        , address_w_(address_w)
        , compare_op_(compare_op) {
        print(MES::_log, "<WebUI_Sampler> 创建采样器");
    }

    ~webui_sampler() override {
        print(MES::_log, "<WebUI_Sampler> 销毁采样器");
    }

private:
    filter_mode mag_filter_;
    filter_mode min_filter_;
    address_mode address_u_;
    address_mode address_v_;
    address_mode address_w_;
    compare_op compare_op_;
};

class webui_shader : public shader {
public:
    webui_shader(uint32_t id, const std::string& code, const std::string& entry_point, WebRHIBridge* bridge)
        : id_(id)
        , code_(code)
        , entry_point_(entry_point)
        , bridge_(bridge) {
        print(MES::_log, "<WebUI_Shader> 创建着色器: " + std::to_string(id));
    }

    ~webui_shader() override {
        if (bridge_) {
            bridge_->unregister_resource(id_);
        }
        print(MES::_log, "<WebUI_Shader> 销毁着色器: " + std::to_string(id_));
    }

    uint32_t get_id() const {
        return id_;
    }

    const std::string& get_code() const {
        return code_;
    }

    const std::string& get_entry_point() const {
        return entry_point_;
    }

private:
    uint32_t id_;
    std::string code_;
    std::string entry_point_;
    WebRHIBridge* bridge_;
};

class webui_pipeline_layout : public pipeline_layout {
public:
    webui_pipeline_layout() {
        print(MES::_log, "<WebUI_PipelineLayout> 创建管线布局");
    }

    ~webui_pipeline_layout() override {
        print(MES::_log, "<WebUI_PipelineLayout> 销毁管线布局");
    }

    void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override {
        if (set_index < k_max_sets) bound_sets_[set_index] = set;
    }

    descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override {
        return set_index < k_max_sets ? bound_sets_[set_index] : nullptr;
    }

private:
    static constexpr uint32_t k_max_sets = 4;
    descriptor_set* bound_sets_[k_max_sets] = {nullptr, nullptr, nullptr, nullptr};
};

class webui_graphics_pipeline : public graphics_pipeline {
public:
    webui_graphics_pipeline(uint32_t id, WebRHIBridge* bridge)
        : id_(id)
        , bridge_(bridge) {
        print(MES::_log, "<WebUI_GraphicsPipeline> 创建图形管线: " + std::to_string(id));
    }

    ~webui_graphics_pipeline() override {
        if (bridge_) {
            bridge_->unregister_resource(id_);
        }
        print(MES::_log, "<WebUI_GraphicsPipeline> 销毁图形管线: " + std::to_string(id_));
    }

    uint32_t get_id() const {
        return id_;
    }

private:
    uint32_t id_;
    WebRHIBridge* bridge_;
};

class webui_compute_pipeline : public compute_pipeline {
public:
    webui_compute_pipeline(uint32_t id, WebRHIBridge* bridge)
        : id_(id)
        , bridge_(bridge) {
        print(MES::_log, "<WebUI_ComputePipeline> 创建计算管线: " + std::to_string(id));
    }

    ~webui_compute_pipeline() override {
        if (bridge_) {
            bridge_->unregister_resource(id_);
        }
        print(MES::_log, "<WebUI_ComputePipeline> 销毁计算管线: " + std::to_string(id_));
    }

    uint32_t get_id() const {
        return id_;
    }

private:
    uint32_t id_;
    WebRHIBridge* bridge_;
};

class webui_command_buffer : public command_buffer {
public:
    explicit webui_command_buffer(WebRHIBridge* bridge)
        : bridge_(bridge)
        , recording_(false) {
        print(MES::_log, "<WebUI_CommandBuffer> 创建命令缓冲区");
    }

    ~webui_command_buffer() override {
        print(MES::_log, "<WebUI_CommandBuffer> 销毁命令缓冲区");
    }

    void begin() override {
        recording_ = true;
        commands_.clear();
    }

    void end() override {
        recording_ = false;
    }

    void resource_barrier() override {
    }

    void draw(uint32_t vertex_count, [[maybe_unused]] uint32_t instance_count = 1) override {
        if (!recording_ || !bridge_) return;
        
        auto cmd = bridge_->draw_arrays_command("TRIANGLES", 0, vertex_count);
        bridge_->send_command(cmd);
    }

    void draw_indexed(uint32_t index_count, uint32_t instance_count = 1,
                      uint32_t first_index = 0, int32_t vertex_offset = 0,
                      uint32_t first_instance = 0) override {
        (void)instance_count; (void)first_index; (void)vertex_offset; (void)first_instance;
        if (!recording_ || !bridge_) return;
        auto cmd = bridge_->draw_elements_command("TRIANGLES", index_count, "UNSIGNED_INT", 0);
        bridge_->send_command(cmd);
    }

    // 以下能力 webui 后端无对应协议或暂不支持：保留规范空桩（可预期软失败，不崩溃）
    void transition_resource(texture&, resource_state, resource_state) override {}
    void transition_resource(buffer&, resource_state, resource_state) override {}
    void bind_compute_pipeline(compute_pipeline*, pipeline_layout*) override {}
    void bind_compute_descriptor_set(descriptor_set*, uint32_t) override {}
    void set_compute_root_constants(uint32_t, uint32_t, const void*) override {}
    bool submit_and_wait() override { return true; }
    void bind_graphics_pipeline(graphics_pipeline*, pipeline_layout*) override {}
    void bind_vertex_buffer(uint32_t, buffer&, size_t, size_t) override {}
    void bind_index_buffer(buffer&, size_t, index_type) override {}
    void set_viewport(float, float, float, float, float, float) override {}
    void set_scissor(int32_t, int32_t, uint32_t, uint32_t) override {}
    void set_graphics_uniform_matrix4f(uint32_t, const float*) override {}
    void set_graphics_uniform_int(uint32_t, int) override {}
    void bind_graphics_texture(uint32_t, texture*) override {}
    void set_blend_state(bool, blend_factor, blend_factor, blend_factor, blend_factor) override {}
    void set_blend_color(float, float, float, float) override {}

    void dispatch([[maybe_unused]] uint32_t group_count_x, [[maybe_unused]] uint32_t group_count_y, [[maybe_unused]] uint32_t group_count_z) override {
        if (!recording_ || !bridge_) return;
    }

    void copy_buffer([[maybe_unused]] const buffer& src, [[maybe_unused]] const buffer& dst, [[maybe_unused]] size_t size) override {
    }

    void copy_buffer_to_texture([[maybe_unused]] const buffer& src, [[maybe_unused]] texture& dst) override {
    }

    void clear_color([[maybe_unused]] texture& texture, const clear_value& value) override {
        if (!bridge_) return;
        
        auto cmd = bridge_->clear_color_command(
            value.value.color[0],
            value.value.color[1],
            value.value.color[2],
            value.value.color[3]
        );
        bridge_->send_command(cmd);
    }

    void clear_depth_stencil([[maybe_unused]] texture& texture, [[maybe_unused]] float depth, [[maybe_unused]] uint32_t stencil) override {
    }

    void begin_render_pass([[maybe_unused]] const render_pass& render_pass, [[maybe_unused]] const framebuffer& framebuffer) override {
    }

    void end_render_pass() override {
    }

private:
    WebRHIBridge* bridge_;
    bool recording_;
    std::vector<json> commands_;
};

class webui_command_pool : public command_pool {
public:
    explicit webui_command_pool(WebRHIBridge* bridge)
        : bridge_(bridge) {
        print(MES::_log, "<WebUI_CommandPool> 创建命令池");
    }

    ~webui_command_pool() override {
        print(MES::_log, "<WebUI_CommandPool> 销毁命令池");
    }

    std::unique_ptr<command_buffer> create_command_buffer() override {
        return std::make_unique<webui_command_buffer>(bridge_);
    }

private:
    WebRHIBridge* bridge_;
};

class webui_fence : public fence {
public:
    explicit webui_fence(bool signaled = false)
        : signaled_(signaled) {
        print(MES::_log, "<WebUI_Fence> 创建栅栏");
    }

    ~webui_fence() override {
        print(MES::_log, "<WebUI_Fence> 销毁栅栏");
    }

    void wait() override {
        // webui 命令经桥接立即发送，无独立 GPU 队列可等：wait 为可预期空桩，
        // 不阻塞调用线程（旧实现会对未信号栅栏死等）
    }

    void reset() override {
        signaled_ = false;
    }

    bool is_signaled() override {
        return signaled_;
    }

    void signal() {
        signaled_ = true;
    }

private:
    std::atomic<bool> signaled_;
};

class webui_semaphore : public semaphore {
public:
    webui_semaphore() {
        print(MES::_log, "<WebUI_Semaphore> 创建信号量");
    }

    ~webui_semaphore() override {
        print(MES::_log, "<WebUI_Semaphore> 销毁信号量");
    }
};

class webui_swapchain : public swapchain {
public:
    webui_swapchain(extents2d extents, WebRHIBridge* bridge)
        : extents_(extents)
        , bridge_(bridge)
        , current_image_(0) {
        print(MES::_log, "<WebUI_Swapchain> 创建交换链");
    }

    ~webui_swapchain() override {
        print(MES::_log, "<WebUI_Swapchain> 销毁交换链");
    }

    uint32_t acquire_next_image() override {
        return current_image_;
    }

    void present([[maybe_unused]] uint32_t image_index) override {
        if (bridge_) {
            auto cmd = bridge_->finish_command();
            bridge_->send_command(cmd);
        }
    }

    extents2d get_extents() const override {
        return extents_;
    }

    uint32_t get_image_count() const override {
        return 1;
    }

    std::unique_ptr<texture> get_image([[maybe_unused]] uint32_t index) override {
        return nullptr;
    }

private:
    extents2d extents_;
    WebRHIBridge* bridge_;
    uint32_t current_image_;
};

class webui_render_pass : public render_pass {
public:
    webui_render_pass() {
        print(MES::_log, "<WebUI_RenderPass> 创建渲染通道");
    }

    ~webui_render_pass() override {
        print(MES::_log, "<WebUI_RenderPass> 销毁渲染通道");
    }
};

class webui_framebuffer : public framebuffer {
public:
    explicit webui_framebuffer(extents2d extents)
        : extents_(extents) {
        print(MES::_log, "<WebUI_Framebuffer> 创建帧缓冲区");
    }

    ~webui_framebuffer() override {
        print(MES::_log, "<WebUI_Framebuffer> 销毁帧缓冲区");
    }

    extents2d get_extents() const override {
        return extents_;
    }

private:
    extents2d extents_;
};

}
}
