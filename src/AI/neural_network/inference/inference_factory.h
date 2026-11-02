// inference_factory.h - 推理引擎工厂（按 InferRev 构造，缺省 V1）
//
// 口径（方案 C2）：rev 只经引擎初始化参数传入——本工厂的 rev 形参就是那个
// 「引擎初始化参数」。不读取 NetworkConfig、不读配置文件、无编译期宏开关。
//
// 缺省 V1：不显式指定 rev 时得到 InferenceEngine（串行定锚，投产行为不变）；
// V2 必须显式指定（InferRev::V2）⇒ ParallelInferenceEngine（单引擎 + 单套算子 +
// 单份权重 + 帧间流水线 + 每算子守卫 + 帧内 inter-op + 算子内 GEMM 并行）。

#pragma once

#include <memory>

#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/inference/infer_rev.h"

namespace AI::neural_network {
namespace inference {

// 按 rev 构造推理引擎。
// @param rev 版本选型；缺省 InferRev::V1（投产行为锚定）
// @return V1：非空 InferenceEngine（默认构造，调用方随后 build_dag/load/set_*）；
//         V2：非空 ParallelInferenceEngine（同上，调用方随后 build_dag/load/set_*；
//             该引擎声明 supports_concurrent_predict()==true 且
//             requires_dedicated_driver_thread()==true）；
//         未知取值 ⇒ nullptr（打印错误）
std::unique_ptr<IInferenceEngine> create_inference_engine(InferRev rev = InferRev::V1);

// 该 rev 当前是否有可用实现（供调用方在构造前做能力判断，避免依赖 nullptr）
// V1 = true；V2 = true（T4a 第 2 子轮：ParallelInferenceEngine 已落地）
bool is_inference_rev_available(InferRev rev) noexcept;

} // namespace inference
} // namespace AI::neural_network
