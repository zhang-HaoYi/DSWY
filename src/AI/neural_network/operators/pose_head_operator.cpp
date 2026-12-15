// pose_head_operator.cpp - YOLOv8-pose 关键点头复合算子实现（CPU 前向，阶段 1）
//
// 结构（纯由 IR params 构造自身，C11-④；见 pose_head_operator.h 的契约说明）：
//   for s in [0, 3):
//     branch_depth-1 层 ConvBnSiLU(3×3, in=in_channels_list[s] 或上一层输出,
//                                  out=cbs_channels[s*bd+b], stride=1, pad=1)
//     + 1 层 Conv2d(1×1, in=cbs_channels[s*bd+bd-2], out=cbs_channels[s*bd+bd-1],
//                   stride=1, pad=0，末层无激活)
//   cbs_channels 是 **scale-major 展平**（T2 遗留风险口径；每尺度 branch_depth 项，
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
// 阶段 1 边界：
// - 无 GPU 入口：supports_gpu() 恒 false（基类缺省 forward_device 不会被路由到，
//   gpu_device_plan 的「无 GPU 入口 ⇒ CPU + 计数」通道负责回退计数）；
// - 无反向入口：backward / backward_multi 返回确定性 failure（推理专用已解码输出）。
//
// 全程 mylib::result，不抛异常；结构无模型名/类别数/关键点数特判（C11）。

#include "AI/neural_network/operators/pose_head_operator.h"

#include "AI/neural_network/operators/conv_bn_silu_operator.h"

#include <any>
#include <cmath>
#include <cstddef>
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

    // ── 2) 边界（任一不自洽 ⇒ 确定性失败；报文含实际值与期望值）──
    if (!decode_folded_) {
        return fail("decode_folded 必须为 true（阶段 1 只支持图内已解码的输出："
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
    // T10-OPT2：原实现 `Tensor cur = inputs[i];` 会深拷贝整张 4D 特征图（首层输入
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
    return mylib::result<Tensor>::success(std::move(out));
}

// ==============================================================================
// 反向：阶段 1 无入口（推理专用已解码输出，不伪装可训练路径）
// ==============================================================================

mylib::result<Tensor> PoseHeadOperator::backward(const Tensor& /*grad_output*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "PoseHeadOperator::backward: 阶段 1 无反向入口（推理专用已解码输出）");
}

mylib::result<std::vector<Tensor>> PoseHeadOperator::backward_multi(
    const Tensor& /*grad_output*/) {
    return mylib::result<std::vector<Tensor>>::failure(
        mylib::error_code::unsupported,
        "PoseHeadOperator::backward_multi: 阶段 1 无反向入口（推理专用已解码输出）");
}

std::string PoseHeadOperator::type() const { return "pose_head"; }

} // namespace AI::neural_network::operators
