// inference_engine.cpp - 推理引擎实现
//
// 实现要点：
// - 构造时依配置 create+setup 算子链，权重用固定值初始化（可复现），可用 load 覆盖
// - 前向逐算子串联；批量由逐样本 forward 组成
// - 后处理对输出拉平做数值稳定 softmax，取最大概率索引与置信度

#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"

#include <cmath>
#include <algorithm>
#include <numeric>

namespace AI::neural_network::inference {

namespace {

// 依据配置配置具体算子（setup 不在 OperatorBase 接口中，需按具体类型分发）
mylib::result<void> configure_operator(const std::shared_ptr<OperatorBase>& op,
                                       const OperatorConfig& cfg) {
    if (auto* d = dynamic_cast<operators::DenseOperator*>(op.get())) return d->setup(cfg);
    if (auto* c = dynamic_cast<operators::Conv2dOperator*>(op.get())) return c->setup(cfg);
    if (auto* b = dynamic_cast<operators::BatchNormOperator*>(op.get())) return b->setup(cfg);
    // 激活等无独立 setup 的算子无需配置
    return mylib::result<void>::success();
}

} // namespace

InferenceEngine::InferenceEngine(const std::vector<OperatorConfig>& cfgs) {
    // create + setup，权重保持分配初值（全零，可复现）；该算子链可被 load() 覆盖权重
    for (const auto& cfg : cfgs) {
        auto created = registry::OperatorRegistry::create(cfg.type);
        if (!created.ok()) continue;  // 构建失败则跳过（无该算子类型时 ops_ 为空，forward 报错）
        auto op = created.value();
        if (configure_operator(op, cfg).ok()) {
            ops_.push_back(std::move(op));
        }
    }
}

mylib::result<Tensor> InferenceEngine::forward(const Tensor& input) {
    if (ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "InferenceEngine: 无算子可执行（构建失败或为空）");
    }
    Tensor x = input;
    for (auto& op : ops_) {
        auto fwd = op->forward(x);
        if (!fwd.ok()) {
            return mylib::result<Tensor>::failure(fwd.error(), fwd.message());
        }
        x = std::move(fwd.value());
    }
    return mylib::result<Tensor>::success(std::move(x));
}

mylib::result<std::vector<Tensor>> InferenceEngine::forward_batch(
    const std::vector<Tensor>& inputs) {
    std::vector<Tensor> outputs;
    outputs.reserve(inputs.size());
    for (const auto& in : inputs) {
        auto fwd = forward(in);
        if (!fwd.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(fwd.error(), fwd.message());
        }
        outputs.push_back(std::move(fwd.value()));
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(outputs));
}

mylib::result<InferenceEngine::PostResult> InferenceEngine::postprocess(
    const Tensor& output) {
    // 拉平输出到一维（3D 检测特征也按拉平处理，本轮以可跑通为准）
    std::vector<float> vals(output.values());

    PostResult pr;
    if (vals.empty()) {
        pr.top_class = -1;
        pr.confidence = 0.0f;
        return mylib::result<PostResult>::success(std::move(pr));
    }

    // 数值稳定 softmax
    float m = *std::max_element(vals.begin(), vals.end());
    pr.probabilities.resize(vals.size());
    double sum = 0.0;
    for (size_t i = 0; i < vals.size(); ++i) {
        float e = std::exp(vals[i] - m);
        pr.probabilities[i] = e;
        sum += e;
    }
    size_t best = 0;
    for (size_t i = 0; i < vals.size(); ++i) {
        pr.probabilities[i] = static_cast<float>(pr.probabilities[i] / sum);
        if (pr.probabilities[i] > pr.probabilities[best]) best = i;
    }
    pr.top_class = static_cast<int>(best);
    pr.confidence = pr.probabilities[best];
    return mylib::result<PostResult>::success(std::move(pr));
}

mylib::result<void> InferenceEngine::save(const std::string& path) const {
    return CheckpointIO::save(ops_, path);
}

mylib::result<void> InferenceEngine::load(const std::string& path) {
    return CheckpointIO::load_into(path, ops_);
}

void InferenceEngine::set_training(bool training) {
    for (auto& op : ops_) {
        if (auto* b = dynamic_cast<operators::BatchNormOperator*>(op.get())) {
            b->set_training(training);
        }
    }
}

} // namespace AI::neural_network::inference