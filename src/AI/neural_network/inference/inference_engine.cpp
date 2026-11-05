// inference_engine.cpp - 推理引擎实现
//
// 实现要点：
// - 构造时依配置 create+setup 算子链，权重用固定值初始化（可复现），可用 load 覆盖
// - 前向逐算子串联；批量由逐样本 forward 组成
// - 后处理对输出拉平做数值稳定 softmax，取最大概率索引与置信度
// - DAG 模式：从 NetworkConfig 构建 DAG，按拓扑序执行（支持 DetectHead/Concat 多输入算子）
// - 检测后处理：从 DAG 输出解析 flat logits → softmax 分类 + DFL decode 回归 + NMS

#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/post_processor.h"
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
#include "AI/neural_network/gpu/gpu_operator.h"            // GPU 算子基类：用于 dynamic_cast 下发计算设备（gpu::GpuOperator）
#include "AI/neural_network/compute/gpu_path_telemetry.h"  // 静默回退可见化（spec S7 / 计划 Task 7 Step 1）：回退台账
#include "AI/neural_network/core/gemm.h"                   // T4d：V1 线程局部算子内并行提示（core::intraop_subtask_scope）
#include <thread>                                           // T4d：提示宽度上限 = std::thread::hardware_concurrency()

#include <cmath>
#include <algorithm>
#include <numeric>
#include <set>
#include <map>
#include <functional>
#include <chrono>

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
    // 设备下发：将 device() 下发给线性链模式中的 GPU 算子（dynamic_cast）
    for (auto& op : ops_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
            gop->set_compute_device(device_);
        }
    }

    const bool use_gpu = (device_ == compute::compute_device::RHI);
    Tensor x = input;
    for (auto& op : ops_) {
        // GPU 路径：设备=RHI 且算子支持 GPU → forward_device；
        // 任一失败出口落到下方 CPU forward（原 if 后直落，语义不变）
        if (use_gpu && op->supports_gpu()) {
            auto ci = gpu::ComputeInput::from_cpu(x, LayoutKind::image);
            auto fwd_r = op->forward_device(ci);
            if (fwd_r.ok()) {
                if (fwd_r.value().has_gpu()) {
                    auto& ctx = compute::compute_context::instance();
                    auto gt = fwd_r.value().gpu.share_buffer();
                    if (ctx.available() && ctx.download_from_gpu(gt)) {
                        // 形状以 GPU 输出为准：上采样/池化等会改变 H/W，
                        // 旧代码用输入 x.shape() 会在元素数不匹配时被 Tensor
                        // 构造 resize 截断/补零 ⇒ 静默错值（N1 接入 upsample 后必现）。
                        if (gt.has_shape()) {
                            x = Tensor(gt.shape(), gt.host_data());
                            continue;
                        }
                        if (gt.host_data().size() == x.size()) {
                            x = Tensor(x.shape(), gt.host_data());
                            continue;
                        }
                        // 无 shape 且 size 不一致：无法安全重建 ⇒ 走下方 CPU 回退
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(),
                            "forward: GPU 输出无 shape 且 size 与输入不一致 → CPU forward");
                    } else {
                        // 静默回退可见化（spec S7 / Task 2 复审 Minor 4）：forward_device 成功但
                        // GPU 输出读回失败 ⇒ 落到 CPU forward，此前无任何告警。按 (算子, 类别) 去重。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(),
                            "forward: forward_device 成功但 GPU 输出读回失败 → CPU forward");
                    }
                } else {
                    x = fwd_r.value().cpu;
                    continue;
                }
            } else {
                // 静默回退可见化（S7）：此前该分支不打印失败消息就回落 CPU forward
                diagnostics::note_gpu_fallback(
                    op->type().c_str(), "forward: forward_device 失败 → CPU forward",
                    fwd_r.message());
            }
            // forward_device 失败 → 回退到 CPU forward
        }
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
    // DAG 模式：ops_ 为空，权重应加载进 DAG 算子序列（需先 build_dag）；
    // 线性链模式：保持原有行为，加载进 ops_
    if (dag_state_ && dag_state_->dag) {
        return CheckpointIO::load_into(path, dag_state_->dag->operators);
    }
    return CheckpointIO::load_into(path, ops_);
}

void InferenceEngine::set_training(bool training) {
    // 线性链算子（含 BatchNorm 与融合算子）
    for (auto& op : ops_) {
        if (op) op->set_training(training);
    }
    // DAG 模式算子（含融合算子及其子 bn）：逐算子级联训练/推理态。
    // 推理态置 false 后，BatchNorm 用 running 统计，融合算子走推理融合分支。
    if (dag_state_ && dag_state_->dag) {
        for (auto& op : dag_state_->dag->operators) {
            if (op) op->set_training(training);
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

    // 设备下发：将 device() 下发给 DAG 构建的 GPU 算子（dynamic_cast）
    // 位于 DAG 前向入口（构建/执行处），device 改变后下次前向即生效；仅设置设备，不改 forward 调用
    for (auto& op : dag_state_->dag->operators) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
            gop->set_compute_device(device_);
        }
    }

    // 1. 识别 source 算子（无入边的节点），将 inputs 按拓扑序存入 router
    std::set<std::string> has_incoming;
    for (const auto& conn : dag_state_->dag->connections) {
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
        for (const auto& conn : dag_state_->dag->connections) {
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
            // GPU 路径：成功后保留 GPU 数据（store_compute），供下游 GPU 算子零传输共享
            if (device_ == compute::compute_device::RHI && op->supports_gpu()) {
                auto ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    dag_state_->dag->router.store_compute(name, fwd_r.value());
                    continue;
                }
            }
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
            // 单输入算子：后层自管理路由（设备一致性 + 最少传输）
            const std::string& dep_name = deps[0];
            const bool try_gpu = (device_ == compute::compute_device::RHI
                                  && op->supports_gpu());

            if (try_gpu) {
                // 构造 ComputeInput：前层有 GPU → 零传输共享；前层仅 CPU → 本层自上传
                gpu::ComputeInput ci;
                if (dag_state_->dag->router.has_compute(dep_name)) {
                    const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                    if (prev_co.has_gpu()) {
                        ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                    } else {
                        ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                    }
                } else {
                    // 前层仅 CPU 数据 → 本层自行上传（1 次）
                    ci = gpu::ComputeInput::from_cpu(
                        dag_state_->dag->router.get(dep_name), LayoutKind::image);
                }

                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    // GPU 成功：保留 GPU 数据（不下载），供下游零传输共享
                    dag_state_->dag->router.store_compute(name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }

            // CPU 路径：前层是 GPU 则自动下载（后层自管理）
            Tensor fwd_input = dag_state_->dag->router.get_as_cpu(dep_name);
            auto fwd = op->forward(fwd_input);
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

            // 多输入算子：按后层自管理取各输入（前层是 GPU 则自动下载）
            std::vector<Tensor> multi_inputs;
            multi_inputs.reserve(deps.size());
            for (const auto& d : deps) {
                multi_inputs.push_back(dag_state_->dag->router.get_as_cpu(d));
            }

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
        for (const auto& conn : dag_state_->dag->connections) {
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
    // 构造临时 PostProcessConfig，从 NMSConfig 填充基本参数
    PostProcessConfig detect_cfg;
    detect_cfg.decoder = "yolov8_decode";
    detect_cfg.conf_threshold = nms_cfg.conf_threshold;
    detect_cfg.iou_threshold = nms_cfg.iou_threshold;
    detect_cfg.max_detections = nms_cfg.max_detections;

    // 填充 DAG 模式下的 detect 元数据（委托给 fill_detect_config）
    if (dag_state_ && dag_state_->dag) {
        auto get_tensor = [&](const std::string& name, Tensor& out) -> bool {
            if (dag_state_->dag->router.has(name)) {
                out = dag_state_->dag->router.get(name);
                return true;
            }
            return false;
        };
        fill_detect_config(detect_cfg, dag_state_->config,
            dag_state_->dag->operators, dag_state_->dag->operator_names,
            get_tensor, inputs);
    }

    // 执行前向 + 解码
    auto predict_result = predict_batch_with_config(inputs, detect_cfg);
    if (!predict_result.ok()) {
        return mylib::result<std::vector<Detection>>::failure(
            predict_result.error(), predict_result.message());
    }

    // 将按样本分组的 detections 扁平化为单个 vector（保持 detect() 返回类型兼容）
    std::vector<Detection> flat;
    for (const auto& sample : predict_result.value().detections) {
        flat.insert(flat.end(), sample.begin(), sample.end());
    }
    return mylib::result<std::vector<Detection>>::success(std::move(flat));
}

// ==============================================================================
// 统一预测接口
// ==============================================================================

void InferenceEngine::set_postprocess_config(const PostProcessConfig& config) {
    post_config_ = config;
}

mylib::result<InferenceResult> InferenceEngine::predict(const Tensor& input) {
    const core::intraop_subtask_scope v1_hint(static_cast<int>(std::thread::hardware_concurrency()));   // T4d/R13-(1)：V1 生产路径缺省算子内并行（宽度=硬件并发；块数由 T4c 决策器裁剪，三锚点与输出逐位不变）
    auto t0 = std::chrono::high_resolution_clock::now();   // 前向（DAG 模式用 forward_dag，线性链模式用 forward）
    InferenceResult result;

    if (dag_state_ && dag_state_->dag) {
        std::vector<Tensor> input_vec = {input};
        auto fwd = forward_dag(input_vec);
        auto t1 = std::chrono::high_resolution_clock::now();
        result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

        if (!fwd.ok()) {
            result.ok = false;
            result.error = fwd.message();
            return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
        }
        result.outputs = std::move(fwd.value());
    } else {
        auto fwd = forward(input);
        auto t1 = std::chrono::high_resolution_clock::now();
        result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

        if (!fwd.ok()) {
            result.ok = false;
            result.error = fwd.message();
            return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
        }
        result.outputs.push_back(std::move(fwd.value()));
    }
    result.ok = true;

    // 查找并调用解码器
    const auto& cfg = post_config_;
    if (cfg.decoder != "none") {
        auto decoder_result = PostProcessorRegistry::instance().create(cfg.decoder, cfg);
        if (decoder_result.ok()) {
            auto decode_result = decoder_result.value()->decode(result.outputs, cfg);
            if (decode_result.ok()) {
                result.detections = std::move(decode_result.value().detections);
            }
        }
    }

    return mylib::result<InferenceResult>::success(std::move(result));
}

mylib::result<InferenceResult> InferenceEngine::predict_batch(
    const std::vector<Tensor>& inputs)
{
    return predict_batch_with_config(inputs, post_config_);
}

// 内部实现：带配置的批量预测
mylib::result<InferenceResult> InferenceEngine::predict_batch_with_config(
    const std::vector<Tensor>& inputs,
    const PostProcessConfig& config)
{
    // 批量前向（DAG 模式用 forward_dag，线性链模式用 forward_batch）
    auto t0 = std::chrono::high_resolution_clock::now();
    mylib::result<std::vector<Tensor>> fwd;
    if (dag_state_ && dag_state_->dag) {
        fwd = forward_dag(inputs);
    } else {
        fwd = forward_batch(inputs);
    }
    auto t1 = std::chrono::high_resolution_clock::now();

    InferenceResult result;
    result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

    if (!fwd.ok()) {
        result.ok = false;
        result.error = fwd.message();
        return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
    }

    result.outputs = std::move(fwd.value());
    result.ok = true;

    // 查找并调用解码器
    if (config.decoder != "none") {
        auto decoder_result = PostProcessorRegistry::instance().create(
            config.decoder, config);
        if (decoder_result.ok()) {
            auto decode_result = decoder_result.value()->decode(result.outputs, config);
            if (decode_result.ok()) {
                result.detections = std::move(decode_result.value().detections);
            }
        }
    }

    return mylib::result<InferenceResult>::success(std::move(result));
}

} // namespace AI::neural_network::inference