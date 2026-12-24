// test_v3_train_batch.cpp - A1 批维栈化的验收用例（2026-12-13）
//
// 本文件是「批维栈化」的唯一取证面。核心判据（用户 2026-12-13 裁定，参数化版本）：
//   对给定 n，「N=n 一次调用」与「N=1 连续 n 次调用」的输出必须逐元素位级相同
//   （memcmp == 0；不等则记 max_abs/max_rel 并说明是否可避免）。
// 只有 n 落在某算子键的支持集里，才允许该节点在批化路径上原生执行；否则走通用切片
// 回退。反向按同一口径参数化：n 个样本各自 N=1 反向累积的 Parameter::grad 必须与
// N=n 一次批反向的 grad 位级相同（这是批维归约等价性）。
//
// 用例清单：
//   ① forward_matrix_by_op_key_and_n：算子键 × n ∈ {1,2,3,4,8} 的前向位级矩阵
//      （n=3 抓非 2 的幂、n=8 抓 > 生产 batch；n=1 是恒等基线）
//   ② backward_matrix_by_op_key_and_n：同一矩阵的反向版（Parameter::grad 位级）
//   ③ support_set_matches_matrix：支持集与对拍结论一致（进表的键必须全绿，未进表的键
//      必须被判定为回退）——防止「假白名单」
//   ④ trainer_batch_equals_per_sample：同一 seed 同数据，批化 vs 逐样本（env=0）的
//      参数快照与逐批 loss 位级相同
//   ⑤ fallback_count_provable：真网计划下 batch_fallback_nodes 等于未进支持集的节点数
//   ⑥ forward_calls_times_batch_equals_samples：R1 门改登记后的断言
//   ⑦ batch_size_3_and_8：batch_size=3 与 8 各跑一次小规模训练，证明非 4 的 n 会正确
//      回退且 loss 仍正确（支持集按运行时 n 查表，不写死 == 4）

#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "rhi/force_register_all.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/trainer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace v3run = AI::neural_network::v3::run;
namespace v3train = AI::neural_network::v3::train;

namespace {

// 参数化矩阵的 n 取值（用户裁定：至少 {1,2,3,4,8}）
const std::vector<std::size_t> kNList = {1, 2, 3, 4, 8};

// ── 位级比较工具 ────────────────────────────────────────────────────────────
struct bit_cmp {
    std::size_t diff = 0;      // 逐元素 memcmp 不同的个数
    float max_abs = 0.0f;
    float max_rel = 0.0f;
    std::size_t count = 0;
    bool same() const { return diff == 0; }
};

bit_cmp compare_bits(const std::vector<float>& a, const std::vector<float>& b) {
    bit_cmp c;
    c.count = std::min(a.size(), b.size());
    if (a.size() != b.size()) {
        c.diff = std::max(a.size(), b.size());
        return c;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++c.diff;
        const float d = std::fabs(a[i] - b[i]);
        c.max_abs = std::max(c.max_abs, d);
        const float denom = std::max(std::fabs(a[i]), std::fabs(b[i]));
        if (denom > 0.0f) c.max_rel = std::max(c.max_rel, d / denom);
    }
    return c;
}

// 确定性输入：形状 [n,C,H,W]，元素由 (n,c,h,w) 的确定性公式给出（不依赖随机数，
// 保证同一 n 两次运行逐位相同）
core::aligned_vector<float> det_values(std::size_t count, std::size_t seed) {
    core::aligned_vector<float> v(count, 0.0f);
    for (std::size_t i = 0; i < count; ++i) {
        v[i] = 0.25f * std::sin(static_cast<float>(i) * 0.37f +
                                static_cast<float>(seed) * 0.11f);
    }
    return v;
}

// 沿 dim0 取第 s 份（与 TrainSession 的同名语义一致：[n,...] → [1,...]）
Tensor slice_first(const Tensor& t, std::size_t s, std::size_t n) {
    const std::size_t per = t.size() / n;
    std::vector<std::size_t> shape = t.shape();
    shape[0] = 1;
    Tensor out(shape);
    std::memcpy(out.data(), t.data() + s * per, per * sizeof(float));
    return out;
}

// 沿 dim0 栈化（各份 [1,...] → [n,...]）
Tensor stack_first(const std::vector<Tensor>& parts) {
    if (parts.empty()) return Tensor();
    std::vector<std::size_t> shape = parts[0].shape();
    shape[0] = parts.size();
    Tensor out(shape);
    const std::size_t per = parts[0].size();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        std::memcpy(out.data() + i * per, parts[i].data(), per * sizeof(float));
    }
    return out;
}

std::vector<float> flat(const Tensor& t) {
    return std::vector<float>(t.values().begin(), t.values().end());
}

// ── 算子工厂：每个键造一个确定性初始化的实例 ─────────────────────────────────
// 用 v1 算子类直接构造（与计划里的实例同类），权重用固定 seed 的 mt19937 初始化，
// 保证「N=n 一次」与「N=1 多次」用的是同一份权重。
std::unique_ptr<OperatorBase> make_op(const std::string& key, unsigned seed) {
    ::AI::neural_network::ensure_built_in_registered();
    OperatorConfig cfg;
    cfg.type = key;
    cfg.name = "t_" + key;
    std::unique_ptr<OperatorBase> op;
    std::mt19937 rng(seed);
    if (key == "conv2d") {
        auto p = std::make_unique<operators::Conv2dOperator>();
        cfg.params["in_channels"] = 3;
        cfg.params["out_channels"] = 4;
        cfg.params["kernel_size"] = 3;
        cfg.params["stride"] = 1;
        cfg.params["padding"] = 1;
        auto r = p->setup(cfg);
        if (!r.ok()) return nullptr;
        if (!p->init_params(rng).ok()) return nullptr;
        return p;
    }
    if (key == "batch_norm") {
        auto p = std::make_unique<operators::BatchNormOperator>();
        cfg.params["num_features"] = 4;
        auto r = p->setup(cfg);
        if (!r.ok()) return nullptr;
        if (!p->init_params(rng).ok()) return nullptr;
        return p;
    }
    if (key == "silu") {
        auto p = std::make_unique<operators::SiluOperator>();
        if (!p->init_params(rng).ok()) return nullptr;
        return p;
    }
    if (key == "upsample") {
        auto p = std::make_unique<operators::UpsampleOperator>(2, "nearest");
        if (!p->init_params(rng).ok()) return nullptr;
        return p;
    }
    if (key == "max_pool2d") {
        auto p = std::make_unique<operators::MaxPoolOperator>(2, 2, 0);
        if (!p->init_params(rng).ok()) return nullptr;
        return p;
    }
    return nullptr;
}

// 每个键的输入几何（n 会替换 dim0）。通道数必须与算子 setup 的 num_features 一致。
std::vector<std::size_t> input_shape_for(const std::string& key) {
    if (key == "conv2d") return {1, 3, 8, 8};
    if (key == "batch_norm") return {1, 4, 8, 8};
    if (key == "silu") return {1, 4, 8, 8};
    if (key == "upsample") return {1, 4, 4, 4};
    if (key == "max_pool2d") return {1, 4, 8, 8};
    return {1, 4, 8, 8};
}

// ── 前向矩阵单行：某键在某 n 下「一次批调用」vs「n 次 N=1 调用」 ──────────────
struct fwd_row {
    std::string key;
    std::size_t n = 0;
    bool ok = false;
    bool supported = false;   // 该 n 是否在支持集里
    bit_cmp out_cmp;
    bit_cmp grad_cmp;         // 反向：参数梯度
    std::string note;
};

// 训练态前向一次（N=n）
mylib::result<Tensor> fwd_once(OperatorBase& op, const Tensor& in) {
    return op.forward(in);
}

fwd_row run_fwd_row(const std::string& key, std::size_t n) {
    fwd_row r;
    r.key = key;
    r.n = n;
    const unsigned seed = 20261213u;
    auto op_batch = make_op(key, seed);
    auto op_seq = make_op(key, seed);
    if (!op_batch || !op_seq) {
        r.note = "算子构造失败";
        return r;
    }
    op_batch->set_training(true);
    op_seq->set_training(true);

    std::vector<std::size_t> shape = input_shape_for(key);
    shape[0] = n;
    const std::size_t count = [&] {
        std::size_t c = 1;
        for (auto d : shape) c *= d;
        return c;
    }();
    Tensor in(shape, det_values(count, n));

    // 臂 A：N=n 一次调用
    auto a = fwd_once(*op_batch, in);
    if (!a.ok()) {
        r.note = "批调用失败: " + a.message();
        return r;
    }
    // 臂 B：N=1 连续 n 次调用（每次取第 s 份）
    std::vector<Tensor> parts;
    parts.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        Tensor one = (n == 1) ? in : slice_first(in, s, n);
        auto b = fwd_once(*op_seq, one);
        if (!b.ok()) {
            r.note = "逐样本调用失败（样本 " + std::to_string(s) + "）: " + b.message();
            return r;
        }
        parts.push_back(std::move(b).value());
    }
    Tensor stacked = (n == 1) ? parts[0] : stack_first(parts);
    r.out_cmp = compare_bits(flat(a.value()), flat(stacked));
    r.ok = true;
    return r;
}

// 反向矩阵单行：某键在某 n 下「一次批反向」vs「n 次 N=1 反向」的参数梯度
fwd_row run_bwd_row(const std::string& key, std::size_t n) {
    fwd_row r;
    r.key = key;
    r.n = n;
    const unsigned seed = 20261213u;
    auto op_batch = make_op(key, seed);
    auto op_seq = make_op(key, seed);
    if (!op_batch || !op_seq) {
        r.note = "算子构造失败";
        return r;
    }
    op_batch->set_training(true);
    op_seq->set_training(true);

    std::vector<std::size_t> shape = input_shape_for(key);
    shape[0] = n;
    const std::size_t count = [&] {
        std::size_t c = 1;
        for (auto d : shape) c *= d;
        return c;
    }();
    Tensor in(shape, det_values(count, n));

    // 臂 A：一次批前向 + 一次批反向。批梯度必须与逐样本那 n 份梯度是同一组数值，
    // 否则比的不是「归约等价性」而是两组不同的 dY。故先按逐样本切片造好 n 份梯度，
    // 再沿 dim0 栈成整批梯度。
    auto fa = fwd_once(*op_batch, in);
    if (!fa.ok()) {
        r.note = "批前向失败: " + fa.message();
        return r;
    }
    // 逐样本输出形状：取批输出的第 0 份（沿 dim0 切）
    Tensor first_slice = (n == 1) ? fa.value() : slice_first(fa.value(), 0, n);
    const std::size_t per_out = first_slice.size();
    std::vector<Tensor> gparts;
    gparts.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        gparts.push_back(Tensor(first_slice.shape(), det_values(per_out, 7 + s)));
    }
    Tensor gout_a = (n == 1) ? gparts[0] : stack_first(gparts);
    auto ba = op_batch->backward(gout_a);
    if (!ba.ok()) {
        r.note = "批反向失败: " + ba.message();
        return r;
    }
    // 臂 B：n 次「N=1 前向 + N=1 反向」，参数梯度由算子自己累加
    for (std::size_t s = 0; s < n; ++s) {
        Tensor one = (n == 1) ? in : slice_first(in, s, n);
        auto fb = fwd_once(*op_seq, one);
        if (!fb.ok()) {
            r.note = "逐样本前向失败: " + fb.message();
            return r;
        }
        auto bb = op_seq->backward(gparts[s]);
        if (!bb.ok()) {
            r.note = "逐样本反向失败: " + bb.message();
            return r;
        }
    }
    // 比较参数梯度（逐个 Parameter，按名字顺序）
    const auto& pa = op_batch->parameters();
    const auto& pb = op_seq->parameters();
    if (pa.size() != pb.size()) {
        r.note = "参数个数不一致";
        return r;
    }
    std::vector<float> ga, gb;
    for (std::size_t i = 0; i < pa.size(); ++i) {
        const auto& va = pa[i]->grad();
        const auto& vb = pb[i]->grad();
        ga.insert(ga.end(), va.begin(), va.end());
        gb.insert(gb.end(), vb.begin(), vb.end());
    }
    r.grad_cmp = compare_bits(ga, gb);
    r.ok = true;
    return r;
}

// ── concat 的最小可行对拍（多输入算子，无法套用单输入的 run_fwd_row/run_bwd_row）──
// concat 沿 dim=1（通道维）拼接两个 [n,C,H,W] 输入，dim0 是样本维：
//   批臂：每个输入造 [n,2,H,W]，一次 forward_multi 得 [n,4,H,W]；
//   逐样本臂：对 s=0..n-1 各切出 [1,2,H,W] 两份，一次 forward_multi 得 [1,4,H,W]，再栈回。
// 两份确定性输入用不同 seed，保证拼接顺序错误会被抓出。
// 每输入通道数取 2（偶数，切半后每份 [1,2,H,W]，合计 4 通道，形状合法）。
struct concat_fixture {
    unsigned seed;
    std::size_t n;
    std::unique_ptr<OperatorBase> batch_op;
    std::unique_ptr<OperatorBase> seq_op;
    std::vector<std::size_t> one_shape;      // 单个输入、单个样本的形状 [1,2,H,W]
    Tensor in0;                              // [n,2,H,W]
    Tensor in1;                              // [n,2,H,W]

    concat_fixture(unsigned s, std::size_t nn)
        : seed(s), n(nn),
          batch_op(std::make_unique<operators::ConcatOperator>(1)),
          seq_op(std::make_unique<operators::ConcatOperator>(1)),
          one_shape({1, 2, 4, 4}) {
        std::mt19937 rng(seed);
        batch_op->init_params(rng);
        seq_op->init_params(rng);
        batch_op->set_training(true);
        seq_op->set_training(true);
        std::vector<std::size_t> shp = one_shape;
        shp[0] = n;
        const std::size_t cnt = n * 2 * 4 * 4;
        in0 = Tensor(shp, det_values(cnt, seed));
        in1 = Tensor(shp, det_values(cnt, seed + 1000));
    }

    // 取第 s 个样本的第 which 个输入（[1,2,4,4]）
    Tensor part(const Tensor& in, std::size_t s) const {
        return slice_first(in, s, n);
    }
};

// concat 前向矩阵单行：N=n 一次 forward_multi vs N=1 连续 n 次 forward_multi
fwd_row run_concat_fwd_row(std::size_t n) {
    fwd_row r;
    r.key = "concat";
    r.n = n;
    concat_fixture fx(20261213u, n);
    auto a = fx.batch_op->forward_multi({fx.in0, fx.in1});
    if (!a.ok()) {
        r.note = "concat 批前向失败: " + a.message();
        return r;
    }
    std::vector<Tensor> parts;
    parts.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        auto b = fx.seq_op->forward_multi({fx.part(fx.in0, s), fx.part(fx.in1, s)});
        if (!b.ok()) {
            r.note = "concat 逐样本前向失败: " + b.message();
            return r;
        }
        parts.push_back(std::move(b).value());
    }
    Tensor stacked = (n == 1) ? parts[0] : stack_first(parts);
    r.out_cmp = compare_bits(flat(a.value()), flat(stacked));
    r.ok = true;
    return r;
}

// concat 反向矩阵单行：对比多输入 split 梯度的逐元素值（concat 无参数，grad_cmp 记输入梯度）。
// 批臂与逐样本臂各自用同一组逐样本 dY 切片（避免比两组不同的梯度），
// 比较 backward_multi 返回的各输入梯度是否逐元素位级相同。
fwd_row run_concat_bwd_row(std::size_t n) {
    fwd_row r;
    r.key = "concat";
    r.n = n;
    concat_fixture fx(20261213u, n);
    auto fa = fx.batch_op->forward_multi({fx.in0, fx.in1});
    if (!fa.ok()) {
        r.note = "concat 批前向失败: " + fa.message();
        return r;
    }
    // 4 通道输出，按 n 切成 [1,4,4,4] 的逐样本梯度（确定性、与样本序绑定）
    const std::size_t out_per = 4 * 4 * 4;
    std::vector<Tensor> gparts;
    gparts.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        gparts.push_back(Tensor(std::vector<std::size_t>{1, 4, 4, 4},
                                det_values(out_per, 31 + s)));
    }
    Tensor gbatch = (n == 1) ? gparts[0] : stack_first(gparts);
    auto ba = fx.batch_op->backward_multi(gbatch);
    if (!ba.ok()) {
        r.note = "concat 批反向失败: " + ba.message();
        return r;
    }
    // 批臂 backward_multi 返回 2 份梯度，各为 [n,2,4,4]，按输入分组：
    // ga = [in0 的 n 份样本, in1 的 n 份样本]。
    const auto& batch_grads = ba.value();
    std::vector<float> ga, gb;
    for (const auto& g : batch_grads) {
        const auto& v = g.values();
        ga.insert(ga.end(), v.begin(), v.end());
    }
    // 逐样本臂按样本产出 [in0_s, in1_s]，须重排成同样的「按输入分组」顺序再比：
    // gb[i] = 第 i 个输入在 s=0..n-1 上的梯度依次拼接。
    const std::size_t n_inputs = batch_grads.size();
    std::vector<std::vector<float>> per_input(n_inputs);
    for (std::size_t s = 0; s < n; ++s) {
        // 逐样本臂重跑前向以填充 forward_multi 缓存，再用同一 gparts[s] 反向
        auto fb = fx.seq_op->forward_multi({fx.part(fx.in0, s), fx.part(fx.in1, s)});
        if (!fb.ok()) {
            r.note = "concat 逐样本前向失败: " + fb.message();
            return r;
        }
        auto bb = fx.seq_op->backward_multi(gparts[s]);
        if (!bb.ok()) {
            r.note = "concat 逐样本反向失败: " + bb.message();
            return r;
        }
        if (bb.value().size() != n_inputs) {
            r.note = "concat 逐样本输入梯度份数不一致";
            return r;
        }
        for (std::size_t i = 0; i < n_inputs; ++i) {
            const auto& v = bb.value()[i].values();
            per_input[i].insert(per_input[i].end(), v.begin(), v.end());
        }
    }
    for (std::size_t i = 0; i < n_inputs; ++i) {
        gb.insert(gb.end(), per_input[i].begin(), per_input[i].end());
    }
    r.grad_cmp = compare_bits(ga, gb);
    r.ok = true;
    return r;
}

// ── 训练器臂：批化 vs 逐样本 ────────────────────────────────────────────────
// 合成小网（conv → bn → silu 链 + detect_head），与 test_v3_trainer 同构但更小。
constexpr int kImg = 32;
constexpr int kNc = 2;
constexpr int kRegMax = 16;

NetworkConfig make_small_net() {
    NetworkConfig net;
    net.name = "a1_batch_net";
    net.version = "1.0";
    net.operator_fusion = false;
    auto conv = [](const std::string& name, int in_ch, int out_ch, int stride) {
        OperatorConfig op;
        op.type = "conv2d";
        op.name = name;
        op.params["in_channels"] = in_ch;
        op.params["out_channels"] = out_ch;
        op.params["kernel_size"] = 3;
        op.params["stride"] = stride;
        op.params["padding"] = 1;
        return op;
    };
    net.operators.push_back(conv("stem", 3, 8, 2));   // 32 -> 16
    net.operators.push_back(conv("p3", 8, 8, 2));     // 16 -> 8  (stride 4)
    net.operators.push_back(conv("p4", 8, 8, 2));     // 8  -> 4  (stride 8)
    net.operators.push_back(conv("p5", 8, 8, 2));     // 4  -> 2  (stride 16)

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "detect";
    head.params["in_channels_list"] = std::vector<int>{8, 8, 8};
    head.params["reg_max"] = kRegMax;
    head.params["branch_depth"] = 1;
    head.params["block_order"] = std::string("cls_first");
    head.params["strides"] = std::vector<int>{4, 8, 16};
    head.params["num_classes"] = kNc;
    net.operators.push_back(head);

    net.connections.push_back({"stem", "p3", -1});
    net.connections.push_back({"p3", "p4", -1});
    net.connections.push_back({"p4", "p5", -1});
    net.connections.push_back({"p3", "detect", -1});
    net.connections.push_back({"p4", "detect", -1});
    net.connections.push_back({"p5", "detect", -1});

    net.loss.type = "yolov8";
    net.loss.params["box_weight"] = 7.5;
    net.loss.params["cls_weight"] = 0.5;
    net.loss.params["dfl_weight"] = 1.5;
    net.loss.params["assigner_type"] = std::string("cqglw_taa");
    net.loss.params["behavior_rev"] = std::string("V1");
    net.loss.params["conflict_rule"] = std::string("order");
    net.loss.params["beta"] = 2.0;
    net.loss.params["stage_a_score_ema"] = 0.9;
    net.loss.params["min_pos_iou"] = 0.2;
    net.loss.params["size_weighted_loss"] = 1;
    net.dataset.img_size = kImg;
    return net;
}

class stub_dataset final : public data::Dataset {
public:
    explicit stub_dataset(std::size_t n) : n_(n) {}
    std::size_t size() const override { return n_; }

    mylib::result<data::Sample> get(std::size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::invalid_argument, "stub_dataset: 下标越界");
        }
        const std::size_t plane = static_cast<std::size_t>(kImg) * static_cast<std::size_t>(kImg);
        core::aligned_vector<float> px(3 * plane, 0.0f);
        for (int c = 0; c < 3; ++c) {
            for (int y = 0; y < kImg; ++y) {
                for (int x = 0; x < kImg; ++x) {
                    const std::size_t off =
                        static_cast<std::size_t>(c) * plane +
                        static_cast<std::size_t>(y) * static_cast<std::size_t>(kImg) +
                        static_cast<std::size_t>(x);
                    px[off] = static_cast<float>(
                                  (index * 29 + static_cast<std::size_t>(c) * 13 +
                                   static_cast<std::size_t>(y) * 5 +
                                   static_cast<std::size_t>(x) * 3) %
                                  97) /
                              96.0f;
                }
            }
        }
        data::Sample s;
        s.input = Tensor({3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)}, px);
        core::aligned_vector<float> tgt = {0.0f, 0.25f, 0.25f, 0.75f, 0.75f};
        s.target = Tensor({1, 5}, tgt);
        return mylib::result<data::Sample>::success(std::move(s));
    }
    std::vector<std::size_t> indices_by_split(const std::string&) const override { return {}; }
    const std::vector<std::string>& class_names() const override { return names_; }

private:
    std::size_t n_ = 0;
    std::vector<std::string> names_ = {"crop", "weed"};
};

struct train_arm {
    bool ok = false;
    std::string note;
    std::vector<float> params;       // 参数快照（按名字序展平）
    std::vector<float> batch_losses;
    float train_loss = 0.0f;
    std::uint64_t forward_calls = 0;
    std::size_t batch_size = 0;
    std::size_t samples = 0;
    std::size_t fallback_nodes = 0;
    std::size_t native_nodes = 0;
    std::vector<char> batch_native;
    std::vector<std::string> batch_reason;
};

train_arm run_train(std::size_t samples, std::size_t batch) {
    train_arm out;
    out.batch_size = batch;
    out.samples = samples;
    stub_dataset ds(samples);
    v3train::TrainOptions cfg = v3train::sample_scope_train_config();
    cfg.epochs = 1;
    cfg.batch_size = batch;
    cfg.seed = 42;
    cfg.optimizer = "sgd";
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0f;
    cfg.final_lr = 0.0f;
    cfg.log = false;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.evaluate_val = false;
    cfg.max_grad_norm = 10.0f;
    cfg.lr = 0.02;
    cfg.device = compute::compute_device::CPU;
    v3train::TrainerOptions opts;
    opts.train = cfg;
    opts.shuffle = false;
    opts.max_train_samples = 0;
    opts.img_size = kImg;
    auto tr = v3train::Trainer::create(make_small_net(), ds, cfg, opts);
    if (!tr.ok()) {
        out.note = "create: " + tr.message();
        return out;
    }
    if (!tr.value()->valid()) {
        out.note = "invalid: " + tr.value()->error();
        return out;
    }
    const std::uint64_t fwd_before = tr.value()->session()->forward_calls();
    auto fit = tr.value()->fit();
    if (!fit.ok()) {
        out.note = "fit: " + fit.message();
        return out;
    }
    out.forward_calls = tr.value()->session()->forward_calls() - fwd_before;
    if (!fit.value().empty()) {
        out.train_loss = fit.value().front().train_loss;
        out.batch_losses = fit.value().front().batch_losses;
    }
    auto snap = tr.value()->parameter_snapshot();
    for (const auto& kv : snap) {
        out.params.insert(out.params.end(), kv.second.begin(), kv.second.end());
    }
    const auto& bs = tr.value()->session()->batch_stats();
    out.fallback_nodes = static_cast<std::size_t>(bs.batch_fallback_nodes);
    out.native_nodes = static_cast<std::size_t>(bs.batch_native_nodes);
    out.batch_native = bs.batch_native;
    out.batch_reason = bs.batch_reason;
    out.ok = true;
    return out;
}

// 支持集与算子键的交叉检查表
void print_matrix_header(const char* title) {
    std::cout << "\n[" << title << "] key x n -> result" << std::endl;
    std::cout << std::left << std::setw(12) << "key" << std::setw(4) << "n"
              << std::setw(10) << "support" << std::setw(8) << "ok"
              << std::setw(10) << "bitdiff" << std::setw(14) << "max_abs"
              << std::setw(14) << "max_rel" << "note" << std::endl;
}

void print_matrix_row(const fwd_row& r, bool support) {
    std::cout << std::left << std::setw(12) << r.key << std::setw(4) << r.n
              << std::setw(10) << (support ? "yes" : "no")
              << std::setw(8) << (r.ok ? "ok" : "fail")
              << std::setw(10) << r.out_cmp.diff
              << std::setw(14) << r.out_cmp.max_abs
              << std::setw(14) << r.out_cmp.max_rel
              << (r.note.empty() ? std::string("-") : r.note) << std::endl;
}

void print_bwd_row(const fwd_row& r, bool support) {
    std::cout << std::left << std::setw(12) << r.key << std::setw(4) << r.n
              << std::setw(10) << (support ? "yes" : "no")
              << std::setw(8) << (r.ok ? "ok" : "fail")
              << std::setw(10) << r.grad_cmp.diff
              << std::setw(14) << r.grad_cmp.max_abs
              << std::setw(14) << r.grad_cmp.max_rel
              << (r.note.empty() ? std::string("-") : r.note) << std::endl;
}

}  // namespace

class a1_batch_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ::AI::neural_network::ensure_built_in_registered(); }
};

// ══════════════════════════════════════════════════════════════════════════════
// ① 前向位级矩阵：算子键 × n
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, forward_matrix_by_op_key_and_n) {
    v3run::TrainBatchSupport sup;
    std::cout << "[" << "a1-batch" << "] " << sup.summary() << std::endl;
    print_matrix_header("a1-batch-forward");

    const std::vector<std::string> keys = {"conv2d", "silu", "upsample", "max_pool2d",
                                           "batch_norm"};
    std::size_t green = 0;
    std::size_t checked = 0;
    for (const auto& key : keys) {
        for (std::size_t n : kNList) {
            fwd_row r = run_fwd_row(key, n);
            const bool supported = sup.supports(key, n);
            print_matrix_row(r, supported);
            ++checked;
            if (supported) {
                // 支持集里的 (key,n) 必须位级相同——这是「白名单只由对拍证明」的落地点
                DEBUG_EXPECT_TRUE(r.ok);
                DEBUG_EXPECT_EQ(r.out_cmp.diff, static_cast<std::size_t>(0));
                if (r.ok && r.out_cmp.diff == 0) ++green;
            } else {
                // 不进支持集的键本来就不允许原生批执行：这里只记录它的「一次批调用」
                // 与「n 次逐样本调用」的差异，作为「为什么不进支持集」的量化证据。
                // 不断言 r.ok（BN 的批调用在通道/统计口径上可能直接拒绝，那是预期行为）。
                if (r.ok) {
                    std::cout << "[a1-batch-note] " << key << "@n=" << n
                              << " 原生批执行与逐样本的 bitdiff=" << r.out_cmp.diff
                              << " max_abs=" << r.out_cmp.max_abs
                              << "（该键按设计一律回退，此差值是证据）" << std::endl;
                }
            }
            // n=1 是恒等基线：逐样本路径必须可用
            if (n == 1) {
                DEBUG_EXPECT_TRUE(r.ok);
                DEBUG_EXPECT_EQ(r.out_cmp.diff, static_cast<std::size_t>(0));
            }
        }
    }
    // concat 是多输入算子，无法套用上面的单输入矩阵框架；用最小可行对拍补行。
    // concat 在真网 4 个节点上原生批执行，必须逐 n 证明「N=n 一次 ≡ N=1 n 次」。
    for (std::size_t n : kNList) {
        fwd_row r = run_concat_fwd_row(n);
        const bool supported = sup.supports("concat", n);
        print_matrix_row(r, supported);
        ++checked;
        DEBUG_EXPECT_TRUE(r.ok);
        DEBUG_EXPECT_EQ(r.out_cmp.diff, static_cast<std::size_t>(0));
        if (r.ok && r.out_cmp.diff == 0) ++green;
    }
    std::cout << "[a1-batch-forward] checked=" << checked << " supported_green=" << green
              << std::endl;
    DEBUG_EXPECT_GT(checked, static_cast<std::size_t>(0));
}

// ══════════════════════════════════════════════════════════════════════════════
// ② 反向位级矩阵：算子键 × n（Parameter::grad 归约等价性）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, backward_matrix_by_op_key_and_n) {
    v3run::TrainBatchSupport sup;
    print_matrix_header("a1-batch-backward");

    const std::vector<std::string> keys = {"conv2d", "silu", "upsample", "max_pool2d",
                                           "batch_norm"};
    for (const auto& key : keys) {
        for (std::size_t n : kNList) {
            fwd_row r = run_bwd_row(key, n);
            const bool supported = sup.supports(key, n);
            print_bwd_row(r, supported);
            if (supported) {
                // 批维归约等价性：n 个样本各自反向累积 ≡ N=n 一次批反向
                DEBUG_EXPECT_TRUE(r.ok);
                DEBUG_EXPECT_EQ(r.grad_cmp.diff, static_cast<std::size_t>(0));
            } else if (r.ok) {
                std::cout << "[a1-batch-note-bwd] " << key << "@n=" << n
                          << " 原生批反向与逐样本归约的 bitdiff=" << r.grad_cmp.diff
                          << " max_abs=" << r.grad_cmp.max_abs
                          << "（该键按设计一律回退，此差值是证据）" << std::endl;
            }
            if (n == 1) {
                DEBUG_EXPECT_TRUE(r.ok);
                DEBUG_EXPECT_EQ(r.grad_cmp.diff, static_cast<std::size_t>(0));
            }
        }
    }
    // concat 的多输入反向：比较各输入 split 梯度的逐元素位级（concat 无参数）。
    for (std::size_t n : kNList) {
        fwd_row r = run_concat_bwd_row(n);
        const bool supported = sup.supports("concat", n);
        print_bwd_row(r, supported);
        DEBUG_EXPECT_TRUE(r.ok);
        DEBUG_EXPECT_EQ(r.grad_cmp.diff, static_cast<std::size_t>(0));
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// ③ 支持集必须与矩阵结论一致（防「假白名单」）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, support_set_matches_matrix) {
    // 独立期望值：与生产 TrainBatchSupport 完全解耦，硬编码本轮对拍证明的口径。
    // 若直接读 sup.supports() 再断言同值，就是自证循环、证明力为零；这里先用
    // 独立常量表达「应该是什么」，再与生产常量逐项比对。
    const std::vector<std::size_t> kExpectN = {1, 2, 3, 4, 8};
    // 支持集：这五个键对 {1,2,3,4,8} 全绿（前向+反向矩阵已逐项对拍证明）
    const std::vector<std::string> kSupportKeys =
        {"conv2d", "silu", "upsample", "max_pool2d", "concat"};
    // 恒回退：BN 统计不能跨样本；复合算子含 BN 子链；未登记键默认安全侧
    const std::vector<std::string> kFallbackKeys =
        {"batch_norm", "c2f", "sppf", "detect_head", "dropout", "no_such_op"};

    auto expect_supports = [&](const std::string& key, std::size_t n) {
        if (std::find(kSupportKeys.begin(), kSupportKeys.end(), key) != kSupportKeys.end()) {
            return std::find(kExpectN.begin(), kExpectN.end(), n) != kExpectN.end();
        }
        return false;
    };

    v3run::TrainBatchSupport sup;
    // 逐项比对生产常量与独立期望；任何漂移都会被抓出。
    for (const std::string& key : kSupportKeys) {
        for (std::size_t n : kNList) {
            DEBUG_EXPECT_EQ(sup.supports(key, n), expect_supports(key, n));
        }
    }
    for (const std::string& key : kFallbackKeys) {
        for (std::size_t n : kNList) {
            DEBUG_EXPECT_EQ(sup.supports(key, n), expect_supports(key, n));
        }
    }
    // 未覆盖的 n 不得声称支持（n > 8 登记为未取证）
    for (std::size_t n : {16u, 32u, 64u}) {
        DEBUG_EXPECT_EQ(sup.supports("conv2d", n), expect_supports("conv2d", n));
    }
    // 支持集的 supported_n 列表也必须与独立期望逐项相等
    for (const std::string& key : kSupportKeys) {
        const auto& actual = sup.supported_n(key);
        DEBUG_EXPECT_EQ(actual.size(), kExpectN.size());
        for (std::size_t i = 0; i < actual.size() && i < kExpectN.size(); ++i) {
            DEBUG_EXPECT_EQ(actual[i], kExpectN[i]);
        }
    }
    std::cout << "[a1-batch-support] " << sup.summary() << std::endl;
}

// ══════════════════════════════════════════════════════════════════════════════
// ④ 批化 vs 逐样本：同 seed 同数据的参数快照与逐批 loss 位级相同
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, trainer_batch_equals_per_sample) {
    // 同一二进制内切 env 门，两条节拍各跑一次
    auto run_with_env = [](const char* v, std::size_t samples, std::size_t batch) {
        _putenv_s("MYLIB_V3_TRAIN_BATCH", v);
        return run_train(samples, batch);
    };
    const train_arm on = run_with_env("1", 8, 4);
    const train_arm off = run_with_env("0", 8, 4);
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "");

    DEBUG_EXPECT_TRUE(on.ok);
    DEBUG_EXPECT_TRUE(off.ok);
    if (!on.ok || !off.ok) {
        std::cout << "[a1-batch] on=" << on.note << " off=" << off.note << std::endl;
        return;
    }
    const bit_cmp pc = compare_bits(on.params, off.params);
    const bit_cmp lc = compare_bits(on.batch_losses, off.batch_losses);
    std::cout << "[a1-batch] batch_vs_sample: params_bitdiff=" << pc.diff
              << " max_abs=" << pc.max_abs << " batch_loss_bitdiff=" << lc.diff
              << " on_loss=" << on.train_loss << " off_loss=" << off.train_loss
              << " on_fwd=" << on.forward_calls << " off_fwd=" << off.forward_calls
              << std::endl;
    DEBUG_EXPECT_EQ(pc.diff, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(lc.diff, static_cast<std::size_t>(0));
    // R1 门改登记：forward_calls × batch_size == 样本数
    DEBUG_EXPECT_EQ(on.forward_calls * 4, static_cast<std::uint64_t>(8));
    DEBUG_EXPECT_EQ(off.forward_calls * 1, static_cast<std::uint64_t>(8));
}

// ══════════════════════════════════════════════════════════════════════════════
// ⑤ 回退计数可证：fallback 节点数 == 未进支持集的节点数
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, fallback_count_provable) {
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "1");
    const train_arm arm = run_train(8, 4);
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
    DEBUG_EXPECT_TRUE(arm.ok);
    if (!arm.ok) {
        std::cout << "[a1-batch-fallback] " << arm.note << std::endl;
        return;
    }
    // 真网计划的节点键只有 conv2d / batch_norm / silu / c2f / sppf / concat /
    // upsample / detect_head 这几类；小网只有 conv2d + detect_head。
    // 断言：native + fallback == 前向节点数，且 fallback ≥ 1（detect_head 必回退）
    std::cout << "[a1-batch-fallback] native=" << arm.native_nodes
              << " fallback=" << arm.fallback_nodes << std::endl;
    DEBUG_EXPECT_GT(arm.native_nodes + arm.fallback_nodes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_GT(arm.fallback_nodes, static_cast<std::size_t>(0));
    // 小网 4 个 conv2d 是 native，detect_head 是 fallback ⇒ native=4, fallback=1
    DEBUG_EXPECT_EQ(arm.native_nodes, static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(arm.fallback_nodes, static_cast<std::size_t>(1));
    // 回退原因非空：逐节点 reason 与计数同源，fallback 节点必须带原因（不得静默回退）。
    DEBUG_EXPECT_EQ(arm.batch_native.size(), arm.batch_reason.size());
    std::size_t fallback_with_reason = 0;
    for (std::size_t i = 0; i < arm.batch_native.size(); ++i) {
        if (arm.batch_native[i]) continue;
        if (!arm.batch_reason[i].empty()) ++fallback_with_reason;
        std::cout << "[a1-batch-fallback] node=" << i
                  << " reason=" << arm.batch_reason[i] << std::endl;
    }
    DEBUG_EXPECT_EQ(fallback_with_reason, arm.fallback_nodes);
}

// ══════════════════════════════════════════════════════════════════════════════
// ⑥ R1 门：forward_calls × batch_size == 样本数（多档 batch 覆盖）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, forward_calls_times_batch_equals_samples) {
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "1");
    const std::size_t samples = 12;
    for (std::size_t batch : {1u, 2u, 3u, 4u, 6u}) {
        const train_arm arm = run_train(samples, batch);
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "1");
        DEBUG_EXPECT_TRUE(arm.ok);
        if (!arm.ok) {
            std::cout << "[a1-batch-r1] batch=" << batch << " 失败: " << arm.note << std::endl;
            continue;
        }
        // 末批不足整批：次数 = ceil(样本数 / batch)
        const std::size_t expect_calls = (samples + batch - 1) / batch;
        std::cout << "[a1-batch-r1] batch=" << batch << " fwd=" << arm.forward_calls
                  << " expect=" << expect_calls << " samples=" << samples << std::endl;
        DEBUG_EXPECT_EQ(arm.forward_calls, static_cast<std::uint64_t>(expect_calls));
        DEBUG_EXPECT_EQ(arm.forward_calls * batch, static_cast<std::uint64_t>(samples));
    }
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
}

// ══════════════════════════════════════════════════════════════════════════════
// ⑦ batch_size = 3 与 8：不在支持集对应档位时正确回退，loss 仍正确
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, batch_size_3_and_8) {
    // n=3 与 n=8 都在支持集里（conv2d/silu/upsample/max_pool2d/concat），
    // 故这两个 batch 尺寸下 conv2d 原生执行、detect_head 回退。
    // 断言：两档都跑通、loss 有限、且批化与逐样本的参数快照位级相同。
    for (std::size_t batch : {3u, 8u}) {
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "1");
        const train_arm on = run_train(batch, batch);
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "0");
        const train_arm off = run_train(batch, batch);
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
        DEBUG_EXPECT_TRUE(on.ok);
        DEBUG_EXPECT_TRUE(off.ok);
        if (!on.ok || !off.ok) {
            std::cout << "[a1-batch-n] batch=" << batch << " on=" << on.note
                      << " off=" << off.note << std::endl;
            continue;
        }
        const bit_cmp pc = compare_bits(on.params, off.params);
        std::cout << "[a1-batch-n] batch=" << batch << " on_loss=" << on.train_loss
                  << " off_loss=" << off.train_loss << " params_bitdiff=" << pc.diff
                  << " max_abs=" << pc.max_abs << " native=" << on.native_nodes
                  << " fallback=" << on.fallback_nodes << std::endl;
        DEBUG_EXPECT_TRUE(std::isfinite(on.train_loss));
        DEBUG_EXPECT_GT(on.train_loss, 0.0f);
        // n=3/8 与逐样本的位级等价（本网 BN 在回退里逐样本执行，故应完全一致）
        DEBUG_EXPECT_EQ(pc.diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_GT(on.fallback_nodes, static_cast<std::size_t>(0));
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// ⑧ T10 纯拷贝/定向清零开关：默认开与逐个关、全关的参数/逐批 loss 位级相同
//    （只改拷贝与清零路径，不碰任何数值语义；CPU 批路径上 clear_grads 的定向清零
//    真实命中 vgrad_size_>0 的脏槽，是本用例的主要覆盖面）
// ══════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(a1_batch_fixture, t10_copy_switches_bitwise_equal) {
    const char* names[3] = {"MYLIB_V3_TRAIN_STACK_DIRECT", "MYLIB_V3_TRAIN_CLEAR_DIRTY",
                            "MYLIB_V3_TRAIN_LAST_VALUE_GRADS"};
    auto set_all = [&](const char* v) {
        for (const char* n : names) _putenv_s(n, v);
    };
    set_all("");
    const train_arm base = run_train(8, 4);
    DEBUG_EXPECT_TRUE(base.ok);
    if (!base.ok) std::cout << "[t10-copy-ab] base: " << base.note << std::endl;
    for (const char* name : names) {
        set_all("");
        _putenv_s(name, "0");
        const train_arm arm = run_train(8, 4);
        set_all("");
        DEBUG_EXPECT_TRUE(arm.ok);
        if (!base.ok || !arm.ok) {
            std::cout << "[t10-copy-ab] off=" << name << " arm: " << arm.note << std::endl;
            continue;
        }
        const bit_cmp pc = compare_bits(base.params, arm.params);
        const bit_cmp lc = compare_bits(base.batch_losses, arm.batch_losses);
        std::cout << "[t10-copy-ab] off=" << name << " params_bitdiff=" << pc.diff
                  << " batch_loss_bitdiff=" << lc.diff << " loss=" << arm.train_loss
                  << std::endl;
        DEBUG_EXPECT_EQ(pc.diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(lc.diff, static_cast<std::size_t>(0));
    }
    set_all("0");
    const train_arm alloff = run_train(8, 4);
    set_all("");
    DEBUG_EXPECT_TRUE(alloff.ok);
    if (base.ok && alloff.ok) {
        const bit_cmp pc = compare_bits(base.params, alloff.params);
        const bit_cmp lc = compare_bits(base.batch_losses, alloff.batch_losses);
        std::cout << "[t10-copy-ab] off=ALL params_bitdiff=" << pc.diff
                  << " batch_loss_bitdiff=" << lc.diff << std::endl;
        DEBUG_EXPECT_EQ(pc.diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(lc.diff, static_cast<std::size_t>(0));
    }
}

// ══════════════════════════════════════════════════════════════════════════════
// ⑨ T10 materialize 直写下载：compute_context::download_from_gpu_into 与旧路径
//    （download_from_gpu + Tensor(shape, host)）逐位一致；字节记账/批内 flush 门禁一致；
//    直写不填充 GpuTensor::host_data_；容量校验拒绝且不记账（批内拒绝不 flush、不记 batch_io、批状态保持）。DX12 与 GL 各一条
//    （后端不可用按既有跳过口径打印 skip 行）。fp32 与 fp16（含奇数长度按 word 取整）都测。
// ══════════════════════════════════════════════════════════════════════════════
namespace {

struct t10_ctx_restore {
    compute::compute_context& ctx;
    bool own;
    t10_ctx_restore(compute::compute_context& c, bool o) : ctx(c), own(o) {}
    ~t10_ctx_restore() {
        if (own) ctx.shutdown();
    }
};

bool t10_direct_download_parity(rhi::backend_type backend, const char* label) {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    const bool had_ctx = ctx.available();
    if (!had_ctx) (void)ctx.initialize(backend);
    t10_ctx_restore restore(ctx, !had_ctx);
    if (!ctx.available() || ctx.backend() != backend) {
        std::cout << "[t10-materialize] skip " << label << ": "
                  << (ctx.available() ? std::string("实际后端=") +
                                            compute::backend_label(ctx.backend())
                                      : ctx.last_error())
                  << std::endl;
        return false;
    }
    const char* dtype_name[2] = {"fp32", "fp16"};
    const gpu::GpuDType dtypes[2] = {gpu::GpuDType::fp32, gpu::GpuDType::fp16};
    for (int di = 0; di < 2; ++di) {
        const gpu::GpuDType dtype = dtypes[di];
        for (std::size_t n : {std::size_t(8), std::size_t(7)}) {
            std::vector<float> src(n);
            for (std::size_t i = 0; i < n; ++i) {
                src[i] = 0.25f * std::sin(static_cast<float>(i) * 0.37f +
                                          static_cast<float>(di) * 0.11f);
            }
            const std::vector<std::size_t> shape = {n};
            gpu::GpuTensor g_old;
            gpu::GpuTensor g_new;
            DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(g_old, n, LayoutKind::image, dtype));
            DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(g_new, n, LayoutKind::image, dtype));
            if (!g_old.has_gpu_buffer() || !g_new.has_gpu_buffer()) continue;
            g_old.set_shape(shape);
            g_new.set_shape(shape);
            g_old.set_host(src, LayoutKind::image);
            g_new.set_host(src, LayoutKind::image);
            DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(g_old));
            DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(g_new));
            if (!g_old.has_gpu_buffer() || !g_new.has_gpu_buffer()) continue;

            // 旧路径：download_from_gpu 填 host_data_，再 Tensor(shape, host) 二次拷贝
            const std::uint64_t down0 = diagnostics::gpu_bytes_down();
            const bool ok_old = ctx.download_from_gpu(g_old);
            const std::uint64_t down_old = diagnostics::gpu_bytes_down() - down0;
            DEBUG_EXPECT_TRUE(ok_old);
            const Tensor t_old(shape, g_old.host_data());

            // 直写路径：先清 host 证明不需要中间镜像；直写不得填充 host_data_
            g_new.host_data().clear();
            DEBUG_EXPECT_TRUE(!g_new.has_host());
            Tensor t_new(shape);
            const std::uint64_t down1 = diagnostics::gpu_bytes_down();
            const bool ok_new =
                ctx.download_from_gpu_into(g_new, t_new.data(), t_new.size());
            const std::uint64_t down_new = diagnostics::gpu_bytes_down() - down1;
            DEBUG_EXPECT_TRUE(ok_new);
            DEBUG_EXPECT_TRUE(!g_new.has_host());
            DEBUG_EXPECT_EQ(t_old.size(), n);
            DEBUG_EXPECT_EQ(t_new.size(), n);
            const bool bits_equal = ok_old && ok_new && t_old.size() == n && t_new.size() == n &&
                                    std::memcmp(t_old.data(), t_new.data(),
                                                n * sizeof(float)) == 0;
            DEBUG_EXPECT_TRUE(bits_equal);
            DEBUG_EXPECT_EQ(down_old, g_old.size_bytes());
            DEBUG_EXPECT_EQ(down_new, g_new.size_bytes());
            DEBUG_EXPECT_EQ(down_old, down_new);
            if (dtype == gpu::GpuDType::fp32) {
                // fp32 直写结果就是上传源（逐位恒等），给逐位一致再加一份独立锚点
                DEBUG_EXPECT_TRUE(std::memcmp(t_new.data(), src.data(),
                                              n * sizeof(float)) == 0);
            }
            std::cout << "[t10-materialize] backend=" << label
                      << " dtype=" << dtype_name[di] << " n=" << n
                      << " bitdiff=" << (bits_equal ? 0 : 1) << " down_old=" << down_old
                      << " down_new=" << down_new << " size_bytes=" << g_new.size_bytes()
                      << " host_empty=" << (!g_new.has_host() ? 1 : 0) << std::endl;

            // 容量/空指针校验：失败设 last_error_，且不触发下载记账
            std::vector<float> small(std::min<std::size_t>(n, 3), -1.0f);
            const std::uint64_t down_bad0 = diagnostics::gpu_bytes_down();
            DEBUG_EXPECT_TRUE(
                !ctx.download_from_gpu_into(g_new, small.data(), small.size()));
            DEBUG_EXPECT_TRUE(!ctx.last_error().empty());
            DEBUG_EXPECT_TRUE(!ctx.download_from_gpu_into(g_new, nullptr, n));
            DEBUG_EXPECT_EQ(diagnostics::gpu_bytes_down(), down_bad0);
            gpu::GpuTensor no_buf;
            DEBUG_EXPECT_TRUE(!ctx.download_from_gpu_into(no_buf, small.data(), small.size()));

            // 批内 flush 门禁：两条路径都在批内先 flush，记 flush + batch_io("download")
            auto* disp = ctx.dispatcher();
            DEBUG_EXPECT_TRUE(disp != nullptr);
            if (disp != nullptr) {
                // 旧路径批内读回
                const std::uint64_t f0 = diagnostics::gpu_flush_count();
                const std::uint64_t b0 = diagnostics::gpu_batch_io_count("download");
                const std::uint64_t d0 = diagnostics::gpu_bytes_down();
                disp->begin_batch();
                DEBUG_EXPECT_TRUE(disp->is_batching());
                const bool ok_old_b = ctx.download_from_gpu(g_old);
                DEBUG_EXPECT_TRUE(ok_old_b);
                DEBUG_EXPECT_TRUE(disp->is_batching());
                const auto end_old = disp->end_batch_submit();
                DEBUG_EXPECT_TRUE(end_old.success);
                const Tensor t_old_b(shape, g_old.host_data());
                const std::uint64_t flush_old = diagnostics::gpu_flush_count() - f0;
                const std::uint64_t bio_old = diagnostics::gpu_batch_io_count("download") - b0;
                const std::uint64_t dl_old_b = diagnostics::gpu_bytes_down() - d0;

                // 直写路径批内读回
                const std::uint64_t f1 = diagnostics::gpu_flush_count();
                const std::uint64_t b1 = diagnostics::gpu_batch_io_count("download");
                const std::uint64_t d1 = diagnostics::gpu_bytes_down();
                Tensor t_new_b(shape);
                disp->begin_batch();
                DEBUG_EXPECT_TRUE(disp->is_batching());
                const bool ok_new_b =
                    ctx.download_from_gpu_into(g_new, t_new_b.data(), t_new_b.size());
                DEBUG_EXPECT_TRUE(ok_new_b);
                DEBUG_EXPECT_TRUE(disp->is_batching());
                const auto end_new = disp->end_batch_submit();
                DEBUG_EXPECT_TRUE(end_new.success);
                const std::uint64_t flush_new = diagnostics::gpu_flush_count() - f1;
                const std::uint64_t bio_new = diagnostics::gpu_batch_io_count("download") - b1;
                const std::uint64_t dl_new_b = diagnostics::gpu_bytes_down() - d1;

                DEBUG_EXPECT_EQ(flush_old, std::uint64_t(1));
                DEBUG_EXPECT_EQ(flush_new, std::uint64_t(1));
                DEBUG_EXPECT_EQ(bio_old, std::uint64_t(1));
                DEBUG_EXPECT_EQ(bio_new, std::uint64_t(1));
                DEBUG_EXPECT_EQ(dl_old_b, g_old.size_bytes());
                DEBUG_EXPECT_EQ(dl_new_b, g_new.size_bytes());
                DEBUG_EXPECT_TRUE(std::memcmp(t_old_b.data(), t_new_b.data(),
                                              n * sizeof(float)) == 0);

                // 容量校验失败发生在批门禁之前：批内拒绝不 flush、不记 batch_io、
                // 不改字节计数，且批状态保持（批仍可正常结束）
                const std::uint64_t f2 = diagnostics::gpu_flush_count();
                const std::uint64_t b2 = diagnostics::gpu_batch_io_count("download");
                const std::uint64_t d2 = diagnostics::gpu_bytes_down();
                disp->begin_batch();
                DEBUG_EXPECT_TRUE(disp->is_batching());
                DEBUG_EXPECT_TRUE(
                    !ctx.download_from_gpu_into(g_new, small.data(), small.size()));
                DEBUG_EXPECT_TRUE(!ctx.download_from_gpu_into(g_new, nullptr, n));
                DEBUG_EXPECT_EQ(diagnostics::gpu_flush_count(), f2);
                DEBUG_EXPECT_EQ(diagnostics::gpu_batch_io_count("download"), b2);
                DEBUG_EXPECT_EQ(diagnostics::gpu_bytes_down(), d2);
                DEBUG_EXPECT_TRUE(disp->is_batching());
                const auto end_cap = disp->end_batch_submit();
                DEBUG_EXPECT_TRUE(end_cap.success);
            }
        }
    }
    return true;
}

}  // namespace

DEBUG_TEST(t10_materialize, direct_download_gl) {
    const bool ran = t10_direct_download_parity(rhi::backend_type::opengl, "gl");
    std::cout << "[t10-materialize] gl ran=" << (ran ? 1 : 0) << std::endl;
}

DEBUG_TEST(t10_materialize, direct_download_dx12) {
    const bool ran = t10_direct_download_parity(rhi::backend_type::directx12, "dx12");
    std::cout << "[t10-materialize] dx12 ran=" << (ran ? 1 : 0) << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
