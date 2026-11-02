// inference_factory.cpp - 推理引擎工厂实现（缺省 V1；V2 = ParallelInferenceEngine）

#include "inference_factory.h"  // 同目录内部头（库的 include 路径只暴露 include/）

#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/parallel_inference_engine.h"
#include "message/print.hpp"

namespace AI::neural_network {
namespace inference {

bool is_inference_rev_available(InferRev rev) noexcept {
    switch (rev) {
        case InferRev::V1: return true;
        case InferRev::V2: return true;   // T4a 第 2 子轮：ParallelInferenceEngine 落地
        default:           return false;
    }
}

std::unique_ptr<IInferenceEngine> create_inference_engine(InferRev rev) {
    switch (rev) {
        case InferRev::V1:
            // V1 = 串行定锚：默认构造（DAG 模式），调用方随后 build_dag + load + set_*
            return std::make_unique<InferenceEngine>();

        case InferRev::V2:
            // V2 = 单引擎内多帧流水线（每帧独立路由/执行状态 + 每算子守卫 + 帧内 inter-op
            // + 算子内 GEMM 并行）。配置与 V1 相同：调用方随后 build_dag + load + set_*。
            // 注意：V2 声明 requires_dedicated_driver_thread()==true，经 AsyncParallelEngine
            // 包装时会改用专用帧线程执行 predict（见 async_parallel_engine.h 线程模型）。
            return std::make_unique<ParallelInferenceEngine>();

        default:
            print(MES::_err, "<create_inference_engine> 未知 InferRev 取值，返回空引擎");
            return nullptr;
    }
}

} // namespace inference
} // namespace AI::neural_network
