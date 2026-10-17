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
#include "tiling_dispatcher.h"
#include "shaders/shader_registry.h"
#include "cpu_reference.h"
#include "../core/error.h"
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/buffer_pool.h"
#include "../../../rhi/device.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <tuple>
#include <unordered_map>
#include <cmath>
#include <numeric>

namespace AI {
namespace network {
namespace gpu {

// ═══════════════════════════════════════════════════════════════════════════
// GPU/CPU对拍日志辅助（Forward）
// ═══════════════════════════════════════════════════════════════════════════
inline void log_gpu_cpu_diff_fwd(const char* layer_name,
                                  const std::vector<float>& gpu_out,
                                  const std::vector<float>& cpu_out) {
    if (gpu_out.size() != cpu_out.size()) {
        print(MES::_war, "<GPU_Fwd_{}> 对拍失败: GPU大小({}) != CPU大小({})",
              layer_name, gpu_out.size(), cpu_out.size());
        return;
    }
    if (gpu_out.empty()) {
        print(MES::_inf, "<GPU_Fwd_{}> 对拍: 输出为空，跳过", layer_name);
        return;
    }
    float max_diff = 0.0f;
    float sum_diff = 0.0f;
    for (size_t i = 0; i < gpu_out.size(); ++i) {
        float diff = std::abs(gpu_out[i] - cpu_out[i]);
        max_diff = std::max(max_diff, diff);
        sum_diff += diff;
    }
    float mean_diff = sum_diff / static_cast<float>(gpu_out.size());
    print(MES::_inf, "<GPU_Fwd_{}> max_diff={:.6f}", layer_name, max_diff);
    print(MES::_inf, "<GPU_Fwd_{}> mean_diff={:.6f}", layer_name, mean_diff);
}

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

    // ── Task 7 真 GEMM + 大图保护：直卷 / im2col+分块GEMM / 自动路由 ──

    // 直卷路径：每输出像素直接卷积（沿用 conv2d_forward_gl.h 单 dispatch）。
    // 特征图 ≤64² 或 K=1&&S=1&&P=0 时使用，避免 im2col 展开 + GEMM 两阶段开销
    result<gpu_tensor> dispatch_conv2d_forward_direct(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    );

    // 真 GEMM 路径：im2col 展开（Stage A）+ 共享内存分块 GEMM（Stage B，BM=BN=BK=8）。
    // 内部按 plan_tiles 循环 dispatch：col buffer 显存放大 K² 倍，空间维按 max_per_tile
    // 切分（batch 维保留整块，plane = OH*OW），单次 dispatch 受 16M 元素保护防 TDR。
    // 输出按 NCHW 布局与 CPU/直卷路径完全一致
    result<gpu_tensor> dispatch_conv2d_forward_tiled_gemm(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        uint32_t max_per_tile = 16u * 1024u * 1024u
    );

    // 自动路由：特征图 ≤64² 或 1x1 直卷（K=1&&S=1&&P=0）→ direct；
    // 否则 → tiled_gemm（大图保护）
    result<gpu_tensor> dispatch_conv2d_forward_auto(
        const gpu_tensor& input,
        const gpu_tensor& weight,
        const gpu_tensor& bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        uint32_t max_per_tile = 16u * 1024u * 1024u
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

    // ===== Task 10 命令批处理 =====
    // 训练链分批：forward 全部算子录制成一批，批尾一次同步（glFinish），
    // 消除每算子一次 CPU 阻塞同步。批内算子间依赖由 uav_barrier 解决。
    // 批内若需 CPU 读回（download_tensor/update_tensor），会自动在批次边界
    // 临时同步（flush），保证读回数据正确。

    // 开始批次录制（forward 链入口）
    void begin_batch() { if (dispatcher_) dispatcher_->begin_batch(); }
    // 结束批次：提交 + 批尾统一同步 + 缓冲池退役；随后统一执行批内延迟读回任务
    // （running stats 等读回点移到批尾，避免每个 conv 一次拆批同步）
    rhi::compute_result end_batch_submit() {
        rhi::compute_result r = dispatcher_ ? dispatcher_->end_batch_submit() : rhi::compute_result{};
        run_deferred_tasks();
        return r;
    }
    // 批内临时同步：提交并执行已录制命令后继续录制（读回点自动调用）
    void flush_batch_if_active() {
        if (dispatcher_) dispatcher_->flush_batch_if_active();
    }
    // 是否处于批次录制模式
    bool is_batching() const { return dispatcher_ && dispatcher_->is_batching(); }

    // 批内延迟任务：批次录制期间注册（如 BN running stats 更新），end_batch_submit
    // 后统一执行——此时批次已执行完毕，任务内 download/update 读到最新 GPU 数据
    void defer_task(std::function<void()> task) {
        deferred_tasks_.push_back(std::move(task));
    }
    // 执行并清空全部延迟任务（end_batch_submit 批尾自动调用）
    void run_deferred_tasks() {
        for (auto& t : deferred_tasks_) t();
        deferred_tasks_.clear();
    }
    // 延迟任务数（诊断用）
    size_t deferred_task_count() const { return deferred_tasks_.size(); }
    
private:
    bool ready_ = false;
    gpu_device_manager* device_mgr_ = nullptr;
    rhi::device* rhi_device_ = nullptr;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    gpu_backend_type backend_type_ = gpu_backend_type::none;
    stats stats_;

    // Task 10 批内延迟任务队列（running stats 等读回点统一移到批尾执行）
    std::vector<std::function<void()>> deferred_tasks_;

    // T3：tiled_gemm col_buf 按尺寸键缓存复用——批内同尺寸层共享同一 col buffer，
    // 避免每 dispatch 新建大 buffer（batch>1 时 col 显存放大 K² 倍，峰值线性放大）。
    // 缓存 buffer 由本成员持有引用（不进池），仅被批内已录制命令引用，批尾统一同步
    // （end_batch_submit）执行完成后即可安全复用下一轮；尺寸变化时重建并追加缓存。
    std::unordered_map<size_t, gpu_tensor> col_buf_cache_;
    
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

    // Task 10：与显存缓冲池退役联动——
    //   单算子/批尾提交完成 → advance_submit_seq；
    //   单算子同步后 → 全量退役；批尾同步后 → 退役本批（序号-1）
    // 共享同一缓冲池（forward/backward 共用），提交序号全局单调推进，
    // 退役规则对两端同时成立；批内缓冲（release_seq=当前序号）不可退役，
    // 由批尾 retire_batch 确认后放行复用
    if (auto pool = device_mgr.get_buffer_pool()) {
        dispatcher_->set_pool_linkage(
            [pool]() { pool->advance_submit_seq(); },
            [pool]() { pool->retire_until(pool->current_submit_seq()); },
            [pool]() -> size_t {
                // 批尾：本批释放的缓冲标记为「提交序号-1」（提交时已推进），
                // 确认该序号及以前的提交完成后方可复用；返回退役数（P2-1）
                uint64_t seq = pool->current_submit_seq();
                if (seq > 0) return pool->retire_until(seq - 1);
                return 0;
            },
            // T7 P1-1：池纪元入描述符缓存完整键——与 backward 共池时任一端物理
            // 驱逐后，另一端缓存条目因纪元不一致 miss 重建（悬垂地址假命中防线）
            [pool]() -> uint64_t { return pool->generation(); });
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
    
    std::string src = shaders::get_conv2d_forward_shader(backend_type_);
    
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
    // T2：输出 buffer 由 conv2d_forward shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    // from_global(全局线程数, local_size) 自动算 group_count = ceil(global/local)
    // 一次 dispatch 覆盖整个 batch（z 维 = batch*OC，shader 内 b=z/OC, oc=z%OC）
    auto ok = execute_shader(shaders::get_conv2d_forward_shader(backend_type_), "conv2d_forward",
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
    // Task 10 批处理：批内读回必须强制在批次边界执行（临时同步），
    // 否则读回数据为录制而未执行时的过期值
    flush_batch_if_active();
    // const_cast：download_from_gpu 通过 non-const 引用修改 host_data
    gpu_tensor& mutable_buf = const_cast<gpu_tensor&>(gpu_data);
    if (auto r = device_mgr_->download_from_gpu(mutable_buf); !r.ok()) return r;
    cpu_data = mutable_buf.host_data;
    return result<void>::success();
}

inline result<void> gpu_forward_dispatcher::update_tensor(
    gpu_tensor& tensor, const std::vector<float>& data) {
    // Task 10 批处理：批内原地刷新 GPU buffer 会改变已录制未执行算子
    // 将读取的数据（旧模型语义在 dispatch 执行后才更新），须先在批次边界同步
    flush_batch_if_active();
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

    // 大图保护：自动路由（小特征图/1x1 直卷，大图走 im2col+分块 GEMM）
    return dispatch_conv2d_forward_auto(
        input, weight, bias,
        batch, in_channels, out_channels,
        height, width, kernel_size, stride, padding,
        out_height, out_width);
}

// ── 直卷路径：每输出像素直接卷积（conv2d_forward_gl.h 单 dispatch）──
// 特征图 ≤64² 或 K=1&&S=1&&P=0 时使用，避免 im2col 展开 + GEMM 两阶段开销
inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_conv2d_forward_direct(
    const gpu_tensor& input,
    const gpu_tensor& weight,
    const gpu_tensor& bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {
    
    // 分配输出 GPU buffer
    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    // T2：输出 buffer 由 conv2d_forward shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    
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
    
    auto ok = execute_shader(shaders::get_conv2d_forward_shader(backend_type_), "conv2d_forward",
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
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward_direct失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    // GPU/CPU对拍调试：复用cpu_reference已验证的Conv2d参考实现
    if (is_gpu_cpu_debug_enabled()) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(w_mut);
        device_mgr_->download_from_gpu(b_mut);

        size_t out_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
        std::vector<float> cpu_out(out_size);
        cpu_reference::conv2d_forward(
            in_mut.host_data.data(), w_mut.host_data.data(),
            b_mut.element_count > 0 ? b_mut.host_data.data() : nullptr,
            cpu_out.data(),
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width);
        log_gpu_cpu_diff_fwd("Conv2d_Direct", gpu_out, cpu_out);
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

// ── 真 GEMM 路径：im2col 展开 + 共享内存分块 GEMM（Task 7）──
// Stage A：输入 → col[R, S_total]（R=IC*K*K，S_total=N*OH*OW）
// Stage B：C[M=OC, S_total] = W[M,R] × col[R, S_total]，BM=BN=BK=8
// 大图保护：col buffer 显存放大 K² 倍，空间维按 plan_tiles(max_per_tile,
// plane=OH*OW) 切分，batch 维保留整块；Stage A/B 均按块循环 dispatch
inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_conv2d_forward_tiled_gemm(
    const gpu_tensor& input,
    const gpu_tensor& weight,
    const gpu_tensor& bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    uint32_t max_per_tile) {

    const int K = kernel_size;
    const int col_rows = in_channels * K * K;                     // R（展开行）
    const int64_t spatial = static_cast<int64_t>(out_height) * out_width;
    const int64_t s_total = static_cast<int64_t>(batch) * spatial;  // N（空间列）
    const int plane = out_height * out_width;                     // batch 保留整块的对齐单位

    // col buffer：[R, S_total]，im2col 显存放大 K² 倍
    // T3：col_buf 按尺寸键缓存复用——批内同尺寸层共享，避免每 dispatch 新建大 buffer；
    // 关键：每次 im2col 前必须清零 col buffer，防止不同层复用同一 buffer 时残留脏数据
    const int64_t col_elements = static_cast<int64_t>(col_rows) * s_total;
    const size_t col_key = static_cast<size_t>(col_elements);
    auto col_it = col_buf_cache_.find(col_key);
    if (col_it == col_buf_cache_.end()) {
        col_it = col_buf_cache_.emplace(col_key, device_mgr_->create_buffer(col_key)).first;
        col_it->second.host_data.clear();
    }
    gpu_tensor& col_buf = col_it->second;

    // 清零 col buffer（防止跨层复用时残留脏数据导致精度问题）
    {
        auto zero_ok = execute_shader(shaders::get_fill_zero_shader(backend_type_), "fill_zero",
            {static_cast<uint32_t>(col_elements)},
            {{0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}},
            {&col_buf},
            rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(col_elements), 256),
            256);
        if (!zero_ok.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> col buffer 清零失败: {}", zero_ok.error_string());
        }
    }

    size_t output_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
    // T2：输出 buffer 由 gemm_tiled Stage B 按 tiles 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

    gpu_tensor& w_mut = const_cast<gpu_tensor&>(weight);
    gpu_tensor& b_mut = const_cast<gpu_tensor&>(bias);
    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);

    // 统一分块器：按空间维切分，batch>1 时对齐到整张图（batch 维保留整块）；
    // batch=1 无跨图风险，纯连续切分使单张大图仍受 16M 保护
    auto tiles = plan_tiles(static_cast<uint64_t>(s_total), max_per_tile,
                            batch > 1 ? static_cast<uint32_t>(plane) : 1u);
    if (tiles.size() > 1) {
        print(MES::_log, "<GPU_Forward_Dispatcher> conv2d tiled_gemm 分块: {} tiles, "
              "R={} S_total={} max_per_tile={}", tiles.size(), col_rows, s_total, max_per_tile);
    }

    // Stage A：im2col 展开（每线程写一个 col 元素，无依赖可整块并行）
    std::vector<rhi::descriptor_binding> im2col_bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    for (const auto& t : tiles) {
        auto ok = execute_shader(shaders::get_conv2d_im2col_shader(backend_type_), "conv2d_im2col",
            {static_cast<uint32_t>(in_channels), static_cast<uint32_t>(K),
             static_cast<uint32_t>(height), static_cast<uint32_t>(width),
             static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
             static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
             static_cast<uint32_t>(plane), static_cast<uint32_t>(s_total),
             t.offset, t.count, static_cast<uint32_t>(col_rows)},
            im2col_bindings,
            {&in_mut, &col_buf},
            rhi::compute_dispatch_dims::from_global(t.count, 8, static_cast<uint32_t>(col_rows), 8),
            8, 8);
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_im2col tile@{}/{} 失败: {}",
                  t.offset, t.count, ok.error_string());
            stats_.cpu_fallbacks++;
            return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
        }
    }

    // Stage B：共享内存分块 GEMM（local 8x8，BM=BN=BK=8）
    std::vector<rhi::descriptor_binding> gemm_bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    const uint32_t has_bias = (bias.element_count > 0 || !bias.host_data.empty()) ? 1u : 0u;
    for (const auto& t : tiles) {
        auto ok = execute_shader(shaders::get_conv2d_gemm_tiled_shader(backend_type_), "conv2d_gemm_tiled",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(s_total),
             static_cast<uint32_t>(col_rows),
             t.offset, t.count, has_bias, static_cast<uint32_t>(plane)},
            gemm_bindings,
            {&w_mut, &col_buf, &b_mut, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_channels), 8, t.count, 8),
            8, 8);
        if (!ok.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_gemm_tiled tile@{}/{} 失败: {}",
                  t.offset, t.count, ok.error_string());
            stats_.cpu_fallbacks++;
            return result<gpu_tensor>::failure(network_error::gpu_unavailable, ok.error_string());
        }
    }

    // GPU/CPU对拍调试：复用cpu_reference已验证的Conv2d参考实现
    if (is_gpu_cpu_debug_enabled()) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(w_mut);
        device_mgr_->download_from_gpu(b_mut);

        size_t out_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
        std::vector<float> cpu_out(out_size);
        cpu_reference::conv2d_forward(
            in_mut.host_data.data(), w_mut.host_data.data(),
            b_mut.element_count > 0 ? b_mut.host_data.data() : nullptr,
            cpu_out.data(),
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width);
        log_gpu_cpu_diff_fwd("Conv2d_GEMM", gpu_out, cpu_out);
    }

    stats_.total_dispatches += static_cast<size_t>(tiles.size()) * 2;  // Stage A + B
    return result<gpu_tensor>::success(std::move(output_buf));
}

// ── 自动路由：小特征图/1x1 直卷，大图走 im2col+分块 GEMM（大图保护）──
inline result<gpu_tensor> gpu_forward_dispatcher::dispatch_conv2d_forward_auto(
    const gpu_tensor& input,
    const gpu_tensor& weight,
    const gpu_tensor& bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    uint32_t max_per_tile) {

    const int64_t spatial = static_cast<int64_t>(out_height) * out_width;
    const bool small_map = spatial <= 64 * 64;
    const bool is_1x1 = kernel_size == 1 && stride == 1 && padding == 0;

    if (small_map || is_1x1) {
        return dispatch_conv2d_forward_direct(
            input, weight, bias,
            batch, in_channels, out_channels,
            height, width, kernel_size, stride, padding,
            out_height, out_width);
    }
    return dispatch_conv2d_forward_tiled_gemm(
        input, weight, bias,
        batch, in_channels, out_channels,
        height, width, kernel_size, stride, padding,
        out_height, out_width, max_per_tile);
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
    // T2：输出 buffer 由 conv2d_forward_fused shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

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

    auto ok = execute_shader(shaders::get_conv2d_forward_fused_shader(backend_type_), "conv2d_forward_fused",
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

    // GPU/CPU对拍调试：复用cpu_reference已验证的Conv2d+BN+Activation融合参考实现
    if (is_gpu_cpu_debug_enabled()) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(w_mut);
        device_mgr_->download_from_gpu(b_mut);
        device_mgr_->download_from_gpu(g_mut);
        device_mgr_->download_from_gpu(bt_mut);
        device_mgr_->download_from_gpu(rm_mut);
        device_mgr_->download_from_gpu(rv_mut);

        size_t out_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
        std::vector<float> cpu_out(out_size);
        cpu_reference::conv2d_bn_activation_forward(
            in_mut.host_data.data(), w_mut.host_data.data(),
            b_mut.element_count > 0 ? b_mut.host_data.data() : nullptr,
            g_mut.host_data.data(), bt_mut.host_data.data(),
            rm_mut.host_data.data(), rv_mut.host_data.data(),
            cpu_out.data(),
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width,
            use_bn, act_type, epsilon);
        log_gpu_cpu_diff_fwd("Conv2d_Fused", gpu_out, cpu_out);
    }

    stats_.total_dispatches++;
    return result<gpu_tensor>::success(std::move(output_buf));
}

inline result<void> gpu_forward_dispatcher::dispatch_activation_gpu(
    gpu_tensor& tensor, int act_type) {
    
    // D4 瘦身：用 element_count 判断元素数（host_data 可能已被清空）
    size_t elem_count = tensor.element_count;
    if (elem_count == 0) {
        return result<void>::success();
    }
    
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    
    auto ok = execute_shader(shaders::get_activation_forward_shader(backend_type_), "activation_forward",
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
    // T2：输出 buffer 由 maxpool shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);

    auto ok = execute_shader(shaders::get_maxpool_forward_shader(backend_type_), "maxpool_forward",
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

    // GPU/CPU对拍调试：复用cpu_reference已验证的CPU回退路径
    if (is_gpu_cpu_debug_enabled()) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in_mut);

        size_t spatial_out = static_cast<size_t>(out_h) * out_w;
        std::vector<float> cpu_out(batch * channels * spatial_out);
        cpu_reference::maxpool_forward(
            in_mut.host_data.data(), cpu_out.data(),
            batch, channels, in_h, in_w,
            pool_size, stride, out_h, out_w, pad);
        log_gpu_cpu_diff_fwd("MaxPool", gpu_out, cpu_out);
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
    // T2：输出 buffer 由 concat shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in0_mut = const_cast<gpu_tensor&>(input0);
    gpu_tensor& in1_mut = const_cast<gpu_tensor&>(input1);

    auto ok = execute_shader(shaders::get_concat_forward_shader(backend_type_), "concat2_forward",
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

    // GPU/CPU对拍调试：复用cpu_reference已验证的CPU回退路径
    if (is_gpu_cpu_debug_enabled()) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in0_mut);
        device_mgr_->download_from_gpu(in1_mut);

        std::vector<float> cpu_out(batch * total_c * h * w);
        cpu_reference::concat2_forward(
            in0_mut.host_data.data(), c0,
            in1_mut.host_data.data(), c1,
            cpu_out.data(), h, w, batch);
        log_gpu_cpu_diff_fwd("Concat2", gpu_out, cpu_out);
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
    // T2：输出 buffer 由 elementwise_add shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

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
    // T2：输出 buffer 由 upsample shader 全覆盖写出，无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };

    gpu_tensor& in_mut = const_cast<gpu_tensor&>(input);

    auto ok = execute_shader(shaders::get_upsample_forward_shader(backend_type_), "upsample_forward",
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
    // T2：两个 buffer 均被融合 shader 全覆盖写出（推理单次/训练 pass1+pass2），无需全 0 预上传
    gpu_tensor output_buf = device_mgr_->create_buffer(output_size);
    gpu_tensor gemm_buf = device_mgr_->create_buffer(output_size);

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

    // ── batch tiling：z = batch*OC 直接 dispatch 大 batch+大图时超 TDR ──
    // 按 plan_tiles 分块，每块 OH*OW*z_count ≤ 16M 元素
    const uint32_t spatial_size = static_cast<uint32_t>(out_height) * static_cast<uint32_t>(out_width);
    const uint32_t total_z = static_cast<uint32_t>(batch) * static_cast<uint32_t>(out_channels);
    constexpr uint32_t MAX_ELEMENTS_PER_TILE = 16u * 1024u * 1024u;
    const uint32_t max_z_per_tile = std::max(1u, MAX_ELEMENTS_PER_TILE / spatial_size);
    auto z_tiles = plan_tiles(total_z, max_z_per_tile);
    if (z_tiles.size() > 1) {
        print(MES::_log, "<GPU_Forward_Dispatcher> conv2d_fused_dual_output batch tiling: {} tiles, "
              "total_z={} spatial={} max_z_per_tile={}",
              z_tiles.size(), total_z, spatial_size, max_z_per_tile);
    }

    // ── 2-pass 训练优化 ──
    // pass1: GEMM only → gemm_buf（跳过 BN+Act，batch stats 尚未计算）
    // pass2: BN + Activation + bn_output 融合 → final_buf + bn_output
    // 原4-pass → 2-pass：消除 pass1 的浪费 BN+Act + 合并 pass3/4

    // 分块 dispatch GEMM-only shader
    auto dispatch_gemm_only_tiled = [&](gpu_tensor& gemm_out) -> result<void> {
        for (const auto& t : z_tiles) {
            auto ok = execute_shader(shaders::get_conv2d_gemm_only_dual_output_shader(backend_type_), "conv2d_gemm_only_dual_output",
                {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
                 static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
                 static_cast<uint32_t>(padding), 0u, 0u, 0u,
                 static_cast<uint32_t>(batch),
                 t.offset, t.count},
                {bindings[0], bindings[1], bindings[2], bindings[3]},
                {&w_mut, &in_mut, &b_mut, &gemm_out},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(out_width), 16,
                    static_cast<uint32_t>(out_height), 16,
                    t.count, 1),
                16, 16);
            if (!ok.ok()) {
                return ok;
            }
        }
        stats_.total_dispatches += z_tiles.size();
        return result<void>::success();
    };

    // 分块 dispatch BN + Activation + bn_output 融合 shader
    auto dispatch_bn_act_fused_tiled = [&](gpu_tensor& gemm_in, gpu_tensor& out,
                                           gpu_tensor& bn_out,
                                           const gpu_tensor& mean, const gpu_tensor& var) -> result<void> {
        gpu_tensor& mean_mut = const_cast<gpu_tensor&>(mean);
        gpu_tensor& var_mut = const_cast<gpu_tensor&>(var);
        gpu_tensor& g_mut = const_cast<gpu_tensor&>(gamma);
        gpu_tensor& bt_mut = const_cast<gpu_tensor&>(beta);
        std::vector<rhi::descriptor_binding> bn_act_bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {6, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        for (const auto& t : z_tiles) {
            auto ok = execute_shader(shaders::get_conv2d_bn_act_fused_shader(backend_type_), "conv2d_bn_act_fused",
                {static_cast<uint32_t>(out_channels),
                 static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width),
                 static_cast<uint32_t>(use_bn ? 1 : 0),
                 static_cast<uint32_t>(act_type), eps_bits,
                 static_cast<uint32_t>(batch),
                 t.offset, t.count},
                bn_act_bindings,
                {&gemm_in, &g_mut, &bt_mut, &mean_mut, &var_mut, &out, &bn_out},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(out_width), 16,
                    static_cast<uint32_t>(out_height), 16,
                    t.count, 1),
                16, 16);
            if (!ok.ok()) {
                return ok;
            }
        }
        stats_.total_dispatches += z_tiles.size();
        return result<void>::success();
    };

    if (training_bn) {
        // ── 2-pass 训练路径 ──
        // pass1: GEMM only → gemm_buf
        auto ok1 = dispatch_gemm_only_tiled(gemm_buf);
        if (!ok1.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 2-pass GEMM失败: {}", ok1.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, ok1.error_string());
        }

        // batch stats（轻量级，1 thread/channel）
        int element_count = batch * out_channels * spatial_size;
        auto stats_r = dispatch_batch_stats_forward(
            gemm_buf, *bn_mean, *bn_var, *bn_std_dev, *bn_normalized,
            out_channels, element_count, spatial_size, batch, epsilon);
        if (!stats_r.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 2-pass batch_stats失败: {}", stats_r.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, stats_r.error_string());
        }

        // pass2: BN + Activation + bn_output 融合 → final_buf + bn_output
        // T2：final_buf 由 bn_act_fused shader 全覆盖写出，无需全 0 预上传
        gpu_tensor final_buf = device_mgr_->create_buffer(output_size);
        auto ok2 = dispatch_bn_act_fused_tiled(gemm_buf, final_buf, *bn_output, *bn_mean, *bn_var);
        if (!ok2.ok()) {
            print(MES::_war, "<GPU_Forward_Dispatcher> conv2d fused 2-pass BN+Act失败: {}", ok2.error_string());
            stats_.cpu_fallbacks++;
            return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, ok2.error_string());
        }

        return result<std::tuple<gpu_tensor, gpu_tensor>>::success(
            std::make_tuple(std::move(final_buf), std::move(gemm_buf)));
    }

    // ── 推理路径：保持原有 fused dual output（单次 dispatch，无需 batch stats）──
    auto dispatch_fused_tiled = [&](gpu_tensor& out, gpu_tensor& gemm_out,
                                    const gpu_tensor& mean, const gpu_tensor& var) -> result<void> {
        gpu_tensor& mean_mut = const_cast<gpu_tensor&>(mean);
        gpu_tensor& var_mut = const_cast<gpu_tensor&>(var);
        for (const auto& t : z_tiles) {
            auto ok = execute_shader(shaders::get_conv2d_forward_fused_dual_output_shader(backend_type_), "conv2d_forward_fused_dual_output",
                {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
                 static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(out_height),
                 static_cast<uint32_t>(out_width), static_cast<uint32_t>(height),
                 static_cast<uint32_t>(width), static_cast<uint32_t>(stride),
                 static_cast<uint32_t>(padding), static_cast<uint32_t>(use_bn ? 1 : 0),
                 static_cast<uint32_t>(act_type), eps_bits,
                 static_cast<uint32_t>(batch),
                 t.offset, t.count},
                bindings,
                {&w_mut, &in_mut, &b_mut, &out, &gemm_out, &g_mut, &bt_mut, &mean_mut, &var_mut},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(out_width), 16,
                    static_cast<uint32_t>(out_height), 16,
                    t.count, 1),
                16, 16);
            if (!ok.ok()) {
                return ok;
            }
        }
        stats_.total_dispatches += z_tiles.size();
        return result<void>::success();
    };

    // pass1: 融合 shader（归一化统计量先绑 running stats，产出 pre-BN GEMM 输出）
    auto ok = dispatch_fused_tiled(output_buf, gemm_buf, rm_mut, rv_mut);
    if (!ok.ok()) {
        print(MES::_war, "<GPU_Forward_Dispatcher> conv2d_forward_fused_dual_output_gpu失败: {}", ok.error_string());
        stats_.cpu_fallbacks++;
        return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(network_error::gpu_unavailable, ok.error_string());
    }

    // GPU/CPU对拍调试：仅推理路径（训练路径用GPU计算的batch stats，CPU参考不等价）
    if (is_gpu_cpu_debug_enabled() && !training_bn) {
        std::vector<float> gpu_out;
        download_tensor(output_buf, gpu_out);
        device_mgr_->download_from_gpu(in_mut);
        device_mgr_->download_from_gpu(w_mut);
        device_mgr_->download_from_gpu(b_mut);
        device_mgr_->download_from_gpu(g_mut);
        device_mgr_->download_from_gpu(bt_mut);
        device_mgr_->download_from_gpu(rm_mut);
        device_mgr_->download_from_gpu(rv_mut);

        size_t out_size = static_cast<size_t>(batch) * out_channels * out_height * out_width;
        std::vector<float> cpu_out(out_size);
        cpu_reference::conv2d_bn_activation_forward(
            in_mut.host_data.data(), w_mut.host_data.data(),
            b_mut.element_count > 0 ? b_mut.host_data.data() : nullptr,
            g_mut.host_data.data(), bt_mut.host_data.data(),
            rm_mut.host_data.data(), rv_mut.host_data.data(),
            cpu_out.data(),
            batch, in_channels, out_channels, height, width,
            kernel_size, stride, padding, out_height, out_width,
            use_bn, act_type, epsilon);
        log_gpu_cpu_diff_fwd("Conv2d_DualOutput", gpu_out, cpu_out);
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

    auto ok = execute_shader(shaders::get_batch_stats_forward_shader(backend_type_), "batch_stats_forward",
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

    auto ok = execute_shader(shaders::get_bn_output_shader(backend_type_), "bn_output",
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
