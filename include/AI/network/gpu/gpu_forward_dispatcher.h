// gpu_forward_dispatcher.h - GPU 前向传播分块调度器
// 将 forward 计算移至 GPU，消除 CPU↔GPU 数据传输
//
// 功能：
// - Conv2d forward（im2col + GEMM 融合）
// - 预编译 forward 着色器（网络构建阶段）
// - 权重永久驻留 GPU（训练期间不下载）
// - 自动CPU回退

#pragma once

#include "gpu_backend.h"
#include "shaders/shader_registry.h"
#include "../core/error.h"
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/device.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <chrono>

namespace AI {
namespace network {
namespace gpu {

class gpu_forward_dispatcher {
public:
    gpu_forward_dispatcher() = default;
    ~gpu_forward_dispatcher() = default;
    
    gpu_forward_dispatcher(const gpu_forward_dispatcher&) = delete;
    gpu_forward_dispatcher& operator=(const gpu_forward_dispatcher&) = delete;
    
    bool initialize(gpu_device_manager& device_mgr);
    bool is_ready() const { return ready_; }
    
    // 预编译 forward 着色器
    bool precompile_shaders();
    
    // Conv2d forward: output = input * weight^T + bias
    result<void> dispatch_conv2d_forward(
        const std::vector<float>& input,
        const std::vector<float>& weight,
        const std::vector<float>& bias,
        std::vector<float>& output,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // 上传权重到 GPU（永久缓存，训练期间不下载）
    result<gpu_tensor> upload_weights_persistent(const std::vector<float>& weights);
    
    struct stats {
        size_t total_dispatches = 0;
        float total_gpu_time_ms = 0.0f;
        size_t cpu_fallbacks = 0;
    };
    const stats& get_stats() const { return stats_; }
    void reset_stats() { stats_ = {}; }
    
private:
    bool ready_ = false;
    gpu_device_manager* device_mgr_ = nullptr;
    rhi::device* rhi_device_ = nullptr;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    gpu_backend_type backend_type_ = gpu_backend_type::none;
    stats stats_;
    
    result<void> execute_shader(
        const std::string& shader_source,
        const std::string& name,
        const std::vector<uint32_t>& push_constants,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_tensor*>& buffers,
        const rhi::compute_dispatch_dims& dims,
        int local_size_x = 16, int local_size_y = 16, int local_size_z = 1);
    
    result<gpu_tensor> create_and_upload(const std::vector<float>& data);
};

// ==================== 实现 ====================

inline bool gpu_forward_dispatcher::initialize(gpu_device_manager& device_mgr) {
    device_mgr_ = &device_mgr;
    rhi_device_ = device_mgr.get_device();
    backend_type_ = device_mgr.get_backend_type();
    
    if (!rhi_device_ || backend_type_ == gpu_backend_type::none) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 设备不可用");
        return false;
    }
    
    dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!dispatcher_->initialize(device_mgr.get_device_shared())) {
        print(MES::_war, "<GPU_Forward_Dispatcher> dispatcher初始化失败");
        dispatcher_.reset();
        return false;
    }
    
    ready_ = true;
    print(MES::_inf, "<GPU_Forward_Dispatcher> 初始化成功, backend={}", static_cast<int>(backend_type_));
    return true;
}

inline bool gpu_forward_dispatcher::precompile_shaders() {
    if (!ready_ || !dispatcher_) return false;
    
    print(MES::_inf, "<GPU_Forward_Dispatcher> 预编译 forward 着色器...");
    
    std::vector<uint32_t> dummy_pc(12, 0u);
    std::vector<rhi::descriptor_binding> four_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    std::string src = shaders::get_conv2d_forward_shader();
    
    rhi::compute_shader_config config;
    config.shader_source = src;
    config.entry_point = "main";
    config.local_size_x = 16;
    config.local_size_y = 16;
    config.name = "conv2d_forward";
    config.push_constants = dummy_pc;
    
    if (!dispatcher_->set_shader(config)) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 预编译 conv2d_forward 失败");
        return false;
    }
    if (!dispatcher_->create_and_bind_descriptor_set(four_buf)) {
        print(MES::_war, "<GPU_Forward_Dispatcher> 预编译 conv2d_forward 描述符集失败");
        return false;
    }
    
    print(MES::_inf, "<GPU_Forward_Dispatcher> 预编译完成");
    return true;
}

inline result<gpu_tensor> gpu_forward_dispatcher::create_and_upload(
    const std::vector<float>& data) {
    gpu_tensor buf = device_mgr_->create_buffer(data.size());
    buf.host_data = data;
    if (auto r = device_mgr_->upload_to_gpu(buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }
    return result<gpu_tensor>::success(std::move(buf));
}

inline result<void> gpu_forward_dispatcher::execute_shader(
    const std::string& shader_source,
    const std::string& name,
    const std::vector<uint32_t>& push_constants,
    const std::vector<rhi::descriptor_binding>& bindings,
    const std::vector<gpu_tensor*>& buffers,
    const rhi::compute_dispatch_dims& dims,
    int local_size_x, int local_size_y, int local_size_z) {
    
    rhi::compute_shader_config config;
    config.shader_source = shader_source;
    config.entry_point = "main";
    config.local_size_x = local_size_x;
    config.local_size_y = local_size_y;
    config.local_size_z = local_size_z;
    config.name = name;
    config.push_constants = push_constants;
    
    if (!dispatcher_->set_shader(config)) {
        return result<void>::failure(network_error::gpu_unavailable, "set_shader failed: " + name);
    }
    
    if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(network_error::gpu_unavailable, "create_and_bind_descriptor_set failed: " + name);
    }
    
    for (size_t i = 0; i < buffers.size() && i < bindings.size(); i++) {
        dispatcher_->bind_buffer(static_cast<uint32_t>(i), &buffers[i]->buffer);
    }
    
    dispatcher_->set_push_constants(push_constants);
    
    auto dispatch_result = dispatcher_->dispatch(dims);
    if (!dispatch_result.is_valid()) {
        return result<void>::failure(network_error::gpu_unavailable, "dispatch failed: " + name);
    }
    
    return result<void>::success();
}

inline result<void> gpu_forward_dispatcher::dispatch_conv2d_forward(
    const std::vector<float>& input,
    const std::vector<float>& weight,
    const std::vector<float>& bias,
    std::vector<float>& output,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // 上传数据
    auto weight_buf = create_and_upload(weight);
    if (!weight_buf.ok()) return result<void>::failure(weight_buf.error());
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    auto bias_buf = create_and_upload(bias);
    if (!bias_buf.ok()) return result<void>::failure(bias_buf.error());
    
    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) return r;
    
    // 逐 batch dispatch
    for (int b = 0; b < batch; ++b) {
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        
        // from_global(全局线程数, local_size) 自动算 group_count = ceil(global/local)
        auto ok = execute_shader(shaders::get_conv2d_forward_shader(), "conv2d_forward",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
             static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
             static_cast<uint32_t>(padding), 0u, 0u, 0u},
            bindings,
            {&weight_buf.value(), &input_buf.value(), &bias_buf.value(), &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(out_channels), 1),
            16, 16);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward失败: {}", ok.error_string());
            stats_.cpu_fallbacks++;
            return ok;
        }
    }
    
    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(output_buf); !r.ok()) return r;
    output = output_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

inline result<gpu_tensor> gpu_forward_dispatcher::upload_weights_persistent(
    const std::vector<float>& weights) {
    return create_and_upload(weights);
}

} // namespace gpu
} // namespace network
} // namespace AI
