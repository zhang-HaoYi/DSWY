// post_processor.cpp - 推理后处理器实现
//
// 实现要点：
// - PostProcessorRegistry 单例注册表（线程安全）
// - 内建解码器：none / classify_softmax_topk / detect_dfl_nms（+ yolov8_decode 别名）
// - detect_dfl_nms 从 InferenceEngine::detect() 提取的完整解码逻辑
// - 静态自注册：匿名命名空间结构体在翻译单元加载时自动注册
//
// 全程 mylib::result，不抛异常

#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/core/tensor.h"

#include <cmath>
#include <algorithm>
#include <numeric>
#include <set>

namespace AI::neural_network::inference {

// ==============================================================================
// fill_detect_config 实现：从网络配置 + 运行时状态填充检测解码器元数据
// ==============================================================================

void fill_detect_config(
    inference::PostProcessConfig& cfg,
    const NetworkConfig& net_config,
    const std::vector<std::shared_ptr<OperatorBase>>& operators,
    const std::vector<std::string>& operator_names,
    TensorGetter get_tensor,
    const std::vector<Tensor>& inputs)
{
    // 遍历算子列表，找到第一个 DetectHeadOperator
    for (size_t i = 0; i < operator_names.size(); ++i) {
        auto* dh = dynamic_cast<operators::DetectHeadOperator*>(operators[i].get());
        if (!dh) continue;

        // 提取 detect head 基本元数据
        cfg.num_classes = dh->num_classes();
        cfg.reg_max = dh->reg_max();

        const std::string& head_name = operator_names[i];

        // 获取 detect_head 的输入依赖名称（按 input_index 排序）
        std::vector<std::pair<int, std::string>> indexed_deps;
        for (const auto& conn : net_config.connections) {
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

        // 从 TensorGetter 获取各尺度特征图空间尺寸
        cfg.feat_h_list.clear();
        cfg.feat_w_list.clear();
        for (const auto& [idx, from] : indexed_deps) {
            Tensor feat;
            if (get_tensor(from, feat) && feat.ndim() == 4) {
                cfg.feat_h_list.push_back(feat.dim(2));
                cfg.feat_w_list.push_back(feat.dim(3));
            }
        }

        // 输入图像空间尺寸
        cfg.input_h = (inputs.empty() || inputs[0].ndim() < 3)
            ? 0 : inputs[0].dim(1);
        cfg.input_w = (inputs.empty() || inputs[0].ndim() < 3)
            ? 0 : inputs[0].dim(2);
        cfg.batch_size = inputs.empty() ? 1 : inputs[0].dim(0);
        cfg.block_order = dh->type();  // detect_head 默认 block_order

        // 从配置中读取 block_order（如果显式配置了的话）
        for (const auto& op_cfg : net_config.operators) {
            if (op_cfg.name == head_name) {
                auto bo_it = op_cfg.params.find("block_order");
                if (bo_it != op_cfg.params.end()) {
                    try {
                        if (auto s = std::any_cast<std::string>(&bo_it->second)) {
                            cfg.block_order = *s;
                        }
                    } catch (...) {}
                }
                break;
            }
        }

        break;  // 只取第一个 detect head 的元数据
    }
}

// ==============================================================================
// PostProcessorRegistry 实现
// ==============================================================================

PostProcessorRegistry& PostProcessorRegistry::instance() {
    static PostProcessorRegistry reg;
    return reg;
}

mylib::result<void> PostProcessorRegistry::register_decoder(
    const std::string& type, PostProcessorFactory factory)
{
    if (!factory) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "PostProcessorRegistry::register_decoder: 工厂函数不能为空");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (factories_.find(type) != factories_.end()) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            "PostProcessorRegistry: 解码器已注册: " + type);
    }
    factories_[type] = std::move(factory);
    return mylib::result<void>::success();
}

mylib::result<std::unique_ptr<PostProcessor>> PostProcessorRegistry::create(
    const std::string& type, const PostProcessConfig& config) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = factories_.find(type);
    if (it == factories_.end()) {
        return mylib::result<std::unique_ptr<PostProcessor>>::failure(
            mylib::error_code::not_found,
            "PostProcessorRegistry: 未知解码器类型: " + type);
    }
    auto processor = it->second(config);
    if (!processor) {
        return mylib::result<std::unique_ptr<PostProcessor>>::failure(
            mylib::error_code::internal_error,
            "PostProcessorRegistry: 工厂函数返回空指针: " + type);
    }
    return mylib::result<std::unique_ptr<PostProcessor>>::success(std::move(processor));
}

std::vector<std::string> PostProcessorRegistry::registered_types() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> types;
    types.reserve(factories_.size());
    for (const auto& [name, fn] : factories_) {
        (void)fn;
        types.push_back(name);
    }
    return types;
}

bool PostProcessorRegistry::is_registered(const std::string& type) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return factories_.find(type) != factories_.end();
}

// ==============================================================================
// 内建解码器 1：none —— 直接返回原始输出，不做任何解码
// ==============================================================================

namespace {

class NoneDecoder : public PostProcessor {
public:
    mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& /*config*/) const override
    {
        InferenceResult result;
        result.outputs = raw;   // 原样拷贝
        result.detections.resize(1);  // 单样本，返回空 vector
        result.ok = true;
        return mylib::result<InferenceResult>::success(std::move(result));
    }
};

// ==============================================================================
// 内建解码器 2：classify_softmax_topk —— softmax + top-k 分类
// ==============================================================================

class ClassifySoftmaxTopkDecoder : public PostProcessor {
public:
    mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& config) const override
    {
        InferenceResult result;
        result.outputs = raw;
        result.ok = true;

        if (raw.empty()) {
            return mylib::result<InferenceResult>::success(std::move(result));
        }

        // 对第一个输出做 softmax + top-k
        const Tensor& output = raw[0];
        core::aligned_vector<float> vals(output.values());

        if (vals.empty()) {
            return mylib::result<InferenceResult>::success(std::move(result));
        }

        // 数值稳定 softmax
        float m = *std::max_element(vals.begin(), vals.end());
        std::vector<float> probs(vals.size());
        double sum = 0.0;
        for (size_t i = 0; i < vals.size(); ++i) {
            float e = std::exp(vals[i] - m);
            probs[i] = e;
            sum += e;
        }
        for (auto& p : probs) {
            p = static_cast<float>(p / sum);
        }

        // top-k：构建索引并按概率降序排列
        int k = std::min(config.top_k, static_cast<int>(probs.size()));
        std::vector<int> indices(probs.size());
        std::iota(indices.begin(), indices.end(), 0);
        std::partial_sort(indices.begin(), indices.begin() + k, indices.end(),
            [&probs](int a, int b) { return probs[a] > probs[b]; });

        // 填充 detections（用 class_id 存 top-k 索引，confidence 存概率）
        result.detections.resize(1);
        result.detections[0].reserve(static_cast<size_t>(k));
        for (int i = 0; i < k; ++i) {
            Detection det;
            det.l = 0.0f;
            det.t = 0.0f;
            det.r = 0.0f;
            det.b = 0.0f;
            det.class_id = indices[static_cast<size_t>(i)];
            det.confidence = probs[indices[static_cast<size_t>(i)]];
            result.detections[0].push_back(det);
        }

        return mylib::result<InferenceResult>::success(std::move(result));
    }
};

// ==============================================================================
// 内建解码器 3：detect_dfl_nms —— DFL decode + softmax 分类 + NMS
// 从 InferenceEngine::detect() 提取的完整检测后处理逻辑
// ==============================================================================

class DetectDflNmsDecoder : public PostProcessor {
public:
    mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& config) const override
    {
        InferenceResult result;
        result.outputs = raw;
        result.ok = true;

        if (raw.empty()) {
            return mylib::result<InferenceResult>::success(std::move(result));
        }

        // 如果元数据不完整，无法解码
        if (config.num_classes <= 0 || config.reg_max <= 0) {
            result.error = "DetectDflNmsDecoder: num_classes 或 reg_max 未配置";
            result.ok = false;
            return mylib::result<InferenceResult>::failure(
                mylib::error_code::invalid_argument, result.error);
        }

        if (config.feat_h_list.empty() || config.feat_w_list.empty()) {
            result.error = "DetectDflNmsDecoder: 特征图尺寸信息未配置";
            result.ok = false;
            return mylib::result<InferenceResult>::failure(
                mylib::error_code::invalid_argument, result.error);
        }

        int num_classes = config.num_classes;
        int reg_max = config.reg_max;
        const bool reg_first = (config.block_order == "reg_first");
        size_t batch_size = config.batch_size;

        // 按样本分组：每个样本独立收集 + 独立 NMS
        result.detections.resize(batch_size);

        // 遍历所有 raw tensors（可能多个 detect head）
        for (const auto& flat_tensor : raw) {
            const auto& flat = flat_tensor.values();
            if (flat.empty()) continue;

            size_t flat_offset = 0;
            for (size_t n = 0; n < batch_size; ++n) {
                std::vector<Detection> sample_dets;  // 本样本的检测结果

                for (size_t s = 0; s < config.feat_h_list.size(); ++s) {
                    size_t H = config.feat_h_list[s];
                    size_t W = config.feat_w_list[s];
                    size_t num_anchors = H * W;

                    // 计算 cls 和 reg 块大小（根据 block_order 确定在 flat 中的布局）
                    size_t cls_size = static_cast<size_t>(num_classes) * num_anchors;
                    size_t reg_size = static_cast<size_t>(reg_max * 4) * num_anchors;

                    if (flat_offset + cls_size + reg_size > flat.size()) break;

                    // 计算 stride
                    float stride_h = (H > 0 && config.input_h > 0)
                        ? static_cast<float>(config.input_h) / static_cast<float>(H) : 1.0f;
                    float stride_w = (W > 0 && config.input_w > 0)
                        ? static_cast<float>(config.input_w) / static_cast<float>(W) : 1.0f;

                    // 确定 cls 和 reg 在 flat 中的起始偏移
                    size_t cls_offset, reg_offset;
                    if (reg_first) {
                        reg_offset = flat_offset;
                        cls_offset = flat_offset + reg_size;
                    } else {
                        cls_offset = flat_offset;
                        reg_offset = flat_offset + cls_size;
                    }

                    // 逐 anchor 解析
                    for (size_t j = 0; j < num_anchors; ++j) {
                        // ── 分类 softmax ──
                        // flat layout: [num_classes, num_anchors] (column-major)
                        // anchor j 的第 c 类 logit = cls_offset + c * num_anchors + j
                        float max_val = flat[cls_offset + j];
                        for (int c = 1; c < num_classes; ++c) {
                            float v = flat[cls_offset + static_cast<size_t>(c) * num_anchors + j];
                            if (v > max_val) max_val = v;
                        }
                        float sum_exp = 0.0f;
                        for (int c = 0; c < num_classes; ++c) {
                            sum_exp += std::exp(
                                flat[cls_offset + static_cast<size_t>(c) * num_anchors + j]
                                - max_val);
                        }

                        // 找最大类别分数
                        int best_c = 0;
                        float best_score = 0.0f;
                        for (int c = 0; c < num_classes; ++c) {
                            float score = std::exp(
                                flat[cls_offset + static_cast<size_t>(c) * num_anchors + j]
                                - max_val) / sum_exp;
                            if (score > best_score) {
                                best_score = score;
                                best_c = c;
                            }
                        }

                        if (best_score < config.conf_threshold) continue;

                        // ── 回归 DFL decode ──
                        // reg 块布局: [reg_max*4, num_anchors] (column-major)
                        // anchor j 的 reg 数据 = reg_offset + j * reg_max * 4
                        size_t anchor_reg_start = reg_offset
                                                 + j * static_cast<size_t>(reg_max * 4);
                        core::aligned_vector<float> dist(
                            flat.begin() + static_cast<ptrdiff_t>(anchor_reg_start),
                            flat.begin() + static_cast<ptrdiff_t>(anchor_reg_start + reg_max * 4));
                        auto bbox = operators::DetectHeadOperator::dfl_decode(dist, reg_max);

                        // 网格坐标 → 图像坐标（锚点统一 (grid+0.5)*stride，与训练一致；
                        // DFL 输出为「像素·锚点相对 ltrb」，直接与锚点合成绝对像素 ltrb）
                        size_t col = j % W;
                        size_t row = j / W;
                        const float acx = (static_cast<float>(col) + 0.5f) * stride_w;
                        const float acy = (static_cast<float>(row) + 0.5f) * stride_h;
                        // DFL 输出为格单位 [0, reg_max-1]，需要乘以 stride 转换为像素
                        // 然后除以输入尺寸归一化到 [0,1]，与 Detection 协议约定一致
                        float l = (acx - bbox[0] * stride_w) / static_cast<float>(config.input_w);
                        float t = (acy - bbox[1] * stride_h) / static_cast<float>(config.input_h);
                        float r = (acx + bbox[2] * stride_w) / static_cast<float>(config.input_w);
                        float b = (acy + bbox[3] * stride_h) / static_cast<float>(config.input_h);

                        sample_dets.push_back({l, t, r, b, best_c, best_score});
                    }

                    flat_offset += cls_size + reg_size;
                }

                // ── 按样本 NMS ──
                // 将 inference::Detection 转为 DetectHeadOperator::Detection 用于 NMS
                std::vector<operators::DetectHeadOperator::Detection> dh_dets;
                dh_dets.reserve(sample_dets.size());
                for (const auto& d : sample_dets) {
                    dh_dets.push_back({d.l, d.t, d.r, d.b, d.class_id, d.confidence});
                }

                auto nms_result = operators::DetectHeadOperator::nms(dh_dets, config.iou_threshold);

                // 截断到最大检测数
                if (static_cast<int>(nms_result.size()) > config.max_detections) {
                    nms_result.resize(static_cast<size_t>(config.max_detections));
                }

                // 转回 inference::Detection，写入本样本结果
                result.detections[n].reserve(nms_result.size());
                for (const auto& d : nms_result) {
                    result.detections[n].push_back({d.l, d.t, d.r, d.b, d.class_id, d.score});
                }
            }
        }

        return mylib::result<InferenceResult>::success(std::move(result));
    }
};

// ==============================================================================
// 静态自注册：内建解码器 + yolov8_decode 别名
// ==============================================================================

struct NoneDecoderRelay {
    NoneDecoderRelay() {
        PostProcessorRegistry::instance().register_decoder("none",
            [](const PostProcessConfig&) -> std::unique_ptr<PostProcessor> {
                return std::make_unique<NoneDecoder>();
            });
    }
};
static NoneDecoderRelay none_relay;

struct ClassifySoftmaxTopkRelay {
    ClassifySoftmaxTopkRelay() {
        PostProcessorRegistry::instance().register_decoder("classify_softmax_topk",
            [](const PostProcessConfig&) -> std::unique_ptr<PostProcessor> {
                return std::make_unique<ClassifySoftmaxTopkDecoder>();
            });
    }
};
static ClassifySoftmaxTopkRelay classify_relay;

struct DetectDflNmsRelay {
    DetectDflNmsRelay() {
        PostProcessorRegistry::instance().register_decoder("detect_dfl_nms",
            [](const PostProcessConfig&) -> std::unique_ptr<PostProcessor> {
                return std::make_unique<DetectDflNmsDecoder>();
            });
    }
};
static DetectDflNmsRelay detect_relay;

// ==============================================================================
// yolov8_decode 别名：与 detect_dfl_nms 完全相同的解码器，使用新名称
// ==============================================================================

struct Yolov8DecodeRelay {
    Yolov8DecodeRelay() {
        PostProcessorRegistry::instance().register_decoder("yolov8_decode",
            [](const PostProcessConfig&) -> std::unique_ptr<PostProcessor> {
                return std::make_unique<DetectDflNmsDecoder>();
            });
    }
};
static Yolov8DecodeRelay yolov8_decode_relay;

} // anonymous namespace

} // namespace AI::neural_network::inference
