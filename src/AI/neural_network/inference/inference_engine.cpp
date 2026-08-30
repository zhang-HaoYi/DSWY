// inference_engine.cpp - 推理引擎实现
//
// 实现要点：
// - 构造时依配置 create+setup 算子链，权重用固定值初始化（可复现），可用 load 覆盖
// - 前向逐算子串联；批量由逐样本 forward 组成
// - 后处理对输出拉平做数值稳定 softmax，取最大概率索引与置信度
// - DAG 模式：从 NetworkConfig 构建 DAG，按拓扑序执行（支持 DetectHead/Concat 多输入算子）
// - 检测后处理：从 DAG 输出解析 flat logits → softmax 分类 + DFL decode 回归 + NMS

#include "AI/neural_network/inference/inference_engine.h"
// 注意：operator_registry.h 必须在 dag_builder.h 之前包含（命名空间冲突）
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <cmath>
#include <algorithm>
#include <numeric>
#include <set>
#include <map>
#include <functional>

namespace AI::neural_network::inference {

namespace {

// 依据配置配置具体算子（setup 不在 OperatorBase 接口中，需按具体类型分发）
mylib::result<void> configure_operator(const std::shared_ptr<OperatorBase>& op,
                                       const OperatorConfig& cfg) {
    if (auto* d = dynamic_cast<operators::DenseOperator*>(op.get())) return d->setup(cfg);
    if (auto* c = dynamic_cast<operators::Conv2dOperator*>(op.get())) return c->setup(cfg);
    if (auto* b = dynamic_cast<operators::BatchNormOperator*>(op.get())) return b->setup(cfg);
    if (auto* s = dynamic_cast<operators::SiluOperator*>(op.get())) {
        (void)s; // 无 setup，直接成功
        return mylib::result<void>::success();
    }
    if (auto* u = dynamic_cast<operators::UpsampleOperator*>(op.get())) {
        (void)u; // 无 setup，通过构造函数配置
        return mylib::result<void>::success();
    }
    if (auto* co = dynamic_cast<operators::ConcatOperator*>(op.get())) {
        (void)co; // 无 setup，通过构造函数配置
        return mylib::result<void>::success();
    }
    if (auto* c2 = dynamic_cast<operators::C2fOperator*>(op.get())) return c2->setup(cfg);
    if (auto* sp = dynamic_cast<operators::SPPFOperator*>(op.get())) return sp->setup(cfg);
    if (auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get())) return dh->setup(cfg);
    return mylib::result<void>::success();
}

} // namespace

// DAGState 定义（DAGBuildResult 在此处完整，避免头文件命名空间冲突）
struct InferenceEngine::DAGState {
    std::unique_ptr<runtime::DAGBuildResult> dag;
    NetworkConfig config;
};

// 析构函数定义
InferenceEngine::~InferenceEngine() = default;

// 默认构造函数定义（DAGState 在此处完整）
InferenceEngine::InferenceEngine() = default;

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
    core::aligned_vector<float> vals(output.values());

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

// ==============================================================================
// DAG 模式
// ==============================================================================

mylib::result<void> InferenceEngine::build_dag(const NetworkConfig& config) {
    auto result = runtime::DAGBuilder::build(config);
    if (!result.ok()) {
        return mylib::result<void>::failure(result.error(),
            "InferenceEngine::build_dag: " + result.message());
    }
    dag_state_ = std::make_unique<DAGState>();
    dag_state_->dag = std::move(result.value());
    dag_state_->config = config;
    return mylib::result<void>::success();
}

mylib::result<void> InferenceEngine::execute_dag_forward_(
    const std::vector<Tensor>& inputs)
{
    if (!dag_state_ || !dag_state_->dag) {
        return mylib::result<void>::failure(
            mylib::error_code::not_initialized,
            "InferenceEngine::execute_dag_forward_: DAG 未构建（请先调用 build_dag）");
    }

    dag_state_->dag->router.clear();

    // 1. 识别 source 算子（无入边的节点），将 inputs 按拓扑序存入 router
    std::set<std::string> has_incoming;
    for (const auto& conn : dag_state_->config.connections) {
        has_incoming.insert(conn.to);
    }
    std::vector<std::string> source_names;
    for (const auto& name : dag_state_->dag->operator_names) {
        if (has_incoming.find(name) == has_incoming.end()) {
            source_names.push_back(name);
        }
    }

    if (inputs.size() != source_names.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "InferenceEngine::execute_dag_forward_: 输入数量(" +
            std::to_string(inputs.size()) + ")与 source 算子数量(" +
            std::to_string(source_names.size()) + ")不匹配");
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        dag_state_->dag->router.store(source_names[i], inputs[i]);
    }

    // 2. 按拓扑序执行每个算子
    for (size_t i = 0; i < dag_state_->dag->operator_names.size(); ++i) {
        const std::string& name = dag_state_->dag->operator_names[i];
        auto& op = dag_state_->dag->operators[i];

        // 获取该算子的输入依赖名称（按 input_index 排序）
        std::vector<std::pair<int, std::string>> indexed_deps;
        for (const auto& conn : dag_state_->config.connections) {
            if (conn.to == name) {
                indexed_deps.emplace_back(conn.input_index, conn.from);
            }
        }
        std::stable_sort(indexed_deps.begin(), indexed_deps.end(),
            [](const auto& a, const auto& b) {
                if (a.first == -1 && b.first == -1) return false;
                if (a.first == -1) return false;
                if (b.first == -1) return true;
                return a.first < b.first;
            });

        std::vector<std::string> deps;
        deps.reserve(indexed_deps.size());
        for (const auto& [idx, from] : indexed_deps) {
            deps.push_back(from);
        }

        if (deps.empty()) {
            // source 算子：input 已存入 router，通过 forward 生成输出并覆盖
            const Tensor& input = dag_state_->dag->router.get(name);
            auto fwd = op->forward(input);
            if (fwd.ok()) {
                dag_state_->dag->router.store(name, fwd.value());
            } else {
                return mylib::result<void>::failure(fwd.error(),
                    "InferenceEngine::execute_dag_forward_: 算子 [" + name +
                    "] forward 失败: " + fwd.message());
            }
            continue;
        }

        if (deps.size() == 1) {
            // 单输入算子：forward(input)
            const Tensor& input = dag_state_->dag->router.get(deps[0]);
            auto fwd = op->forward(input);
            if (fwd.ok()) {
                dag_state_->dag->router.store(name, fwd.value());
            } else {
                return mylib::result<void>::failure(fwd.error(),
                    "InferenceEngine::execute_dag_forward_: 算子 [" + name +
                    "] forward 失败: " + fwd.message());
            }
        } else {
            // 多输入算子：DetectHead 或 Concat 使用 forward_multi
            bool is_detect = (dynamic_cast<operators::DetectHeadOperator*>(op.get()) != nullptr);
            bool is_concat = (dynamic_cast<operators::ConcatOperator*>(op.get()) != nullptr);

            std::vector<Tensor> multi_inputs = dag_state_->dag->router.get_multi(deps);

            if (is_detect) {
                auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get());
                auto fwd = dh->forward_multi(multi_inputs);
                if (fwd.ok()) {
                    dag_state_->dag->router.store(name, fwd.value());
                } else {
                    return mylib::result<void>::failure(fwd.error(),
                        "InferenceEngine::execute_dag_forward_: 算子 [" + name +
                        "] forward_multi 失败: " + fwd.message());
                }
            } else if (is_concat) {
                auto* co = dynamic_cast<operators::ConcatOperator*>(op.get());
                auto fwd = co->forward_multi(multi_inputs);
                if (fwd.ok()) {
                    dag_state_->dag->router.store(name, fwd.value());
                } else {
                    return mylib::result<void>::failure(fwd.error(),
                        "InferenceEngine::execute_dag_forward_: 算子 [" + name +
                        "] forward_multi 失败: " + fwd.message());
                }
            } else {
                // 其他多输入算子：取第一个输入使用 forward
                auto fwd = op->forward(multi_inputs[0]);
                if (fwd.ok()) {
                    dag_state_->dag->router.store(name, fwd.value());
                } else {
                    return mylib::result<void>::failure(fwd.error(),
                        "InferenceEngine::execute_dag_forward_: 算子 [" + name +
                        "] forward 失败: " + fwd.message());
                }
            }
        }
    }

    return mylib::result<void>::success();
}

mylib::result<std::vector<Tensor>> InferenceEngine::forward_dag(
    const std::vector<Tensor>& inputs)
{
    auto exec = execute_dag_forward_(inputs);
    if (!exec.ok()) {
        return mylib::result<std::vector<Tensor>>::failure(exec.error(), exec.message());
    }

    // 收集所有 detect_head 算子的输出
    std::vector<Tensor> outputs;
    for (size_t i = 0; i < dag_state_->dag->operator_names.size(); ++i) {
        if (dynamic_cast<operators::DetectHeadOperator*>(dag_state_->dag->operators[i].get())) {
            const std::string& name = dag_state_->dag->operator_names[i];
            if (dag_state_->dag->router.has(name)) {
                outputs.push_back(dag_state_->dag->router.get(name));
            }
        }
    }

    // 如果没有 detect_head，返回所有输出（仅叶节点：无出边的算子）
    if (outputs.empty()) {
        // 识别叶节点（不出现在任何 connection.from 中的算子）
        std::set<std::string> has_outgoing;
        for (const auto& conn : dag_state_->config.connections) {
            has_outgoing.insert(conn.from);
        }
        for (const auto& name : dag_state_->dag->operator_names) {
            if (has_outgoing.find(name) == has_outgoing.end()
                && dag_state_->dag->router.has(name)) {
                outputs.push_back(dag_state_->dag->router.get(name));
            }
        }
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(outputs));
}

mylib::result<std::vector<Detection>> InferenceEngine::detect(
    const std::vector<Tensor>& inputs,
    const NMSConfig& nms_cfg)
{
    // 1. 执行 DAG 前向，获取 raw 输出
    auto fwd = forward_dag(inputs);
    if (!fwd.ok()) {
        return mylib::result<std::vector<Detection>>::failure(fwd.error(), fwd.message());
    }

    std::vector<Detection> all_detections;

    // 2. 对每个 detect_head 输出解析并后处理
    for (size_t i = 0; i < dag_state_->dag->operator_names.size(); ++i) {
        auto* dh = dynamic_cast<operators::DetectHeadOperator*>(dag_state_->dag->operators[i].get());
        if (!dh) continue;

        const std::string& head_name = dag_state_->dag->operator_names[i];
        if (!dag_state_->dag->router.has(head_name)) continue;

        const Tensor& flat_tensor = dag_state_->dag->router.get(head_name);
        const auto& flat = flat_tensor.values();

        int num_classes = dh->num_classes();
        int reg_max = dh->reg_max();

        // 获取 detect_head 的输入依赖名称，用于提取各尺度特征图的空间尺寸
        std::vector<std::pair<int, std::string>> indexed_deps;
        for (const auto& conn : dag_state_->config.connections) {
            if (conn.to == head_name) {
                indexed_deps.emplace_back(conn.input_index, conn.from);
            }
        }
        std::stable_sort(indexed_deps.begin(), indexed_deps.end(),
            [](const auto& a, const auto& b) {
                if (a.first == -1 && b.first == -1) return false;
                if (a.first == -1) return false;
                if (b.first == -1) return true;
                return a.first < b.first;
            });

        std::vector<std::string> dep_names;
        for (const auto& [idx, from] : indexed_deps) {
            dep_names.push_back(from);
        }

        // 从 router 中获取各尺度特征图的空间尺寸 [N, C, H, W]
        std::vector<size_t> H_list, W_list;
        for (const auto& dep : dep_names) {
            if (dag_state_->dag->router.has(dep)) {
                const Tensor& feat = dag_state_->dag->router.get(dep);
                if (feat.ndim() == 4) {
                    H_list.push_back(feat.dim(2));
                    W_list.push_back(feat.dim(3));
                }
            }
        }

        if (H_list.empty()) continue;

        // 批次大小
        size_t batch_size = inputs.empty() ? 1 : inputs[0].ndim() >= 1 ? inputs[0].dim(0) : 1;

        // 输入图像空间尺寸（用于计算 stride）
        size_t input_h = (inputs.empty() || inputs[0].ndim() < 3) ? 0 : inputs[0].dim(1);
        size_t input_w = (inputs.empty() || inputs[0].ndim() < 3) ? 0 : inputs[0].dim(2);

        // 3. 按样本、按尺度解析 flat 输出
        size_t flat_offset = 0;
        for (size_t n = 0; n < batch_size; ++n) {
            for (size_t s = 0; s < H_list.size(); ++s) {
                size_t H = H_list[s];
                size_t W = W_list[s];
                size_t num_anchors = H * W;
                size_t cls_size = static_cast<size_t>(num_classes) * num_anchors;
                size_t reg_size = static_cast<size_t>(reg_max * 4) * num_anchors;

                if (flat_offset + cls_size + reg_size > flat.size()) break;

                // 计算 stride：输入空间 / 特征图空间
                float stride_h = (H > 0 && input_h > 0)
                    ? static_cast<float>(input_h) / static_cast<float>(H) : 1.0f;
                float stride_w = (W > 0 && input_w > 0)
                    ? static_cast<float>(input_w) / static_cast<float>(W) : 1.0f;

                // 逐 anchor 解析
                for (size_t j = 0; j < num_anchors; ++j) {
                    // ── 分类 softmax ──
                    // flat layout: [num_classes, num_anchors] (column-major)
                    // anchor j 的第 c 类 logit = flat[offset + c * num_anchors + j]
                    float max_val = flat[flat_offset + j];
                    for (int c = 1; c < num_classes; ++c) {
                        float v = flat[flat_offset + static_cast<size_t>(c) * num_anchors + j];
                        if (v > max_val) max_val = v;
                    }
                    float sum_exp = 0.0f;
                    for (int c = 0; c < num_classes; ++c) {
                        sum_exp += std::exp(
                            flat[flat_offset + static_cast<size_t>(c) * num_anchors + j]
                            - max_val);
                    }

                    // 找最大类别分数
                    int best_c = 0;
                    float best_score = 0.0f;
                    for (int c = 0; c < num_classes; ++c) {
                        float score = std::exp(
                            flat[flat_offset + static_cast<size_t>(c) * num_anchors + j]
                            - max_val) / sum_exp;
                        if (score > best_score) {
                            best_score = score;
                            best_c = c;
                        }
                    }

                    if (best_score < nms_cfg.conf_threshold) continue;

                    // ── 回归 DFL decode ──
                    size_t reg_start = flat_offset + cls_size
                                     + j * static_cast<size_t>(reg_max * 4);
                    core::aligned_vector<float> dist(
                        flat.begin() + static_cast<ptrdiff_t>(reg_start),
                        flat.begin() + static_cast<ptrdiff_t>(reg_start + reg_max * 4));
                    auto bbox = operators::DetectHeadOperator::dfl_decode(dist, reg_max);

                    // 网格坐标 → 图像坐标
                    size_t col = j % W;
                    size_t row = j / W;
                    float xc = (static_cast<float>(col) + bbox[0]) * stride_w;
                    float yc = (static_cast<float>(row) + bbox[1]) * stride_h;
                    float bw = bbox[2] * stride_w;
                    float bh = bbox[3] * stride_h;

                    all_detections.push_back({xc, yc, bw, bh, best_c, best_score});
                }

                flat_offset += cls_size + reg_size;
            }
        }
    }

    // 4. NMS
    // 将 inference::Detection 转为 DetectHeadOperator::Detection 用于 NMS
    std::vector<operators::DetectHeadOperator::Detection> dh_dets;
    dh_dets.reserve(all_detections.size());
    for (const auto& d : all_detections) {
        dh_dets.push_back({d.xc, d.yc, d.w, d.h, d.class_id, d.confidence});
    }

    auto nms_result = operators::DetectHeadOperator::nms(dh_dets, nms_cfg.iou_threshold);

    // 5. 截断到最大检测数
    if (static_cast<int>(nms_result.size()) > nms_cfg.max_detections) {
        nms_result.resize(static_cast<size_t>(nms_cfg.max_detections));
    }

    // 6. 转回 inference::Detection
    std::vector<Detection> results;
    results.reserve(nms_result.size());
    for (const auto& d : nms_result) {
        results.push_back({d.cx, d.cy, d.w, d.h, d.class_id, d.score});
    }

    return mylib::result<std::vector<Detection>>::success(std::move(results));
}

} // namespace AI::neural_network::inference