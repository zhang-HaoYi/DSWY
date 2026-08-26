// device_selector.h - 推理框架设备选择
//
// 功能：
// - 解析用户请求的设备类型（"auto"/"cpu"/"rhi-gl"/"rhi-dx"）
// - 自动选择时复用 gpu_backend.h 的平台最优后端探测逻辑
// - 将解析结果归一化为网络层的 device_type（CPU/GPU/AUTO）
//
// 说明：
// - 设备字符串统一小写归一化
// - "auto" 语义：RHI 后端可用 → 平台最优（Win: DX12, 其他: GL) → 回退 CPU
// - 实现见 src/ai_network/inference/device_selector.cpp

#pragma once

#include <string>

#include "model_adapter.h"
#include "AI/network/api/network_base.h"

namespace AI {
namespace inference {

// 设备选择器（纯静态，无状态）
class device_selector {
public:
    // 解析设备请求，归一化 device_config.type 为可执行设备
    // "auto" 会实际解析为 "cpu" / "rhi-gl" / "rhi-dx"
    static device_config resolve(const std::string& requested);

    // 归一化设备字符串（小写 + 别名合并）
    static std::string normalize(const std::string& req);

    // 将推理设备映射到网络层 device_type（GPU=任一 RHI 后端）
    static network::device_type to_network_device(const device_config& dev);

    // 是否属于 RHI(GPU) 后端
    static bool is_rhi(const device_config& dev);
};

} // namespace inference
} // namespace AI