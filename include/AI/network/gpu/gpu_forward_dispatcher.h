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
#include <tuple>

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
    
    // Conv2d forward: output = input * weight^T + bias (CPU接口)
    result<void> dispatch_conv2d_forward(
        const std::vector<float>& input,
        const std::vector<float>& weight,
        const std::vector<float>& bias,
        std::vector<float>& output,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // ===== GPU 常驻接口：中间层不下载，数据留在 GPU =====
    
    // 上传 CPU 数据到 GPU（入口/出口点）
    result<gpu_tensor> upload_tensor(const std::vector<float>& data);
    
    // 下载 GPU 数据到 CPU（出口点）
    result<void> download_tensor(const gpu_tensor& gpu_data, std::vector<float>& cpu_data);

    // 原地刷新已有 GPU buffer 内容（不重新分配，写入同一 buffer）
    // 与 download_tensor 对称：更新 host_data 后上传到同一 GPU buffer，
    // 持有共享 buffer 的 gpu_tensor 副本（如 C2F 权重缓存）同步可见新值
    result<void> update_tensor(gpu_tensor& tensor, const std::vector<float>& data);
    
    // Conv2d forward GPU 常驻版：input/output 都是 gpu_tensor
    result<gpu_tensor> dispatch_conv2d_forward_gpu(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );

    // Conv2d forward 融合版：GEMM + BN + Activation 一体化
    // 消除 BN/激活的中间数据传输，性能更优
    result<gpu_tensor> dispatch_conv2d_forward_fused_gpu(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        const gpu_tensor& gamma,
        const gpu_tensor& beta,
        const gpu_tensor& running_mean,
        const gpu_tensor& running_var,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        bool use_bn, int act_type, float epsilon = 1e-5f
    );

    // 激活函数 GPU 常驻版（原地操作）
    result<void> dispatch_activation_gpu(gpu_tensor& tensor, int act_type);
    
    // MaxPool forward GPU 常驻版（支持 batch）
    // pad=0（默认）：valid 语义，与原行为一致；pad=K/2：same 语义（SPPF 串联 maxpool）
    result<gpu_tensor> dispatch_maxpool_forward_gpu(
        const gpu_tensor& input,
        int channels, int in_h, int in_w, int pool_size, int stride,
        int out_h, int out_w, int batch = 1, int pad = 0
    );

    // Concat 2路 GPU 常驻版（通道维度拼接，支持 batch）
    result<gpu_tensor> dispatch_concat2_forward_gpu(
        const gpu_tensor& input0, int c0,
        const gpu_tensor& input1, int c1,
        int h, int w, int batch = 1
    );

    // 逐元素加法 GPU 常驻版：out = a + b（同尺寸，bottleneck 残差连接等用）
    result<gpu_tensor> dispatch_elementwise_add_gpu(
        const gpu_tensor& a,
        const gpu_tensor& b
    );

    // Upsample GPU 常驻版（最近邻插值，支持 batch）
    result<gpu_tensor> dispatch_upsample_forward_gpu(
        const gpu_tensor& input,
        int channels, int in_h, int in_w,
        int out_h, int out_w, int scale_factor, int batch = 1
    );

    // Conv2d forward 融合双输出版：GEMM + BN + Activation，同时输出pre-BN GEMM结果
    // 用于消除forward阶段的download+CPU BN+upload循环
    // 返回：tuple<final_output, gemm_pre_bn>
    //
    // 训练模式（use_bn=true）下可传入 BN 状态 buffer（mean/var/std_dev/normalized/bn_output）：
    //   融合 shader 的归一化统计量 [7]/[8] 改绑 batch stats —— 内部先对 pre-BN GEMM 输出
    //   （BN 输入）计算 batch stats（dispatch_batch_stats_forward），再用 batch mean/var
    //   重跑融合 shader 归一化，使 forward 输出与 CPU 训练语义（norm_layer.cpp:42-84）一致；
    //   normalized/bn_output 同时写入调用方 buffer 供 backward 使用。
    // 推理模式（use_bn=true 且不传 buffer）：融合 shader 直接绑定 running stats。
    result<std::tuple<gpu_tensor, gpu_tensor>> dispatch_conv2d_forward_fused_dual_output(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        const gpu_tensor& gamma,
        const gpu_tensor& beta,
        const gpu_tensor& running_mean,
        const gpu_tensor& running_var,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        bool use_bn, int act_type, float epsilon = 1e-5f,
        gpu_tensor* bn_mean = nullptr,
        gpu_tensor* bn_var = nullptr,
        gpu_tensor* bn_std_dev = nullptr,
        gpu_tensor* bn_normalized = nullptr,
        gpu_tensor* bn_output = nullptr
    );

    // Batch Normalization Statistics Forward：GPU计算mean/variance/std_dev/normalized
    // 用于backward阶段读取normalized/std_dev
    result<void> dispatch_batch_stats_forward(
        const gpu_tensor& input,
        gpu_tensor& mean_out,
        gpu_tensor& var_out,
        gpu_tensor& std_dev_out,
        gpu_tensor& normalized_out,
        int num_features, int element_count, int spatial_size, int batch_size, float epsilon
    );

    // 重建 BN 输出（Activation 输入）：out = gamma * normalized + beta
    // 供 backward 的 activation 梯度链使用（Act backward 需要 activation 输入）
    result<void> dispatch_bn_output_gpu(
        const gpu_tensor& normalized,
        const gpu_tensor& gamma,
        const gpu_tensor& beta,
        gpu_tensor& output,
        int num_features, int element_count, int spatial_size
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
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // from_global(全局线程数, local_size) 自动算 group_count = ceil(global/local)
    // 一次 dispatch 覆盖整个 batch（z 维 = batch*OC，shader 内 b=z/OC, oc=z%OC）
    auto ok = execute_shader(shaders::get_conv2d_forward_shader(), "conv2d_forward",
        {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
         static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
         static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
         static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
         static_cast<uint32_t>(padding), 0u, 0u, 0u,
         static_cast<uint32_t>(batch)},
        bindings,
        {&weight_buf.value(), &input_buf.value(), &bias_buf.value(), &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_width), 16,
            static_cast<uint32_t>(out_height), 16,
            static_cast<uint32_t>(batch * out_channels), 1),
        16, 16);
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return ok;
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

// ==================== GPU 常驻接口实现 ====================

inline result<gpu_tensor> gpu_forward_dispatcher::upload_tensor(
    const std::vector<float>& data) {
    return create_and_upload(data);
}

inline result<void> gpu_forward_dispatcher::download_tensor(
    const gpu_tensor& gpu_data, std::vector<float>& cpu_data) {
    // const_cast：download_from_gpu 通过 non-const 引用修改 host_data
    gpu_tensor& mutable_buf = const_cast<gpu_tensor&>(gpu_data);
    if (auto r = device_mgr_->download_from_gpu(mutable_buf); !r.ok()) return r;
    cpu_data = mutable_buf.host_data;
    return result<void>::success();
}

inline result<void> gpu_forward_dispatcher::update_tensor(
    gpu_tensor& tensor, const std::vector<float>& data) {
    if (data.size() != tensor.element_count) {
        return result<void>::failure(
            network_error::invalid_argument, "update_tensor 数据尺寸与 buffer 不匹配");
    }
    tensor.host_data = data;
    if (auto r = device_mgr_->upload_to_gpu(tensor); !r.ok()) return r;
    return result<void>::success();
}

inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_conv2d_forward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& weight,
    const gpu_tensor& bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    // 分配输出 GPU buffer
    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // weight/bias 是 const gpu_tensor&，需要去掉 const 以获取 buffer 指针
    gpu_tensor& w_mut = const_cast<gpu_tensor&>(weight);
    gpu_tensor& b_mut = const_cast<gpu_tensor&>(bias);
    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);
    
    auto ok = execute_shader(shaders::get_conv2d_forward_shader(), "conv2d_forward",
        {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
         static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
         static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
         static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
         static_cast<uint32_t>(padding), 0u, 0u, 0u,
         static_cast<uint32_t>(batch)},
        bindings,
        {&w_mut, &in_mut, &b_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_width), 16,
            static_cast<uint32_t>(out_height), 16,
            static_cast<uint32_t>(batch * out_channels), 1),
        16, 16);
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }
    
    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

// Conv2d forward 融合版：GEMM + BN + Activation 一体化
inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_conv2d_forward_fused_gpu(
    const gpu_tensor& input,
    const gpu_tensor& weight,
    const gpu_tensor& bias,
    const gpu_tensor& gamma,
    const gpu_tensor& beta,
    const gpu_tensor& running_mean,
    const gpu_tensor& running_var,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    bool use_bn, int act_type, float epsilon) {

    // 分配输出 GPU buffer
    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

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

    gpu_tensor& w_mut = const_cast<gpu_tensor&>(weight);
    gpu_tensor& b_mut = const_cast<gpu_tensor&>(bias);
    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);
    gpu_tensor& g_mut = const_cast<gpu_tensor&>(gamma);
    gpu_tensor& bt_mut = const_cast<gpu_tensor&>(beta);
    gpu_tensor& rm_mut = const_cast<gpu_tensor&>(running_mean);
    gpu_tensor& rv_mut = const_cast<gpu_tensor&>(running_var);

    uint32_t eps_bits;
    memcpy(&eps_bits, &epsilon, sizeof(float));

    auto ok = execute_shader(shaders::get_conv2d_forward_fused_shader(), "conv2d_forward_fused",
        {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
         static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
         static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
         static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
         static_cast<uint32_t>(padding), static_cast<uint32_t>(use_bn ? 1 : 0),
         static_cast<uint32_t>(act_type), eps_bits,
         static_cast<uint32_t>(batch)},
        bindings,
        {&w_mut, &in_mut, &b_mut, &output_buf, &g_mut, &bt_mut, &rm_mut, &rv_mut},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_width), 16,
            static_cast<uint32_t>(out_height), 16,
            static_cast<uint32_t>(batch * out_channels), 1),
        16, 16);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward_fused_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

inline result<void> gpu_forward_dispatcher::dispatch_activation_gpu(
    gpu_tensor& tensor, int act_type) {
    
    size_t elem_count = tensor.host_data.size();
    if (elem_count == 0) {
        return result<void>::success();
    }
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    auto ok = execute_shader(shaders::get_activation_forward_shader(), "activation_forward",
        {static_cast<uint32_t>(elem_count), static_cast<uint32_t>(act_type), 0u, 0u},
        bindings,
        {&tensor},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(elem_count), 256),
        256);
    
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> activation_forward失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return ok;
    }
    
    stats_.total_dispatches++;
    return result<void>::success();
}

inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_maxpool_forward_gpu(
    const gpu_tensor& input,
    int channels, int in_h, int in_w, int pool_size, int stride,
    int out_h, int out_w, int batch, int pad) {

    size_t output_size = static_cast<size_t>(batch) * channels * out_h * out_w;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);

    auto ok = execute_shader(shaders::get_maxpool_forward_shader(), "maxpool_forward",
        {static_cast<uint32_t>(channels), static_cast<uint32_t>(in_h),
         static_cast<uint32_t>(in_w), static_cast<uint32_t>(out_h),
         static_cast<uint32_t>(out_w), static_cast<uint32_t>(pool_size),
         static_cast<uint32_t>(stride), static_cast<uint32_t>(batch),
         static_cast<uint32_t>(pad)},
        bindings,
        {&in_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_w), 16,
            static_cast<uint32_t>(out_h), 16,
            static_cast<uint32_t>(batch * channels), 1),
        16, 16);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> maxpool_forward_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_concat2_forward_gpu(
    const gpu_tensor& input0, int c0,
    const gpu_tensor& input1, int c1,
    int h, int w, int batch) {

    int total_c = c0 + c1;
    size_t output_size = static_cast<size_t>(batch) * total_c * h * w;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in0_mut = const_cast<gpu_tensor&>(input0);
    gpu_tensor& in1_mut = const_cast<gpu_tensor&>(input1);

    auto ok = execute_shader(shaders::get_concat_forward_shader(), "concat2_forward",
        {static_cast<uint32_t>(output_size), static_cast<uint32_t>(h),
         static_cast<uint32_t>(w), static_cast<uint32_t>(c0),
         static_cast<uint32_t>(c1), static_cast<uint32_t>(batch)},
        bindings,
        {&in0_mut, &in1_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(output_size), 256),
        256);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> concat2_forward_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

// ═══════════════════════════════════════════════════════════════════════════
// Elementwise Add — out[i] = a[i] + b[i]（GPU 常驻）
// ═══════════════════════════════════════════════════════════════════════════
inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_elementwise_add_gpu(
    const gpu_tensor& a,
    const gpu_tensor& b) {

    if (a.element_count != b.element_count || a.element_count == 0) {
        return result<gpu_tensor>::failure(network_error::invalid_argument,
            "elementwise_add_gpu: 输入尺寸不一致或为空");
    }
    size_t output_size = a.element_count;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& a_mut = const_cast<gpu_tensor&>(a);
    gpu_tensor& b_mut = const_cast<gpu_tensor&>(b);

    auto ok = execute_shader(shaders::get_elementwise_add_shader(), "elementwise_add_gpu",
        {static_cast<uint32_t>(output_size)},
        bindings,
        {&a_mut, &b_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(output_size), 256),
        256);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> elementwise_add_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_upsample_forward_gpu(
    const gpu_tensor& input,
    int channels, int in_h, int in_w,
    int out_h, int out_w, int scale_factor, int batch) {

    size_t output_size = static_cast<size_t>(batch) * channels * out_h * out_w;
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);

    auto ok = execute_shader(shaders::get_upsample_forward_shader(), "upsample_forward",
        {static_cast<uint32_t>(channels), static_cast<uint32_t>(in_h),
         static_cast<uint32_t>(in_w), static_cast<uint32_t>(out_h),
         static_cast<uint32_t>(out_w), static_cast<uint32_t>(scale_factor),
         static_cast<uint32_t>(batch)},
        bindings,
        {&in_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_w), 16,
            static_cast<uint32_t>(out_h), 16,
            static_cast<uint32_t>(batch * channels), 1),
        16, 16);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> upsample_forward_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

// ═══════════════════════════════════════════════════════════════════════════
// Conv2d Forward Fused Dual Output — GEMM + BN + Activation，同时输出pre-BN GEMM结果
// ═══════════════════════════════════════════════════════════════════════════
// 训练模式（use_bn 且传入 BN 状态 buffer）下内部两阶段：
//   pass1: 融合 shader（绑定 running stats）→ gemm_buf（pre-BN GEMM 输出）
//   pass2: dispatch_batch_stats_forward(gemm_buf) → batch mean/var/std_dev/normalized
//   pass3: 融合 shader 改绑 batch mean/var 重跑 → 最终输出（batch stats 归一化语义）
//   pass4: 重建 BN 输出 bn_output = gamma*normalized + beta（= Activation 输入，供 backward）
// 推理模式：单次融合 dispatch（绑定 running stats），返回即最终输出。
inline result<std::tuple<gpu_tensor, gpu_tensor>>
gpu_forward_dispatcher::dispatch_conv2d_forward_fused_dual_output(
    const gpu_tensor& input, const gpu_tensor& weight, const gpu_tensor& bias,
    const gpu_tensor& gamma, const gpu_tensor& beta,
    const gpu_tensor& running_mean, const gpu_tensor& running_var,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    bool use_bn, int act_type, float epsilon,
    gpu_tensor* bn_mean, gpu_tensor* bn_var,
    gpu_tensor* bn_std_dev, gpu_tensor* bn_normalized, gpu_tensor* bn_output) {

    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    bool training_bn = use_bn && bn_mean && bn_var && bn_std_dev && bn_normalized && bn_output;

    // 分配两个输出buffer：final result + pre-BN GEMM result
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    gpu_tensor gemm_buf = device_mgr_->create_buffer(output_size);
    std::fill(output_buf.host_data.begin(), output_buf.host_data.end(), 0.0f);
    std::fill(gemm_buf.host_data.begin(), gemm_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(output_buf); !r.ok()) {
        return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(r.error());
    }
    if (auto r = device_mgr_->upload_to_gpu(gemm_buf); !r.ok()) {
        return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {6, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {7, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {8, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& w_mut = const_cast<gpu_tensor&>(weight);
    gpu_tensor& b_mut = const_cast<gpu_tensor&>(bias);
    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);
    gpu_tensor& g_mut = const_cast<gpu_tensor&>(gamma);
    gpu_tensor& bt_mut = const_cast<gpu_tensor&>(beta);
    gpu_tensor& rm_mut = const_cast<gpu_tensor&>(running_mean);
    gpu_tensor& rv_mut = const_cast<gpu_tensor&>(running_var);

    uint32_t eps_bits;
    memcpy(&eps_bits, &epsilon, sizeof(float));

    auto dispatch_fused = [&](gpu_tensor& out, gpu_tensor& gemm_out,
                              const gpu_tensor& mean, const gpu_tensor& var) {
        gpu_tensor& mean_mut = const_cast<gpu_tensor&>(mean);
        gpu_tensor& var_mut = const_cast<gpu_tensor&>(var);
        return execute_shader(shaders::get_conv2d_forward_fused_dual_output_shader(), "conv2d_forward_fused_dual_output",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
             static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
             static_cast<uint32_t>(padding), static_cast<uint32_t>(use_bn ? 1 : 0),
             static_cast<uint32_t>(act_type), eps_bits,
             static_cast<uint32_t>(batch)},
            bindings,
            {&w_mut, &in_mut, &b_mut, &out, &gemm_out, &g_mut, &bt_mut, &mean_mut, &var_mut},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(batch * out_channels), 1),
            16, 16);
    };

    // pass1: 融合 shader（归一化统计量先绑 running stats，产出 pre-BN GEMM 输出）
    auto ok = dispatch_fused(output_buf, gemm_buf, rm_mut, rv_mut);
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward_fused_dual_output_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, ok.error_string());
    }
    stats_.total_dispatches++;

    if (training_bn) {
        int spatial_size = out_height * out_width;
        int element_count = batch * out_channels * spatial_size;

        // pass2: 对 pre-BN GEMM 输出（BN 输入）计算 batch stats
        auto stats_r = dispatch_batch_stats_forward(
            gemm_buf, *bn_mean, *bn_var, *bn_std_dev, *bn_normalized,
            out_channels, element_count, spatial_size, batch, epsilon);
        if (!stats_r.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 训练路径 batch_stats失败: {}", stats_r.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, stats_r.error_string());
        }

        // pass3: 融合 shader 改绑 batch mean/var 重新归一化+激活 → 最终输出
        gpu_tensor final_buf = device_mgr_->create_buffer(output_size);
        std::fill(final_buf.host_data.begin(), final_buf.host_data.end(), 0.0f);
        if (auto r = device_mgr_->upload_to_gpu(final_buf); !r.ok()) {
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(r.error());
        }
        // 复用 gemm_buf 作为 pass3 的 gemm 输出（同输入同权重，结果一致，仅覆盖）
        auto ok2 = dispatch_fused(final_buf, gemm_buf, *bn_mean, *bn_var);
        if (!ok2.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 训练路径重归一化失败: {}", ok2.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, ok2.error_string());
        }
        stats_.total_dispatches++;

        // pass4: 重建 BN 输出（= Activation 输入，供 backward 的 activation 链）
        auto bn_out_r = dispatch_bn_output_gpu(
            *bn_normalized, gamma, beta, *bn_output,
            out_channels, element_count, spatial_size);
        if (!bn_out_r.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 训练路径 bn_output重建失败: {}", bn_out_r.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, bn_out_r.error_string());
        }

        return result<std::tuple<gpu_tensor, gpu_tensor>>::success(
            std::make_tuple(std::move(final_buf), std::move(gemm_buf)));
    }

    return result<std::tuple<gpu_tensor, gpu_tensor>>::success(std::make_tuple(std::move(output_buf), std::move(gemm_buf)));
}

// ═══════════════════════════════════════════════════════════════════════════
// Batch Normalization Statistics Forward — GPU计算mean/variance/std_dev/normalized
// ═══════════════════════════════════════════════════════════════════════════
inline result<void>
gpu_forward_dispatcher::dispatch_batch_stats_forward(
    const gpu_tensor& input,
    gpu_tensor& mean_out, gpu_tensor& var_out, gpu_tensor& std_dev_out, gpu_tensor& normalized_out,
    int num_features, int element_count, int spatial_size, int batch_size, float epsilon) {

    uint32_t eps_bits;
    memcpy(&eps_bits, &epsilon, sizeof(float));

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);
    gpu_tensor& mean_mut = const_cast<gpu_tensor&>(mean_out);
    gpu_tensor& var_mut = const_cast<gpu_tensor&>(var_out);
    gpu_tensor& std_mut = const_cast<gpu_tensor&>(std_dev_out);
    gpu_tensor& norm_mut = const_cast<gpu_tensor&>(normalized_out);

    auto ok = execute_shader(shaders::get_batch_stats_forward_shader(), "batch_stats_forward",
        {static_cast<uint32_t>(num_features), static_cast<uint32_t>(element_count),
         static_cast<uint32_t>(spatial_size), static_cast<uint32_t>(batch_size), eps_bits},
        bindings,
        {&in_mut, &mean_mut, &var_mut, &std_mut, &norm_mut},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(num_features), 256),
        256);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> batch_stats_forward_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<void>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<void>::success();
}

// ═══════════════════════════════════════════════════════════════════════════
// BN 输出重建 — bn_out = gamma * normalized + beta（Activation 的输入）
// ═══════════════════════════════════════════════════════════════════════════
inline result<void>
gpu_forward_dispatcher::dispatch_bn_output_gpu(
    const gpu_tensor& normalized,
    const gpu_tensor& gamma,
    const gpu_tensor& beta,
    gpu_tensor& output,
    int num_features, int element_count, int spatial_size) {

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& norm_mut = const_cast<gpu_tensor&>(normalized);
    gpu_tensor& gamma_mut = const_cast<gpu_tensor&>(gamma);
    gpu_tensor& beta_mut = const_cast<gpu_tensor&>(beta);
    gpu_tensor& out_mut = const_cast<gpu_tensor&>(output);

    auto ok = execute_shader(shaders::get_bn_output_shader(), "bn_output",
        {static_cast<uint32_t>(num_features), static_cast<uint32_t>(element_count),
         static_cast<uint32_t>(spatial_size)},
        bindings,
        {&norm_mut, &gamma_mut, &beta_mut, &out_mut},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>((element_count + 255) / 256), 256, 1, 1, 1, 1), 256);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> bn_output_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<void>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<void>::success();
}

} // namespace gpu
} // namespace network
} // namespace AI
