// inference_result.h - 推理框架类型安全结果
//
// 功能：
// - 定义推理框架统一使用的通用张量 tensor_data
// - 定义类型安全专用结果包装（detect_result / classify_result）
// - 提供 inference_result 携带原始张量、错误信息与耗时
//
// 说明：
// - 位于独立命名空间 AI::inference，不依赖 network_base.h 中的
//   AI::network::inference_result，避免命名冲突
// - 非模板成员实现见 src/ai_network/inference/inference_result.cpp

#pragma once

#include <vector>
#include <string>
#include <any>
#include <cstddef>

namespace AI {
namespace inference {

// ======================= 通用张量 =======================
// 形状 + 扁平数据，兼顾模型输入与输出两种场景
struct tensor_data {
    std::vector<long long> shape;    // 各维度大小（如 {1,3,640,640}）
    std::vector<float> data;         // 扁平数据（行主序 / 与 network 约定一致）

    // 元素总个数（若 shape 为空或含非正维度则为 0）
    size_t size() const;

    // 打开空张量
    static tensor_data empty();

    bool empty_data() const { return data.empty(); }
};

// 从一维数组便捷构造张量（常用于分类/简单模型输出）
tensor_data make_tensor(std::vector<float> vals, std::vector<long long> shp = {});

// ======================= 目标检测结果 =======================
struct detect_result {
    struct detection {
        float x1 = 0, y1 = 0, x2 = 0, y2 = 0;  // 坐标（已映射回原图）
        int class_id = -1;                       // 类别 ID
        float confidence = 0;                    // 置信度 (0~1)
        std::string label;                       // 类别标签（可为空）
    };
    std::vector<detection> detections;
};

// ======================= 分类结果 =======================
struct classify_result {
    int top_class = -1;                // 预测类别 ID
    float confidence = 0;              // 最高类别置信度
    std::vector<float> probabilities;  // 各类别概率
};

// ======================= 统一推理结果包装 =======================
// ok() == true 时，raw()/as<T>() 可用；否则 error() 返回失败描述
class inference_result {
public:
    inference_result() = default;

    // 构造成功结果（含耗时）
    inference_result(tensor_data raw, float elapsed_ms);

    // 构造失败结果
    static inference_result failure(std::string msg);

    // 底层原始张量
    const tensor_data& raw() const;
    tensor_data& raw();

    // 类型安全提取（成功才可调用）
    // T = detect_result | classify_result | tensor_data
    template<typename T>
    T as() const {
        if (auto p = std::any_cast<T>(&extra_)) return *p;
        return T{};
    }

    // 设计文档中的别名：output<T>() ≡ as<T>()
    template<typename T>
    T output() const { return as<T>(); }

    // 设置/获取附带的结果对象（由后处理填充）
    template<typename T>
    void set(const T& val) { extra_ = val; }

    // 便捷：直接拿到 detect_result（等价 as<detect_result>()）
    const detect_result& detections() const;

    bool ok() const;
    std::string error() const;

    // 推理耗时（毫秒）
    float elapsed_ms() const;

    // 设置推理耗时（供 run 编排阶段回填整体耗时）
    void set_elapsed_ms(float ms) { elapsed_ms_ = ms; }

private:
    tensor_data raw_;
    std::any extra_;
    float elapsed_ms_ = 0.0f;
    std::string error_;
};

} // namespace inference
} // namespace AI