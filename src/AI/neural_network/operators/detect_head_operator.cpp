// detect_head_operator.cpp - YOLOv8 检测头复合算子实现
// 实现 DetectHeadOperator 的 setup、forward_multi、dfl_decode、nms 和注册
//
// 实现要点：
// - setup 从 OperatorConfig 读取 in_channels_list/num_classes/reg_max
//   并为每个尺度创建 1x1 Conv2d 分类头和回归头
// - forward_multi：训练模式，将每个尺度输入通过对应 cls/reg 头，
//   拼接所有尺度的 flatten 输出为单个 Tensor
// - forward_multi_device（N2 阶段 1）：全 GPU 输入时 6 个 1x1 头经
//   forward_device 驻留 + detect_assemble shader 组装；非全 GPU / GPU 失败
//   回退纯 CPU 多输入（C1），不改 loss 公式 / TAA 语义
// - dfl_decode：对 reg_max 维分布做 softmax 加权求和，解码为 bbox 坐标
// - nms：标准非极大值抑制（按 class_id 分组，IoU 抑制）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <any>
#include <sstream>

namespace AI::neural_network::operators {

// 反例实验静态开关：默认开（true）；false 时 supports_gpu 回落 false
bool DetectHeadOperator::gpu_enabled_for_test_ = true;

// ==============================================================================
// 配置参数提取辅助
// ==============================================================================

namespace {

// 从 OperatorConfig 提取 vector<int>
std::vector<int> get_int_vector_param(
    const OperatorConfig& config, const std::string& key,
    const std::vector<int>& default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
            return *p;
        }
    } catch (...) {}
    return default_val;
}

// 从 OperatorConfig 提取 int
int get_int_param(
    const OperatorConfig& config, const std::string& key, int default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return *p;
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<int>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // anonymous namespace

// ==============================================================================
// setup：创建所有子算子
// ==============================================================================

mylib::result<void> DetectHeadOperator::setup(const OperatorConfig& config) {
    // 读取配置参数
    in_channels_list_ = get_int_vector_param(config, "in_channels_list", {});
    num_classes_ = get_int_param(config, "num_classes", 0);
    reg_max_ = get_int_param(config, "reg_max", 16);

    // 配置驱动：各尺度步长与 raw 输出块顺序（与 Yolov8Loss 解析同读，单一事实源）
    strides_ = get_int_vector_param(config, "strides", {8, 16, 32});
    auto bo_it = config.params.find("block_order");
    if (bo_it != config.params.end()) {
        try {
            if (auto s = std::any_cast<std::string>(&bo_it->second)) block_order_ = *s;
        } catch (...) {}
    }
    if (block_order_ != "reg_first" && block_order_ != "cls_first") {
        block_order_ = "cls_first";  // 未知顺序回退为历史布局
    }

    // 验证参数
    if (in_channels_list_.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: in_channels_list 为空");
    }
    if (num_classes_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: num_classes 必须 > 0");
    }
    if (reg_max_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: reg_max 必须 > 0");
    }

    cls_heads_.clear();
    reg_heads_.clear();

    // 为每个尺度创建分类头和回归头
    for (size_t i = 0; i < in_channels_list_.size(); ++i) {
        size_t in_ch = static_cast<size_t>(in_channels_list_[i]);
        if (in_ch == 0) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::setup: in_channels_list[" +
                std::to_string(i) + "] 为 0");
        }

        // 分类头：Conv2d(in_ch → num_classes, 1x1, stride=1, padding=0)
        // 使用无参构造 + setup(OperatorConfig) 路径，以注入 bias 初始化值
        // bias_init = -log((1-prior)/prior) ≈ -4.595（prior = 0.01）
        auto cls_head = std::make_shared<Conv2dOperator>();
        OperatorConfig cls_cfg;
        cls_cfg.params["in_channels"] = static_cast<int>(in_ch);
        cls_cfg.params["out_channels"] = num_classes_;
        cls_cfg.params["kernel_size"] = 1;
        cls_cfg.params["stride"] = 1;
        cls_cfg.params["padding"] = 0;
        cls_cfg.has_bias_init = true;
        cls_cfg.bias_init_value = -std::log((1.0f - 0.01f) / 0.01f);  // ≈ -4.5951
        auto cls_setup = cls_head->setup(cls_cfg);
        if (!cls_setup.ok()) {
            return mylib::result<void>::failure(
                cls_setup.error(),
                "DetectHeadOperator::setup: cls_head[" + std::to_string(i) +
                "] setup 失败: " + cls_setup.error_string());
        }
        cls_heads_.push_back(cls_head);
        add_sub_operator(cls_head);

        // 回归头：Conv2d(in_ch → reg_max*4, 1x1, stride=1, padding=0)
        auto reg_head = std::make_shared<Conv2dOperator>(
            in_ch, static_cast<size_t>(reg_max_ * 4), 1, 1, 0);
        reg_heads_.push_back(reg_head);
        add_sub_operator(reg_head);
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// forward：单输入兼容接口（不做实际计算）
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward(const Tensor& /*input*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::forward: 请使用 forward_multi 处理多尺度输入");
}

// ==============================================================================
// forward_multi：训练模式前向传播
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward_multi(
    const std::vector<Tensor>& inputs)
{
    // CPU 前向入口：本轮非 GPU 驻留，sync 走「无需取回」分支（C1）
    gpu_forward_valid_ = false;

    // 前置检查
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 算子未 setup");
    }
    if (inputs.size() != in_channels_list_.size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 输入数量(" +
            std::to_string(inputs.size()) + ")与尺度数量(" +
            std::to_string(in_channels_list_.size()) + ")不匹配");
    }

    // 验证输入形状
    for (size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i].ndim() != 4) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: 输入须为 4D [N,C,H,W]，" +
                std::to_string(i) + " 维度数为 " +
                std::to_string(inputs[i].ndim()));
        }
        if (static_cast<int>(inputs[i].dim(1)) != in_channels_list_[i]) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: inputs[" +
                std::to_string(i) + "] 通道数(" +
                std::to_string(inputs[i].dim(1)) + ")与期望(" +
                std::to_string(in_channels_list_[i]) + ")不匹配");
        }
    }

    size_t batch_size = inputs[0].dim(0);
    const bool reg_first = (block_order_ == "reg_first");
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;

    // 缓存各尺度输入形状 [N,C,H,W]（供 backward 拆分 4D 梯度，消灭尺寸反推）
    cached_input_shapes_.clear();
    for (size_t i = 0; i < inputs.size(); ++i) {
        cached_input_shapes_.push_back({inputs[i].dim(0), inputs[i].dim(1),
                                        inputs[i].dim(2), inputs[i].dim(3)});
    }

    // 1) 逐尺度整 batch 子头前向（子头 Conv2dOperator 支持 4D）：
    //    [N, C_in, H, W] → cls[N, num_classes, H, W] 与 reg[N, reg_max*4, H, W]
    std::vector<Tensor> cls_fwd(inputs.size()), reg_fwd(inputs.size());
    std::vector<size_t> spatial_per_scale(inputs.size());
    for (size_t i = 0; i < inputs.size(); ++i) {
        spatial_per_scale[i] = inputs[i].dim(2) * inputs[i].dim(3);
        auto c = cls_heads_[i]->forward(inputs[i]);
        if (!c.ok()) {
            return mylib::result<Tensor>::failure(c.error(),
                "DetectHeadOperator::forward_multi: cls_heads[" + std::to_string(i) +
                "] forward 失败: " + c.error_string());
        }
        cls_fwd[i] = std::move(c.value());
        auto r = reg_heads_[i]->forward(inputs[i]);
        if (!r.ok()) {
            return mylib::result<Tensor>::failure(r.error(),
                "DetectHeadOperator::forward_multi: reg_heads[" + std::to_string(i) +
                "] forward 失败: " + r.error_string());
        }
        reg_fwd[i] = std::move(r.value());
    }

    // 2) 按「样本外层 + 尺度内层 + [reg|cls]（按块顺序）」组装 1D 输出
    const size_t per_scale_total = reg_out + cls_out;
    size_t total_per_sample = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        total_per_sample += per_scale_total * spatial_per_scale[i];
    }
    core::aligned_vector<float> out_buf(static_cast<size_t>(batch_size) * total_per_sample);
    float* ob = out_buf.data();
    for (size_t n = 0; n < static_cast<size_t>(batch_size); ++n) {
        for (size_t i = 0; i < inputs.size(); ++i) {
            size_t sp = spatial_per_scale[i];
            const float* cs = cls_fwd[i].data() + n * cls_out * sp;
            const float* rs = reg_fwd[i].data() + n * reg_out * sp;
            if (reg_first) {
                std::copy(rs, rs + reg_out * sp, ob); ob += reg_out * sp;
                std::copy(cs, cs + cls_out * sp, ob); ob += cls_out * sp;
            } else {
                std::copy(cs, cs + cls_out * sp, ob); ob += cls_out * sp;
                std::copy(rs, rs + reg_out * sp, ob); ob += reg_out * sp;
            }
        }
    }

    Tensor output({out_buf.size()}, out_buf);
    return mylib::result<Tensor>::success(std::move(output));
}

// backward：不适用（DetectHead 有 3 个输入，应使用 backward_multi）
mylib::result<Tensor> DetectHeadOperator::backward(
    const Tensor& grad_output)
{
    // DetectHead 是多输入算子，backward 接口无法正确分发梯度到3个上游。
    // DAGTrainer 会直接调用 backward_multi，此方法仅作为接口兼容。
    core::aligned_vector<float> zero_grad(grad_output.size(), 0.0f);
    return mylib::result<Tensor>::success(Tensor(grad_output.shape(), std::move(zero_grad)));
}

// ==============================================================================
// backward_multi：按块顺序将 1D flat 梯度拆分回各尺度特征图的 4D 梯度
// 依赖 forward_multi 缓存的各尺度输入形状（cached_input_shapes_），不再尺寸反推。
// 通过子头 Conv2dOperator::backward 整 batch 回传子头权重梯度 + 上游 4D 梯度。
// ==============================================================================

mylib::result<std::vector<Tensor>> DetectHeadOperator::backward_multi(
    const Tensor& grad_output)
{
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 算子未 setup");
    }
    if (cached_input_shapes_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 需先调用 forward_multi（未缓存输入形状）");
    }

    const size_t num_scales = cached_input_shapes_.size();
    const size_t N = cached_input_shapes_[0][0];
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;
    const bool reg_first = (block_order_ == "reg_first");
    const float* gd = grad_output.data();
    const size_t grad_size = grad_output.size();

    // 各尺度空间大小与期望梯度总长（与 forward_multi 组装布局一致）
    std::vector<size_t> sp(num_scales);
    size_t total = 0;
    for (size_t s = 0; s < num_scales; ++s) {
        sp[s] = cached_input_shapes_[s][2] * cached_input_shapes_[s][3];
        total += N * (cls_out + reg_out) * sp[s];
    }
    if (grad_size < total) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 梯度规模不一致（" +
            std::to_string(grad_size) + " < " + std::to_string(total) + "）");
    }

    std::vector<Tensor> result;
    result.reserve(num_scales);
    for (size_t s = 0; s < num_scales; ++s) {
        const size_t H = cached_input_shapes_[s][2];
        const size_t W = cached_input_shapes_[s][3];
        const size_t sps = sp[s];
        core::aligned_vector<float> cls_g(N * cls_out * sps, 0.0f);
        core::aligned_vector<float> reg_g(N * reg_out * sps, 0.0f);

        // 从 1D 梯度按「样本外层 + 尺度内层 + [reg|cls]」提取第 s 尺度的 cls/reg 梯度
        size_t pos = 0;
        for (size_t n = 0; n < N; ++n) {
            for (size_t q = 0; q < num_scales; ++q) {
                const size_t qs = sp[q];
                if (q == s) {
                    if (reg_first) {
                        std::copy(gd + pos, gd + pos + reg_out * qs,
                                  reg_g.data() + n * reg_out * qs);
                        std::copy(gd + pos + reg_out * qs, gd + pos + (reg_out + cls_out) * qs,
                                  cls_g.data() + n * cls_out * qs);
                    } else {
                        std::copy(gd + pos, gd + pos + cls_out * qs,
                                  cls_g.data() + n * cls_out * qs);
                        std::copy(gd + pos + cls_out * qs, gd + pos + (cls_out + reg_out) * qs,
                                  reg_g.data() + n * reg_out * qs);
                    }
                }
                pos += (cls_out + reg_out) * qs;
            }
        }

        // 子头整 batch 反向：更新子头权重梯度并得到上游 [N, in_ch, H, W] 梯度
        Tensor cls4d({N, cls_out, H, W}, std::move(cls_g));
        Tensor reg4d({N, reg_out, H, W}, std::move(reg_g));
        auto dx_cls = cls_heads_[s]->backward(cls4d);
        if (!dx_cls.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(dx_cls.error(),
                "DetectHeadOperator::backward_multi: cls_heads[" + std::to_string(s) +
                "] backward 失败: " + dx_cls.error_string());
        }
        auto dx_reg = reg_heads_[s]->backward(reg4d);
        if (!dx_reg.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(dx_reg.error(),
                "DetectHeadOperator::backward_multi: reg_heads[" + std::to_string(s) +
                "] backward 失败: " + dx_reg.error_string());
        }
        // 该尺度特征图同时是 cls 与 reg 头的输入，上游梯度为二者之和
        auto sum = dx_cls.value().add(dx_reg.value());
        if (!sum.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(sum.error(),
                "DetectHeadOperator::backward_multi: dx 累加失败: " + sum.message());
        }
        result.push_back(sum.value());
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(result));
}

// ==============================================================================
// GPU 阶段 1：forward_multi_device + Prologue/Epilogue/sync 钩子
// ==============================================================================

// 纯 CPU 多输入回退（唯一出口）：把仍缺的 GPU 输入下载后走 forward_multi。
// 调用方契约（dag_trainer）：非全 GPU 时已 end_batch_for_cpu ⇒ 本函数内下载在批外。
// 全 GPU 时 GPU 路径失败**不得**在此下载（批可能仍开着）—— 由调用方返回 failure
// 后走既有关批 + get_as_cpu_multi 出口。
namespace {

// 从 ComputeInput 解析 4D 形状；成功时 filled=true
bool resolve_input_shape(const gpu::ComputeInput& in, std::vector<size_t>& out) {
    if (in.has_gpu() && in.gpu.has_shape() && in.gpu.shape().size() == 4) {
        out = in.gpu.shape();
        return true;
    }
    if (in.has_cpu() && in.cpu.ndim() == 4) {
        out = {in.cpu.dim(0), in.cpu.dim(1), in.cpu.dim(2), in.cpu.dim(3)};
        return true;
    }
    return false;
}

} // anonymous namespace

mylib::result<gpu::ComputeOutput>
DetectHeadOperator::forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) {
    // 每轮入口重置 GPU 前向判据（C1：不可用上轮闩锁）
    gpu_forward_valid_ = false;

    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available()
        && !cls_heads_.empty() && !reg_heads_.empty()
        && inputs.size() == in_channels_list_.size()
        && num_scales() >= 1 && num_scales() <= 4;

    // 非全 GPU / 入口条件不满足 → 纯 CPU 回退（C1）
    bool all_gpu = !inputs.empty();
    for (auto& in : inputs) {
        if (!in.has_gpu()) { all_gpu = false; break; }
    }

    auto cpu_fallback = [&]() -> mylib::result<gpu::ComputeOutput> {
        diagnostics::note_gpu_fallback(
            "detect_head",
            want_gpu && all_gpu
                ? "forward_multi_device GPU 路径失败 → 纯 CPU 多输入"
                : "forward_multi_device 非全 GPU/入口不满足 → 纯 CPU 多输入");
        std::vector<Tensor> cpu_inputs;
        cpu_inputs.reserve(inputs.size());
        for (auto& in : inputs) {
            if (in.has_cpu()) {
                cpu_inputs.push_back(in.cpu);
            } else if (in.has_gpu()) {
                gpu::GpuTensor copy = in.gpu.share_buffer();
                if (!ctx.download_from_gpu(copy)) {
                    return mylib::result<gpu::ComputeOutput>::failure(
                        mylib::error_code::internal_error,
                        "DetectHead forward_multi_device: GPU 输入下载失败");
                }
                Tensor t;
                if (copy.has_shape() && !copy.shape().empty()) {
                    t = Tensor(copy.shape());
                    const size_t n = std::min(t.size(), copy.host_data().size());
                    if (n > 0) {
                        std::copy(copy.host_data().begin(),
                                  copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
                                  t.data());
                    }
                } else {
                    t = Tensor({copy.host_data().size()});
                    if (!copy.host_data().empty()) {
                        std::copy(copy.host_data().begin(), copy.host_data().end(),
                                  t.data());
                    }
                }
                cpu_inputs.push_back(std::move(t));
            } else {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "DetectHead forward_multi_device: 输入无数据");
            }
        }
        auto r = forward_multi(cpu_inputs);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        LayoutKind layout = inputs.empty() ? LayoutKind::image : inputs[0].layout;
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), layout));
    };

    if (!want_gpu || !all_gpu) {
        return cpu_fallback();
    }

    // ── GPU 路径：全 GPU 输入，设备下发给 6 个 1x1 头 ──
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& h : cls_heads_) push_device(h.get());
    for (auto& h : reg_heads_) push_device(h.get());

    // 形状解析（GPU 链唯一可靠供源 = GpuTensor 携带的 4D shape）
    const size_t n_scales = inputs.size();
    const size_t N = 0; // 从 shape[0] 读，见下
    (void)N;
    std::vector<std::vector<size_t>> shapes(n_scales);
    std::vector<size_t> spatial(n_scales);
    size_t batch = 0;
    for (size_t i = 0; i < n_scales; ++i) {
        if (!resolve_input_shape(inputs[i], shapes[i])) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入[" + std::to_string(i) + "]缺少 4D shape");
        }
        if (static_cast<int>(shapes[i][1]) != in_channels_list_[i]) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入[" + std::to_string(i) + "]通道数不匹配");
        }
        if (i == 0) batch = shapes[i][0];
        else if (shapes[i][0] != batch) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 各尺度 batch 不一致");
        }
        spatial[i] = shapes[i][2] * shapes[i][3];
        if (batch == 0 || spatial[i] == 0) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入尺寸为 0");
        }
    }

    // 逐尺度 cls/reg 头 GPU 前向（1x1 Conv 的 forward_device）
    std::vector<gpu::GpuTensor> cls_g(n_scales), reg_g(n_scales);
    for (size_t i = 0; i < n_scales; ++i) {
        gpu::ComputeInput ci = gpu::ComputeInput::from_gpu(inputs[i].gpu, inputs[i].layout);
        auto cr = cls_heads_[i]->forward_device(ci);
        if (!cr.ok() || !cr.value().has_gpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                cr.ok() ? mylib::error_code::invalid_argument : cr.error(),
                "DetectHead GPU: cls_heads[" + std::to_string(i) + "] 前向失败或降级: "
                + (cr.ok() ? std::string("返回 CPU 结果") : cr.message()));
        }
        cls_g[i] = cr.value().gpu.share_buffer();
        auto rr = reg_heads_[i]->forward_device(ci);
        if (!rr.ok() || !rr.value().has_gpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                rr.ok() ? mylib::error_code::invalid_argument : rr.error(),
                "DetectHead GPU: reg_heads[" + std::to_string(i) + "] 前向失败或降级: "
                + (rr.ok() ? std::string("返回 CPU 结果") : rr.message()));
        }
        reg_g[i] = rr.value().gpu.share_buffer();
    }

    // 组装几何：与 CPU forward_multi 同构
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;
    const bool reg_first = (block_order_ == "reg_first");
    size_t total_per_sample = 0;
    for (size_t i = 0; i < n_scales; ++i) {
        total_per_sample += (cls_out + reg_out) * spatial[i];
    }
    const size_t total_out = batch * total_per_sample;
    if (total_out == 0 || total_out > 0x7fffffffull) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "DetectHead GPU: 组装输出长度非法");
    }

    // 分配输出 + dispatch 组装 shader
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, total_out, inputs[0].layout)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "DetectHead GPU: 无 dispatcher");
    }

    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_detect_assemble_hlsl
        : gpu::shaders::k_detect_assemble_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    // 与 GLSL/HLSL 变体分名（shader 缓存键只认 name，见 concat 同款约束）
    cfg.name = (ctx.backend() == rhi::backend_type::directx12)
        ? "detect_assemble_hlsl" : "detect_assemble_gl";
    std::vector<uint32_t> sp_pc(4, 0);
    for (size_t i = 0; i < n_scales && i < 4; ++i) {
        sp_pc[i] = static_cast<uint32_t>(spatial[i]);
    }
    cfg.push_constants = {
        static_cast<uint32_t>(total_out),          // [0]
        static_cast<uint32_t>(batch),              // [1]
        static_cast<uint32_t>(cls_out),            // [2]
        static_cast<uint32_t>(reg_out),            // [3]
        reg_first ? 1u : 0u,                       // [4]
        static_cast<uint32_t>(n_scales),           // [5]
        static_cast<uint32_t>(total_per_sample),   // [6]
        sp_pc[0], sp_pc[1], sp_pc[2], sp_pc[3]     // [7..10]
    };

    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 9; ++i) {
        bindings.push_back({static_cast<uint32_t>(i),
                            rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 设置组装着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 创建组装描述符集失败");
    }

    // 绑定：u0..u7 = cls0,reg0,cls1,reg1,...；未用槽位绑输出避免 validation error
    for (int slot = 0; slot < 8; ++slot) {
        const size_t scale = static_cast<size_t>(slot) / 2;
        const bool is_reg = (slot % 2) == 1;
        gpu::GpuTensor* src = nullptr;
        if (scale < n_scales) {
            src = is_reg ? &reg_g[scale] : &cls_g[scale];
        }
        if (src && src->has_gpu_buffer()) {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &const_cast<std::shared_ptr<rhi::buffer>&>(src->buffer()),
                rhi::descriptor_type::storage_buffer);
        } else {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &out.buffer(),
                rhi::descriptor_type::storage_buffer);
        }
    }
    disp->bind_buffer(8, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total_out), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 组装 dispatch 失败: " + dr.error_message);
    }

    // 供 CPU 反向拆分 4D 梯度（与 forward_multi 同一缓存）
    cached_input_shapes_ = shapes;
    out.set_shape({total_out});
    gpu_forward_valid_ = true;
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(out), inputs[0].layout));
}

// T-P1A Prologue：递归预热带参子算子（6 个 1x1 Conv 的权重驻留）
void DetectHeadOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}

// T-P1B Epilogue：递归 flush 子算子 pending 参数梯度
//（阶段 1 头反向走 CPU 时子算子无 pending；为阶段 2 GPU 反向预留同一出口）
void DetectHeadOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}

// N3：递归收集 pending 指针（阶段 1 恒空；阶段 2 预留）
void DetectHeadOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}

// N3：递归完结
void DetectHeadOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}

// T-P1B：递归丢弃子算子 pending 参数梯度
void DetectHeadOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}

// 回退 CPU backward 前按需补各头 CPU 反向缓存。
// 阶段 1：前向 GPU 驻留时头缓存可能为空（from_gpu 无 host 镜像）；
// 由各 Conv2d 从自身 gpu_input_cache_ 惰性下载重建。
bool DetectHeadOperator::sync_cpu_backward_cache_from_gpu() {
    // 本轮前向就是 CPU 路径（forward_multi 已填好各头缓存）→ 无需取回
    if (!gpu_forward_valid_) return true;
    // GPU 前向：cached_input_shapes_ 已在成功分支写入；各头自行 sync
    if (cached_input_shapes_.empty()) return false;
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}

// ==============================================================================
// type
// ==============================================================================

std::string DetectHeadOperator::type() const {
    return "detect_head";
}

// ==============================================================================
// serialize / deserialize（复合算子不直接序列化）
// ==============================================================================

mylib::result<std::string> DetectHeadOperator::serialize() const {
    return mylib::result<std::string>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::serialize: 复合算子不支持直接序列化");
}

mylib::result<void> DetectHeadOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::deserialize: 复合算子不支持直接反序列化");
}

// ==============================================================================
// DFL 解码
// ==============================================================================

core::aligned_vector<float> DetectHeadOperator::dfl_decode(
    const core::aligned_vector<float>& distribution, int reg_max)
{
    // distribution 大小应为 4 * reg_max
    // 对每个坐标 (cx, cy, w, h)：
    //   dist = distribution[coord * reg_max .. (coord+1) * reg_max]
    //   softmax → prob
    //   加权求和 val = sum(j * prob[j])，j = 0..reg_max-1

    core::aligned_vector<float> result(4, 0.0f);

    if (static_cast<int>(distribution.size()) < 4 * reg_max || reg_max <= 0) {
        return result;
    }

    for (int coord = 0; coord < 4; ++coord) {
        const float* dist = distribution.data() + coord * reg_max;

        // 数值稳定的 softmax
        float max_val = dist[0];
        for (int j = 1; j < reg_max; ++j) {
            if (dist[j] > max_val) max_val = dist[j];
        }

        float sum_exp = 0.0f;
        core::aligned_vector<float> prob(static_cast<size_t>(reg_max));
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] = std::exp(dist[j] - max_val);
            sum_exp += prob[static_cast<size_t>(j)];
        }
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] /= sum_exp;
        }

        // 加权求和
        float val = 0.0f;
        for (int j = 0; j < reg_max; ++j) {
            val += static_cast<float>(j) * prob[static_cast<size_t>(j)];
        }
        result[static_cast<size_t>(coord)] = val;
    }

    return result;
}

// ==============================================================================
// NMS（非极大值抑制）
// ==============================================================================

std::vector<DetectHeadOperator::Detection> DetectHeadOperator::nms(
    const std::vector<Detection>& detections, float iou_threshold)
{
    if (detections.empty()) return {};

    // 按分数降序排序
    auto sorted = detections;
    std::sort(sorted.begin(), sorted.end(),
              [](const Detection& a, const Detection& b) {
                  return a.score > b.score;
              });

    std::vector<bool> suppressed(sorted.size(), false);
    std::vector<Detection> result;

    for (size_t i = 0; i < sorted.size(); ++i) {
        if (suppressed[i]) continue;
        result.push_back(sorted[i]);

        for (size_t j = i + 1; j < sorted.size(); ++j) {
            if (suppressed[j]) continue;
            // 只对同一类别做 NMS
            if (sorted[i].class_id != sorted[j].class_id) continue;

            // 计算 IoU（两框均为 ltrb）
            float x1 = std::max(sorted[i].l, sorted[j].l);
            float y1 = std::max(sorted[i].t, sorted[j].t);
            float x2 = std::min(sorted[i].r, sorted[j].r);
            float y2 = std::min(sorted[i].b, sorted[j].b);

            float inter_w = std::max(0.0f, x2 - x1);
            float inter_h = std::max(0.0f, y2 - y1);
            float inter = inter_w * inter_h;

            float area_i = (sorted[i].r - sorted[i].l) * (sorted[i].b - sorted[i].t);
            float area_j = (sorted[j].r - sorted[j].l) * (sorted[j].b - sorted[j].t);
            float union_area = area_i + area_j - inter;
            float iou = (union_area > 1e-7f) ? (inter / union_area) : 0.0f;

            if (iou > iou_threshold) {
                suppressed[j] = true;
            }
        }
    }

    return result;
}

// ==============================================================================
} // namespace AI::neural_network::operators
