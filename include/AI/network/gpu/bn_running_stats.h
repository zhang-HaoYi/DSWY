// bn_running_stats.h - BN 训练语义共享助手（GL 加速链）
//
// 收敛 conv_layer.cpp（conv2d_layer::forward_gpu_resident）与
// yolov8_network.h（forward_gpu_sequential CONV 分支）两处重复逻辑：
//   1. BN 状态 GPU buffer 预分配（fused 训练路径 + backward 的 batch stats 产物）
//   2. running stats CPU 侧指数滑动更新 + GPU 缓存回传
// 此前两处实现逐字重复且回传机制不一致（yolov8 用 create_and_upload_cached
// 替换缓存、conv 用 update_tensor 原地刷新），已统一为 update_tensor 原地回传，
// 避免后续实现漂移。

#pragma once

#include "../layers/norm_layer.h"
#include "gpu_forward_dispatcher.h"
#include "../core/error.h"
#include "message/print.hpp"
#include <vector>

namespace AI {
namespace network {
namespace bn {

// ── BN 状态 GPU buffer 预分配 ──
// 确保 normalized/std_dev/mean/var/bn_output 五个 batch stats 产物 buffer 已分配
// （尺寸随 batch × 通道 × 空间变化，懒分配避免每轮重复 upload）
inline void ensure_bn_state_buffers(
    layers::batch_norm_layer& bn,
    int batch_size, int out_channels, int spatial_size,
    gpu::gpu_forward_dispatcher& dispatcher) {
    int element_count = batch_size * out_channels * spatial_size;
    // D4 瘦身：用 element_count 成员判断（host_data 可能被清空，不得再依赖其 size）
    if (bn.normalized_gpu.element_count != static_cast<size_t>(element_count)) {
        bn.normalized_gpu = dispatcher.upload_tensor(std::vector<float>(element_count, 0.0f)).value();
        bn.normalized_gpu.host_data.clear();
    }
    if (bn.std_dev_gpu.element_count != static_cast<size_t>(out_channels)) {
        bn.std_dev_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        bn.std_dev_gpu.host_data.clear();
    }
    if (bn.mean_gpu.element_count != static_cast<size_t>(out_channels)) {
        bn.mean_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        bn.mean_gpu.host_data.clear();
    }
    if (bn.var_gpu.element_count != static_cast<size_t>(out_channels)) {
        bn.var_gpu = dispatcher.upload_tensor(std::vector<float>(out_channels, 0.0f)).value();
        bn.var_gpu.host_data.clear();
    }
    if (bn.bn_output_gpu.element_count != static_cast<size_t>(element_count)) {
        bn.bn_output_gpu = dispatcher.upload_tensor(std::vector<float>(element_count, 0.0f)).value();
        bn.bn_output_gpu.host_data.clear();
    }
}

// ── running stats CPU 侧指数滑动更新 + GPU 缓存原地回传 ──
// 训练语义：下载 fused shader 写入的 batch mean/var → CPU 指数滑动更新
// （与 norm_layer.cpp:74-77 完全同时序）→ update_tensor 原地刷新 running 缓存 buffer
// （不重新分配，持有共享 buffer 的调用方副本同步可见）。
// 回传失败时 CPU 已前进而 GPU 缓存停留旧值，会静默复发 GPU/CPU 状态漂移，
// 因此失败路径必打印告警；running stats 刷新属 best-effort，不终止 forward。
inline result<void> update_running_stats_cpu(
    layers::batch_norm_layer& bn,
    gpu::gpu_tensor& running_mean_gpu,
    gpu::gpu_tensor& running_var_gpu,
    gpu::gpu_forward_dispatcher& dispatcher) {
    // 下载 batch stats（fused shader 训练语义下写入 bn.mean_gpu/var_gpu）
    std::vector<float> mean_cpu, var_cpu;
    auto dm = dispatcher.download_tensor(bn.mean_gpu, mean_cpu);
    auto dv = dispatcher.download_tensor(bn.var_gpu, var_cpu);
    if (!dm.ok() || !dv.ok()
        || mean_cpu.size() < static_cast<size_t>(bn.num_features)
        || var_cpu.size() < static_cast<size_t>(bn.num_features)) {
        print(MES::_war, "[bn] batch stats 下载失败，running stats 未更新: {} / {}",
              dm.error_string(), dv.error_string());
        return result<void>::failure(network_error::gpu_error,
                                     "batch stats 下载失败，running stats 未更新");
    }

    // CPU 侧指数滑动更新（momentum 取自该层 BN）
    for (int f = 0; f < bn.num_features; ++f) {
        bn.running_mean[f] = (1.0f - bn.momentum) * bn.running_mean[f] + bn.momentum * mean_cpu[f];
        bn.running_var[f]  = (1.0f - bn.momentum) * bn.running_var[f]  + bn.momentum * var_cpu[f];
    }

    // 原地回传该层 GPU 缓存的 running mean/var（update_tensor 写入同一 buffer）
    auto u1 = dispatcher.update_tensor(running_mean_gpu,
        std::vector<float>(bn.running_mean.begin(), bn.running_mean.end()));
    auto u2 = dispatcher.update_tensor(running_var_gpu,
        std::vector<float>(bn.running_var.begin(), bn.running_var.end()));
    if (!u1.ok() || !u2.ok()) {
        print(MES::_war, "[bn] running stats 回传 GPU 缓存失败（CPU 已更新，GPU 缓存停留旧值，存在状态漂移风险）: {} / {}",
              u1.error_string(), u2.error_string());
        return result<void>::failure(network_error::gpu_error,
                                     "running stats 回传 GPU 缓存失败");
    }
    return result<void>::success();
}

// ── Task 10 批处理版本：running stats 更新延迟到批次尾部执行 ──
// 批次录制期间调用 update_running_stats_cpu 会因 download_tensor 的「读回强制
// 批次边界同步」而逐 conv 拆批（每 conv 一次 glFinish），彻底抵消命令批处理收益。
// 本函数在批次录制期间把任务注册到 dispatcher 延迟队列，end_batch_submit 批尾
// 统一执行（此时批次已执行完毕，下载读到最新 batch stats，语义与即时更新一致）。
// 非批次模式行为不变（立即执行）。任务捕获 gpu_tensor 副本保活 GPU buffer，
// bn 与 dispatcher 以引用捕获——两者均由调用方网络持有，存活期覆盖批次录制期。
inline void update_running_stats_batched(
    layers::batch_norm_layer& bn,
    gpu::gpu_tensor& running_mean_gpu,
    gpu::gpu_tensor& running_var_gpu,
    gpu::gpu_forward_dispatcher& dispatcher) {
    if (dispatcher.is_batching()) {
        dispatcher.defer_task([&bn, &running_mean_gpu, &running_var_gpu, &dispatcher]() {
            update_running_stats_cpu(bn, running_mean_gpu, running_var_gpu, dispatcher);
        });
    } else {
        update_running_stats_cpu(bn, running_mean_gpu, running_var_gpu, dispatcher);
    }
}

} // namespace bn
} // namespace network
} // namespace AI
