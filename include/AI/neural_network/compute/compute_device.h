// compute_device.h - 神经网络分支计算设备枚举
//
// 职责：
// - 定义算子可在其上执行的计算设备（CPU / RHI）
// - 计算设备只承载于推理/训练结构体，不参与网络配置（见方案 1.2）
//
// 设计约束：
// - 枚举最小化：当前仅 CPU、RHI 两种；RHI 内部按 compute_context
//   自动选择最优后端（Win 优先 DX12 → GL），对算子无感知
// - 不在此引入后端细节，避免污染算子抽象层

#pragma once

namespace AI::neural_network::compute {

// 计算设备枚举
enum class compute_device {
    CPU,    // 纯 CPU 执行（SIMD GEMM）
    RHI     // 经 RHI 计算着色器执行（后端由 compute_context 自动选择）
};

} // namespace AI::neural_network::compute