// pose_head_operator.cpp - YOLOv8-pose 关键点头复合算子实现（CPU 前向 + 训练态反向 + GPU 常驻）
//
// 结构（纯由 IR params 构造自身，C11-④；见 pose_head_operator.h 的契约说明）：
//   for s in [0, 3):
//     branch_depth-1 层 ConvBnSiLU(3×3, in=in_channels_list[s] 或上一层输出,
//                                  out=cbs_channels[s*bd+b], stride=1, pad=1)
//     + 1 层 Conv2d(1×1, in=cbs_channels[s*bd+bd-2], out=cbs_channels[s*bd+bd-1],
//                   stride=1, pad=0，末层无激活)
//   cbs_channels 是 scale-major 展平（T2 遗留风险口径；每尺度 branch_depth 项，
//   末项 = 3K 尾通道，与 kpt_channels 互为自证）。
//
// 前向（decode_folded=true ⇒ 输出即 letterbox 像素 + vis 已 sigmoid）：
//   逐尺度 conv 输出 [N,3K,H,W] （= 图内逐尺度 Reshape [0|1,3K,-1] 的数据面）
//   → 跨尺度按 s 升序 concat（图内 Concat axis=2）
//   → 图内 (2*pred + anchor-0.5) * stride 与 sigmoid(vis) 的解码
//   → [N,3K,A]，通道序 = k0_x,k0_y,k0_vis,k1_x,...（与 output0 的 kpt 段逐行对应）。
//   anchor 网格按图实测常量口径：x 索引 = col、y 索引 = row（行优先展开；
//   matcher.cpp:1340-1372 对 [2,A] anchor 常量做过逐项自证）。
//   解码运算顺序与 ONNX 图逐节点一致（Mul 2 → Add grid → Mul stride；Sigmoid 一次），
//   以便误差只来自卷积核实现差异，不含公式改写。
//
// 训练态/GPU 边界（T2 起）：
// - supports_gpu()=true：forward_multi_device 逐尺度子链 GPU 前向 + pose_decode 着色器；
//   backward_gpu_multi_tensor 走 pose_decode_bwd 反解码 + 逐尺度逆序子链 GPU 反向；
// - CPU 反向：backward_multi 反解码 + 逐尺度逆序子链反向（训练态）；
// - 单输入 forward 与单输出 backward 仍返回确定性 failure（多尺度复合头）；
// - GPU 失败由会话按既有通道回退 CPU 并计数（sync_cpu_backward_cache_from_gpu 会从
//   cached_raw_gpu_ 重建 CPU 反向所需的 cached_raw_）。
//
// vis 通道反向口径：缺省按 sigmoid 导数 v(1-v)；当 setup 参数
// kpt_vis_grad_logit_space=true（训练 plan 由 apply_task_head_specs 注入）时直通上游
// 梯度（上游已是 logit 空间 p-v，与 loss.kpt_vis_is_probability 成对）。
//
// 全程 mylib::result，不抛异常；结构无模型名/类别数/关键点数特判（C11）。

#include "AI/neural_network/operators/pose_head_operator.h"

#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/pose_decode_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace AI::neural_network::operators {

namespace {

// 三尺度契约：与 T3 pose_head.shape_fn（lower.cpp:229-240）的「strides /
// in_channels_list 各 3 项」「cbs_channels 长度 = branch_depth × 3」同一口径。
// 这是 pose 头的结构契约（三尺度特征图 + 跨尺度 concat），不是某个模型的类别数特判。
constexpr int kPoseScales = 3;
// 关键点每点 D=3（x/y/vis）是 kpt_shape 的通用契约（lower.cpp:218-222 同口径）。
constexpr int kKptDims = 3;

// 从 OperatorConfig 提取 vector<int>（compile 的 param_to_any 把 int64_list 转成
// vector<int>；此处再兼容 int64/double 列表，避免外部构造路径的类型差异被静默忽略）
bool get_int_vector_param(const OperatorConfig& config, const char* key,
                          std::vector<int>& out) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return false;
    try {
        if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
            out = *p;
            return true;
        }
        if (auto p = std::any_cast<std::vector<std::int64_t>>(&it->second)) {
            out.clear();
            out.reserve(p->size());
            for (std::int64_t x : *p) out.push_back(static_cast<int>(x));
            return true;
        }
        if (auto p = std::any_cast<std::vector<double>>(&it->second)) {
            out.clear();
            out.reserve(p->size());
            for (double x : *p) out.push_back(static_cast<int>(std::lround(x)));
            return true;
        }
    } catch (...) {
    }
    return false;
}

// 从 OperatorConfig 提取 int（兼容 int/int64/double）
int get_int_param(const OperatorConfig& config, const char* key, int default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second)) return *p;
        if (auto p = std::any_cast<std::int64_t>(&it->second)) {
            return static_cast<int>(*p);
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<int>(std::lround(*p));
        }
    } catch (...) {
    }
    return default_val;
}

// 从 OperatorConfig 提取 bool（兼容 bool/int/int64/double）
bool get_bool_param(const OperatorConfig& config, const char* key, bool default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<bool>(&it->second)) return *p;
        if (auto p = std::any_cast<int>(&it->second)) return *p != 0;
        if (auto p = std::any_cast<std::int64_t>(&it->second)) return *p != 0;
        if (auto p = std::any_cast<double>(&it->second)) return *p != 0.0;
    } catch (...) {
    }
    return default_val;
}

std::string join_ints(const std::vector<int>& v) {
    std::string s = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        s += (i ? "," : "") + std::to_string(v[i]);
    }
    return s + "]";
}

} // anonymous namespace

// ==============================================================================
// setup：读取 IR params，校验自洽边界，真建每尺度子算子链
// ==============================================================================

mylib::result<void> PoseHeadOperator::setup(const OperatorConfig& config) {
    auto fail = [](const std::string& m) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "PoseHeadOperator::setup: " + m);
    };

    // ── 1) 参数读取（未知键一律忽略：T4 多任务流程注入的 class_kpt_offset /
    //      class_kpt_channels / species_kpt_channels / loss_mask_shape 不参与前向）──
    kpt_channels_ = get_int_param(config, "kpt_channels", 0);
    std::vector<int> kpt_shape;
    const bool has_kpt_shape = get_int_vector_param(config, "kpt_shape", kpt_shape);
    const bool has_strides = get_int_vector_param(config, "strides", strides_);
    const bool has_in_channels =
        get_int_vector_param(config, "in_channels_list", in_channels_list_);
    branch_depth_ = get_int_param(config, "branch_depth", 0);
    const bool has_cbs = get_int_vector_param(config, "cbs_channels", cbs_channels_);
    decode_folded_ = get_bool_param(config, "decode_folded", false);
    vis_grad_logit_space_ = get_bool_param(config, "kpt_vis_grad_logit_space", false);

    // ── 2) 边界（任一不自洽 ⇒ 确定性失败；报文含实际值与期望值）──
    if (!decode_folded_) {
        return fail("decode_folded 必须为 true（图内已解码的输出："
                    "输出即 letterbox 像素 + vis 已 sigmoid；C7 禁止下游二次解码）");
    }
    if (kpt_channels_ <= 0) {
        return fail("kpt_channels=" + std::to_string(kpt_channels_) +
                    " 必须为正（= 3K）");
    }
    if (!has_kpt_shape || kpt_shape.size() != 2) {
        return fail("kpt_shape 缺失或长度不是 2（须为 [K,3]）");
    }
    if (kpt_shape[1] != kKptDims) {
        return fail("kpt_shape 必须是 [K,3]（每点 x/y/vis 三通道），实际 [" +
                    std::to_string(kpt_shape[0]) + "," +
                    std::to_string(kpt_shape[1]) + "]");
    }
    if (kpt_shape[0] < 1) {
        return fail("kpt_shape[0]（K）=" + std::to_string(kpt_shape[0]) +
                    " 必须是正整数");
    }
    kpt_points_ = kpt_shape[0];
    const int want_channels = kpt_points_ * kKptDims;
    if (kpt_channels_ != want_channels) {
        return fail("kpt_channels=" + std::to_string(kpt_channels_) +
                    " 与 kpt_shape=[" + std::to_string(kpt_points_) + ",3] 不互洽" +
                    "（期望 3K=" + std::to_string(want_channels) + "）");
    }
    if (!has_strides || strides_.size() != static_cast<std::size_t>(kPoseScales)) {
        return fail("strides 缺失或不是三尺度（期望 " + std::to_string(kPoseScales) +
                    " 项，实际 " + std::to_string(strides_.size()) + " 项）");
    }
    for (int s = 0; s < kPoseScales; ++s) {
        if (strides_[s] <= 0) {
            return fail("strides[" + std::to_string(s) + "]=" +
                        std::to_string(strides_[s]) + " 必须为正");
        }
    }
    if (!has_in_channels ||
        in_channels_list_.size() != static_cast<std::size_t>(kPoseScales)) {
        return fail("in_channels_list 缺失或不是三尺度（期望 " +
                    std::to_string(kPoseScales) + " 项，实际 " +
                    std::to_string(in_channels_list_.size()) + " 项）");
    }
    for (int s = 0; s < kPoseScales; ++s) {
        if (in_channels_list_[s] <= 0) {
            return fail("in_channels_list[" + std::to_string(s) + "]=" +
                        std::to_string(in_channels_list_[s]) + " 必须为正");
        }
    }
    if (branch_depth_ < 1) {
        return fail("branch_depth=" + std::to_string(branch_depth_) +
                    " 必须是正整数（≥1：CBS×(branch_depth-1) + 1×1 尾）");
    }
    const std::size_t want_cbs = static_cast<std::size_t>(kPoseScales) *
                                 static_cast<std::size_t>(branch_depth_);
    if (!has_cbs || cbs_channels_.size() != want_cbs) {
        return fail("cbs_channels 缺失或长度 " + std::to_string(cbs_channels_.size()) +
                    " 与 3×branch_depth=" + std::to_string(want_cbs) + " 不一致");
    }
    for (int s = 0; s < kPoseScales; ++s) {
        const std::size_t base = static_cast<std::size_t>(s) *
                                 static_cast<std::size_t>(branch_depth_);
        const int tail_out = cbs_channels_[base +
                                           static_cast<std::size_t>(branch_depth_) - 1];
        if (tail_out != kpt_channels_) {
            return fail("尺度 " + std::to_string(s) + " 的尾层通道 " +
                        std::to_string(tail_out) + " != kpt_channels=" +
                        std::to_string(kpt_channels_) +
                        "（cbs_channels 末项必须 = 3K；实际 cbs_channels=" +
                        join_ints(cbs_channels_) + "）");
        }
    }

    // ── 3) 真建子算子（每尺度 branch_depth-1 层 CBS + 1 层 1×1 Conv 尾）──
    branches_.clear();
    ready_ = false;
    for (int s = 0; s < kPoseScales; ++s) {
        const std::size_t base = static_cast<std::size_t>(s) *
                                 static_cast<std::size_t>(branch_depth_);
        std::vector<std::shared_ptr<OperatorBase>> layers;
        int in_ch = in_channels_list_[s];
        for (int b = 0; b + 1 < branch_depth_; ++b) {
            const int out_ch = cbs_channels_[base + static_cast<std::size_t>(b)];
            if (out_ch <= 0) {
                return fail("cbs_channels[" + std::to_string(base + b) + "]=" +
                            std::to_string(out_ch) + " 必须为正（尺度 " +
                            std::to_string(s) + " 第 " + std::to_string(b) + " 层）");
            }
            auto cbs = std::make_shared<ConvBnSiLUOperator>();
            OperatorConfig cbs_cfg;
            cbs_cfg.params["in_channels"] = in_ch;
            cbs_cfg.params["out_channels"] = out_ch;
            cbs_cfg.params["kernel_size"] = 3;
            cbs_cfg.params["stride"] = 1;
            cbs_cfg.params["padding"] = 1;
            auto r = cbs->setup(cbs_cfg);
            if (!r.ok()) {
                return mylib::result<void>::failure(
                    r.error(), "PoseHeadOperator::setup: 尺度 " + std::to_string(s) +
                                   " 第 " + std::to_string(b) +
                                   " 层 ConvBnSiLU setup 失败: " + r.message());
            }
            layers.push_back(cbs);
            in_ch = out_ch;
        }
        // 尾层 1×1 Conv（无激活、保留 bias；与图内 cv4.s.<n> 的最后一个 Conv 对应）
        const int tail_out = cbs_channels_[base +
                                           static_cast<std::size_t>(branch_depth_) - 1];
        auto tail = std::make_shared<Conv2dOperator>();
        OperatorConfig tail_cfg;
        tail_cfg.params["in_channels"] = in_ch;
        tail_cfg.params["out_channels"] = tail_out;
        tail_cfg.params["kernel_size"] = 1;
        tail_cfg.params["stride"] = 1;
        tail_cfg.params["padding"] = 0;
        auto tr = tail->setup(tail_cfg);
        if (!tr.ok()) {
            return mylib::result<void>::failure(
                tr.error(), "PoseHeadOperator::setup: 尺度 " + std::to_string(s) +
                                " 尾层 Conv2d setup 失败: " + tr.message());
        }
        layers.push_back(tail);

        // 注册到复合算子基类（参数/BN 统计按 scale-major 同序递归收集，
        // 与前端权重包 push 序一致：每 CBS [W,b,gamma,beta]，尾层 [W,b]）
        for (auto& layer : layers) add_sub_operator(layer);
        branches_.push_back(std::move(layers));
    }

    ready_ = true;
    return mylib::result<void>::success();
}

// ==============================================================================
// forward：单输入兼容接口（多尺度复合头，单输入无意义）
// ==============================================================================

mylib::result<Tensor> PoseHeadOperator::forward(const Tensor& /*input*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "PoseHeadOperator::forward: 请使用 forward_multi 处理三尺度输入");
}

// ==============================================================================
// forward_multi：三尺度特征图 → 已解码关键点 [N, 3K, A]
// ==============================================================================

mylib::result<Tensor> PoseHeadOperator::forward_multi(
    const std::vector<Tensor>& inputs) {
    if (!ready_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "PoseHeadOperator::forward_multi: 算子未 setup");
    }
    if (inputs.size() != static_cast<std::size_t>(kPoseScales)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "PoseHeadOperator::forward_multi: 输入数量(" +
                std::to_string(inputs.size()) + ")与三尺度(" +
                std::to_string(kPoseScales) + ")不匹配");
    }

    // ── 按通道数匹配三尺度（不假定入参顺序；通道是逐尺度唯一标识）──
    std::vector<int> scale_of(inputs.size(), -1);
    std::vector<bool> taken(static_cast<std::size_t>(kPoseScales), false);
    std::size_t batch = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const Tensor& t = inputs[i];
        if (t.ndim() != 4) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "PoseHeadOperator::forward_multi: 输入[" + std::to_string(i) +
                    "] 须为 4D [N,C,H,W]，实际维度数 " + std::to_string(t.ndim()));
        }
        if (i == 0) {
            batch = t.dim(0);
        } else if (t.dim(0) != batch) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "PoseHeadOperator::forward_multi: 输入[" + std::to_string(i) +
                    "] 批大小 " + std::to_string(t.dim(0)) + " 与输入[0] " +
                    std::to_string(batch) + " 不一致");
        }
        const int ch = static_cast<int>(t.dim(1));
        int matched = -1;
        for (int s = 0; s < kPoseScales; ++s) {
            if (in_channels_list_[s] != ch) continue;
            if (taken[static_cast<std::size_t>(s)]) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "PoseHeadOperator::forward_multi: 通道数 " + std::to_string(ch) +
                        " 被多个输入重复命中尺度 " + std::to_string(s) +
                        "（无法唯一匹配）");
            }
            matched = s;
            break;
        }
        if (matched < 0) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "PoseHeadOperator::forward_multi: 输入[" + std::to_string(i) +
                    "] 通道数 " + std::to_string(ch) + " 不在 in_channels_list=" +
                    join_ints(in_channels_list_) + " 中（无法匹配尺度）");
        }
        taken[static_cast<std::size_t>(matched)] = true;
        scale_of[i] = matched;
    }

    // ── 逐尺度分支前向：输入 → (CBS×n + 1×1 尾) → [N, 3K, H_s, W_s] ──
    // T10-OPT2：原实现 Tensor cur = inputs[i]; 会深拷贝整张 4D 特征图（首层输入
    // 只读、无需拥有），本改动改为「首层直接用输入引用、仅在其后持有输出」。
    // 位级等价：卷积读的是同一份数据、同一运算次序，不产生新的浮点路径。
    std::vector<Tensor> feat(static_cast<std::size_t>(kPoseScales));
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const int s = scale_of[i];
        const auto& layers = branches_[static_cast<std::size_t>(s)];
        if (layers.empty()) {
            // 空链（branch_depth=0 的退化配置）：输出即输入，保持原语义的拷贝。
            feat[static_cast<std::size_t>(s)] = inputs[i];
            continue;
        }
        Tensor owned;                       // 第一层输出之后才需要拥有的缓冲
        const Tensor* cur = &inputs[i];     // 首层输入：只读借用，免一次整图拷贝
        for (std::size_t b = 0; b < layers.size(); ++b) {
            auto r = layers[b]->forward(*cur);
            if (!r.ok()) {
                return mylib::result<Tensor>::failure(
                    r.error(), "PoseHeadOperator::forward_multi: 尺度 " +
                                   std::to_string(s) + " 第 " + std::to_string(b) +
                                   " 层 forward 失败: " + r.message());
            }
            owned = std::move(r).value();
            cur = &owned;
        }
        feat[static_cast<std::size_t>(s)] = std::move(owned);
    }

    // ── 几何：逐尺度 H/W/A（A_s = H_s × W_s），A = Σ A_s（图内 Concat axis=2 的末轴）──
    // 尺度序 = s 升序（与图内 cv4.0/1/2 的 Concat 输入序一致，与入参顺序无关）。
    std::vector<std::size_t> hs(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> ws(static_cast<std::size_t>(kPoseScales), 0);
    std::size_t anchors = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const int s = scale_of[i];
        hs[static_cast<std::size_t>(s)] = inputs[i].dim(2);
        ws[static_cast<std::size_t>(s)] = inputs[i].dim(3);
    }
    for (int s = 0; s < kPoseScales; ++s) {
        const std::size_t h = hs[static_cast<std::size_t>(s)];
        const std::size_t w = ws[static_cast<std::size_t>(s)];
        if (h == 0 || w == 0) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "PoseHeadOperator::forward_multi: 尺度 " + std::to_string(s) +
                    " 的空间尺寸为 0（" + std::to_string(h) + "×" +
                    std::to_string(w) + "）");
        }
        if (static_cast<int>(feat[static_cast<std::size_t>(s)].dim(1)) !=
            kpt_channels_) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error,
                "PoseHeadOperator::forward_multi: 尺度 " + std::to_string(s) +
                    " 分支输出通道 " +
                    std::to_string(feat[static_cast<std::size_t>(s)].dim(1)) +
                    " != kpt_channels=" + std::to_string(kpt_channels_));
        }
        anchors += h * w;
    }

    // ── 解码（逐字复现图内 kpts_decode）：[N,3K,A] ──
    // 对每个锚点 a（尺度内行优先 j = row*w + col）：
    //   x = (2*x_raw + col) * stride、y = (2*y_raw + row) * stride、vis = sigmoid(vis_raw)
    // 运算顺序与 ONNX 图逐节点一致（Mul 2 → Add 网格 → Mul stride），浮点舍入点不变。
    Tensor out({batch, static_cast<std::size_t>(kpt_channels_), anchors});
    float* od = out.data();
    const std::size_t A = anchors;
    std::size_t a_base = 0;
    // T10-OPT1：anchor 网格（col/row）只与锚点索引 j 有关，与关键点 k 无关 ⇒ 每尺度
    // 预算一次、跨 k 复用。原式在 k 循环内对每个 j 重算 j%w 与 j/w（同一 j 被算
    // kpt_points_ 次），本改动只把这 17 倍重复的整数除法/取模提到循环外。
    // 位级等价：col/row 仍是 j%w、j/w 的精确整数值再转 float，浮点运算次序不变。
    std::vector<float> grid_col, grid_row;
    for (int s = 0; s < kPoseScales; ++s) {
        const std::size_t h = hs[static_cast<std::size_t>(s)];
        const std::size_t w = ws[static_cast<std::size_t>(s)];
        const std::size_t sp = h * w;
        const float stride = static_cast<float>(strides_[s]);
        const Tensor& f = feat[static_cast<std::size_t>(s)];
        const float* src = f.data();
        grid_col.resize(sp);
        grid_row.resize(sp);
        for (std::size_t j = 0; j < sp; ++j) {
            grid_col[j] = static_cast<float>(j % w);
            grid_row[j] = static_cast<float>(j / w);
        }
        for (std::size_t n = 0; n < batch; ++n) {
            const std::size_t sample = n * static_cast<std::size_t>(kpt_channels_);
            for (int k = 0; k < kpt_points_; ++k) {
                const std::size_t ch = static_cast<std::size_t>(kKptDims) *
                                       static_cast<std::size_t>(k);
                const float* px = src + (sample + ch + 0) * sp;
                const float* py = src + (sample + ch + 1) * sp;
                const float* pv = src + (sample + ch + 2) * sp;
                float* ox = od + (sample + ch + 0) * A + a_base;
                float* oy = od + (sample + ch + 1) * A + a_base;
                float* ov = od + (sample + ch + 2) * A + a_base;
                for (std::size_t j = 0; j < sp; ++j) {
                    const float col = grid_col[j];
                    const float row = grid_row[j];
                    const float xs = px[j] * 2.0f;
                    const float ys = py[j] * 2.0f;
                    ox[j] = (xs + col) * stride;
                    oy[j] = (ys + row) * stride;
                    ov[j] = 1.0f / (1.0f + std::exp(-pv[j]));
                }
            }
        }
        a_base += sp;
    }

    // ── 反向缓存（训练态/GPU 共用）：尺度映射、逐输入与逐尺度形状、原始卷积输出 ──
    cached_batch_ = batch;
    cached_scale_of_ = scale_of;
    cached_input_shapes_.assign(inputs.size(), {});
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        cached_input_shapes_[i] = {inputs[i].dim(0), inputs[i].dim(1), inputs[i].dim(2),
                                   inputs[i].dim(3)};
    }
    cached_scale_shapes_.assign(static_cast<std::size_t>(kPoseScales), {});
    for (int s = 0; s < kPoseScales; ++s) {
        cached_scale_shapes_[static_cast<std::size_t>(s)] = {
            batch, static_cast<std::size_t>(kpt_channels_),
            hs[static_cast<std::size_t>(s)], ws[static_cast<std::size_t>(s)]};
    }
    cached_ws_ = ws;
    cached_raw_ = std::move(feat);
    gpu_forward_valid_ = false;
    return mylib::result<Tensor>::success(std::move(out));
}

// ==============================================================================
// 反向（CPU）：已解码输出梯度 → 反解码 → 逆序子链 → 各尺度输入梯度
// ==============================================================================

mylib::result<Tensor> PoseHeadOperator::backward(const Tensor& /*grad_output*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "PoseHeadOperator::backward: 多尺度复合头请使用 backward_multi");
}

mylib::result<std::vector<Tensor>> PoseHeadOperator::backward_multi(
    const Tensor& grad_output) {
    auto fail = [](const std::string& m) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument, "PoseHeadOperator::backward_multi: " + m);
    };
    if (!ready_) return fail("算子未 setup");
    if (cached_input_shapes_.empty() || cached_scale_of_.empty() ||
        cached_scale_shapes_.size() != static_cast<std::size_t>(kPoseScales)) {
        return fail("未找到前向缓存，请先调用 forward_multi");
    }
    if (grad_output.ndim() != 3) {
        return fail("grad_output 须为 3D [N,3K,A]，实际维度数 " +
                    std::to_string(grad_output.ndim()));
    }
    const std::size_t batch = cached_batch_;
    const std::size_t kc = static_cast<std::size_t>(kpt_channels_);
    std::vector<std::size_t> hs(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> ws(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> sp(static_cast<std::size_t>(kPoseScales), 0);
    std::size_t anchors = 0;
    for (int s = 0; s < kPoseScales; ++s) {
        const auto& sh = cached_scale_shapes_[static_cast<std::size_t>(s)];
        if (sh.size() != 4) return fail("前向缓存形状缺失");
        hs[static_cast<std::size_t>(s)] = sh[2];
        ws[static_cast<std::size_t>(s)] = sh[3];
        sp[static_cast<std::size_t>(s)] =
            hs[static_cast<std::size_t>(s)] * ws[static_cast<std::size_t>(s)];
        anchors += sp[static_cast<std::size_t>(s)];
    }
    if (grad_output.dim(0) != batch || grad_output.dim(1) != kc ||
        grad_output.dim(2) != anchors) {
        return fail("grad_output 形状与三尺度解码输出不符");
    }
    if (cached_raw_.size() != static_cast<std::size_t>(kPoseScales)) {
        return fail("前向原始输出缓存缺失");
    }

    // ── 1) 反解码：逐尺度写回原始卷积输出梯度 [N,3K,H_s,W_s] ──
    std::vector<Tensor> raw_grads;
    raw_grads.reserve(static_cast<std::size_t>(kPoseScales));
    for (int s = 0; s < kPoseScales; ++s) {
        raw_grads.emplace_back(Tensor({batch, kc, hs[static_cast<std::size_t>(s)],
                                       ws[static_cast<std::size_t>(s)]}));
        std::fill(raw_grads.back().data(),
                  raw_grads.back().data() + raw_grads.back().size(), 0.0f);
    }
    const float* od = grad_output.data();
    const std::size_t A = anchors;
    std::size_t a_base = 0;
    for (int s = 0; s < kPoseScales; ++s) {
        const std::size_t sps = sp[static_cast<std::size_t>(s)];
        const float stride = static_cast<float>(strides_[s]);
        const float* raw = cached_raw_[static_cast<std::size_t>(s)].data();
        float* gd = raw_grads[static_cast<std::size_t>(s)].data();
        if (raw == nullptr || gd == nullptr) return fail("前向原始输出或梯度缓冲为空");
        for (std::size_t n = 0; n < batch; ++n) {
            for (int k = 0; k < kpt_points_; ++k) {
                const std::size_t ch = static_cast<std::size_t>(kKptDims) *
                                       static_cast<std::size_t>(k);
                const std::size_t sample = n * kc;
                const float* gx = od + (sample + ch + 0) * A + a_base;
                const float* gy = od + (sample + ch + 1) * A + a_base;
                const float* gv = od + (sample + ch + 2) * A + a_base;
                const float* pv = raw + (sample + ch + 2) * sps;
                float* dx = gd + (sample + ch + 0) * sps;
                float* dy = gd + (sample + ch + 1) * sps;
                float* dv = gd + (sample + ch + 2) * sps;
                for (std::size_t j = 0; j < sps; ++j) {
                    dx[j] = gx[j] * 2.0f * stride;
                    dy[j] = gy[j] * 2.0f * stride;
                    if (vis_grad_logit_space_) {
                        // 上游已是 logit 空间梯度（p-v，与 loss 概率口径成对）：直通到
                        // 原卷积输出，不再乘 sigmoid 导数（fp32/fp16 下均无饱和失真）。
                        dv[j] = gv[j];
                    } else {
                        const float v = 1.0f / (1.0f + std::exp(-pv[j]));
                        dv[j] = gv[j] * v * (1.0f - v);
                    }
                }
            }
        }
        a_base += sps;
    }

    // ── 2) 逐尺度逆序子链反向（尾 conv → CBS...），参数梯度由子算子原地累加 ──
    const std::size_t n_inputs = cached_scale_of_.size();
    std::vector<Tensor> per_scale(static_cast<std::size_t>(kPoseScales));
    for (int s = 0; s < kPoseScales; ++s) {
        const auto& layers = branches_[static_cast<std::size_t>(s)];
        Tensor g = std::move(raw_grads[static_cast<std::size_t>(s)]);
        for (std::size_t ri = layers.size(); ri-- > 0;) {
            auto r = layers[ri]->backward(g);
            if (!r.ok()) {
                return mylib::result<std::vector<Tensor>>::failure(
                    r.error(), "PoseHeadOperator::backward_multi: 尺度 " +
                                   std::to_string(s) + " 第 " + std::to_string(ri) +
                                   " 层 backward 失败: " + r.message());
            }
            g = std::move(r).value();
        }
        per_scale[static_cast<std::size_t>(s)] = std::move(g);
    }
    std::vector<Tensor> out(n_inputs);
    for (std::size_t i = 0; i < n_inputs; ++i) {
        const int s = cached_scale_of_[i];
        if (s < 0 || s >= kPoseScales) return fail("前向尺度映射非法");
        out[i] = std::move(per_scale[static_cast<std::size_t>(s)]);
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(out));
}

// ==============================================================================
// GPU 常驻：forward_multi_device / backward_gpu_multi_tensor / 钩子
// ==============================================================================

namespace {

// push_constants 统一构造：total/N/kc/A/sp[3]/w[3]/stride[3]/vis_logit_grad
std::vector<std::uint32_t> pose_decode_pc(std::uint32_t total, std::uint32_t n,
                                          std::uint32_t kc, std::uint32_t anchors,
                                          const std::vector<std::size_t>& sp,
                                          const std::vector<std::size_t>& ws,
                                          const std::vector<int>& strides,
                                          bool vis_logit_grad) {
    std::vector<std::uint32_t> pc(14, 0);
    pc[0] = total;
    pc[1] = n;
    pc[2] = kc;
    pc[3] = anchors;
    for (int s = 0; s < kPoseScales; ++s) {
        pc[4 + s] = static_cast<std::uint32_t>(sp[static_cast<std::size_t>(s)]);
        pc[7 + s] = static_cast<std::uint32_t>(ws[static_cast<std::size_t>(s)]);
        pc[10 + s] = static_cast<std::uint32_t>(strides[static_cast<std::size_t>(s)]);
    }
    pc[13] = vis_logit_grad ? 1u : 0u;
    return pc;
}

} // namespace

mylib::result<gpu::ComputeOutput> PoseHeadOperator::forward_multi_device(
    const std::vector<gpu::ComputeInput>& inputs) {
    gpu_forward_valid_ = false;
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI) &&
                          ctx.available() && ready_ &&
                          inputs.size() == static_cast<std::size_t>(kPoseScales);
    bool all_gpu = !inputs.empty();
    for (const auto& in : inputs) {
        if (!in.has_gpu()) {
            all_gpu = false;
            break;
        }
    }
    if (!want_gpu || !all_gpu) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable,
            "PoseHead GPU: 设备/输入不满足（设备或全 GPU 输入）");
    }
    const gpu::GpuDType dt = inputs[0].gpu.dtype();
    for (const auto& in : inputs) {
        if (in.gpu.dtype() != dt) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "PoseHead GPU: 各尺度输入 dtype 不一致");
        }
    }
    // 按通道匹配尺度 + 形状校验（与 CPU forward_multi 同判据）
    std::vector<int> scale_of(inputs.size(), -1);
    std::vector<bool> taken(static_cast<std::size_t>(kPoseScales), false);
    std::vector<std::vector<std::size_t>> in_shapes(inputs.size());
    std::vector<std::size_t> hs(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> ws(static_cast<std::size_t>(kPoseScales), 0);
    std::size_t batch = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!inputs[i].gpu.has_shape() || inputs[i].gpu.shape().size() != 4) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "PoseHead GPU: 输入[" + std::to_string(i) + "] 缺 4D shape");
        }
        in_shapes[i] = inputs[i].gpu.shape();
        if (i == 0) batch = in_shapes[i][0];
        else if (in_shapes[i][0] != batch) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "PoseHead GPU: 各尺度 batch 不一致");
        }
        const int ch = static_cast<int>(in_shapes[i][1]);
        int matched = -1;
        for (int s = 0; s < kPoseScales; ++s) {
            if (in_channels_list_[s] != ch) continue;
            if (taken[static_cast<std::size_t>(s)]) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "PoseHead GPU: 通道数被多个输入重复命中尺度");
            }
            matched = s;
            break;
        }
        if (matched < 0) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "PoseHead GPU: 输入通道数无法匹配尺度");
        }
        taken[static_cast<std::size_t>(matched)] = true;
        scale_of[i] = matched;
        hs[static_cast<std::size_t>(matched)] = in_shapes[i][2];
        ws[static_cast<std::size_t>(matched)] = in_shapes[i][3];
    }
    if (batch == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "PoseHead GPU: batch 为 0");
    }
    for (int s = 0; s < kPoseScales; ++s) {
        if (!taken[static_cast<std::size_t>(s)] || hs[static_cast<std::size_t>(s)] == 0 ||
            ws[static_cast<std::size_t>(s)] == 0) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "PoseHead GPU: 尺度输入缺失或空间为 0");
        }
    }

    // 设备下发：任意复合前向仍以显式设备为门
    for (auto& layers : branches_) {
        for (auto& layer : layers) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(layer.get())) {
                gop->set_compute_device(compute_device());
            }
        }
    }

    // 逐尺度子链 GPU 前向（训练态由 ConvBnSiLU 子链委托，中间层必须保持 GPU）
    std::vector<gpu::GpuTensor> raw(static_cast<std::size_t>(kPoseScales));
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const int s = scale_of[i];
        const auto& layers = branches_[static_cast<std::size_t>(s)];
        gpu::ComputeInput cur = gpu::ComputeInput::from_gpu(inputs[i].gpu, inputs[i].layout);
        gpu::GpuTensor out;
        bool first = true;
        for (std::size_t b = 0; b < layers.size(); ++b) {
            auto r = layers[b]->forward_device(cur);
            if (!r.ok()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    r.error(), "PoseHead GPU: 尺度 " + std::to_string(s) + " 第 " +
                                   std::to_string(b) + " 层前向失败: " + r.message());
            }
            if (!r.value().has_gpu()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "PoseHead GPU: 子链层返回 CPU 结果（中间层须保持 GPU）");
            }
            out = r.value().gpu.share_buffer();
            if (!out.has_shape()) out.set_shape(in_shapes[i]);
            cur = gpu::ComputeInput::from_gpu(out, r.value().layout);
            first = false;
        }
        if (first) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "PoseHead GPU: 分支为空");
        }
        raw[static_cast<std::size_t>(s)] = std::move(out);
    }

    std::vector<std::size_t> sp(static_cast<std::size_t>(kPoseScales), 0);
    std::size_t anchors = 0;
    for (int s = 0; s < kPoseScales; ++s) {
        sp[static_cast<std::size_t>(s)] = hs[static_cast<std::size_t>(s)] *
                                          ws[static_cast<std::size_t>(s)];
        anchors += sp[static_cast<std::size_t>(s)];
    }
    const std::size_t kc = static_cast<std::size_t>(kpt_channels_);
    const std::size_t total = batch * kc * anchors;
    if (total == 0 || total > 0x7fffffffull) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "PoseHead GPU: 输出长度非法");
    }
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, total, inputs[0].layout, dt)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "PoseHead GPU: 无 dispatcher");
    }
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_pose_decode_glsl, gpu::shaders::k_pose_decode_fp16_glsl,
            gpu::shaders::k_pose_decode_hlsl, gpu::shaders::k_pose_decode_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12) ? "pose_decode_hlsl"
                                                            : "pose_decode_gl",
            ctx.backend() == rhi::backend_type::directx12, dt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = pose_decode_pc(static_cast<std::uint32_t>(total),
                                        static_cast<std::uint32_t>(batch),
                                        static_cast<std::uint32_t>(kc),
                                        static_cast<std::uint32_t>(anchors), sp, ws,
                                        strides_, false);
    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 4; ++i) {
        bindings.push_back({static_cast<std::uint32_t>(i),
                            rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "PoseHead GPU: 设置解码着色器失败");
    }
    for (int s = 0; s < kPoseScales; ++s) {
        disp->bind_buffer(static_cast<std::uint32_t>(s),
                          &raw[static_cast<std::size_t>(s)].buffer(),
                          rhi::descriptor_type::storage_buffer);
    }
    disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(static_cast<std::uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "PoseHead GPU: 解码 dispatch 失败: " + dr.error_message);
    }
    out.set_shape({batch, kc, anchors});

    // 缓存（供 GPU 反向与 CPU 回退）
    cached_batch_ = batch;
    cached_scale_of_ = scale_of;
    cached_input_shapes_ = in_shapes;
    cached_scale_shapes_.assign(static_cast<std::size_t>(kPoseScales), {});
    for (int s = 0; s < kPoseScales; ++s) {
        cached_scale_shapes_[static_cast<std::size_t>(s)] = {
            batch, kc, hs[static_cast<std::size_t>(s)], ws[static_cast<std::size_t>(s)]};
    }
    cached_ws_ = ws;
    cached_raw_gpu_ = raw;
    cached_raw_.clear();
    gpu_forward_valid_ = true;
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(out), inputs[0].layout));
}

mylib::result<std::vector<gpu::GpuTensor>> PoseHeadOperator::backward_gpu_multi_tensor(
    const gpu::GpuTensor& grad_output) {
    auto fail = [](mylib::error_code ec, const std::string& m) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(ec, m);
    };
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return fail(mylib::error_code::unavailable, "PoseHead GPU 反向: 上下文不可用");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return fail(mylib::error_code::invalid_argument,
                    "PoseHead GPU 反向: grad_output 无有效 GPU 缓冲");
    }
    if (!gpu_forward_valid_ || cached_raw_gpu_.size() != static_cast<std::size_t>(kPoseScales) ||
        cached_scale_shapes_.size() != static_cast<std::size_t>(kPoseScales)) {
        return fail(mylib::error_code::invalid_argument,
                    "PoseHead GPU 反向: 未找到 GPU 前向缓存");
    }
    const std::size_t batch = cached_batch_;
    const std::size_t kc = static_cast<std::size_t>(kpt_channels_);
    std::vector<std::size_t> sp(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> ws(static_cast<std::size_t>(kPoseScales), 0);
    std::vector<std::size_t> hs(static_cast<std::size_t>(kPoseScales), 0);
    std::size_t anchors = 0;
    for (int s = 0; s < kPoseScales; ++s) {
        const auto& sh = cached_scale_shapes_[static_cast<std::size_t>(s)];
        if (sh.size() != 4) return fail(mylib::error_code::invalid_argument, "缓存形状缺失");
        hs[static_cast<std::size_t>(s)] = sh[2];
        ws[static_cast<std::size_t>(s)] = sh[3];
        sp[static_cast<std::size_t>(s)] = sh[2] * sh[3];
        anchors += sp[static_cast<std::size_t>(s)];
    }
    const std::size_t total = batch * kc * anchors;
    if (total != grad_output.element_count()) {
        return fail(mylib::error_code::invalid_argument,
                    "PoseHead GPU 反向: 梯度元素数与三尺度解码输出不匹配");
    }
    const gpu::GpuDType dt = grad_output.dtype();
    for (int s = 0; s < kPoseScales; ++s) {
        if (cached_raw_gpu_[static_cast<std::size_t>(s)].dtype() != dt) {
            return fail(mylib::error_code::unavailable, "PoseHead GPU 反向: dtype 不一致");
        }
    }
    std::vector<gpu::GpuTensor> raw_grads(static_cast<std::size_t>(kPoseScales));
    for (int s = 0; s < kPoseScales; ++s) {
        if (!ctx.allocate_gpu_tensor(raw_grads[static_cast<std::size_t>(s)],
                                     batch * kc * sp[static_cast<std::size_t>(s)],
                                     LayoutKind::image, dt)) {
            return fail(mylib::error_code::internal_error,
                        "PoseHead GPU 反向: 尺度 " + std::to_string(s) + " 梯度分配失败");
        }
    }
    auto* disp = ctx.dispatcher();
    if (!disp) return fail(mylib::error_code::unavailable, "PoseHead GPU 反向: 无 dispatcher");
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_pose_decode_bwd_glsl, gpu::shaders::k_pose_decode_bwd_fp16_glsl,
            gpu::shaders::k_pose_decode_bwd_hlsl, gpu::shaders::k_pose_decode_bwd_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12) ? "pose_decode_bwd_hlsl"
                                                            : "pose_decode_bwd_gl",
            ctx.backend() == rhi::backend_type::directx12, dt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = pose_decode_pc(static_cast<std::uint32_t>(total),
                                        static_cast<std::uint32_t>(batch),
                                        static_cast<std::uint32_t>(kc),
                                        static_cast<std::uint32_t>(anchors), sp, ws,
                                        strides_, vis_grad_logit_space_);
    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 7; ++i) {
        bindings.push_back({static_cast<std::uint32_t>(i),
                            rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return fail(mylib::error_code::internal_error, "PoseHead GPU 反向: 设置反解码着色器失败");
    }
    disp->bind_buffer(0,
        &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
        rhi::descriptor_type::storage_buffer);
    for (int s = 0; s < kPoseScales; ++s) {
        disp->bind_buffer(static_cast<std::uint32_t>(1 + s),
                          &cached_raw_gpu_[static_cast<std::size_t>(s)].buffer(),
                          rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(static_cast<std::uint32_t>(4 + s),
                          &raw_grads[static_cast<std::size_t>(s)].buffer(),
                          rhi::descriptor_type::storage_buffer);
    }
    auto dr = disp->dispatch_global(static_cast<std::uint32_t>(total), 1, 1);
    if (!dr.success) {
        return fail(mylib::error_code::internal_error,
                    "PoseHead GPU 反向: 反解码 dispatch 失败: " + dr.error_message);
    }
    for (int s = 0; s < kPoseScales; ++s) {
        raw_grads[static_cast<std::size_t>(s)].set_shape(
            {batch, kc, hs[static_cast<std::size_t>(s)], ws[static_cast<std::size_t>(s)]});
    }
    // 逐尺度逆序子链 GPU 反向
    std::vector<gpu::GpuTensor> per_scale(static_cast<std::size_t>(kPoseScales));
    for (int s = 0; s < kPoseScales; ++s) {
        const auto& layers = branches_[static_cast<std::size_t>(s)];
        gpu::GpuTensor g = std::move(raw_grads[static_cast<std::size_t>(s)]);
        for (std::size_t ri = layers.size(); ri-- > 0;) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(layers[ri].get());
            if (!gop) {
                return fail(mylib::error_code::unavailable,
                            "PoseHead GPU 反向: 尺度 " + std::to_string(s) + " 第 " +
                                std::to_string(ri) + " 层不支持 GPU");
            }
            gop->set_compute_device(compute_device());
            auto r = gop->backward_gpu_tensor(g);
            if (!r.ok()) {
                return fail(r.error(), "PoseHead GPU 反向: 尺度 " + std::to_string(s) +
                                           " 第 " + std::to_string(ri) +
                                           " 层失败: " + r.message());
            }
            if (!r.value().has_gpu_buffer()) {
                return fail(mylib::error_code::invalid_argument,
                            "PoseHead GPU 反向: 子链返回非 GPU 梯度");
            }
            g = std::move(r).value();
        }
        per_scale[static_cast<std::size_t>(s)] = std::move(g);
    }
    const std::size_t n_inputs = cached_scale_of_.size();
    std::vector<gpu::GpuTensor> result(n_inputs);
    for (std::size_t i = 0; i < n_inputs; ++i) {
        const int s = cached_scale_of_[i];
        if (s < 0 || s >= kPoseScales) {
            return fail(mylib::error_code::invalid_argument, "PoseHead GPU 反向: 尺度映射非法");
        }
        result[i] = per_scale[static_cast<std::size_t>(s)];
        if (i < cached_input_shapes_.size()) result[i].set_shape(cached_input_shapes_[i]);
    }
    return mylib::result<std::vector<gpu::GpuTensor>>::success(std::move(result));
}

void PoseHeadOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}
void PoseHeadOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}
void PoseHeadOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}
void PoseHeadOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}
void PoseHeadOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}
bool PoseHeadOperator::sync_cpu_backward_cache_from_gpu() {
    if (!gpu_forward_valid_) return true;
    if (cached_input_shapes_.empty() ||
        cached_scale_shapes_.size() != static_cast<std::size_t>(kPoseScales) ||
        cached_raw_gpu_.size() != static_cast<std::size_t>(kPoseScales)) {
        return false;
    }
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;
    // GPU 前向成功时清空了 cached_raw_（GPU 前向不填 CPU 反向缓存）。GPU 反向失败
    // 回退 CPU 时，CPU backward_multi 依赖 cached_raw_ 的原始卷积输出（vis 导数/反解码
    // 几何）：这里从 cached_raw_gpu_ 下载重建一次（含形状缓存），否则回退必报
    // 「前向原始输出缓存缺失」。只在回退路径执行。
    if (cached_raw_.size() != static_cast<std::size_t>(kPoseScales)) {
        cached_raw_.assign(static_cast<std::size_t>(kPoseScales), Tensor());
    }
    for (int s = 0; s < kPoseScales; ++s) {
        const auto& sh = cached_scale_shapes_[static_cast<std::size_t>(s)];
        if (sh.size() != 4) return false;
        gpu::GpuTensor& src = cached_raw_gpu_[static_cast<std::size_t>(s)];
        if (!src.has_gpu_buffer()) return false;
        gpu::GpuTensor copy = src.share_buffer();  // 共享 GPU buffer，不拷贝 host
        if (!copy.has_shape() || copy.shape().size() != 4) copy.set_shape(sh);
        if (!ctx.download_from_gpu(copy)) return false;
        Tensor t(sh);
        if (t.size() != copy.host_data().size()) return false;
        std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
        cached_raw_[static_cast<std::size_t>(s)] = std::move(t);
    }
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}

std::string PoseHeadOperator::type() const { return "pose_head"; }

} // namespace AI::neural_network::operators
