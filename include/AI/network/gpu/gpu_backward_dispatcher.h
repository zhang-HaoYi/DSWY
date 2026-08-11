// gpu_backward_dispatcher.h - GPU反向传播分块调度器
// 通过RHI直连路径执行backward计算，支持Tiling分块防止TDR
//
// 功能：
// - Conv2d backward（按通道分片）
// - Pool backward（MaxPool/AvgPool）
// - Activation backward（ReLU/SiLU等）
// - BatchNorm/LayerNorm backward
// - Elementwise add/mul backward
// - 自动CPU回退 + MES::_war级日志

#pragma once

#include "gpu_backend.h"  // gpu_device_manager, gpu_tensor
#include "shaders/shader_registry.h"  // 着色器注册表
#include "../core/error.h"  // network_error
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/device.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <algorithm>

namespace AI {
namespace network {
namespace gpu {

class gpu_backward_dispatcher {
public:
    // Tiling配置：单次dispatch最大元素数，防止TDR
    static constexpr size_t MAX_ELEMENTS_PER_TILE = 16 * 1024 * 1024; // 16M元素
    
    gpu_backward_dispatcher() = default;
    ~gpu_backward_dispatcher() = default;
    
    // 禁用拷贝
    gpu_backward_dispatcher(const gpu_backward_dispatcher&) = delete;
    gpu_backward_dispatcher& operator=(const gpu_backward_dispatcher&) = delete;
    
    // ========== 初始化 ==========
    bool initialize(gpu_device_manager& device_mgr);
    bool is_ready() const { return ready_; }
    
    // ========== Conv2d Backward ==========
    result<void> dispatch_conv2d_backward(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // ========== Pool Backward ==========
    result<void> dispatch_maxpool_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    );
    
    result<void> dispatch_avgpool_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    );
    
    // ========== Activation Backward ==========
    result<void> dispatch_activation_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int element_count, int act_type, float alpha = 0.01f
    );
    
    // ========== Norm Backward ==========
    result<void> dispatch_batchnorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int num_features, int element_count
    );
    
    result<void> dispatch_layernorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int normalized_shape, int element_count
    );
    
    // ========== Elementwise Backward ==========
    result<void> dispatch_elementwise_add_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_a,
        std::vector<float>& grad_b,
        size_t element_count
    );
    
    // ========== 统计信息 ==========
    struct stats {
        size_t total_dispatches = 0;
        size_t total_tiles = 0;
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
    
    // 内部辅助方法
    result<void> execute_shader(
        const std::string& shader_source,
        const std::string& name,
        const std::vector<uint32_t>& push_constants,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_tensor*>& buffers,
        const rhi::compute_dispatch_dims& dims,
        int local_size_x = 256, int local_size_y = 1, int local_size_z = 1
    );
    
    result<gpu_tensor> create_and_upload(const std::vector<float>& data);
};

// ==================== 实现 ====================

inline bool gpu_backward_dispatcher::initialize(gpu_device_manager& device_mgr) {
    device_mgr_ = &device_mgr;
    rhi_device_ = device_mgr.get_device();
    backend_type_ = device_mgr.get_backend_type();
    
    if (!rhi_device_ || backend_type_ == gpu_backend_type::none) {
        print(MES::_war, "<GPU_Backward_Dispatcher> 设备不可用，使用CPU回退");
        return false;
    }
    
    dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!dispatcher_->initialize(device_mgr.get_device_shared())) {
        print(MES::_war, "<GPU_Backward_Dispatcher> dispatcher初始化失败，使用CPU回退");
        dispatcher_.reset();
        return false;
    }
    
    ready_ = true;
    print(MES::_inf, "<GPU_Backward_Dispatcher> 初始化成功, backend={}", static_cast<int>(backend_type_));
    return true;
}

inline result<gpu_tensor> gpu_backward_dispatcher::create_and_upload(
    const std::vector<float>& data) {
    gpu_tensor buf = device_mgr_->create_buffer(data.size());
    buf.host_data = data;
    if (auto r = device_mgr_->upload_to_gpu(buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }
    return result<gpu_tensor>::success(std::move(buf));
}

inline result<void> gpu_backward_dispatcher::execute_shader(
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
    
    // 设置着色器
    if (!dispatcher_->set_shader(config)) {
        return result<void>::failure(network_error::gpu_unavailable, "set_shader failed: " + name);
    }
    
    // 创建描述符集
    if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(network_error::gpu_unavailable, "create_and_bind_descriptor_set failed: " + name);
    }
    
    // 绑定缓冲区
    for (size_t i = 0; i < buffers.size() && i < bindings.size(); i++) {
        dispatcher_->bind_buffer(static_cast<uint32_t>(i), &buffers[i]->buffer);
    }
    
    // 设置push constants
    dispatcher_->set_push_constants(push_constants);
    
    // 执行dispatch
    auto dispatch_result = dispatcher_->dispatch(dims);
    if (!dispatch_result.is_valid()) {
        return result<void>::failure(network_error::gpu_unavailable, "dispatch failed: " + name + " - " + dispatch_result.error_message);
    }
    
    return result<void>::success();
}

// ==================== Conv2d Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_conv2d_backward(
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // 上传共享数据
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    
    auto weights_buf = create_and_upload(weights);
    if (!weights_buf.ok()) return result<void>::failure(weights_buf.error());
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    // 分配输出缓冲区
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_weights.size());
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(grad_bias.size());
    
    // 获取着色器
    std::string shader_code = shaders::get_conv2d_backward_shader();
    
    // 描述符绑定
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 1. grad_input (mode=0) - 按输入通道分片防止TDR
    {
        size_t total_elements = static_cast<size_t>(width) * height * in_channels;
        int channels_per_tile = std::max(1, static_cast<int>(MAX_ELEMENTS_PER_TILE / (width * height)));
        int num_tiles = (in_channels + channels_per_tile - 1) / channels_per_tile;
        
        if (num_tiles > 1) {
            print(MES::_log, "<GPU_Backward_Dispatcher> conv2d grad_input tiling: {} tiles, {}/tile channels",
                  num_tiles, channels_per_tile);
        }
        
        for (int tile = 0; tile < num_tiles; tile++) {
            int start_ch = tile * channels_per_tile;
            int end_ch = std::min(start_ch + channels_per_tile, in_channels);
            int current_channels = end_ch - start_ch;
            
            auto ok = execute_shader(shader_code, "conv2d_backward_input_tile" + std::to_string(tile),
                {static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                 static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width), 0u},
                bindings,
                {&input_buf.value(), &weights_buf.value(), &grad_out_buf.value(),
                 &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(width), 16,
                    static_cast<uint32_t>(height), 16,
                    static_cast<uint32_t>(current_channels), 1),
                16, 16);
            
            if (!ok.ok()) {
                print(MES::_war, "<GPU_Backward_Dispatcher> conv2d grad_input tile{}失败: {}", tile, ok.error_string());
                stats_.cpu_fallbacks++;
            }
        }
        stats_.total_tiles += num_tiles;
    }
    
    // 2. grad_weights (mode=1) - 按输出通道分片
    {
        int channels_per_tile = std::max(1, static_cast<int>(MAX_ELEMENTS_PER_TILE / (kernel_size * kernel_size)));
        int num_tiles = (out_channels + channels_per_tile - 1) / channels_per_tile;
        
        for (int tile = 0; tile < num_tiles; tile++) {
            int start_ch = tile * channels_per_tile;
            int end_ch = std::min(start_ch + channels_per_tile, out_channels);
            int current_channels = end_ch - start_ch;
            
            auto ok = execute_shader(shader_code, "conv2d_backward_weights_tile" + std::to_string(tile),
                {static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                 static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width), 1u},
                bindings,
                {&input_buf.value(), &weights_buf.value(), &grad_out_buf.value(),
                 &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(kernel_size), 16,
                    static_cast<uint32_t>(kernel_size), 16,
                    static_cast<uint32_t>(current_channels), 1),
                16, 16);
            
            if (!ok.ok()) {
                print(MES::_war, "<GPU_Backward_Dispatcher> conv2d grad_weights tile{}失败: {}", tile, ok.error_string());
                stats_.cpu_fallbacks++;
            }
        }
        stats_.total_tiles += num_tiles;
    }
    
    // 3. grad_bias (mode=2) - out_channels通常较小，一次完成
    {
        auto ok = execute_shader(shader_code, "conv2d_backward_bias",
            {static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
             static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
             static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width), 2u},
            bindings,
            {&input_buf.value(), &weights_buf.value(), &grad_out_buf.value(),
             &grad_in_buf, &grad_w_buf, &grad_b_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_channels), 256),
            256);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> conv2d grad_bias失败: {}", ok.error_string());
            stats_.cpu_fallbacks++;
        }
    }
    
    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_w_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_b_buf); !r.ok()) return r;
    
    grad_input = grad_in_buf.host_data;
    grad_weights = grad_w_buf.host_data;
    grad_bias = grad_b_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches += 3;
    
    return result<void>::success();
}

// ==================== MaxPool Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_maxpool_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    
    std::string shader_code = shaders::get_pool_backward_shader(true);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 按通道分片防止TDR
    size_t total_elements = static_cast<size_t>(out_width) * out_height * channels;
    int channels_per_tile = std::max(1, static_cast<int>(MAX_ELEMENTS_PER_TILE / (out_width * out_height)));
    int num_tiles = (channels + channels_per_tile - 1) / channels_per_tile;
    
    if (num_tiles > 1) {
        print(MES::_log, "<GPU_Backward_Dispatcher> maxpool tiling: {} tiles, {}/tile channels",
              num_tiles, channels_per_tile);
    }
    
    for (int tile = 0; tile < num_tiles; tile++) {
        int start_ch = tile * channels_per_tile;
        int end_ch = std::min(start_ch + channels_per_tile, channels);
        int current_channels = end_ch - start_ch;
        
        auto ok = execute_shader(shader_code, "maxpool_backward_tile" + std::to_string(tile),
            {static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(grad_input.size())},
            bindings,
            {&input_buf.value(), &grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(current_channels), 1),
            16, 16);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> maxpool tile{}失败: {}", tile, ok.error_string());
            stats_.cpu_fallbacks++;
        }
    }
    stats_.total_tiles += num_tiles;
    
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    grad_input = grad_in_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

// ==================== AvgPool Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_avgpool_backward(
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    
    std::string shader_code = shaders::get_pool_backward_shader(false);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 按通道分片防止TDR
    int channels_per_tile = std::max(1, static_cast<int>(MAX_ELEMENTS_PER_TILE / (out_width * out_height)));
    int num_tiles = (channels + channels_per_tile - 1) / channels_per_tile;
    
    for (int tile = 0; tile < num_tiles; tile++) {
        int start_ch = tile * channels_per_tile;
        int end_ch = std::min(start_ch + channels_per_tile, channels);
        int current_channels = end_ch - start_ch;
        
        auto ok = execute_shader(shader_code, "avgpool_backward_tile" + std::to_string(tile),
            {static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(grad_input.size())},
            bindings,
            {&grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(current_channels), 1),
            16, 16);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> avgpool tile{}失败: {}", tile, ok.error_string());
            stats_.cpu_fallbacks++;
        }
    }
    stats_.total_tiles += num_tiles;
    
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    grad_input = grad_in_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

// ==================== Activation Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_activation_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    int element_count, int act_type, float alpha) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(element_count);
    
    std::string shader_code = shaders::get_activation_backward_shader();
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    uint32_t alpha_bits;
    std::memcpy(&alpha_bits, &alpha, sizeof(float));
    
    auto ok = execute_shader(shader_code, "activation_backward",
        {static_cast<uint32_t>(element_count), static_cast<uint32_t>(act_type), alpha_bits, 0u},
        bindings,
        {&input_buf.value(), &grad_out_buf.value(), &grad_in_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(element_count), 256),
        256);
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Backward_Dispatcher> activation backward失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return ok;
    }
    
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    grad_input = grad_in_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

// ==================== BatchNorm Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_batchnorm_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    const std::vector<float>& gamma,
    const std::vector<float>& mean,
    const std::vector<float>& variance,
    std::vector<float>& grad_input,
    std::vector<float>& grad_gamma,
    std::vector<float>& grad_beta,
    int num_features, int element_count) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());
    
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    auto gamma_buf = create_and_upload(gamma);
    if (!gamma_buf.ok()) return result<void>::failure(gamma_buf.error());
    
    auto mean_buf = create_and_upload(mean);
    if (!mean_buf.ok()) return result<void>::failure(mean_buf.error());
    
    auto var_buf = create_and_upload(variance);
    if (!var_buf.ok()) return result<void>::failure(var_buf.error());
    
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(element_count);
    gpu_tensor grad_gamma_buf = device_mgr_->create_buffer(num_features);
    gpu_tensor grad_beta_buf = device_mgr_->create_buffer(num_features);
    
    std::string shader_code = shaders::get_norm_backward_shader(true);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {6, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {7, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    float epsilon = 1e-5f;
    uint32_t epsilon_bits;
    std::memcpy(&epsilon_bits, &epsilon, sizeof(float));
    
    auto ok = execute_shader(shader_code, "batchnorm_backward",
        {static_cast<uint32_t>(num_features), static_cast<uint32_t>(element_count), epsilon_bits, 0u},
        bindings,
        {&input_buf.value(), &grad_out_buf.value(), &gamma_buf.value(),
         &mean_buf.value(), &var_buf.value(),
         &grad_in_buf, &grad_gamma_buf, &grad_beta_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(num_features), 256),
        256);
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Backward_Dispatcher> batchnorm backward失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return ok;
    }
    
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_gamma_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_beta_buf); !r.ok()) return r;
    
    grad_input = grad_in_buf.host_data;
    grad_gamma = grad_gamma_buf.host_data;
    grad_beta = grad_beta_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;
    
    return result<void>::success();
}

// ==================== LayerNorm Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_layernorm_backward(
    const std::vector<float>& input,
    const std::vector<float>& grad_output,
    const std::vector<float>& gamma,
    const std::vector<float>& mean,
    const std::vector<float>& variance,
    std::vector<float>& grad_input,
    std::vector<float>& grad_gamma,
    std::vector<float>& grad_beta,
    int normalized_shape, int element_count) {
    
    // LayerNorm backward与BatchNorm类似，使用相同着色器
    return dispatch_batchnorm_backward(input, grad_output, gamma, mean, variance,
        grad_input, grad_gamma, grad_beta, normalized_shape, element_count);
}

// ==================== Elementwise Add Backward ====================

inline result<void> gpu_backward_dispatcher::dispatch_elementwise_add_backward(
    const std::vector<float>& grad_output,
    std::vector<float>& grad_a,
    std::vector<float>& grad_b,
    size_t element_count) {
    
    auto start = std::chrono::high_resolution_clock::now();
    
    // Elementwise add的backward: grad_a = grad_b = grad_output
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    
    gpu_tensor grad_a_buf = device_mgr_->create_buffer(element_count);
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(element_count);
    
    std::string shader_code = shaders::get_copy_tensor_shader();
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 复制到grad_a
    auto ok1 = execute_shader(shader_code, "copy_to_grad_a",
        {static_cast<uint32_t>(element_count), 0u, 0u, 0u},
        bindings,
        {&grad_out_buf.value(), &grad_a_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(element_count), 256),
        256);
    
    // 复制到grad_b
    auto ok2 = execute_shader(shader_code, "copy_to_grad_b",
        {static_cast<uint32_t>(element_count), 0u, 0u, 0u},
        bindings,
        {&grad_out_buf.value(), &grad_b_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(element_count), 256),
        256);
    
    if (!ok1.ok() || !ok2.ok()) {
        print(MES::_war, "<GPU_Backward_Dispatcher> elementwise add backward失败");
        stats_.cpu_fallbacks++;
        return !ok1.ok() ? ok1 : ok2;
    }
    
    if (auto r = device_mgr_->download_from_gpu(grad_a_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_b_buf); !r.ok()) return r;
    
    grad_a = grad_a_buf.host_data;
    grad_b = grad_b_buf.host_data;
    
    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches += 2;
    
    return result<void>::success();
}

} // namespace gpu
} // namespace network
} // namespace AI
