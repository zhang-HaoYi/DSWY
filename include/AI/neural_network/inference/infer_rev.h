// infer_rev.h - 推理版本选型（V1 串行定锚 / V2 并行）
//
// 口径（方案 C2）：
// - rev 只经引擎初始化参数传入：不写入 NetworkConfig、不写配置文件、不做 CMake 宏
//   （全仓不得出现 MYLIB_AI_INFER_REV 之类的编译期开关）。
// - 缺省 V1：不显式指定 rev 时得到投产行为不变的串行路径；V2 必须显式指定。
//
// 构造入口：src/AI/neural_network/inference/inference_factory.h
//   std::unique_ptr<IInferenceEngine> create_inference_engine(InferRev rev = InferRev::V1);

#pragma once

namespace AI::neural_network {
namespace inference {

// 推理版本
enum class InferRev {
    V1,  // 串行定锚：逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码（缺省）
    V2   // 单引擎内并行：帧间流水线 + 每算子守卫 + 帧内 inter-op（T4a 第 2 子轮实现）
};

// 版本名（日志/统计与错误文案用）
constexpr const char* infer_rev_name(InferRev rev) noexcept {
    switch (rev) {
        case InferRev::V1: return "V1";
        case InferRev::V2: return "V2";
        default:           return "unknown";
    }
}

} // namespace inference
} // namespace AI::neural_network
