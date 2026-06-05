#pragma once

/**
 * @file debug_resource.h
 * @brief RHI调试资源包装器
 * 
 * 包装所有RHI资源接口，提供资源追踪、泄漏检测和生命周期管理
 */

#include "debug_macros.h"
#include "../resources.h"
#include "../descriptor_set.h"
#include <unordered_set>
#include <sstream>
#include <mutex>
#include <memory>

namespace rhi {
namespace debug {

// 资源追踪器（单例模式）
class resource_tracker {
public:
    static resource_tracker& get_instance() {
        static resource_tracker instance;
        return instance;
    }

    // 注册资源
    void register_resource(const std::string& type, void* ptr) {
        std::lock_guard<std::mutex> lock(tracker_mutex);
        std::ostringstream oss;
        oss << type << "_" << ptr;
        std::string key = oss.str();
        allocated_resources.insert(key);
        
#if RHI_DEBUG_ENABLE
        if (should_log(debug_level::verbose)) {
            std::ostringstream msg;
            msg << "资源注册: " << key << " (当前总数: " << allocated_resources.size() << ")";
            print(MES::_log, msg.str());
        }
#endif
    }

    // 注销资源
    void unregister_resource(const std::string& type, void* ptr) {
        std::lock_guard<std::mutex> lock(tracker_mutex);
        std::ostringstream oss;
        oss << type << "_" << ptr;
        std::string key = oss.str();
        auto it = allocated_resources.find(key);
        if (it != allocated_resources.end()) {
            allocated_resources.erase(it);
            
#if RHI_DEBUG_ENABLE
            if (should_log(debug_level::verbose)) {
                std::ostringstream msg;
                msg << "资源注销: " << key << " (剩余总数: " << allocated_resources.size() << ")";
                print(MES::_log, msg.str());
            }
#endif
        } else {
            RHI_DEBUG_WARN("尝试注销未注册的资源: " + key);
        }
    }

    // 检查资源泄漏
    void check_leaks() {
        std::lock_guard<std::mutex> lock(tracker_mutex);
        if (!allocated_resources.empty()) {
            std::ostringstream oss;
            oss << "检测到 " << allocated_resources.size() << " 个资源未释放！";
            RHI_DEBUG_ERROR(oss.str());
            
            // 输出泄漏的资源列表（最多显示前10个）
            int count = 0;
            for (const auto& resource : allocated_resources) {
                if (count++ >= 10) {
                    print(MES::_err, "... 还有 " + std::to_string(allocated_resources.size() - 10) + " 个未显示");
                    break;
                }
                print(MES::_err, "  - " + resource);
            }
        } else {
            RHI_DEBUG_INFO("所有资源已正确释放，无内存泄漏");
        }
    }

    // 获取资源统计信息
    struct resource_statistics {
        size_t total_count;
        size_t buffer_count;
        size_t texture_count;
        size_t shader_count;
        size_t pipeline_count;
        size_t other_count;
    };

    resource_statistics get_statistics() {
        std::lock_guard<std::mutex> lock(tracker_mutex);
        resource_statistics stats = {};
        stats.total_count = allocated_resources.size();
        
        for (const auto& resource : allocated_resources) {
            if (resource.find("buffer") != std::string::npos) {
                stats.buffer_count++;
            } else if (resource.find("texture") != std::string::npos) {
                stats.texture_count++;
            } else if (resource.find("shader") != std::string::npos) {
                stats.shader_count++;
            } else if (resource.find("pipeline") != std::string::npos) {
                stats.pipeline_count++;
            } else {
                stats.other_count++;
            }
        }
        
        return stats;
    }

    // 清空追踪记录（用于重置）
    void clear() {
        std::lock_guard<std::mutex> lock(tracker_mutex);
        allocated_resources.clear();
        RHI_DEBUG_INFO("资源追踪记录已清空");
    }

private:
    resource_tracker() = default;
    ~resource_tracker() {
        check_leaks();
    }

    resource_tracker(const resource_tracker&) = delete;
    resource_tracker& operator=(const resource_tracker&) = delete;

    std::unordered_set<std::string> allocated_resources;
    std::mutex tracker_mutex;
};

// 调试缓冲区包装器
class debug_buffer : public buffer {
public:
    debug_buffer(std::unique_ptr<buffer> inner_buffer)
        : inner(std::move(inner_buffer)) {
        resource_tracker::get_instance().register_resource("buffer", this);
        RHI_DEBUG_RESOURCE_CREATE("buffer", this);
    }

    ~debug_buffer() override {
        resource_tracker::get_instance().unregister_resource("buffer", this);
        RHI_DEBUG_RESOURCE_DESTROY("buffer", this);
    }

    void* map() override {
        RHI_DEBUG_API_CALL("buffer::map");
        return inner->map();
    }

    void unmap() override {
        RHI_DEBUG_API_CALL("buffer::unmap");
        inner->unmap();
    }

    size_t get_size() const override {
        return inner->get_size();
    }

    buffer_type get_type() const override {
        return inner->get_type();
    }

    buffer* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<buffer> inner;
};

// 调试纹理包装器
class debug_texture : public texture {
public:
    debug_texture(std::unique_ptr<texture> inner_texture)
        : inner(std::move(inner_texture)) {
        resource_tracker::get_instance().register_resource("texture", this);
        RHI_DEBUG_RESOURCE_CREATE("texture", this);
    }

    ~debug_texture() override {
        resource_tracker::get_instance().unregister_resource("texture", this);
        RHI_DEBUG_RESOURCE_DESTROY("texture", this);
    }

    texture_type get_type() const override {
        return inner->get_type();
    }

    texture_format get_format() const override {
        return inner->get_format();
    }

    extents3d get_extents() const override {
        return inner->get_extents();
    }

    uint32_t get_mip_levels() const override {
        return inner->get_mip_levels();
    }

    uint32_t get_array_layers() const override {
        return inner->get_array_layers();
    }

    void upload_data(const void* data, uint32_t mip_level) override {
        inner->upload_data(data, mip_level);
    }

    void* get_native_handle() const override {
        return inner->get_native_handle();
    }

    texture* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<texture> inner;
};

// 调试采样器包装器
class debug_sampler : public sampler {
public:
    debug_sampler(std::unique_ptr<sampler> inner_sampler)
        : inner(std::move(inner_sampler)) {
        resource_tracker::get_instance().register_resource("sampler", this);
        RHI_DEBUG_RESOURCE_CREATE("sampler", this);
    }

    ~debug_sampler() override {
        resource_tracker::get_instance().unregister_resource("sampler", this);
        RHI_DEBUG_RESOURCE_DESTROY("sampler", this);
    }

    sampler* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<sampler> inner;
};

// 调试着色器包装器
class debug_shader : public shader {
public:
    debug_shader(std::unique_ptr<shader> inner_shader)
        : inner(std::move(inner_shader)) {
        resource_tracker::get_instance().register_resource("shader", this);
        RHI_DEBUG_RESOURCE_CREATE("shader", this);
    }

    ~debug_shader() override {
        resource_tracker::get_instance().unregister_resource("shader", this);
        RHI_DEBUG_RESOURCE_DESTROY("shader", this);
    }

    shader* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<shader> inner;
};

// 调试管线布局包装器
class debug_pipeline_layout : public pipeline_layout {
public:
    debug_pipeline_layout(std::unique_ptr<pipeline_layout> inner_layout)
        : inner(std::move(inner_layout)) {
        resource_tracker::get_instance().register_resource("pipeline_layout", this);
        RHI_DEBUG_RESOURCE_CREATE("pipeline_layout", this);
    }

    ~debug_pipeline_layout() override {
        resource_tracker::get_instance().unregister_resource("pipeline_layout", this);
        RHI_DEBUG_RESOURCE_DESTROY("pipeline_layout", this);
    }

    void bind_descriptor_set(descriptor_set* set, uint32_t set_index = 0) override {
        RHI_DEBUG_API_CALL("pipeline_layout::bind_descriptor_set");
        inner->bind_descriptor_set(set, set_index);
    }

    descriptor_set* get_descriptor_set(uint32_t set_index = 0) const override {
        RHI_DEBUG_API_CALL("pipeline_layout::get_descriptor_set");
        return inner->get_descriptor_set(set_index);
    }

    pipeline_layout* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<pipeline_layout> inner;
};

// 调试图形管线包装器
class debug_graphics_pipeline : public graphics_pipeline {
public:
    debug_graphics_pipeline(std::unique_ptr<graphics_pipeline> inner_pipeline)
        : inner(std::move(inner_pipeline)) {
        resource_tracker::get_instance().register_resource("graphics_pipeline", this);
        RHI_DEBUG_RESOURCE_CREATE("graphics_pipeline", this);
    }

    ~debug_graphics_pipeline() override {
        resource_tracker::get_instance().unregister_resource("graphics_pipeline", this);
        RHI_DEBUG_RESOURCE_DESTROY("graphics_pipeline", this);
    }

    graphics_pipeline* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<graphics_pipeline> inner;
};

// 调试计算管线包装器
class debug_compute_pipeline : public compute_pipeline {
public:
    debug_compute_pipeline(std::unique_ptr<compute_pipeline> inner_pipeline)
        : inner(std::move(inner_pipeline)) {
        resource_tracker::get_instance().register_resource("compute_pipeline", this);
        RHI_DEBUG_RESOURCE_CREATE("compute_pipeline", this);
    }

    ~debug_compute_pipeline() override {
        resource_tracker::get_instance().unregister_resource("compute_pipeline", this);
        RHI_DEBUG_RESOURCE_DESTROY("compute_pipeline", this);
    }

    compute_pipeline* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<compute_pipeline> inner;
};

// 调试命令缓冲区包装器
class debug_command_buffer : public command_buffer {
public:
    debug_command_buffer(std::unique_ptr<command_buffer> inner_cmd_buffer)
        : inner(std::move(inner_cmd_buffer)) {
        resource_tracker::get_instance().register_resource("command_buffer", this);
        RHI_DEBUG_RESOURCE_CREATE("command_buffer", this);
    }

    ~debug_command_buffer() override {
        resource_tracker::get_instance().unregister_resource("command_buffer", this);
        RHI_DEBUG_RESOURCE_DESTROY("command_buffer", this);
    }

    void begin() override {
        RHI_DEBUG_API_CALL("command_buffer::begin");
        inner->begin();
    }

    void end() override {
        RHI_DEBUG_API_CALL("command_buffer::end");
        inner->end();
    }

    void resource_barrier() override {
        RHI_DEBUG_API_CALL("command_buffer::resource_barrier");
        inner->resource_barrier();
    }

    void draw(uint32_t vertex_count, uint32_t instance_count = 1) override {
        RHI_DEBUG_API_CALL("command_buffer::draw");
        inner->draw(vertex_count, instance_count);
    }

    void draw_indexed(uint32_t index_count, uint32_t instance_count = 1) override {
        RHI_DEBUG_API_CALL("command_buffer::draw_indexed");
        inner->draw_indexed(index_count, instance_count);
    }

    void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override {
        RHI_DEBUG_API_CALL("command_buffer::dispatch");
        inner->dispatch(group_count_x, group_count_y, group_count_z);
    }

    void copy_buffer(const buffer& src, const buffer& dst, size_t size) override {
        RHI_DEBUG_API_CALL("command_buffer::copy_buffer");
        inner->copy_buffer(src, dst, size);
    }

    void copy_buffer_to_texture(const buffer& src, texture& dst) override {
        RHI_DEBUG_API_CALL("command_buffer::copy_buffer_to_texture");
        inner->copy_buffer_to_texture(src, dst);
    }

    void clear_color(texture& texture, const clear_value& value) override {
        RHI_DEBUG_API_CALL("command_buffer::clear_color");
        inner->clear_color(texture, value);
    }

    void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) override {
        RHI_DEBUG_API_CALL("command_buffer::clear_depth_stencil");
        inner->clear_depth_stencil(texture, depth, stencil);
    }

    void begin_render_pass(const render_pass& render_pass, const framebuffer& framebuffer) override {
        RHI_DEBUG_API_CALL("command_buffer::begin_render_pass");
        inner->begin_render_pass(render_pass, framebuffer);
    }

    void end_render_pass() override {
        RHI_DEBUG_API_CALL("command_buffer::end_render_pass");
        inner->end_render_pass();
    }

    void transition_resource(
        texture& tex,
        resource_state old_state,
        resource_state new_state
    ) override {
        RHI_DEBUG_API_CALL("command_buffer::transition_resource(texture)");
        inner->transition_resource(tex, old_state, new_state);
    }

    void transition_resource(
        buffer& buf,
        resource_state old_state,
        resource_state new_state
    ) override {
        RHI_DEBUG_API_CALL("command_buffer::transition_resource(buffer)");
        inner->transition_resource(buf, old_state, new_state);
    }

    command_buffer* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<command_buffer> inner;
};

// 调试命令池包装器
class debug_command_pool : public command_pool {
public:
    debug_command_pool(std::unique_ptr<command_pool> inner_pool)
        : inner(std::move(inner_pool)) {
        resource_tracker::get_instance().register_resource("command_pool", this);
        RHI_DEBUG_RESOURCE_CREATE("command_pool", this);
    }

    ~debug_command_pool() override {
        resource_tracker::get_instance().unregister_resource("command_pool", this);
        RHI_DEBUG_RESOURCE_DESTROY("command_pool", this);
    }

    std::unique_ptr<command_buffer> create_command_buffer() override {
        RHI_DEBUG_API_CALL("command_pool::create_command_buffer");
        auto inner_buffer = inner->create_command_buffer();
        return std::make_unique<debug_command_buffer>(std::move(inner_buffer));
    }

    command_pool* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<command_pool> inner;
};

// 调试围栏包装器
class debug_fence : public fence {
public:
    debug_fence(std::unique_ptr<fence> inner_fence)
        : inner(std::move(inner_fence)) {
        resource_tracker::get_instance().register_resource("fence", this);
        RHI_DEBUG_RESOURCE_CREATE("fence", this);
    }

    ~debug_fence() override {
        resource_tracker::get_instance().unregister_resource("fence", this);
        RHI_DEBUG_RESOURCE_DESTROY("fence", this);
    }

    void wait() override {
        RHI_DEBUG_API_CALL("fence::wait");
        inner->wait();
    }

    void reset() override {
        RHI_DEBUG_API_CALL("fence::reset");
        inner->reset();
    }

    bool is_signaled() override {
        return inner->is_signaled();
    }

    fence* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<fence> inner;
};

// 调试信号量包装器
class debug_semaphore : public semaphore {
public:
    debug_semaphore(std::unique_ptr<semaphore> inner_semaphore)
        : inner(std::move(inner_semaphore)) {
        resource_tracker::get_instance().register_resource("semaphore", this);
        RHI_DEBUG_RESOURCE_CREATE("semaphore", this);
    }

    ~debug_semaphore() override {
        resource_tracker::get_instance().unregister_resource("semaphore", this);
        RHI_DEBUG_RESOURCE_DESTROY("semaphore", this);
    }

    semaphore* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<semaphore> inner;
};

// 调试交换链包装器
class debug_swapchain : public swapchain {
public:
    debug_swapchain(std::unique_ptr<swapchain> inner_swapchain)
        : inner(std::move(inner_swapchain)) {
        resource_tracker::get_instance().register_resource("swapchain", this);
        RHI_DEBUG_RESOURCE_CREATE("swapchain", this);
    }

    ~debug_swapchain() override {
        resource_tracker::get_instance().unregister_resource("swapchain", this);
        RHI_DEBUG_RESOURCE_DESTROY("swapchain", this);
    }

    uint32_t acquire_next_image() override {
        RHI_DEBUG_API_CALL("swapchain::acquire_next_image");
        return inner->acquire_next_image();
    }

    void present(uint32_t image_index) override {
        RHI_DEBUG_API_CALL("swapchain::present");
        inner->present(image_index);
    }

    extents2d get_extents() const override {
        return inner->get_extents();
    }

    uint32_t get_image_count() const override {
        return inner->get_image_count();
    }

    std::unique_ptr<texture> get_image(uint32_t index) override {
        RHI_DEBUG_API_CALL("swapchain::get_image");
        auto inner_texture = inner->get_image(index);
        return std::make_unique<debug_texture>(std::move(inner_texture));
    }

    swapchain* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<swapchain> inner;
};

// 调试渲染通道包装器
class debug_render_pass : public render_pass {
public:
    debug_render_pass(std::unique_ptr<render_pass> inner_render_pass)
        : inner(std::move(inner_render_pass)) {
        resource_tracker::get_instance().register_resource("render_pass", this);
        RHI_DEBUG_RESOURCE_CREATE("render_pass", this);
    }

    ~debug_render_pass() override {
        resource_tracker::get_instance().unregister_resource("render_pass", this);
        RHI_DEBUG_RESOURCE_DESTROY("render_pass", this);
    }

    render_pass* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<render_pass> inner;
};

// 调试帧缓冲区包装器
class debug_framebuffer : public framebuffer {
public:
    debug_framebuffer(std::unique_ptr<framebuffer> inner_framebuffer)
        : inner(std::move(inner_framebuffer)) {
        resource_tracker::get_instance().register_resource("framebuffer", this);
        RHI_DEBUG_RESOURCE_CREATE("framebuffer", this);
    }

    ~debug_framebuffer() override {
        resource_tracker::get_instance().unregister_resource("framebuffer", this);
        RHI_DEBUG_RESOURCE_DESTROY("framebuffer", this);
    }

    extents2d get_extents() const override {
        return inner->get_extents();
    }

    framebuffer* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<framebuffer> inner;
};

// 调试描述符集布局包装器
class debug_descriptor_set_layout : public descriptor_set_layout {
public:
    debug_descriptor_set_layout(std::unique_ptr<descriptor_set_layout> inner_layout)
        : inner(std::move(inner_layout)) {
        resource_tracker::get_instance().register_resource("descriptor_set_layout", this);
        RHI_DEBUG_RESOURCE_CREATE("descriptor_set_layout", this);
    }

    ~debug_descriptor_set_layout() override {
        resource_tracker::get_instance().unregister_resource("descriptor_set_layout", this);
        RHI_DEBUG_RESOURCE_DESTROY("descriptor_set_layout", this);
    }

    const descriptor_set_layout_create_info& get_create_info() const override {
        return inner->get_create_info();
    }

    descriptor_set_layout* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<descriptor_set_layout> inner;
};

// 调试描述符集包装器
class debug_descriptor_set : public descriptor_set {
public:
    debug_descriptor_set(std::unique_ptr<descriptor_set> inner_set)
        : inner(std::move(inner_set)) {
        resource_tracker::get_instance().register_resource("descriptor_set", this);
        RHI_DEBUG_RESOURCE_CREATE("descriptor_set", this);
    }

    ~debug_descriptor_set() override {
        resource_tracker::get_instance().unregister_resource("descriptor_set", this);
        RHI_DEBUG_RESOURCE_DESTROY("descriptor_set", this);
    }

    void write(const std::vector<descriptor_write>& writes) override {
        RHI_DEBUG_API_CALL("descriptor_set::write");
        inner->write(writes);
    }

    void copy_from(const descriptor_set& src, const std::vector<descriptor_copy>& copies) override {
        RHI_DEBUG_API_CALL("descriptor_set::copy_from");
        inner->copy_from(*static_cast<const debug_descriptor_set*>(&src)->inner, copies);
    }

    descriptor_set_layout* get_layout() const override {
        return inner->get_layout();
    }

    descriptor_set* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<descriptor_set> inner;
};

// 调试描述符池包装器
class debug_descriptor_pool : public descriptor_pool {
public:
    debug_descriptor_pool(std::unique_ptr<descriptor_pool> inner_pool)
        : inner(std::move(inner_pool)) {
        resource_tracker::get_instance().register_resource("descriptor_pool", this);
        RHI_DEBUG_RESOURCE_CREATE("descriptor_pool", this);
    }

    ~debug_descriptor_pool() override {
        resource_tracker::get_instance().unregister_resource("descriptor_pool", this);
        RHI_DEBUG_RESOURCE_DESTROY("descriptor_pool", this);
    }

    std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) override {
        RHI_DEBUG_API_CALL("descriptor_pool::allocate");
        auto inner_set = inner->allocate(layout);
        return std::make_unique<debug_descriptor_set>(std::move(inner_set));
    }

    void reset() override {
        RHI_DEBUG_API_CALL("descriptor_pool::reset");
        inner->reset();
    }

    descriptor_pool* get_inner() const { return inner.get(); }

private:
    std::unique_ptr<descriptor_pool> inner;
};

} // namespace debug
} // namespace rhi
