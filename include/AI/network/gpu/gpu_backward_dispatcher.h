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
#include "tiling_dispatcher.h"  // plan_tiles 统一分块调度器
#include "shaders/shader_registry.h"  // 着色器注册表
#include "cpu_reference.h"  // CPU参考实现（对拍用）
#include "../core/error.h"  // network_error
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/buffer_pool.h"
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
    
    // 预编译 backward 着色器（在网络构建阶段调用，避免 backward 时编译开销）
    bool precompile_shaders();

    // 上传 tensor（供 backward 使用）
    result<gpu_tensor> upload_tensor(const std::vector<float>& data);
    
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
    
    // 批量 dispatch：一次处理整个 batch，减少 dispatch 次数
    // weights_buf 由调用方缓存，避免重复上传
    result<void> dispatch_conv2d_backward_batched(
        const gpu_tensor& weights_buf,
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
    
    // 上传并返回可缓存的 gpu_tensor（供调用方缓存 weights）
    result<gpu_tensor> create_and_upload_cached(const std::vector<float>& data);
    
    // 下载 gpu_tensor 到 CPU vector
    result<void> download_tensor(const gpu_tensor& gpu_data, std::vector<float>& cpu_data);
    
    // ===== GPU 常驻 backward 接口：数据全程在 GPU =====
    
    // Conv2d backward GPU 常驻版
    struct conv2d_backward_gpu_result {
        gpu_tensor grad_input;
        gpu_tensor grad_weights;
        gpu_tensor grad_bias;
    };
    result<conv2d_backward_gpu_result> dispatch_conv2d_backward_gpu(
        const gpu_tensor& input,
        const gpu_tensor& weights,
        const gpu_tensor& grad_output,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );
    
    // MaxPool backward GPU 常驻版
    result<gpu_tensor> dispatch_maxpool_backward_gpu(
        const gpu_tensor& input,
        const gpu_tensor& grad_output,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    );
    
    // Activation backward GPU 常驻版（原地 grad_input）
    // 【输入语义】input 必须是激活后输出 y（与 CPU activate_der(y) 一致，
    // conv_layer.cpp backward 传 full_output；fused forward 的 final output 即 y）
    result<gpu_tensor> dispatch_activation_backward_gpu(
        const gpu_tensor& input,
        const gpu_tensor& grad_output,
        int element_count, int act_type, float alpha = 0.01f
    );

    // BatchNorm backward GPU 常驻版：输入输出均为 GPU tensor
    // grad_input_out: 返回给上游的梯度（GPU）
    result<gpu_tensor> dispatch_bn_backward_gpu(
        const gpu_tensor& input,
        const gpu_tensor& grad_output,
        const gpu_tensor& gamma,
        const gpu_tensor& mean,
        const gpu_tensor& var,
        int batch, int channels, int spatial_size,
        float epsilon,
        gpu_tensor* out_grad_gamma = nullptr,
        gpu_tensor* out_grad_beta = nullptr
    );

    // 分解式 conv backward：Activation backward → BN backward → Conv backward
    // 中间梯度保持在 GPU 上，返回 grad_input + grad_weights + grad_bias
    // conv_input:    conv 的输入（Conv backward 用）
    // bn_input:      BN 的输入（= pre-BN GEMM 输出，BN backward 用）
    // act_output:    Activation 的输出（激活后 y，Act backward 用；= fused forward 的 final output）
    // mean/var:      batch stats（训练模式，forward 阶段 dispatch_batch_stats_forward 计算）
    struct decomposed_conv_backward_gpu_result {
        gpu_tensor grad_input;
        gpu_tensor grad_weights;
        gpu_tensor grad_bias;
        // BN γ/β 梯度（GPU 常驻链此前丢弃，导致 BN 参数冻结；经 BN backward 透传出）
        gpu_tensor grad_gamma;
        gpu_tensor grad_beta;
    };
    result<decomposed_conv_backward_gpu_result> dispatch_conv_backward_decomposed_gpu(
        const gpu_tensor& conv_input,
        const gpu_tensor& bn_input,
        const gpu_tensor& act_output,
        const gpu_tensor& weights,
        const gpu_tensor& grad_output,
        // BN 参数
        const gpu_tensor& gamma,
        const gpu_tensor& mean,
        const gpu_tensor& var,
        // 卷积参数
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        int act_type, float bn_epsilon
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
    // 【输入语义】input 必须是激活后输出 y（与 CPU activate_der(y) 一致，非激活前输入）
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

    // GPU buffer版本：从GPU读取normalized/std_dev，避免下载
    result<void> dispatch_batchnorm_backward_gpu(
        const gpu_tensor& input_gpu,
        const gpu_tensor& grad_output_gpu,
        const gpu_tensor& gamma_gpu,
        const gpu_tensor& normalized_gpu,
        const gpu_tensor& std_dev_gpu,
        gpu_tensor& grad_input_gpu,
        gpu_tensor& grad_gamma_gpu,
        gpu_tensor& grad_beta_gpu,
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

    // 逐元素加法 GPU 常驻版：out = a + b（bottleneck 残差梯度叠加用）
    result<gpu_tensor> dispatch_elementwise_add_gpu(
        const gpu_tensor& a,
        const gpu_tensor& b
    );
    
    // GPU 层间梯度裁剪：就地缩放 data，使 max_abs(data) ≤ max_norm
    // 与 CPU 路径 clip_gradient_inplace(max_norm=10) 语义一致；GPU 链零传输
    // （reduce 求 max_abs → 回读 workgroup 数个标量 → 就地 scale，不下载梯度本体）
    result<void> dispatch_clip_gpu(gpu_tensor& data, float max_norm = 10.0f);
    
    // ========== 统计信息 ==========
    struct stats {
        size_t total_dispatches = 0;
        size_t total_tiles = 0;
        float total_gpu_time_ms = 0.0f;
        size_t cpu_fallbacks = 0;
    };
    const stats& get_stats() const { return stats_; }
    void reset_stats() { stats_ = {}; }

    // ===== Task 10 命令批处理 =====
    // backward 独立一批：全部算子录制成批，批尾一次同步。
    // 批内函数自带的 CPU 读回（dispatch_conv2d_backward_gpu 下载结果、
    // dispatch_clip_gpu 回读 max_abs 等）会在读回前自动临时同步（flush_batch），
    // 保证读回数据正确（正确性优先：宁可拆批也不在批内读到过期值）。

    // 开始批次录制（backward 链入口）
    void begin_batch() { if (dispatcher_) dispatcher_->begin_batch(); }
    // 结束批次：提交 + 批尾统一同步 + 缓冲池退役
    rhi::compute_result end_batch_submit() {
        return dispatcher_ ? dispatcher_->end_batch_submit() : rhi::compute_result{};
    }
    // 批内临时同步：提交并执行已录制命令后继续录制（读回点自动调用）
    void flush_batch_if_active() {
        if (dispatcher_) dispatcher_->flush_batch_if_active();
    }
    // 是否处于批次录制模式
    bool is_batching() const { return dispatcher_ && dispatcher_->is_batching(); }
    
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

    // Task 10：与显存缓冲池退役联动（与 forward dispatcher 共享同一缓冲池，
    // 提交序号全局单调推进；批内缓冲由批尾 retire_batch 确认后放行复用）
    if (auto pool = device_mgr.get_buffer_pool()) {
        dispatcher_->set_pool_linkage(
            [pool]() { pool->advance_submit_seq(); },
            [pool]() { pool->retire_until(pool->current_submit_seq()); },
            [pool]() -> size_t {
                uint64_t seq = pool->current_submit_seq();
                if (seq > 0) return pool->retire_until(seq - 1);
                return 0;
            },
            // T7 P1-1：池纪元入描述符缓存完整键——与 forward 共池时任一端物理
            // 驱逐后，另一端缓存条目因纪元不一致 miss 重建（悬垂地址假命中防线）
            [pool]() -> uint64_t { return pool->generation(); });
    }

    ready_ = true;
    print(MES::_inf, "<GPU_Backward_Dispatcher> 初始化成功, backend={}", static_cast<int>(backend_type_));
    return true;
}

// 预编译 backward 着色器：在网络构建阶段调用，将 shader 编译 + 管线创建提前完成
// 避免 backward 时的首次编译开销（~50-200ms per shader）
inline bool gpu_backward_dispatcher::precompile_shaders() {
    if (!ready_ || !dispatcher_) return false;

    print(MES::_inf, "<GPU_Backward_Dispatcher> 预编译 backward 着色器...");

    // 用虚拟参数触发 set_shader（会命中缓存或首次编译）
    // push_constants 只用于缓存 key，实际值不影响编译
    auto compile_one = [&](const std::string& name, const char* source,
                           const std::vector<uint32_t>& push_constants,
                           const std::vector<rhi::descriptor_binding>& bindings) -> bool {
        rhi::compute_shader_config config;
        config.shader_source = source;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = name;
        config.push_constants = push_constants;

        if (!dispatcher_->set_shader(config)) {
            print(MES::_war, "<GPU_Backward_Dispatcher> 预编译 {} 失败", name);
            return false;
        }
        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_war, "<GPU_Backward_Dispatcher> 预编译 {} 描述符集失败", name);
            return false;
        }
        return true;
    };

    std::vector<rhi::descriptor_binding> three_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    std::vector<rhi::descriptor_binding> two_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    std::vector<rhi::descriptor_binding> one_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    // 用虚拟 push_constants 触发编译（12个int）
    std::vector<uint32_t> dummy_pc(12, 0u);

    // 先存储 shader 字符串，避免临时 string 的 c_str() 悬空
    std::string input_src = shaders::get_conv2d_backward_input_shader(backend_type_);
    std::string weights_src = shaders::get_conv2d_backward_weights_shader(backend_type_);
    std::string bias_src = shaders::get_conv2d_backward_bias_shader(backend_type_);
    std::string clip_reduce_src = shaders::get_clip_gpu_reduce_shader(backend_type_);
    std::string clip_scale_src = shaders::get_clip_gpu_scale_shader(backend_type_);

    int ok_count = 0;
    if (compile_one("conv2d_backward_input_fused", input_src.c_str(), dummy_pc, three_buf)) ok_count++;
    if (compile_one("conv2d_backward_weights_fused", weights_src.c_str(), dummy_pc, three_buf)) ok_count++;
    if (compile_one("conv2d_backward_bias", bias_src.c_str(), dummy_pc, two_buf)) ok_count++;
    if (compile_one("clip_gpu_reduce", clip_reduce_src.c_str(), dummy_pc, two_buf)) ok_count++;
    if (compile_one("clip_gpu_scale", clip_scale_src.c_str(), dummy_pc, one_buf)) ok_count++;

    print(MES::_inf, "<GPU_Backward_Dispatcher> 预编译完成: {}/5 着色器就绪", ok_count);
    return ok_count == 5;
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

// ==================== Conv2d Backward (GEMM + im2col预计算 + 向量化) ====================
//
// 优化策略：
// 1. 预计算im2col矩阵：CPU端展开grad_output和input，着色器只做纯GEMM（无边界检查）
// 2. 向量化加载：着色器内用vec4一次加载4个float
// 3. 共享upload：3个GEMM共享同一组uploaded缓冲区
//
// 数据流：
//   grad_input   = W^T[IC, OC*K*K]       × im2col_G[OC*K*K, OH*OW]    → C[IC, OH*OW]
//   grad_weights = grad_out^T × im2col_X → dW[OC, IC*K*K]
//   grad_bias    = sum(G)                → db[OC]

// 内部辅助：im2col展开grad_output（无边界检查）
inline void im2col_grad_output(const float* G, float* im2col_G, int OC, int OH, int OW, int K) {
    int OH_OW = OH * OW;
    for (int oc = 0; oc < OC; oc++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int row = (oc * K + ky) * K + kx;
                const float* g_row = G + oc * OH_OW;
                float* out_row = im2col_G + row * OH_OW;
                for (int i = 0; i < OH_OW; i++) {
                    out_row[i] = g_row[i];
                }
            }
        }
    }
}

// 内部辅助：im2col展开input（含边界检查）
inline void im2col_input(const float* X, float* im2col_X, int IC, int H, int W, int K, int S, int P, int OH, int OW) {
    int IC_KK = IC * K * K;
    int OH_OW = OH * OW;
    std::fill(im2col_X, im2col_X + IC_KK * OH_OW, 0.0f);
    for (int ic = 0; ic < IC; ic++) {
        for (int ky = 0; ky < K; ky++) {
            for (int kx = 0; kx < K; kx++) {
                int row = (ic * K + ky) * K + kx;
                for (int oy = 0; oy < OH; oy++) {
                    int in_y = oy * S + ky - P;
                    if (in_y < 0 || in_y >= H) continue;
                    for (int ox = 0; ox < OW; ox++) {
                        int in_x = ox * S + kx - P;
                        if (in_x >= 0 && in_x < W) {
                            im2col_X[row * OH_OW + oy * OW + ox] = X[(ic * H + in_y) * W + in_x];
                        }
                    }
                }
            }
        }
    }
}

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

    int KK = out_channels * kernel_size * kernel_size;
    int OH_OW = out_height * out_width;
    int IC_KK = in_channels * kernel_size * kernel_size;

    // ── Step 1: 上传原始数据（im2col 在着色器内融合，无需 CPU 预计算） ──
    auto weights_buf = create_and_upload(weights);
    if (!weights_buf.ok()) return result<void>::failure(weights_buf.error());
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());

    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_weights.size());
    std::fill(grad_w_buf.host_data.begin(), grad_w_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_w_buf); !r.ok()) return r;
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(grad_bias.size());
    std::fill(grad_b_buf.host_data.begin(), grad_b_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_b_buf); !r.ok()) return r;

    constexpr int TILE = 16;

    // 1. grad_input: C[IC, IH*IW] = W^T[IC, OC*K*K] × G[OC, OH*OW]
    //    着色器内融合 im2col: iG[flat_k][n] = G[oc * B_OH_OW + n]
    //    统一分块器：IC 行维按 16M 元素切分（每行 IH*IW 元素，大图防 TDR）
    {
        std::string shader = shaders::get_conv2d_backward_input_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        uint32_t per_row = std::max(1u, static_cast<uint32_t>(height * width));
        uint32_t max_ic_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_row);
        auto tiles = plan_tiles(static_cast<uint64_t>(in_channels), max_ic_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_Backward_Dispatcher> grad_input tiling: {} tiles", tiles.size());
        }
        // 注意：from_global 传入原始元素数（非预 ceil 值），由内部按 local_size 计算工作组数；
        // 预 ceil 后再传会导致 double-ceil → 工作组不足 → 部分输出恒为 0（历史 bug）
        // grad_input 输出为输入空间 [IC, IH*IW]，x 维度 = height*width（B=1 语义）
        for (const auto& t : tiles) {
            auto ok = execute_shader(shader, "conv2d_backward_input_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(in_channels), static_cast<uint32_t>(out_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width),
                 t.count, t.offset},
                bindings,
                {&weights_buf.value(), &grad_out_buf.value(), &grad_in_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(height * width), TILE, t.count, TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_input tile@{}/{} fused失败: {}", t.offset, t.count, ok.error_string()); stats_.cpu_fallbacks++; }
        }
        stats_.total_tiles += tiles.size();
    }

    // 2. grad_weights: dW[OC, IC*K*K] = G^T[OC, OH*OW] × X_im2col_T[OH*OW, IC*K*K]
    //    着色器内融合 im2col: iXT[n][flat_k] = X[ic][oy*S+ky-P][ox*S+kx-P]
    //    统一分块器：列维（IC*K*K）按 16M 元素切分（每列 OH*OW 元素）
    {
        std::string shader = shaders::get_conv2d_backward_weights_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        uint32_t per_col = std::max(1u, static_cast<uint32_t>(out_height * out_width));
        uint32_t max_n_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_col);
        auto tiles = plan_tiles(static_cast<uint64_t>(IC_KK), max_n_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_Backward_Dispatcher> grad_weights tiling: {} tiles", tiles.size());
        }
        for (const auto& t : tiles) {
            auto ok = execute_shader(shader, "conv2d_backward_weights_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(IC_KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width),
                 t.count, t.offset},
                bindings,
                {&grad_out_buf.value(), &input_buf.value(), &grad_w_buf},
                rhi::compute_dispatch_dims::from_global(
                    t.count, TILE, static_cast<uint32_t>(out_channels), TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_weights tile@{}/{} fused失败: {}", t.offset, t.count, ok.error_string()); stats_.cpu_fallbacks++; }
        }
        stats_.total_tiles += tiles.size();
    }

    // 3. grad_bias（不变）
    {
        std::string shader = shaders::get_conv2d_backward_bias_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        auto ok = execute_shader(shader, "conv2d_backward_bias",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(batch * out_height * out_width)},
            bindings, {&grad_out_buf.value(), &grad_b_buf},
            rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(out_channels), 1, 1, 1, 1, 1), 256);
        if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_bias失败: {}", ok.error_string()); stats_.cpu_fallbacks++; }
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

// ==================== Conv2d Backward Batched（im2col融合 + 整个 batch 一次 dispatch） ====================
//
// 优化策略：
// 1. im2col 在着色器内按需计算，消除 CPU 端 im2col + 2 次 buffer upload
// 2. grad_input: 直接从原始 G 读取（im2col 只是 reshape，无计算）
// 3. grad_weights: 从原始 X 按需读取（含边界检查）
// 4. weights_buf 由调用方传入（预缓存），避免重复上传
// 5. 一次 dispatch 处理所有 batch

inline result<void> gpu_backward_dispatcher::dispatch_conv2d_backward_batched(
    const gpu_tensor& weights_buf,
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

    int KK = out_channels * kernel_size * kernel_size;
    int OH_OW = out_height * out_width;
    int IC_KK = in_channels * kernel_size * kernel_size;
    int B_OH_OW = batch * OH_OW;

    // ── Step 1: 上传原始数据（无 im2col 预计算） ──
    // weights_buf 复用，不重新上传
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());
    auto input_buf = create_and_upload(input);
    if (!input_buf.ok()) return result<void>::failure(input_buf.error());

    // grad_input 大小必须匹配调用方分配的大小（batch * IC * input_H * input_W）
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input.size());
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_weights.size());
    std::fill(grad_w_buf.host_data.begin(), grad_w_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_w_buf); !r.ok()) return r;
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(grad_bias.size());
    std::fill(grad_b_buf.host_data.begin(), grad_b_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_b_buf); !r.ok()) return r;

    constexpr int TILE = 16;

    // 1. grad_input: C[IC, B*OH*OW] = W^T[IC, OC*K*K] × G[OC, B*OH*OW]
    //    着色器内融合 im2col: iG[flat_k][n] = G[oc * B_OH_OW + n]
    //    统一分块器：IC 行维按 16M 元素切分（每行 IH*IW 元素，大图防 TDR）
    {
        std::string shader = shaders::get_conv2d_backward_input_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        uint32_t per_row = std::max(1u, static_cast<uint32_t>(height * width));
        uint32_t max_ic_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_row);
        auto tiles = plan_tiles(static_cast<uint64_t>(in_channels), max_ic_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_Backward_Dispatcher> grad_input(batched) tiling: {} tiles", tiles.size());
        }
        for (const auto& t : tiles) {
            auto ok = execute_shader(shader, "conv2d_backward_input_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(in_channels), static_cast<uint32_t>(out_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width),
                 t.count, t.offset},
                bindings,
                {const_cast<gpu_tensor*>(&weights_buf), &grad_out_buf.value(), &grad_in_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(height * width), TILE, t.count, TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_input tile@{}/{} fused失败: {}", t.offset, t.count, ok.error_string()); stats_.cpu_fallbacks++; }
        }
        stats_.total_tiles += tiles.size();
    }

    // 2. grad_weights: dW[OC, IC*K*K] = G^T[OC, B*OH*OW] × X_im2col_T[B*OH*OW, IC*K*K]
    //    着色器内融合 im2col: iXT[n][flat_k] = X[ic][oy*S+ky-P][ox*S+kx-P]
    //    统一分块器：列维（IC*K*K）按 16M 元素切分（每列 OH*OW 元素）
    {
        std::string shader = shaders::get_conv2d_backward_weights_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        uint32_t per_col = std::max(1u, static_cast<uint32_t>(out_height * out_width));
        uint32_t max_n_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_col);
        auto tiles = plan_tiles(static_cast<uint64_t>(IC_KK), max_n_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_Backward_Dispatcher> grad_weights(batched) tiling: {} tiles", tiles.size());
        }
        for (const auto& t : tiles) {
            auto ok = execute_shader(shader, "conv2d_backward_weights_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(IC_KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width),
                 t.count, t.offset},
                bindings,
                {&grad_out_buf.value(), &input_buf.value(), &grad_w_buf},
                rhi::compute_dispatch_dims::from_global(
                    t.count, TILE, static_cast<uint32_t>(out_channels), TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_weights tile@{}/{} fused失败: {}", t.offset, t.count, ok.error_string()); stats_.cpu_fallbacks++; }
        }
        stats_.total_tiles += tiles.size();
    }

    // 3. grad_bias（不变）
    {
        std::string shader = shaders::get_conv2d_backward_bias_shader(backend_type_);
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        auto ok = execute_shader(shader, "conv2d_backward_bias_batched",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(batch * out_height * out_width)},
            bindings, {&grad_out_buf.value(), &grad_b_buf},
            rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(out_channels), 1, 1, 1, 1, 1), 256);
        if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_bias batched失败: {}", ok.error_string()); stats_.cpu_fallbacks++; }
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

inline result<gpu_tensor> gpu_backward_dispatcher::create_and_upload_cached(
    const std::vector<float>& data) {
    return create_and_upload(data);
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
    
    std::string shader_code = shaders::get_pool_backward_shader(true, backend_type_);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 统一分块器：通道维按 16M 元素切分（每通道 out_w*out_h 元素，防止大图 TDR）
    uint32_t per_channel = std::max(1u, static_cast<uint32_t>(out_width * out_height));
    uint32_t channels_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_channel);
    auto tiles = plan_tiles(static_cast<uint64_t>(channels), channels_per_tile);
    
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_Backward_Dispatcher> maxpool tiling: {} tiles, {}/tile channels",
              tiles.size(), channels_per_tile);
    }
    
    for (const auto& t : tiles) {
        int start_ch = static_cast<int>(t.offset);
        int current_channels = static_cast<int>(t.count);
        
        auto ok = execute_shader(shader_code, "maxpool_backward_tile" + std::to_string(start_ch),
            {static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(grad_input.size()),
             static_cast<uint32_t>(start_ch)},
            bindings,
            {&input_buf.value(), &grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(current_channels), 1),
            16, 16);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> maxpool tile{}失败: {}", start_ch, ok.error_string());
            stats_.cpu_fallbacks++;
        }
    }
    stats_.total_tiles += tiles.size();
    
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
    
    std::string shader_code = shaders::get_pool_backward_shader(false, backend_type_);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // 统一分块器：通道维按 16M 元素切分（每通道 out_w*out_h 元素，防止大图 TDR）
    uint32_t per_channel = std::max(1u, static_cast<uint32_t>(out_width * out_height));
    uint32_t channels_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_channel);
    auto tiles = plan_tiles(static_cast<uint64_t>(channels), channels_per_tile);
    
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_Backward_Dispatcher> avgpool tiling: {} tiles, {}/tile channels",
              tiles.size(), channels_per_tile);
    }
    
    for (const auto& t : tiles) {
        int start_ch = static_cast<int>(t.offset);
        int current_channels = static_cast<int>(t.count);
        
        auto ok = execute_shader(shader_code, "avgpool_backward_tile" + std::to_string(start_ch),
            {static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
             static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(grad_input.size()),
             static_cast<uint32_t>(start_ch)},
            bindings,
            {&grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), 16,
                static_cast<uint32_t>(out_height), 16,
                static_cast<uint32_t>(current_channels), 1),
            16, 16);
        
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> avgpool tile{}失败: {}", start_ch, ok.error_string());
            stats_.cpu_fallbacks++;
        }
    }
    stats_.total_tiles += tiles.size();
    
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
    
    std::string shader_code = shaders::get_activation_backward_shader(backend_type_);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    uint32_t alpha_bits;
    std::memcpy(&alpha_bits, &alpha, sizeof(float));

    // 统一分块器：元素维按 16M 切分（大梯度防 TDR），shader 以 offset 定位全局索引
    auto tiles = plan_tiles(static_cast<uint64_t>(element_count), MAX_ELEMENTS_PER_TILE);
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_Backward_Dispatcher> activation_backward tiling: {} tiles",
              tiles.size());
    }
    for (const auto& t : tiles) {
        auto ok = execute_shader(shader_code, "activation_backward",
            {t.count, static_cast<uint32_t>(act_type), alpha_bits, t.offset},
            bindings,
            {&input_buf.value(), &grad_out_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(t.count, 256),
            256);

        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> activation backward tile@{}/{} 失败: {}",
                  t.offset, t.count, ok.error_string());
            stats_.cpu_fallbacks++;
            return ok;
        }
    }
    stats_.total_tiles += tiles.size();
    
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
    
    std::string shader_code = shaders::get_norm_backward_shader(true, backend_type_);
    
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

    // 统一分块器：特征维按 16M 元素切分（每特征 element_count/num_features 元素，
    // 大 batch*spatial 防 TDR）；shader 以 feature_offset 定位全局特征
    uint64_t per_feature = std::max<uint64_t>(
        1ull, static_cast<uint64_t>(element_count) / std::max(1, num_features));
    uint32_t max_feat_per_tile = std::max(1u,
        static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) /
        static_cast<uint32_t>(std::min<uint64_t>(per_feature, MAX_ELEMENTS_PER_TILE)));
    auto tiles = plan_tiles(static_cast<uint64_t>(num_features), max_feat_per_tile);
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_Backward_Dispatcher> batchnorm_backward tiling: {} tiles",
              tiles.size());
    }
    // B=1 语义：spatial = element_count/num_features（与 shader iidx 布局一致）
    uint32_t spatial = static_cast<uint32_t>(per_feature);
    for (const auto& t : tiles) {
        auto ok = execute_shader(shader_code, "batchnorm_backward",
            {t.count, static_cast<uint32_t>(element_count), epsilon_bits, spatial,
             static_cast<uint32_t>(num_features), t.offset},
            bindings,
            {&input_buf.value(), &grad_out_buf.value(), &gamma_buf.value(),
             &mean_buf.value(), &var_buf.value(),
             &grad_in_buf, &grad_gamma_buf, &grad_beta_buf},
            rhi::compute_dispatch_dims::from_global(t.count, 256),
            256);

        if (!ok.ok()) {
            print(MES::_war, "<GPU_Backward_Dispatcher> batchnorm backward tile@{}/{} 失败: {}",
                  t.offset, t.count, ok.error_string());
            stats_.cpu_fallbacks++;
            return ok;
        }
    }
    stats_.total_tiles += tiles.size();
    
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
// 纯拷贝操作（grad_a = grad_b = grad_output），GPU无加速意义，直接CPU

inline result<void> gpu_backward_dispatcher::dispatch_elementwise_add_backward(
    const std::vector<float>& grad_output,
    std::vector<float>& grad_a,
    std::vector<float>& grad_b,
    size_t element_count) {

    // CPU直接拷贝，无需GPU往返
    grad_a.assign(grad_output.begin(), grad_output.begin() + element_count);
    grad_b.assign(grad_output.begin(), grad_output.begin() + element_count);

    return result<void>::success();
}

// ═══════════════════════════════════════════════════════════════════════════
// Elementwise Add — out[i] = a[i] + b[i]（GPU 常驻，残差梯度叠加）
// ═══════════════════════════════════════════════════════════════════════════
inline result<gpu_tensor> gpu_backward_dispatcher::dispatch_elementwise_add_gpu(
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

    auto ok = execute_shader(shaders::get_elementwise_add_shader(backend_type_), "elementwise_add_gpu",
        {static_cast<uint32_t>(output_size)},
        bindings,
        {&a_mut, &b_mut, &output_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(output_size), 256),
        256);

    if (!ok.ok()) {
        print(MES::_war, "<GPU_Backward_Dispatcher> elementwise_add_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

// ═══════════════════════════════════════════════════════════════════════════
// GPU 层间梯度裁剪 — 就地缩放 data，使 max_abs(data) ≤ max_norm
// 两遍实现（GPU 链零传输）：
//   1. reduce 着色器：每工作组 shared memory 求局部 max_abs，写 partial[wg]
//   2. CPU 回读 partial（workgroup 数 float，小标量回读，参考 BN running stats
//      回读先例），若 max_abs > max_norm 则计算 scale
//   3. scale 着色器：data[i] *= scale 就地缩放
// 语义与 CPU 路径 clip_gradient_inplace（yolov8_network.h:458-466）一致。
inline result<void> gpu_backward_dispatcher::dispatch_clip_gpu(
    gpu_tensor& data, float max_norm) {
    if (!ready_ || !dispatcher_) {
        return result<void>::failure(network_error::gpu_unavailable, "clip_gpu: dispatcher 未就绪");
    }
    size_t n = data.element_count > 0 ? data.element_count : data.host_data.size();
    if (n == 0) return result<void>::success();

    // Pass 1: 每 256 元素一个工作组，求局部 max_abs 写入 partial
    size_t workgroups = (n + 255) / 256;
    gpu_tensor partial = device_mgr_->create_buffer(workgroups);
    if (auto r = device_mgr_->upload_to_gpu(partial); !r.ok()) {
        return result<void>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> two_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    auto ok = execute_shader(shaders::get_clip_gpu_reduce_shader(backend_type_), "clip_gpu_reduce",
        {static_cast<uint32_t>(n)},
        two_buf, {&data, &partial},
        rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(n), 256),
        256);
    if (!ok.ok()) {
        print(MES::_war, "<GPU_BWD_GPU> clip_gpu reduce 失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<void>::failure(network_error::gpu_unavailable, "clip_gpu reduce failed: " + ok.error_string());
    }

    // 回读 partial（小标量回读：workgroup 数个 float）
    // Task 10 批处理：回读是控制依赖（scale 依赖 max_abs），须先在批次边界同步
    flush_batch_if_active();
    if (auto r = device_mgr_->download_from_gpu(partial); !r.ok()) {
        return result<void>::failure(r.error());
    }
    float max_abs = 0.0f;
    for (float v : partial.host_data) {
        if (!std::isfinite(v)) v = 0.0f;  // NaN 防御
        if (v > max_abs) max_abs = v;
    }

    stats_.total_dispatches++;
    if (max_abs <= max_norm) return result<void>::success();  // 无需裁剪

    // Pass 2: 就地缩放 data *= max_norm / max_abs
    float scale = max_norm / max_abs;
    uint32_t scale_bits;
    std::memcpy(&scale_bits, &scale, sizeof(float));

    std::vector<rhi::descriptor_binding> one_buf = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    auto ok2 = execute_shader(shaders::get_clip_gpu_scale_shader(backend_type_), "clip_gpu_scale",
        {static_cast<uint32_t>(n), scale_bits},
        one_buf, {&data},
        rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(n), 256),
        256);
    if (!ok2.ok()) {
        print(MES::_war, "<GPU_BWD_GPU> clip_gpu scale 失败: {}", ok2.error_string());
        stats_.cpu_fallbacks++;
        return result<void>::failure(network_error::gpu_unavailable, "clip_gpu scale failed: " + ok2.error_string());
    }
    stats_.total_dispatches++;
    return result<void>::success();
}

// ==================== GPU 常驻 Backward 接口 ====================
// input/grad_output/weights 已在 GPU 上，grad 输出也留在 GPU

inline result<void> gpu_backward_dispatcher::download_tensor(
    const gpu_tensor& gpu_data, std::vector<float>& cpu_data) {
    // Task 10 批处理：批内读回必须强制在批次边界执行（临时同步）
    flush_batch_if_active();
    gpu_tensor& mutable_buf = const_cast<gpu_tensor&>(gpu_data);
    if (auto r = device_mgr_->download_from_gpu(mutable_buf); !r.ok()) return r;
    cpu_data = mutable_buf.host_data;
    return result<void>::success();
}

inline result<gpu_backward_dispatcher::conv2d_backward_gpu_result>
gpu_backward_dispatcher::dispatch_conv2d_backward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& weights,
    const gpu_tensor& grad_output,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {


    if (is_gpu_cpu_debug_enabled()) print(MES::_inf, "<BWD-ENTRY> batch={} in_buf={} grad_buf={}", batch,
      input.buffer!=0, grad_output.buffer!=0);
    // ============ batch<=0 保护 ============
    if (batch <= 0) {
        print(MES::_war, "<GPU_BWD_GPU> conv2d_backward_gpu batch={} <= 0, 返回空结果", batch);
        conv2d_backward_gpu_result empty;
        return ::AI::network::result<conv2d_backward_gpu_result>::success(std::move(empty));
    }

    // ============ Batch > 1 切分：逐 batch 调用 batch=1 路径，累加结果 ============
    // 着色器（conv2d_backward_dx / conv2d_backward_weights）只处理 B=1 数据布局。
    // 当 batch > 1 时，从 GPU 下载 input/grad_output → 按样本切片 → 逐 batch 递归调用
    // （batch=1 走下方原始路径）→ 累加 dw/db → 平均后上传返回。
    if (batch > 1) {
        if (is_gpu_cpu_debug_enabled()) {
            print(MES::_inf, "<GPU_BWD_GPU> conv2d_backward_batched entry: batch={} in_buf={} grad_out_buf={}",
                  batch, input.buffer != nullptr, grad_output.buffer != nullptr);
        }
        print(MES::_log, "<GPU_BWD_GPU> conv2d_backward_gpu batch={} > 1, 按 batch=1 切分循环", batch);

        const int per_sample_in  = in_channels * height * width;
        const int per_sample_out = out_channels * out_height * out_width;
        const size_t grad_w_size = static_cast<size_t>(out_channels) * in_channels * kernel_size * kernel_size;

        // --- 1. 确保 host_data 可用 ---
        // 本分支为"CPU 主导的 GPU/CPU 聚合算子"：batch>1 需在 CPU 侧按样本切分、
        // 逐样本跑 B=1 shader、再在 CPU 聚合。因此以 GPU buffer 为唯一真相——
        // 凡 buffer 有效一律 download 刷新 host；buffer 无效（纯 CPU 输入）才用已有 host。
        // 原因：多数反向生产者（Act/BN backward 等）只维护 GPU buffer，其 host 是"上传镜像"
        // 未经 download 回填；若直接信任该镜像当真实梯度，会读成全 0 导致本层梯度清零。
        const gpu_tensor* in_ptr = &input;
        gpu_tensor in_download;
        {
            const size_t in_need = static_cast<size_t>(batch) * per_sample_in;
            if (input.buffer && input.buffer != 0) {
                in_download = input;
                in_download.host_data.resize(in_need);
                if (auto r = device_mgr_->download_from_gpu(in_download); !r.ok()) {
                    print(MES::_err, "<GPU_BWD_GPU> batch_split: input 下载失败: {}", r.error_string());
                    return result<conv2d_backward_gpu_result>::failure(r.error());
                }
                in_ptr = &in_download;
            } else {
                if (input.host_data.size() < in_need) {
                    print(MES::_err, "<GPU_BWD_GPU> batch_split: input 仅 host 态但尺寸不足");
                    return result<conv2d_backward_gpu_result>::failure(network_error::gpu_error,
                        "batch_split: input 仅 host 态但尺寸不足");
                }
                in_ptr = &input;
            }
        }
        // grad_output
        const gpu_tensor* gout_ptr = &grad_output;
        gpu_tensor gout_download;
        if (is_gpu_cpu_debug_enabled()){ 
            float m=0; 
            for(auto&v:gout_download.host_data) if(std::abs(v)>m) m=std::abs(v);
            print(MES::_inf,"<BWD-SPLIT> 下载后 grad_output max={}", m);
        }
        {
            const size_t out_need = static_cast<size_t>(batch) * per_sample_out;
            if (grad_output.buffer && grad_output.buffer != 0) {
                gout_download = grad_output;
                gout_download.host_data.resize(out_need);
                if (auto r = device_mgr_->download_from_gpu(gout_download); !r.ok()) {
                    print(MES::_err, "<GPU_BWD_GPU> batch_split: grad_output 下载失败: {}", r.error_string());
                    return result<conv2d_backward_gpu_result>::failure(r.error());
                }
                gout_ptr = &gout_download;
            } else {
                if (grad_output.host_data.size() < out_need) {
                    print(MES::_err, "<GPU_BWD_GPU> batch_split: grad_output 仅 host 态但尺寸不足");
                    return result<conv2d_backward_gpu_result>::failure(network_error::gpu_error,
                        "batch_split: grad_output 仅 host 态但尺寸不足");
                }
                gout_ptr = &grad_output;
            }
        }

        // --- 2. 累积 buffer（CPU） ---
        std::vector<float> acc_din(static_cast<size_t>(batch) * per_sample_in, 0.0f);
        std::vector<float> acc_dw(grad_w_size, 0.0f);
        std::vector<float> acc_db(out_channels, 0.0f);

        // --- 3. 逐 batch 调用 ---
        for (int b = 0; b < batch; ++b) {
            // 切片 input 第 b 个样本
            gpu_tensor single_input = device_mgr_->create_buffer(per_sample_in);
            std::copy(in_ptr->host_data.begin() + static_cast<size_t>(b) * per_sample_in,
                      in_ptr->host_data.begin() + static_cast<size_t>(b + 1) * per_sample_in,
                      single_input.host_data.begin());
            if (auto r = device_mgr_->upload_to_gpu(single_input); !r.ok()) {
                print(MES::_err, "<GPU_BWD_GPU> batch_split: sample {} input upload 失败", b);
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }

            // 切片 grad_output 第 b 个样本
            gpu_tensor single_grad = device_mgr_->create_buffer(per_sample_out);
            std::copy(gout_ptr->host_data.begin() + static_cast<size_t>(b) * per_sample_out,
                      gout_ptr->host_data.begin() + static_cast<size_t>(b + 1) * per_sample_out,
                      single_grad.host_data.begin());
            if (auto r = device_mgr_->upload_to_gpu(single_grad); !r.ok()) {
                print(MES::_err, "<GPU_BWD_GPU> batch_split: sample {} grad_output upload 失败", b);
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }

            // 递归调用 batch=1（走下方原始路径，不会无限递归）
            auto r = dispatch_conv2d_backward_gpu(
                single_input, weights, single_grad,
                1, in_channels, out_channels,
                height, width, kernel_size, stride, padding,
                out_height, out_width);

            if (!r.ok()) {
                print(MES::_war, "<GPU_BWD_GPU> batch_split: sample {} backward 失败: {}", b, r.error_string());
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }

            // 下载并累加结果
            {
                std::vector<float> din_tmp;
                device_mgr_->download_from_gpu(r.value().grad_input);
                din_tmp = std::move(r.value().grad_input.host_data);
                size_t copy_n = std::min(din_tmp.size(), static_cast<size_t>(per_sample_in));
                std::copy(din_tmp.begin(), din_tmp.begin() + copy_n,
                          acc_din.begin() + static_cast<size_t>(b) * per_sample_in);
            }
            {
                std::vector<float> dw_tmp;
                device_mgr_->download_from_gpu(r.value().grad_weights);
                dw_tmp = std::move(r.value().grad_weights.host_data);
                for (size_t k = 0; k < acc_dw.size() && k < dw_tmp.size(); ++k)
                    acc_dw[k] += dw_tmp[k];
            }
            {
                std::vector<float> db_tmp;
                device_mgr_->download_from_gpu(r.value().grad_bias);
                db_tmp = std::move(r.value().grad_bias.host_data);
                for (size_t k = 0; k < acc_db.size() && k < db_tmp.size(); ++k)
                    acc_db[k] += db_tmp[k];
            }
        }

        // --- 4. 汇总 dw/db ---
        // 不再对 dw/db 除以 batch：前向 loss 已在 detect_head 按 batch 归一化
        // （1/batch），上游 grad_output 每样本已含该因子；CPU conv_layer 对 dw/db
        // 为纯累加不除 batch。此处再除 batch 会令参数梯度比 CPU 小 batch 倍。

        // --- 5. 上传最终结果到 GPU ---
        conv2d_backward_gpu_result result_out;
        {
            gpu_tensor gi = device_mgr_->create_buffer(acc_din.size());
            gi.host_data = acc_din;
            if (auto r = device_mgr_->upload_to_gpu(gi); !r.ok()) {
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }
            result_out.grad_input = std::move(gi);
        }
        {
            gpu_tensor gw = device_mgr_->create_buffer(acc_dw.size());
            gw.host_data = acc_dw;
            if (auto r = device_mgr_->upload_to_gpu(gw); !r.ok()) {
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }
            result_out.grad_weights = std::move(gw);
        }
        {
            gpu_tensor gb = device_mgr_->create_buffer(acc_db.size());
            gb.host_data = acc_db;
            if (auto r = device_mgr_->upload_to_gpu(gb); !r.ok()) {
                return result<conv2d_backward_gpu_result>::failure(r.error());
            }
            result_out.grad_bias = std::move(gb);
        }

        print(MES::_log, "<GPU_BWD_GPU> conv2d_backward_gpu batch={} 切分完成", batch);
        return ::AI::network::result<conv2d_backward_gpu_result>::success(std::move(result_out));
    }

    // ============ 原始 batch=1 路径（不变） ============

    int KK = out_channels * kernel_size * kernel_size;
    int OH_OW = out_height * out_width;
    int IC_KK = in_channels * kernel_size * kernel_size;
    int B_OH_OW = batch * OH_OW;

    // 安全：如果 buffer 无效，从 host_data 重新上传到局部 tensor
    gpu_tensor input_local, weights_local, grad_out_local;
    auto upload_if_needed = [&](const gpu_tensor& t, gpu_tensor& local, const char* name) -> bool {
        if (t.buffer && t.buffer != 0) return true;
        if (t.host_data.empty()) {
            print(MES::_err, "<GPU_BWD_GPU> {} host_data 为空且 buffer 无效，无法上传", name);
            return false;
        }
        print(MES::_war, "<GPU_BWD_GPU> {} buffer 无效，从 host 重传 (size={})", name, t.host_data.size());
        local = device_mgr_->create_buffer(t.host_data.size());
        local.host_data = t.host_data;
        if (auto r = device_mgr_->upload_to_gpu(local); !r.ok()) {
            print(MES::_err, "<GPU_BWD_GPU> {} 上传失败: {}", name, r.error_string());
            return false;
        }
        return true;
    };
    bool input_ok = upload_if_needed(input, input_local, "input");
    bool weights_ok = upload_if_needed(weights, weights_local, "weights");
    bool grad_out_ok = upload_if_needed(grad_output, grad_out_local, "grad_output");
    if (!input_ok || !weights_ok || !grad_out_ok) {
        return result<conv2d_backward_gpu_result>::failure(network_error::gpu_error);
    }

    // 选择有效 tensor 引用
    const gpu_tensor& in_ref = input_local.buffer ? input_local : input;
    const gpu_tensor& w_ref = weights_local.buffer ? weights_local : weights;
    const gpu_tensor& g_ref = grad_out_local.buffer ? grad_out_local : grad_output;

    // 分配 grad 输出 GPU buffer
    size_t grad_input_size = static_cast<size_t>(batch) * in_channels * height * width;
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(grad_input_size);
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) {
        return result<conv2d_backward_gpu_result>::failure(r.error());
    }

    size_t grad_w_size = static_cast<size_t>(out_channels) * in_channels * kernel_size * kernel_size;
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_w_size);
    std::fill(grad_w_buf.host_data.begin(), grad_w_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_w_buf); !r.ok()) {
        return result<conv2d_backward_gpu_result>::failure(r.error());
    }

    gpu_tensor grad_b_buf = device_mgr_->create_buffer(out_channels);
    std::fill(grad_b_buf.host_data.begin(), grad_b_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_b_buf); !r.ok()) {
        return result<conv2d_backward_gpu_result>::failure(r.error());
    }

    constexpr int TILE = 16;

    print(MES::_log, "<GPU_BWD_GPU> === conv2d_backward_gpu 开始 === B={} IC={} OC={} K={} S={} P={} H={} W={} OH={} OW={}",
          batch, in_channels, out_channels, kernel_size, stride, padding, height, width, out_height, out_width);
    print(MES::_log, "<GPU_BWD_GPU> input buffer={} host_size={}", input.buffer?(void*)input.buffer.get():nullptr, input.host_data.size());
    print(MES::_log, "<GPU_BWD_GPU> weights buffer={} host_size={}", weights.buffer?(void*)weights.buffer.get():nullptr, weights.host_data.size());
    print(MES::_log, "<GPU_BWD_GPU> grad_output buffer={} host_size={}", grad_output.buffer?(void*)grad_output.buffer.get():nullptr, grad_output.host_data.size());

    // 1. grad_input
    {
        print(MES::_log, "<GPU_BWD_GPU> [1/3] grad_input dispatch 开始");
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        gpu_tensor& w_mut = const_cast<gpu_tensor&>(w_ref);
        gpu_tensor& g_mut = const_cast<gpu_tensor&>(g_ref);
        // 统一分块器：IC 行维按 16M 元素切分（每行 IH*IW 元素，大图防 TDR）
        uint32_t per_row = std::max(1u, static_cast<uint32_t>(height * width));
        uint32_t max_ic_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_row);
        auto tiles = plan_tiles(static_cast<uint64_t>(in_channels), max_ic_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_BWD_GPU> grad_input tiling: {} tiles", tiles.size());
        }
        for (const auto& t : tiles) {
            auto ok = execute_shader(shaders::get_conv2d_backward_input_shader(backend_type_), "conv2d_backward_input_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(in_channels), static_cast<uint32_t>(out_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width),
                 t.count, t.offset},
                bindings,
                {&w_mut, &g_mut, &grad_in_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(height * width), TILE,
                    t.count, TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_err, "<GPU_BWD_GPU> [1/3] grad_input tile@{}/{} 失败: {}", t.offset, t.count, ok.error_string()); }
        }
        stats_.total_tiles += tiles.size();
        print(MES::_log, "<GPU_BWD_GPU> [1/3] grad_input 完成");
    }

    // 2. grad_weights
    {
        print(MES::_log, "<GPU_BWD_GPU> [2/3] grad_weights dispatch 开始");
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        gpu_tensor& g_mut = const_cast<gpu_tensor&>(g_ref);
        gpu_tensor& in_mut = const_cast<gpu_tensor&>(in_ref);
        // 统一分块器：列维（IC*K*K）按 16M 元素切分（每列 OH*OW 元素）
        uint32_t per_col = std::max(1u, static_cast<uint32_t>(out_height * out_width));
        uint32_t max_n_per_tile = std::max(1u, static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) / per_col);
        auto tiles = plan_tiles(static_cast<uint64_t>(IC_KK), max_n_per_tile);
        if (tiles.size() > 1) {
            print(MES::_log, "<GPU_BWD_GPU> grad_weights tiling: {} tiles", tiles.size());
        }
        for (const auto& t : tiles) {
            auto ok = execute_shader(shaders::get_conv2d_backward_weights_shader(backend_type_), "conv2d_backward_weights_tile" + std::to_string(t.offset),
                {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(IC_KK),
                 static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                 static_cast<uint32_t>(height), static_cast<uint32_t>(width), t.count, t.offset},
                bindings,
                {&g_mut, &in_mut, &grad_w_buf},
                rhi::compute_dispatch_dims::from_global(
                    t.count, TILE,
                    static_cast<uint32_t>(out_channels), TILE, 1, 1), TILE, TILE);
            if (!ok.ok()) { print(MES::_err, "<GPU_BWD_GPU> [2/3] grad_weights tile@{}/{} 失败: {}", t.offset, t.count, ok.error_string()); }
        }
        stats_.total_tiles += tiles.size();
        print(MES::_log, "<GPU_BWD_GPU> [2/3] grad_weights 完成");
    }

    // 3. grad_bias
    {
        print(MES::_log, "<GPU_BWD_GPU> [3/3] grad_bias dispatch 开始");
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        gpu_tensor& g_mut = const_cast<gpu_tensor&>(g_ref);

        print(MES::_log, "<GPU_BWD_GPU> [3/3] OC={} OH={} OW={} B_OH_OW={}", out_channels, out_height, out_width, B_OH_OW);
        print(MES::_log, "<GPU_BWD_GPU> [3/3] g_ref buffer={} host_size={}", g_ref.buffer?(void*)g_ref.buffer.get():nullptr, g_ref.host_data.size());
        print(MES::_log, "<GPU_BWD_GPU> [3/3] grad_b_buf buffer={} host_size={}", grad_b_buf.buffer?(void*)grad_b_buf.buffer.get():nullptr, grad_b_buf.host_data.size());

        auto ok = execute_shader(shaders::get_conv2d_backward_bias_shader(backend_type_), "conv2d_backward_bias_batched",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(B_OH_OW)},
            bindings, {&g_mut, &grad_b_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_channels), 1, 1, 1, 1, 1), 256);
        if (!ok.ok()) { print(MES::_err, "<GPU_BWD_GPU> [3/3] grad_bias 失败: {}", ok.error_string()); }
        else { print(MES::_log, "<GPU_BWD_GPU> [3/3] grad_bias 完成"); }
    }

    print(MES::_log, "<GPU_BWD_GPU> === conv2d_backward_gpu 结束 ===");

    // Task 10 批处理：下载结果是 CPU 读回，须先在批次边界同步，否则读到过期值
    flush_batch_if_active();

    // 下载结果到 host_data
    print(MES::_log, "<GPU_BWD_GPU> 下载 grad_in_buf (size={})", grad_in_buf.host_data.size());
    device_mgr_->download_from_gpu(grad_in_buf);
    print(MES::_log, "<GPU_BWD_GPU> 下载 grad_w_buf (size={})", grad_w_buf.host_data.size());
    device_mgr_->download_from_gpu(grad_w_buf);
    print(MES::_log, "<GPU_BWD_GPU> 下载 grad_b_buf (size={})", grad_b_buf.host_data.size());
    device_mgr_->download_from_gpu(grad_b_buf);

    // GPU/CPU对拍调试
    if (is_gpu_cpu_debug_enabled()) {
        device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(in_ref));
        device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(w_ref));
        device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(g_ref));
        // GPU结果
        std::vector<float> gpu_grad_in = grad_in_buf.host_data;
        std::vector<float> gpu_grad_w = grad_w_buf.host_data;
        std::vector<float> gpu_grad_b = grad_b_buf.host_data;
        // CPU参考
        std::vector<float> cpu_grad_in(grad_in_buf.host_data.size(), 0.0f);
        std::vector<float> cpu_grad_w(grad_w_buf.host_data.size(), 0.0f);
        std::vector<float> cpu_grad_b(grad_b_buf.host_data.size(), 0.0f);
        cpu_reference::conv2d_backward(
            in_ref.host_data.data(), w_ref.host_data.data(), g_ref.host_data.data(),
            cpu_grad_in.data(), cpu_grad_w.data(), cpu_grad_b.data(),
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width);
        auto compare = [](const std::vector<float>& a, const std::vector<float>& b, const char* name) {
            float max_diff = 0.0f, sum_diff = 0.0f;
            size_t n = std::min(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) {
                float d = std::abs(a[i] - b[i]);
                max_diff = std::max(max_diff, d);
                sum_diff += d;
            }
            print(MES::_inf, "<GPU_BWD_Conv2d_{}> max_diff={:.6f} mean_diff={:.6f}",
                  name, max_diff, sum_diff / std::max(1.0f, static_cast<float>(n)));
        };
        compare(gpu_grad_in, cpu_grad_in, "grad_input");
        compare(gpu_grad_w, cpu_grad_w, "grad_weights");
        compare(gpu_grad_b, cpu_grad_b, "grad_bias");
    }

    stats_.total_dispatches += 3;

    conv2d_backward_gpu_result gpu_result;
    gpu_result.grad_input = std::move(grad_in_buf);
    gpu_result.grad_weights = std::move(grad_w_buf);
    gpu_result.grad_bias = std::move(grad_b_buf);
    return ::AI::network::result<conv2d_backward_gpu_result>::success(std::move(gpu_result));
}

inline result<gpu_tensor> gpu_backward_dispatcher::dispatch_maxpool_backward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& grad_output,
    int channels, int height, int width,
    int pool_size, int stride, int out_height, int out_width) {

    size_t input_size = static_cast<size_t>(channels) * height * width;
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(input_size);
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);
    gpu_tensor& g_mut = const_cast<gpu_tensor&>(grad_output);
    auto ok = execute_shader(shaders::get_pool_backward_shader(true, backend_type_), "maxpool_backward",
        {static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
         static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
         static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
         static_cast<uint32_t>(out_width),
         static_cast<uint32_t>(out_height * out_width), 0u, 0u, 0u, 0u},
        bindings, {&in_mut, &g_mut, &grad_in_buf},
        rhi::compute_dispatch_dims::from_global(
            static_cast<uint32_t>(out_width), 16,
            static_cast<uint32_t>(out_height), 16,
            static_cast<uint32_t>(channels), 1), 16, 16);

    if (!ok.ok()) { print(MES::_war, "<GPU_BWD_GPU> maxpool_backward失败: {}", ok.error_string()); }
    stats_.total_dispatches++;

    // GPU/CPU对拍调试
    if (is_gpu_cpu_debug_enabled()) {
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(g_mut);
        device_mgr_->download_from_gpu(grad_in_buf);
        // 保存GPU结果到独立buffer
        std::vector<float> gpu_result = grad_in_buf.host_data;
        // CPU参考计算到grad_in_buf.host_data（覆盖）
        cpu_reference::maxpool_backward(
            in_mut.host_data.data(), g_mut.host_data.data(), grad_in_buf.host_data.data(),
            channels, height, width, pool_size, stride, out_height, out_width);
        // 比较
        float max_diff = 0.0f, sum_diff = 0.0f;
        for (size_t i = 0; i < gpu_result.size(); ++i) {
            float d = std::abs(gpu_result[i] - grad_in_buf.host_data[i]);
            max_diff = std::max(max_diff, d);
            sum_diff += d;
        }
        print(MES::_inf, "<GPU_BWD_MaxPool> max_diff={:.6f} mean_diff={:.6f}",
              max_diff, sum_diff / std::max(1.0f, static_cast<float>(gpu_result.size())));
    }

    if (is_gpu_cpu_debug_enabled()) {
        device_mgr_->download_from_gpu(grad_in_buf);
        float m=0; for(auto&v:grad_in_buf.host_data) m=std::max(m,std::abs(v));
        print(MES::_inf,"<ACT-OUT> grad_act_max=%.6f elem=%zu", m, grad_in_buf.host_data.size());
    }

    return result<gpu_tensor>::success(std::move(grad_in_buf));
}

inline result<gpu_tensor> gpu_backward_dispatcher::dispatch_activation_backward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& grad_output,
    int element_count, int act_type, float alpha) {

    // 安全：buffer 无效时从 host_data 重传
    gpu_tensor input_local, grad_out_local;
    auto upload_if_needed = [&](const gpu_tensor& t, gpu_tensor& local) -> const gpu_tensor& {
        if (t.buffer && t.buffer != 0) return t;
        local = device_mgr_->create_buffer(t.host_data.size());
        local.host_data = t.host_data;
        device_mgr_->upload_to_gpu(local);
        return local;
    };
    const gpu_tensor& in_ref = upload_if_needed(input, input_local);
    const gpu_tensor& g_ref = upload_if_needed(grad_output, grad_out_local);

    // Activation backward 输入诊断
    if (is_gpu_cpu_debug_enabled()) {
        gpu_tensor in_dl = in_ref, g_dl = g_ref;
        if (in_ref.buffer) device_mgr_->download_from_gpu(in_dl);
        if (g_ref.buffer) device_mgr_->download_from_gpu(g_dl);
        float a = 0.0f, g = 0.0f;
        for (auto& v : in_dl.host_data) { float ab = std::abs(v); if (ab > a) a = ab; }
        for (auto& v : g_dl.host_data) { float ab = std::abs(v); if (ab > g) g = ab; }
        print(MES::_inf, "<ACT-INPUT> act_out_max={:.6f} grad_out_max={:.6f} elem={} act_type={}",
              a, g, element_count, act_type);
    }

    size_t elem = static_cast<size_t>(element_count);
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(elem);
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    uint32_t alpha_bits = 0;
    memcpy(&alpha_bits, &alpha, sizeof(float));

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(in_ref);
    gpu_tensor& g_mut = const_cast<gpu_tensor&>(g_ref);
    print(MES::_log, "<GPU_ActBWD> dispatch 开始, elem={} act_type={} in_buf={} g_buf={}",
          element_count, act_type,
          in_mut.buffer?(void*)in_mut.buffer.get():nullptr,
          g_mut.buffer?(void*)g_mut.buffer.get():nullptr);

    // 统一分块器：元素维按 16M 切分（大梯度防 TDR），shader 以 offset 定位全局索引
    auto tiles = plan_tiles(static_cast<uint64_t>(element_count), MAX_ELEMENTS_PER_TILE);
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_ActBWD> tiling: {} tiles", tiles.size());
    }
    for (const auto& t : tiles) {
        auto ok = execute_shader(shaders::get_activation_backward_shader(backend_type_), "activation_backward",
            {t.count, static_cast<uint32_t>(act_type), alpha_bits, t.offset},
            bindings, {&in_mut, &g_mut, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(t.count, 256, 1, 1, 1, 1), 256);

        if (!ok.ok()) { print(MES::_err, "<GPU_ActBWD> activation_backward tile@{}/{} 失败: {}", t.offset, t.count, ok.error_string()); }
    }
    print(MES::_log, "<GPU_ActBWD> dispatch 完成");
    stats_.total_tiles += tiles.size();
    stats_.total_dispatches += tiles.size();

    // GPU/CPU对拍调试
    if (is_gpu_cpu_debug_enabled()) {
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(g_mut);
        device_mgr_->download_from_gpu(grad_in_buf);
        std::vector<float> gpu_result = grad_in_buf.host_data;
        cpu_reference::activation_backward(
            in_mut.host_data.data(), g_mut.host_data.data(), grad_in_buf.host_data.data(),
            element_count, act_type, alpha);
        float max_diff = 0.0f, sum_diff = 0.0f;
        for (size_t i = 0; i < gpu_result.size(); ++i) {
            float d = std::abs(gpu_result[i] - grad_in_buf.host_data[i]);
            max_diff = std::max(max_diff, d);
            sum_diff += d;
        }
        print(MES::_inf, "<GPU_BWD_Activation> max_diff={:.6f} mean_diff={:.6f}",
              max_diff, sum_diff / std::max(1.0f, static_cast<float>(gpu_result.size())));
    }

    if (is_gpu_cpu_debug_enabled()){
        device_mgr_->download_from_gpu(grad_in_buf);
        float m=0; for(auto&v:grad_in_buf.host_data) m=std::max(m,std::abs(v));
        print(MES::_inf,"<ACT-OUT> grad_act_max={} elem={}", m, grad_in_buf.host_data.size());
    }

    // Task 10：Activation 反向 shader 已录制进批，须先在批次边界同步，否则下游/下载读到未执行结果(=0)
    // 对齐 dispatch_conv2d_backward_gpu 的 flush_batch_if_active 同款语义
    flush_batch_if_active();

    return result<gpu_tensor>::success(std::move(grad_in_buf));
}

// ==================== GPU 常驻版 BatchNorm backward ====================
inline result<gpu_tensor> gpu_backward_dispatcher::dispatch_bn_backward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& grad_output,
    const gpu_tensor& gamma,
    const gpu_tensor& mean,
    const gpu_tensor& var,
    int batch, int channels, int spatial_size,
    float epsilon,
    gpu_tensor* out_grad_gamma,
    gpu_tensor* out_grad_beta) {

    int element_count = batch * channels * spatial_size;

    // 安全：buffer 无效时从 host_data 重传
    gpu_tensor input_local, grad_out_local, gamma_local, mean_local, var_local;
    auto upload_if_needed = [&](const gpu_tensor& t, gpu_tensor& local) -> const gpu_tensor& {
        if (t.buffer && t.buffer != 0) return t;
        local = device_mgr_->create_buffer(t.host_data.size());
        local.host_data = t.host_data;
        device_mgr_->upload_to_gpu(local);
        return local;
    };
    const gpu_tensor& in_ref = upload_if_needed(input, input_local);
    const gpu_tensor& g_ref = upload_if_needed(grad_output, grad_out_local);
    const gpu_tensor& gamma_ref = upload_if_needed(gamma, gamma_local);
    const gpu_tensor& mean_ref = upload_if_needed(mean, mean_local);
    const gpu_tensor& var_ref = upload_if_needed(var, var_local);

    // 输出 buffer
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(element_count);
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }

    gpu_tensor grad_gamma_buf = device_mgr_->create_buffer(channels);
    std::fill(grad_gamma_buf.host_data.begin(), grad_gamma_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_gamma_buf); !r.ok()) return result<gpu_tensor>::failure(r.error());

    gpu_tensor grad_beta_buf = device_mgr_->create_buffer(channels);
    std::fill(grad_beta_buf.host_data.begin(), grad_beta_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_beta_buf); !r.ok()) return result<gpu_tensor>::failure(r.error());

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

    uint32_t epsilon_bits;
    std::memcpy(&epsilon_bits, &epsilon, sizeof(float));

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(in_ref);
    gpu_tensor& g_mut = const_cast<gpu_tensor&>(g_ref);
    gpu_tensor& gamma_mut = const_cast<gpu_tensor&>(gamma_ref);
    gpu_tensor& mean_mut = const_cast<gpu_tensor&>(mean_ref);
    gpu_tensor& var_mut = const_cast<gpu_tensor&>(var_ref);

    print(MES::_log, "<GPU_BNBWD> dispatch 开始, elem={} channels={} in_buf={} g_buf={}",
          element_count, channels,
          in_mut.buffer?(void*)in_mut.buffer.get():nullptr,
          g_mut.buffer?(void*)g_mut.buffer.get():nullptr);

    // 统一分块器：特征维按 16M 元素切分（每特征 batch*spatial 元素，防大 batch TDR）
    uint64_t per_feature = std::max<uint64_t>(
        1ull, static_cast<uint64_t>(element_count) / std::max(1, channels));
    uint32_t max_feat_per_tile = std::max(1u,
        static_cast<uint32_t>(MAX_ELEMENTS_PER_TILE) /
        static_cast<uint32_t>(std::min<uint64_t>(per_feature, MAX_ELEMENTS_PER_TILE)));
    auto tiles = plan_tiles(static_cast<uint64_t>(channels), max_feat_per_tile);
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_BNBWD> tiling: {} tiles", tiles.size());
    }
    for (const auto& t : tiles) {
        auto ok = execute_shader(shaders::get_norm_backward_shader(true, backend_type_), "batchnorm_backward",
            {t.count, static_cast<uint32_t>(element_count), epsilon_bits,
             static_cast<uint32_t>(spatial_size),
             static_cast<uint32_t>(channels), t.offset},
            bindings,
            {&in_mut, &g_mut, &gamma_mut, &mean_mut, &var_mut,
             &grad_in_buf, &grad_gamma_buf, &grad_beta_buf},
            rhi::compute_dispatch_dims::from_global(t.count, 256),
            256);

        if (!ok.ok()) {
            print(MES::_err, "<GPU_BNBWD> bn_backward tile@{}/{} 失败: {}", t.offset, t.count, ok.error_string());
            stats_.cpu_fallbacks++;
            return result<gpu_tensor>::failure(network_error::gpu_error);
        }
    }


    print(MES::_log, "<GPU_BNBWD> dispatch 完成");
    stats_.total_tiles += tiles.size();
    stats_.total_dispatches += tiles.size();

    // GPU/CPU对拍调试
    if (is_gpu_cpu_debug_enabled()) {
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(g_mut);
        device_mgr_->download_from_gpu(gamma_mut);
        device_mgr_->download_from_gpu(mean_mut);
        device_mgr_->download_from_gpu(var_mut);
        device_mgr_->download_from_gpu(grad_in_buf);
        device_mgr_->download_from_gpu(grad_gamma_buf);
        device_mgr_->download_from_gpu(grad_beta_buf);
        // BN backward 输入诊断
        if (is_gpu_cpu_debug_enabled()){
            float in_max = 0.0f, g_max = 0.0f;
            for (float v : in_mut.host_data) { float a = std::abs(v); if (a > in_max) in_max = a; }
            for (float v : g_mut.host_data) { float a = std::abs(v); if (a > g_max) g_max = a; }
            print(MES::_inf, "<GPU_BNBWD> inputs: gemm_pre_bn max={:.6f} (size={}) grad_act max={:.6f} (size={})",
                  in_max, in_mut.host_data.size(), g_max, g_mut.host_data.size());
        }
        std::vector<float> gpu_grad_in = grad_in_buf.host_data;
        std::vector<float> gpu_grad_gamma = grad_gamma_buf.host_data;
        std::vector<float> gpu_grad_beta = grad_beta_buf.host_data;
        std::vector<float> cpu_grad_in(element_count, 0.0f);
        std::vector<float> cpu_grad_gamma(channels, 0.0f);
        std::vector<float> cpu_grad_beta(channels, 0.0f);
        cpu_reference::batchnorm_backward(
            in_mut.host_data.data(), g_mut.host_data.data(), gamma_mut.host_data.data(),
            mean_mut.host_data.data(), var_mut.host_data.data(),
            cpu_grad_in.data(), cpu_grad_gamma.data(), cpu_grad_beta.data(),
            channels, element_count, epsilon);
        auto compare = [](const std::vector<float>& a, const std::vector<float>& b, const char* name) {
            float max_diff = 0.0f, sum_diff = 0.0f;
            size_t n = std::min(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) {
                float d = std::abs(a[i] - b[i]);
                max_diff = std::max(max_diff, d);
                sum_diff += d;
            }
            print(MES::_inf, "<GPU_BWD_BN_{}> max_diff={:.6f} mean_diff={:.6f}",
                  name, max_diff, sum_diff / std::max(1.0f, static_cast<float>(n)));
        };
        compare(gpu_grad_in, cpu_grad_in, "grad_input");
        compare(gpu_grad_gamma, cpu_grad_gamma, "grad_gamma");
        compare(gpu_grad_beta, cpu_grad_beta, "grad_beta");
    }

    // 返回到调用方：仅当调用方通过 out_grad_gamma/out_grad_beta 请求时才移出，
    // 否则保持原行为（γ/β buffer 随之析构，不额外下载）。
    if (out_grad_gamma) *out_grad_gamma = std::move(grad_gamma_buf);
    if (out_grad_beta)  *out_grad_beta  = std::move(grad_beta_buf);

    // Task 10：BN 反向 shader 已录制进批，须先在批次边界同步，否则下游/下载读到未执行结果(=0)
    // 对齐 dispatch_conv2d_backward_gpu 的 flush_batch_if_active（conv_layer.cpp/旧路径同款语义）
    flush_batch_if_active();

    return result<gpu_tensor>::success(std::move(grad_in_buf));
}

// ==================== 分解式 conv backward ====================
inline result<gpu_backward_dispatcher::decomposed_conv_backward_gpu_result>
gpu_backward_dispatcher::dispatch_conv_backward_decomposed_gpu(
    const gpu_tensor& conv_input,
    const gpu_tensor& bn_input,
    const gpu_tensor& act_output,
    const gpu_tensor& weights,
    const gpu_tensor& grad_output,
    const gpu_tensor& gamma,
    const gpu_tensor& mean,
    const gpu_tensor& var,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    int act_type, float bn_epsilon) {

    print(MES::_log, "<DECOMPOSED_BWD> === 开始 decomposed backward === IC={} OC={} H={} W={} K={} S={} P={} OH={} OW={} B={} act={}",
          in_channels, out_channels, height, width, kernel_size, stride, padding, out_height, out_width, batch, act_type);

    // 链：y = Act(BN(Conv(x)))
    // 1. Activation backward: grad_output → grad_bn_output（需要 activation 后输出 = act_output）
    print(MES::_log, "<DECOMPOSED_BWD> [1/3] Activation backward 开始, act_type={}", act_type);
    auto grad_act = dispatch_activation_backward_gpu(
        act_output, grad_output, batch * out_channels * height * width, act_type);
    if (!grad_act.ok()) {
        print(MES::_err, "<DECOMPOSED_BWD> [1/3] Activation backward 失败!");
        return result<decomposed_conv_backward_gpu_result>::failure(grad_act.error());
    }
    print(MES::_log, "<DECOMPOSED_BWD> [1/3] Activation backward 完成, grad_act buffer={} host_size={}",
          grad_act.value().buffer ? (void*)grad_act.value().buffer.get() : nullptr, grad_act.value().host_data.size());

    // 2. BN backward: grad_act → grad_bn_input（需要 BN 输入 = bn_input + batch stats）
    //    通过 out 参数取回 γ/β 梯度（decomposed 链透传到调用方，C2F 层据此更新 BN 参数）
    print(MES::_log, "<DECOMPOSED_BWD> [2/3] BN backward 开始, bn_input buffer={} host_size={}",
          bn_input.buffer ? (void*)bn_input.buffer.get() : nullptr, bn_input.host_data.size());
    AI::network::gpu::gpu_tensor gamma_grad_buf, beta_grad_buf;
    auto grad_bn = dispatch_bn_backward_gpu(
        bn_input, grad_act.value(), gamma, mean, var,
        batch, out_channels, height * width, bn_epsilon,
        &gamma_grad_buf, &beta_grad_buf);
    if (!grad_bn.ok()) {
        print(MES::_err, "<DECOMPOSED_BWD> [2/3] BN backward 失败!");
        return result<decomposed_conv_backward_gpu_result>::failure(grad_bn.error());
    }
    print(MES::_log, "<DECOMPOSED_BWD> [2/3] BN backward 完成, grad_bn buffer={} host_size={}",
          grad_bn.value().buffer ? (void*)grad_bn.value().buffer.get() : nullptr, grad_bn.value().host_data.size());

    // 3. Conv backward (纯 GEMM): grad_bn → grad_input + grad_weights + grad_bias
    print(MES::_log, "<DECOMPOSED_BWD> [3/3] Conv backward 开始, input buffer={} weights buffer={} grad_bn buffer={}",
          conv_input.buffer ? (void*)conv_input.buffer.get() : nullptr,
          weights.buffer ? (void*)weights.buffer.get() : nullptr,
          grad_bn.value().buffer ? (void*)grad_bn.value().buffer.get() : nullptr);
    auto conv_r = dispatch_conv2d_backward_gpu(
        conv_input, weights, grad_bn.value(),
        batch, in_channels, out_channels,
        height, width, kernel_size, stride, padding,
        out_height, out_width);
    if (!conv_r.ok()) {
        print(MES::_err, "<DECOMPOSED_BWD> [3/3] Conv backward 失败!");
        return result<decomposed_conv_backward_gpu_result>::failure(conv_r.error());
    }
    print(MES::_log, "<DECOMPOSED_BWD> [3/3] Conv backward 完成");
    print(MES::_log, "<DECOMPOSED_BWD> === decomposed backward 结束 ===");

    decomposed_conv_backward_gpu_result result;
    result.grad_input = std::move(conv_r.value().grad_input);
    result.grad_weights = std::move(conv_r.value().grad_weights);
    result.grad_bias = std::move(conv_r.value().grad_bias);
    result.grad_gamma = std::move(gamma_grad_buf);
    result.grad_beta = std::move(beta_grad_buf);
    return AI::network::result<decomposed_conv_backward_gpu_result>::success(std::move(result));
}

// ==================== upload tensor ====================
inline result<gpu_tensor> gpu_backward_dispatcher::upload_tensor(const std::vector<float>& data) {
    gpu_tensor buf = device_mgr_->create_buffer(data.size());
    buf.host_data.assign(data.begin(), data.end());
    if (auto r = device_mgr_->upload_to_gpu(buf); !r.ok()) {
        return result<gpu_tensor>::failure(r.error());
    }
    return result<gpu_tensor>::success(std::move(buf));
}

// ==================== BatchNorm Backward GPU版本 ====================
// 从GPU buffer读取normalized/std_dev，避免下载开销
inline result<void> gpu_backward_dispatcher::dispatch_batchnorm_backward_gpu(
    const gpu_tensor& input_gpu,
    const gpu_tensor& grad_output_gpu,
    const gpu_tensor& gamma_gpu,
    const gpu_tensor& normalized_gpu,
    const gpu_tensor& std_dev_gpu,
    gpu_tensor& grad_input_gpu,
    gpu_tensor& grad_gamma_gpu,
    gpu_tensor& grad_beta_gpu,
    int num_features, int element_count) {

    auto start = std::chrono::high_resolution_clock::now();

    // 从std_dev计算variance: var = std_dev^2 - epsilon
    // 注意：shader需要variance，但我们存储的是std_dev
    // 我们需要在GPU上计算variance，或者修改shader接受std_dev
    // 为简化，这里先下载std_dev，计算variance，再上传
    std::vector<float> std_dev_cpu;
    if (auto r = device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(std_dev_gpu)); !r.ok()) {
        return result<void>::failure(r.error());
    }
    std_dev_cpu = std_dev_gpu.host_data;
    
    float epsilon = 1e-5f;
    std::vector<float> variance_cpu(num_features);
    for (int i = 0; i < num_features; ++i) {
        float sd = std_dev_cpu[i];
        variance_cpu[i] = sd * sd - epsilon;
    }
    
    auto variance_buf = create_and_upload(variance_cpu);
    if (!variance_buf.ok()) return result<void>::failure(variance_buf.error());

    // 使用现有的dispatch_batchnorm_backward，但传入GPU buffer
    // 注意：这里需要将GPU buffer转换为CPU vector，或者创建新的shader版本
    // 为简化，先下载所有数据到CPU
    std::vector<float> input_cpu, grad_out_cpu, gamma_cpu;
    if (auto r = device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(input_gpu)); !r.ok()) return result<void>::failure(r.error());
    input_cpu = input_gpu.host_data;
    if (auto r = device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(grad_output_gpu)); !r.ok()) return result<void>::failure(r.error());
    grad_out_cpu = grad_output_gpu.host_data;
    if (auto r = device_mgr_->download_from_gpu(const_cast<gpu_tensor&>(gamma_gpu)); !r.ok()) return result<void>::failure(r.error());
    gamma_cpu = gamma_gpu.host_data;
    
    std::vector<float> grad_input_cpu, grad_gamma_cpu, grad_beta_cpu;
    auto r = dispatch_batchnorm_backward(input_cpu, grad_out_cpu, gamma_cpu,
        std_dev_cpu, variance_cpu, grad_input_cpu, grad_gamma_cpu, grad_beta_cpu,
        num_features, element_count);
    if (!r.ok()) return r;
    
    // 上传结果到GPU
    grad_input_gpu = device_mgr_->create_buffer(grad_input_cpu.size());
    grad_input_gpu.host_data = grad_input_cpu;
    if (auto r = device_mgr_->upload_to_gpu(grad_input_gpu); !r.ok()) return result<void>::failure(r.error());
    
    grad_gamma_gpu = device_mgr_->create_buffer(grad_gamma_cpu.size());
    grad_gamma_gpu.host_data = grad_gamma_cpu;
    if (auto r = device_mgr_->upload_to_gpu(grad_gamma_gpu); !r.ok()) return result<void>::failure(r.error());
    
    grad_beta_gpu = device_mgr_->create_buffer(grad_beta_cpu.size());
    grad_beta_gpu.host_data = grad_beta_cpu;
    if (auto r = device_mgr_->upload_to_gpu(grad_beta_gpu); !r.ok()) return result<void>::failure(r.error());

    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches++;

    return result<void>::success();
}

} // namespace gpu
} // namespace network
} // namespace AI
