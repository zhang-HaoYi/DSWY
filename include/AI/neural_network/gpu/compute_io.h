// compute_io.h - 设备感知的算子输入/输出承载（方案 3.1 方案 A）
//
// 职责：
// - ComputeInput  ：算子在 GPU 路径下的统一输入，可承载 CPU Tensor 或 GPU GpuTensor
// - ComputeOutput ：算子在 GPU 路径下的统一输出，可承载 CPU Tensor 或 GPU GpuTensor
// - 二者均携带设备与布局标记，供 GPU 上下文选择一致的 buffer 排布与线程映射（见方案 1.1）
//
// 设计约束：
// - 不承载任何执行逻辑；仅数据 + 标记，供 GpuOperator 实现"设备一致性 + 最少传输"
// - 原 forward(const Tensor&) 契约不变，本类型仅在设备感知路径（forward_device）使用

#pragma once

#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/gpu/gpu_tensor.h"

namespace AI::neural_network::gpu {

// GPU 路径的算子输入
struct ComputeInput {
    compute::compute_device device = compute::compute_device::CPU;  // 数据当前所在设备
    LayoutKind layout = LayoutKind::image;                          // 布局标记

    Tensor cpu;      // 有效当 device==CPU 或源在 CPU（后层 CPU 通道）
    GpuTensor gpu;   // 有效当源在 GPU（后层 GPU 通道，共享 buffer）

    bool has_cpu() const { return cpu.size() > 0; }
    bool has_gpu() const { return gpu.has_gpu_buffer(); }

    // 从 CPU Tensor 构造（device=CPU）
    static ComputeInput from_cpu(const Tensor& t, LayoutKind l = LayoutKind::image) {
        ComputeInput in;
        in.device = compute::compute_device::CPU;
        in.layout = l;
        in.cpu = t;
        return in;
    }

    // 从 GPU GpuTensor 共享构造（device=RHI，共享 buffer 的最少传输来源）
    static ComputeInput from_gpu(const GpuTensor& g, LayoutKind l = LayoutKind::image) {
        ComputeInput in;
        in.device = compute::compute_device::RHI;
        in.layout = l;
        in.gpu = g.share_buffer();
        return in;
    }
};

// GPU 路径的算子输出
struct ComputeOutput {
    compute::compute_device device = compute::compute_device::CPU;  // 结果所在设备
    LayoutKind layout = LayoutKind::image;                          // 布局标记

    Tensor cpu;      // 结果在 CPU（CPU 回退 / 下载后）
    GpuTensor gpu;   // 结果在 GPU（dispatch 成功，最小传输）

    bool has_cpu() const { return cpu.size() > 0; }
    bool has_gpu() const { return gpu.has_gpu_buffer(); }

    // 构造 CPU 结果
    static ComputeOutput cpu_result(Tensor t, LayoutKind l = LayoutKind::image) {
        ComputeOutput out;
        out.device = compute::compute_device::CPU;
        out.layout = l;
        out.cpu = std::move(t);
        return out;
    }

    // 构造 GPU 结果（dispatch 成功，不下载）
    static ComputeOutput gpu_result(GpuTensor g, LayoutKind l = LayoutKind::image) {
        ComputeOutput out;
        out.device = compute::compute_device::RHI;
        out.layout = l;
        out.gpu = std::move(g);
        return out;
    }
};

} // namespace AI::neural_network::gpu