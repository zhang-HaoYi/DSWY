// test_train_loss_bridge.cpp - T2 v1 语义桥的验收用例（R1 2026-12-12 单段口径）
//
// 参照侧（ref）不复用 loss_bridge 的任何代码路径：它在本文件里按 v1 的 sample 口径
// 手写一遍（逐样本 compute → gradient，无批分母、无两遍协议），并手写一份 setup 参数表；
// 两份损失实例都经 LossRegistry 建出。桥侧只喂 NetworkConfig 与 det 输出张量。
//
// 用例清单：
//   ① 配置键同源：桥的派生参数表与手写参数表逐键相同，并打印实际生效值
//      （含 denom_scope 读回 sample）
//   ② 合成小图批 3 位级对拍：逐样本 loss / dPred / 参数梯度；每样本恰一次 assign；
//      逐样本累加次数必须等于 nb（累加那道门自证）
//   ③ 真实 det 标注（合成输入 / 合成 det 头）单样本对拍，登记 max_abs 与相对差；
//      真实标注资产缺失时本用例不执行断言，main 统一返回 77（CTest 记 Skipped）
//   ④ inject_dpred 尺寸校验：超尺寸与欠尺寸各一例，同码 V3TR1014
//   ⑤ 单段边界与错误码：样本形状不符（V3TR1018）/ 损失类型非法（V3TR1015）/
//      det value 名为空（V3TR1016）；并取证「每样本 assign 增量恰 1」
//   ⑥ 配置与强制口径冲突：写 batch 时记冲突诊断、不报错、仍按 sample 生效

#include "debug/test.hpp"

#include "../asset_skip.h"

#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/loss_bridge.h"
#include "AI/neural_network/v3/train/train_plan.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3reg = AI::neural_network::v3::registry;
namespace v3train = AI::neural_network::v3::train;
namespace v3run = AI::neural_network::v3::run;

namespace {

constexpr int kNc = 4;
constexpr int kRegMax = 16;
constexpr int kImg = 32;
constexpr int kDetCh = kNc + 4 * kRegMax;          // 68
// 画布 32 与 stride {8,16,32} 推出的三档网格：4x4 + 2x2 + 1x1 = 21 锚点
constexpr int kAnchors0 = 4;
constexpr int kAnchors1 = 2;
constexpr int kAnchors2 = 1;
constexpr int kAnchors = kAnchors0 * kAnchors0 + kAnchors1 * kAnchors1 +
                         kAnchors2 * kAnchors2;    // 21
constexpr std::size_t kPred = static_cast<std::size_t>(kAnchors) * kDetCh;  // 1428

const char* kDetValue = "v_det";

// 与 v1 预设同款的权重与分配器参数（两份路径共用同一批字面量）
constexpr double kBoxWeight = 7.5;
constexpr double kClsWeight = 0.5;
constexpr double kDflWeight = 1.5;

ParamValue I(std::int64_t v) { return v; }

v3reg::Registry make_reg() {
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    return reg;
}

// ─── 同一份 NetworkConfig：布局元数据在 detect_head，权重与分配器键在 loss.params ───
NetworkConfig make_network_config(const std::string& loss_type = "yolov8") {
    NetworkConfig net;
    net.name = "t2_loss_bridge";
    net.version = "1.0";
    OperatorConfig head;
    head.type = "detect_head";
    head.name = "detect";
    head.params["num_classes"] = kNc;
    head.params["reg_max"] = kRegMax;
    head.params["block_order"] = std::string("cls_first");
    head.params["in_channels_list"] = std::vector<int>{8, 8, 8};
    head.params["branch_depth"] = 3;
    net.operators.push_back(head);
    net.loss.type = loss_type;
    net.loss.params["box_weight"] = kBoxWeight;
    net.loss.params["cls_weight"] = kClsWeight;
    net.loss.params["dfl_weight"] = kDflWeight;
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

// 参照侧手写参数表：键名与取值照 NetworkConfig 原样抄录，不经桥的任何派生代码。
// denom_scope 显式写 sample —— 这是 v1 的缺省口径，也是单段逐样本的对拍口径。
std::map<std::string, std::any> ref_params() {
    std::map<std::string, std::any> p;
    p["num_classes"] = kNc;
    p["reg_max"] = kRegMax;
    p["block_order"] = std::string("cls_first");
    p["scale_sizes"] = std::vector<std::pair<int, int>>{{4, 4}, {2, 2}, {1, 1}};
    p["box_weight"] = kBoxWeight;
    p["cls_weight"] = kClsWeight;
    p["dfl_weight"] = kDflWeight;
    p["assigner_type"] = std::string("cqglw_taa");
    p["behavior_rev"] = std::string("V1");
    p["conflict_rule"] = std::string("order");
    p["beta"] = 2.0;
    p["stage_a_score_ema"] = 0.9;
    p["min_pos_iou"] = 0.2;
    p["size_weighted_loss"] = 1;
    p["denom_scope"] = std::string("sample");
    return p;
}

// 参照侧损失实例：注册表建出 + 手写参数表 setup，denom_scope 显式 sample
std::shared_ptr<LossBase> make_ref_loss() {
    auto created = ::AI::neural_network::registry::LossRegistry::create("yolov8");
    if (!created.ok()) return nullptr;
    auto l = created.value();
    auto su = l->setup(ref_params());
    if (!su.ok()) return nullptr;
    return l;
}

constexpr int kMaxK = 3;

// HeadSpec 照 test_train_session.cpp 的 det_head_params 配方（species 与 class_species
// 参与损失布局派生，缺它会触发 V3TR1002/V3TR1004）
Params det_head_params(const std::string& branch) {
    HeadSpec spec;
    spec.kind = "det";
    spec.branch_node = branch;
    spec.num_classes = kNc;
    spec.reg_max = kRegMax;
    spec.strides = {8, 16, 32};
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", kMaxK, false},
                    {"grass_b", kMaxK, false},
                    {"grass_c", kMaxK, false}};
    spec.class_species = {0, 1, 2, 3};
    spec.outputs = {kDetValue};
    auto p = head_spec_to_params(spec);
    return p.ok() ? p.value() : Params{};
}

// det 单任务小图：x[21,4] - dense - silu - dense[21,68]，与 T1 配方同款建图方式
Ir make_ir() {
    Ir ir;
    ir.name = "t2_bridge_synth";
    auto val = [](const std::string& n, const std::string& prod,
                  std::vector<std::int64_t> shape) {
        Value v;
        v.name = n;
        v.kind = prod.empty() ? ValueKind::input : ValueKind::activation;
        v.dtype = DType::f32;
        v.shape = std::move(shape);
        v.layout = Layout::nchw;
        v.producer = prod;
        return v;
    };
    ir.values.push_back(val("x", "", {kAnchors, 4}));
    ir.values.push_back(val("v_trunk", "trunk", {kAnchors, 8}));
    ir.values.push_back(val("v_act", "act", {kAnchors, 8}));
    ir.values.push_back(val("v_det", "head_det", {kAnchors, kDetCh}));

    auto node = [](const std::string& name, const std::string& op, const std::string& in,
                   const std::string& out, std::int64_t in_f, std::int64_t out_f) {
        Node n;
        n.name = name;
        n.op_key = op;
        n.inputs = {{"input_00", in}};
        n.outputs = {{"output_00", out}};
        if (in_f > 0) n.params = {{"in_features", I(in_f)}, {"out_features", I(out_f)}};
        return n;
    };
    ir.nodes.push_back(node("trunk", "dense", "x", "v_trunk", 4, 8));
    ir.nodes.push_back(node("act", "silu", "v_trunk", "v_act", 0, 0));
    ir.nodes.push_back(node("head_det", "dense", "v_act", "v_det", 8, kDetCh));
    ir.outputs = {kDetValue};

    Task det;
    det.name = "det";
    det.kind = "det";
    det.outputs = {kDetValue};
    det.head_spec = det_head_params("head_det");
    det.loss = "det";
    ir.tasks = {det};
    ir.rebuild_connectivity();
    return ir;
}

v3c::CompileOptions base_opts() {
    v3c::CompileOptions o;
    o.thread_budget = 4;
    o.run_ir_validation = false;
    return o;
}

v3train::TrainOptions train_opts() {
    v3train::TrainOptions t;
    t.optimizer = "sgd";
    t.lr = 0.01;
    t.momentum = 0.0;
    t.weight_decay = 0.0;
    return t;
}

// 与 test_train_plan / test_train_session 同一份确定性权重初始化（对拍前提）
void init_weights(ExecPlan& plan) {
    for (std::size_t ni = 0; ni < plan.operators.size(); ++ni) {
        auto& op = plan.operators[ni];
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            auto& vals = params[pi]->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                const float seed = static_cast<float>(ni * 131 + pi * 17 + i);
                vals[i] = 0.05f * std::sin(seed * 0.7f) + 0.01f * std::cos(seed * 1.3f);
            }
            params[pi]->touch();
        }
    }
}

Tensor make_input(int seed) {
    std::vector<float> x(static_cast<std::size_t>(kAnchors) * 4);
    for (std::size_t i = 0; i < x.size(); ++i) {
        const float a = static_cast<float>(i) * 0.9f + static_cast<float>(seed) * 1.7f;
        x[i] = 0.3f * std::sin(a);
    }
    return Tensor({kAnchors, 4}, x);
}

// 画布系归一化 [N,5] 目标：类别 id 0..3，框覆盖画布中部到边缘，保证有正样本
Tensor make_target(int seed) {
    std::vector<float> t;
    const int cls0 = (seed + 1) % kNc;
    const int cls1 = (seed + 2) % kNc;
    // 大框（覆盖多数锚点中心）+ 中框，两者类别不同
    t.insert(t.end(), {static_cast<float>(cls0), 0.02f, 0.03f, 0.62f, 0.58f});
    t.insert(t.end(), {static_cast<float>(cls1), 0.55f, 0.30f, 0.98f, 0.95f});
    return Tensor({2, 5}, t);
}

std::vector<float> tensor_values(const Tensor& t) {
    return std::vector<float>(t.values().begin(), t.values().end());
}

std::size_t bit_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return std::max(a.size(), b.size());
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) ++d;
    }
    return d;
}

std::size_t grad_bits_diff(const std::vector<std::pair<std::string, std::vector<float>>>& a,
                           const std::vector<std::pair<std::string, std::vector<float>>>& b) {
    if (a.size() != b.size()) return 1;
    std::size_t d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) ++d;
        d += bit_diff(a[i].second, b[i].second);
    }
    return d;
}

// 逐样本参数梯度按样本序累加（sample 口径下批内梯度就是各样本之和）。
// 返回本次实际累加进去的样本数（1 = 累加成功，0 = 快照为空或项数/名字/尺寸不符）。
// 调用方据此断言累加次数 == 样本数：让「批参数梯度 == 各样本之和」这条门自证，
// 而不是在空快照上被 grad_bits_diff 的 0 恒真通过（尺寸不符一律判失败，不静默跳过）。
std::size_t accum_param_grads(std::vector<std::pair<std::string, std::vector<float>>>& acc,
                              const std::vector<std::pair<std::string, std::vector<float>>>& snap,
                              const char* tag) {
    if (snap.empty()) {
        std::cout << "[bridge] " << tag << " 参数梯度快照为空（backward 未产出可累加项）"
                  << std::endl;
        DEBUG_EXPECT_TRUE(!snap.empty());
        return 0;
    }
    if (acc.empty()) {
        acc = snap;
        return 1;
    }
    if (acc.size() != snap.size()) {
        std::cout << "[bridge] " << tag << " 参数梯度项数不符: acc=" << acc.size()
                  << " snap=" << snap.size() << std::endl;
        DEBUG_EXPECT_TRUE(acc.size() == snap.size());
        return 0;
    }
    for (std::size_t i = 0; i < acc.size(); ++i) {
        if (acc[i].first != snap[i].first) {
            std::cout << "[bridge] " << tag << " 第 " << i << " 项参数名不符: acc="
                      << acc[i].first << " snap=" << snap[i].first << std::endl;
            DEBUG_EXPECT_TRUE(acc[i].first == snap[i].first);
            return 0;
        }
        if (acc[i].second.size() != snap[i].second.size()) {
            std::cout << "[bridge] " << tag << " 第 " << i << " 项尺寸不符: acc="
                      << acc[i].second.size() << " snap=" << snap[i].second.size() << std::endl;
            DEBUG_EXPECT_TRUE(acc[i].second.size() == snap[i].second.size());
            return 0;
        }
        for (std::size_t k = 0; k < acc[i].second.size(); ++k) {
            acc[i].second[k] += snap[i].second[k];
        }
    }
    return 1;
}

// 参照侧手写清洗：sample 口径只把非有限值置 0（不乘 1/nb——没有批分母）
std::vector<float> ref_clean(const Tensor& g) {
    std::vector<float> out(g.size(), 0.0f);
    for (std::size_t k = 0; k < g.size(); ++k) {
        const float v = g.data()[k];
        out[k] = std::isfinite(v) ? v : 0.0f;
    }
    return out;
}

double max_abs_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 1e30;
    double m = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double d = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
        if (d > m) m = d;
    }
    return m;
}

double max_rel_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 1e30;
    double m = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double den = std::max(std::fabs(static_cast<double>(a[i])), 1e-12);
        const double d = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i])) / den;
        if (d > m) m = d;
    }
    return m;
}

// 真实数据集路径解析：编译期 SOURCE_DIR 在非 ASCII 仓库路径下会被 MSVC 命令行编码
// 破坏，故优先按运行期可解析的位置找（仓库根相对 cwd、可执行文件相对），
// SOURCE_DIR 仅作最后兜底。
std::string locate_dataset() {
    const std::string rel =
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8.ndjson";
    namespace fs = std::filesystem;
    std::vector<fs::path> cands;
    cands.emplace_back(rel);
    for (int up = 3; up <= 6; ++up) {
        fs::path p;
        for (int i = 0; i < up; ++i) p /= "..";
        p /= rel;
        cands.push_back(p);
    }
    cands.emplace_back(fs::path(SOURCE_DIR) / rel);
    for (const auto& c : cands) {
        std::error_code ec;
        if (fs::exists(c, ec) && !ec) return c.string();
    }
    return cands.front().string();
}

// 资产缺失时 main 的跳过判据（与 AssetSkip 同口径：本目标只有这个真实资产依赖）
const std::string& dataset_path_ref() {
    static const std::string p = locate_dataset();
    return p;
}

// 建计划失败的诊断打印（DEBUG_ASSERT_TRUE 只报表达式真假，不报错误消息）
template <typename T>
bool check_plan(const mylib::result<T>& r, const char* tag) {
    if (r.ok()) return true;
    std::cout << "[bridge] compile_train " << tag << " 失败: " << r.message() << std::endl;
    return false;
}

}  // namespace
class loss_bridge_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── ① 配置键同源：桥派生表与手写表逐键相同，并打印实际生效值 ─────────────────
DEBUG_TEST_F(loss_bridge_fixture, config_keys_from_same_source) {
    const NetworkConfig net = make_network_config();
    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    DEBUG_ASSERT_TRUE(br.valid());
    if (!br.valid()) {
        std::cout << "[bridge] 构造失败: " << br.error() << std::endl;
        return;
    }
    const auto& p = br.derived_params();
    auto ri = [&](const char* k) -> int {
        auto it = p.find(k);
        if (it == p.end()) return -999;
        if (auto* v = std::any_cast<int>(&it->second)) return *v;
        return -998;
    };
    auto rs = [&](const char* k) -> std::string {
        auto it = p.find(k);
        if (it == p.end()) return "<missing>";
        if (auto* v = std::any_cast<std::string>(&it->second)) return *v;
        return "<not-string>";
    };
    auto rd = [&](const char* k) -> double {
        auto it = p.find(k);
        if (it == p.end()) return -1e30;
        if (auto* v = std::any_cast<double>(&it->second)) return *v;
        if (auto* f = std::any_cast<float>(&it->second)) return static_cast<double>(*f);
        return -1e29;
    };
    const auto rp = ref_params();
    auto rpi = [&](const char* k) {
        return std::any_cast<int>(rp.at(k));
    };
    auto rpd = [&](const char* k) {
        return std::any_cast<double>(rp.at(k));
    };
    auto rps = [&](const char* k) {
        return std::any_cast<std::string>(rp.at(k));
    };

    DEBUG_EXPECT_TRUE(ri("num_classes") == rpi("num_classes"));
    DEBUG_EXPECT_TRUE(ri("reg_max") == rpi("reg_max"));
    DEBUG_EXPECT_TRUE(rs("block_order") == rps("block_order"));
    DEBUG_EXPECT_TRUE(rd("box_weight") == rpd("box_weight"));
    DEBUG_EXPECT_TRUE(rd("cls_weight") == rpd("cls_weight"));
    DEBUG_EXPECT_TRUE(rd("dfl_weight") == rpd("dfl_weight"));
    // 强制口径 = sample（单段逐样本），且与参照侧手写表逐键相同
    DEBUG_EXPECT_TRUE(rs("denom_scope") == std::string("sample"));
    DEBUG_EXPECT_TRUE(rs("assigner_type") == std::string("cqglw_taa"));
    DEBUG_EXPECT_TRUE(rs("denom_scope") == rps("denom_scope"));
    DEBUG_EXPECT_TRUE(rs("assigner_type") == rps("assigner_type"));
    DEBUG_EXPECT_TRUE(br.num_classes() == kNc);
    DEBUG_EXPECT_TRUE(br.reg_max() == kRegMax);
    DEBUG_EXPECT_TRUE(br.scale_sizes().size() == 3);
    DEBUG_EXPECT_TRUE(br.scale_sizes()[0] == std::make_pair(4, 4));
    DEBUG_EXPECT_TRUE(br.scale_sizes()[1] == std::make_pair(2, 2));
    DEBUG_EXPECT_TRUE(br.scale_sizes()[2] == std::make_pair(1, 1));
    DEBUG_EXPECT_TRUE(br.expected_pred_size() == kPred);
    // 实际生效值必须真是 v1 实例读回的那一份
    DEBUG_EXPECT_TRUE(br.assigner_type() == "cqglw_taa");
    DEBUG_EXPECT_TRUE(br.denom_scope() == "sample");
    std::cout << "[bridge] nc=" << br.num_classes() << " reg_max=" << br.reg_max()
              << " block_order=" << br.block_order() << " scale_sizes="
              << br.scale_sizes()[0].first << "x" << br.scale_sizes()[0].second << ","
              << br.scale_sizes()[1].first << "x" << br.scale_sizes()[1].second << ","
              << br.scale_sizes()[2].first << "x" << br.scale_sizes()[2].second
              << " denom_scope=" << br.denom_scope() << " assigner_type=" << br.assigner_type()
              << " pred_size=" << br.expected_pred_size()
              << " weights=" << rd("box_weight") << "/" << rd("cls_weight") << "/"
              << rd("dfl_weight") << std::endl;
    for (const auto& n : br.config_notes()) std::cout << "[bridge] note: " << n << std::endl;
}

// ── ② 合成小图批发 3 样本位级对拍（loss / dPred / 参数梯度 / assign 计数）──────
DEBUG_TEST_F(loss_bridge_fixture, synthetic_sample_bitwise_parity) {
    const NetworkConfig net = make_network_config();
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trnA = v3train::compile_train(ir, reg, base_opts(), train_opts());
    auto trnB = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trnA, "A") && check_plan(trnB, "B"));
    if (!trnA.ok() || !trnB.ok()) return;
    init_weights(trnA.value().plan);
    init_weights(trnB.value().plan);

    constexpr std::size_t nb = 3;
    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    DEBUG_ASSERT_TRUE(br.valid());
    if (!br.valid()) {
        std::cout << "[bridge] 构造失败: " << br.error() << std::endl;
        return;
    }
    auto ref = make_ref_loss();
    DEBUG_ASSERT_TRUE(ref != nullptr);
    if (!ref) return;
    auto* ref_yolo = dynamic_cast<::AI::neural_network::loss::Yolov8Loss*>(ref.get());
    DEBUG_ASSERT_TRUE(ref_yolo != nullptr);
    if (!ref_yolo) return;

    v3run::TrainSession sesA(trnA.value());
    v3run::TrainSession sesB(trnB.value());
    DEBUG_ASSERT_TRUE(sesA.valid() && sesB.valid());
    if (!sesA.valid() || !sesB.valid()) return;

    // 单段节拍：每样本一次前向 + 一次 step_sample + 一次反向
    std::vector<std::pair<std::string, std::vector<float>>> pgA;
    std::vector<std::pair<std::string, std::vector<float>>> pgB;
    std::size_t pgA_n = 0;
    std::size_t pgB_n = 0;
    std::size_t loss_bits = 0;
    std::size_t dpred_bits = 0;
    std::size_t assign_per_sample_ok = 0;
    std::vector<float> lossA;
    std::vector<float> lossB;
    for (std::size_t s = 0; s < nb; ++s) {
        const Tensor input = make_input(static_cast<int>(s));
        const Tensor target = make_target(static_cast<int>(s));
        auto fA = sesA.forward({input});
        auto fB = sesB.forward({input});
        DEBUG_ASSERT_TRUE(fA.ok() && fB.ok());
        if (!fA.ok() || !fB.ok()) return;
        DEBUG_ASSERT_TRUE(fA.value().size() == 1 && fB.value().size() == 1);
        if (fA.value().size() != 1 || fB.value().size() != 1) return;
        const Tensor predA = fA.value()[0];
        const Tensor predB = fB.value()[0];
        DEBUG_EXPECT_TRUE(bit_diff(tensor_values(predA), tensor_values(predB)) == 0);

        // 桥侧：单段；参照侧：手写 compute → gradient（sample 口径）
        const std::size_t assign_before = br.assign_invoke_count();
        auto st = br.step_sample(predA, target);
        DEBUG_ASSERT_TRUE(st.ok());
        if (!st.ok()) {
            std::cout << "[bridge] step_sample 失败: " << st.message() << std::endl;
            return;
        }
        // 每样本恰一次 assign：一次 step_sample 的增量必须是 1（不是 2，也不随批增长）
        const std::size_t assign_delta = br.assign_invoke_count() - assign_before;
        DEBUG_EXPECT_TRUE(assign_delta == 1);
        if (assign_delta == 1) ++assign_per_sample_ok;

        auto lb = ref->compute(predB, target);
        auto gb = ref->gradient(predB, target);
        DEBUG_ASSERT_TRUE(lb.ok() && gb.ok());
        if (!lb.ok() || !gb.ok()) return;
        lossA.push_back(st.value().loss);
        lossB.push_back(lb.value());
        loss_bits += bit_diff({st.value().loss}, {lb.value()});
        const std::vector<float> dB = ref_clean(gb.value());
        DEBUG_EXPECT_TRUE(st.value().dpred.size() == kPred);
        dpred_bits += bit_diff(st.value().dpred, dB);

        DEBUG_EXPECT_TRUE(sesA.inject_dpred(kDetValue, st.value().dpred).ok());
        DEBUG_EXPECT_TRUE(sesB.inject_dpred(kDetValue, dB).ok());
        DEBUG_ASSERT_TRUE(sesA.backward().ok() && sesB.backward().ok());
        pgA_n += accum_param_grads(pgA, sesA.param_grad_snapshot(), "桥侧");
        pgB_n += accum_param_grads(pgB, sesB.param_grad_snapshot(), "参照侧");
    }
    DEBUG_EXPECT_TRUE(loss_bits == 0);
    DEBUG_EXPECT_TRUE(dpred_bits == 0);
    // 每样本恰一次 assign：成功计数必须等于样本数（批内不随样本数增长）
    DEBUG_EXPECT_TRUE(assign_per_sample_ok == nb);
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == nb);
    DEBUG_EXPECT_TRUE(ref_yolo->assign_invoke_count() == nb);
    // 「批参数梯度 = 各样本之和」自证：累加次数必须恰为 nb，两个累加器都必须非空
    DEBUG_EXPECT_TRUE(pgA_n == nb);
    DEBUG_EXPECT_TRUE(pgB_n == nb);
    DEBUG_EXPECT_TRUE(!pgA.empty());
    DEBUG_EXPECT_TRUE(!pgB.empty());
    const std::size_t pg_bits = grad_bits_diff(pgA, pgB);
    DEBUG_EXPECT_TRUE(pg_bits == 0);
    std::cout << "[bridge] synth nb=" << nb << " loss bit-diff=" << loss_bits
              << " dPred bit-diff=" << dpred_bits
              << " assign=" << br.assign_invoke_count() << "/" << nb
              << "（每样本增量 1 的样本数 " << assign_per_sample_ok << "/" << nb << "）"
              << " param_grad bit-diff=" << pg_bits << " params=" << pgA.size()
              << " pg_accum=" << pgA_n << "/" << pgB_n << " (期望各 " << nb << ")"
              << " loss首=" << (lossA.empty() ? -1.0f : lossA.front())
              << " loss末=" << (lossA.empty() ? -1.0f : lossA.back())
              << " 参照末=" << (lossB.empty() ? -1.0f : lossB.back()) << std::endl;
}

// ── ②b assign 计数不随批样本数增长：nb=1/2/4 各喂一遍，增量恒等于样本数 ──────
DEBUG_TEST_F(loss_bridge_fixture, assign_once_per_sample) {
    const NetworkConfig net = make_network_config();
    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    DEBUG_ASSERT_TRUE(br.valid());
    if (!br.valid()) return;

    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trn, "assign"));
    if (!trn.ok()) return;
    init_weights(trn.value().plan);
    v3run::TrainSession ses(trn.value());
    DEBUG_ASSERT_TRUE(ses.valid());
    if (!ses.valid()) return;

    for (std::size_t nb : {std::size_t(1), std::size_t(2), std::size_t(4)}) {
        const std::size_t before = br.assign_invoke_count();
        const std::uint64_t fwd_before = ses.forward_calls();
        for (std::size_t s = 0; s < nb; ++s) {
            auto fw = ses.forward({make_input(static_cast<int>(s))});
            DEBUG_ASSERT_TRUE(fw.ok());
            if (!fw.ok()) return;
            auto st = br.step_sample(fw.value()[0], make_target(static_cast<int>(s)));
            DEBUG_ASSERT_TRUE(st.ok());
            if (!st.ok()) return;
        }
        const std::size_t delta = br.assign_invoke_count() - before;
        const std::uint64_t fwd_delta = ses.forward_calls() - fwd_before;
        std::cout << "[bridge] nb=" << nb << " assign 增量=" << delta
                  << "（期望 " << nb << "）forward 次数=" << fwd_delta
                  << "（期望 " << nb << "）" << std::endl;
        DEBUG_EXPECT_TRUE(delta == nb);
        // 单段口径的关键读数：一次 step_sample 不额外前向，前向次数 == 样本数
        DEBUG_EXPECT_TRUE(fwd_delta == nb);
    }
}

// ── ③ 真实 det 标注（合成输入 / 合成 det 头）单样本对拍 ──────────────────────
// 真实标注来自 DetectDataset 的数据集样本；输入张量与 det 头权重都是合成的。
// 资产缺失不进断言：本用例打印 [SKIP] 后返回，main 统一返回 77（CTest 记 Skipped），
// 资产就位时照旧跑完全部断言（同 tests/ai/neural_network/asset_skip.h 口径）。
DEBUG_TEST_F(loss_bridge_fixture, real_det_sample_parity) {

    const std::string resolved = locate_dataset();
    auto ds = data::DetectDataset::create(resolved, static_cast<size_t>(kImg), 2, false);
    if (!ds.ok()) {
        if (!test_assets::exists(resolved)) {
            std::cout << "[SKIP] 真实 det 标注不存在：" << resolved
                      << "（该文件未入库，需要时从备份/训练产物放入）" << std::endl;
            return;
        }
        // 资产在却建不出来 = 真失败，不得伪装成跳过
        std::cout << "[bridge] 真实 det 标注存在但数据集建不出来: " << ds.message() << std::endl;
        DEBUG_EXPECT_TRUE(ds.ok());
        return;
    }
    auto sm = ds.value().get(0);
    DEBUG_ASSERT_TRUE(sm.ok());
    if (!sm.ok()) {
        std::cout << "[bridge] 真实样本取失败: " << sm.message() << std::endl;
        return;
    }
    const Tensor target = sm.value().target;
    DEBUG_ASSERT_TRUE(target.ndim() == 2 && target.dim(1) == 5);
    if (target.ndim() != 2 || target.dim(1) != 5) return;

    const NetworkConfig net = make_network_config();
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trnA = v3train::compile_train(ir, reg, base_opts(), train_opts());
    auto trnB = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trnA, "A") && check_plan(trnB, "B"));
    if (!trnA.ok() || !trnB.ok()) return;
    init_weights(trnA.value().plan);
    init_weights(trnB.value().plan);

    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    DEBUG_ASSERT_TRUE(br.valid());
    if (!br.valid()) return;
    auto ref = make_ref_loss();
    DEBUG_ASSERT_TRUE(ref != nullptr);
    if (!ref) return;
    auto* ref_yolo = dynamic_cast<::AI::neural_network::loss::Yolov8Loss*>(ref.get());
    DEBUG_ASSERT_TRUE(ref_yolo != nullptr);
    if (!ref_yolo) return;

    v3run::TrainSession sesA(trnA.value());
    v3run::TrainSession sesB(trnB.value());
    DEBUG_ASSERT_TRUE(sesA.valid() && sesB.valid());
    if (!sesA.valid() || !sesB.valid()) return;

    const Tensor input = make_input(7);
    auto fA = sesA.forward({input});
    auto fB = sesB.forward({input});
    DEBUG_ASSERT_TRUE(fA.ok() && fB.ok());
    if (!fA.ok() || !fB.ok()) return;
    const Tensor predA = fA.value()[0];
    const Tensor predB = fB.value()[0];

    auto st = br.step_sample(predA, target);
    auto lb = ref->compute(predB, target);
    auto gb = ref->gradient(predB, target);
    DEBUG_ASSERT_TRUE(st.ok() && lb.ok() && gb.ok());
    if (!st.ok() || !lb.ok() || !gb.ok()) return;
    const std::vector<float> dB = ref_clean(gb.value());
    const std::size_t loss_bits = bit_diff({st.value().loss}, {lb.value()});
    const std::size_t dpred_bits = bit_diff(st.value().dpred, dB);
    const double dmax = max_abs_diff(st.value().dpred, dB);
    const double drel = max_rel_diff(st.value().dpred, dB);
    DEBUG_EXPECT_TRUE(loss_bits == 0);
    DEBUG_EXPECT_TRUE(dpred_bits == 0);
    DEBUG_EXPECT_TRUE(st.value().dpred.size() == kPred);
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == 1);
    DEBUG_EXPECT_TRUE(ref_yolo->assign_invoke_count() == 1);

    DEBUG_EXPECT_TRUE(sesA.inject_dpred(kDetValue, st.value().dpred).ok());
    DEBUG_EXPECT_TRUE(sesB.inject_dpred(kDetValue, dB).ok());
    DEBUG_ASSERT_TRUE(sesA.backward().ok() && sesB.backward().ok());
    const auto snapA = sesA.param_grad_snapshot();
    const auto snapB = sesB.param_grad_snapshot();
    // 单样本对拍同样要求两个快照非空，否则 grad_bits_diff 会退化成空对空恒 0
    DEBUG_EXPECT_TRUE(!snapA.empty());
    DEBUG_EXPECT_TRUE(!snapB.empty());
    const std::size_t pg_bits = grad_bits_diff(snapA, snapB);
    std::cout << "[bridge] real det gt_boxes=" << target.dim(0) << " loss=" << st.value().loss
              << " loss bit-diff=" << loss_bits << " dPred bit-diff=" << dpred_bits
              << " max_abs=" << dmax << " max_rel=" << drel
              << " assign=" << br.assign_invoke_count()
              << " param_grad bit-diff=" << pg_bits << " params=" << snapA.size() << std::endl;
    DEBUG_EXPECT_TRUE(pg_bits == 0);
    (void)dmax;
    (void)drel;
}

// ── ④ inject_dpred 尺寸校验：超尺寸与欠尺寸同码 V3TR1014 ─────────────────────
DEBUG_TEST_F(loss_bridge_fixture, inject_dpred_size_guard) {
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trn, "single"));
    if (!trn.ok()) return;
    init_weights(trn.value().plan);
    v3run::TrainSession ses(trn.value());
    DEBUG_ASSERT_TRUE(ses.valid());
    if (!ses.valid()) return;
    auto fw = ses.forward({make_input(0)});
    DEBUG_ASSERT_TRUE(fw.ok());
    if (!fw.ok()) return;
    const v3run::TrainGradSlot* slot = ses.grad_slot(std::string("grad/") + kDetValue);
    DEBUG_ASSERT_TRUE(slot != nullptr);
    if (slot == nullptr) return;
    DEBUG_EXPECT_TRUE(slot->count == kPred);

    // 欠尺寸：此前会被静默补零，现在必须给确定性错误码
    auto under = ses.inject_dpred(kDetValue, std::vector<float>(kPred - 1, 0.1f));
    DEBUG_EXPECT_TRUE(!under.ok());
    if (!under.ok()) {
        DEBUG_EXPECT_TRUE(under.message().find("V3TR1014") != std::string::npos);
        std::cout << "[bridge] 欠尺寸注入 ⇒ " << under.message() << std::endl;
    }
    // 超尺寸：同码
    auto over = ses.inject_dpred(kDetValue, std::vector<float>(kPred + 1, 0.1f));
    DEBUG_EXPECT_TRUE(!over.ok());
    if (!over.ok()) {
        DEBUG_EXPECT_TRUE(over.message().find("V3TR1014") != std::string::npos);
        std::cout << "[bridge] 超尺寸注入 ⇒ " << over.message() << std::endl;
    }
    // 正确尺寸：接受
    auto exact = ses.inject_dpred(kDetValue, std::vector<float>(kPred, 0.0f));
    DEBUG_EXPECT_TRUE(exact.ok());
}

// ── ⑤ 单段边界与错误码（形状不符 / 损失类型非法 / det value 名为空）───────────
DEBUG_TEST_F(loss_bridge_fixture, single_segment_and_error_codes) {
    const NetworkConfig net = make_network_config();
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trn, "single"));
    if (!trn.ok()) return;
    init_weights(trn.value().plan);
    v3run::TrainSession ses(trn.value());
    DEBUG_ASSERT_TRUE(ses.valid());
    if (!ses.valid()) return;

    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    DEBUG_ASSERT_TRUE(br.valid());
    if (!br.valid()) return;

    auto fw0 = ses.forward({make_input(0)});
    DEBUG_ASSERT_TRUE(fw0.ok());
    if (!fw0.ok()) return;
    const Tensor pred = fw0.value()[0];
    const Tensor target = make_target(0);

    // 形状不符：pred 元素数不对（不会再有任何「未开批」类状态机错误——那类码已随
    // 两遍协议移除，V3TR1017 不再产生）
    auto r1 = br.step_sample(Tensor(std::vector<size_t>{kAnchors, kDetCh - 1}), target);
    DEBUG_EXPECT_TRUE(!r1.ok());
    if (!r1.ok()) {
        DEBUG_EXPECT_TRUE(r1.message().find("V3TR1018") != std::string::npos);
        DEBUG_EXPECT_TRUE(r1.message().find("V3TR1017") == std::string::npos);
        std::cout << "[bridge] pred 尺寸不符 ⇒ " << r1.message() << std::endl;
    }
    // 形状不符：target 不是 [N,5]
    std::vector<float> bad_tgt(kAnchors * 4, 0.1f);
    auto r2 = br.step_sample(pred, Tensor({kAnchors, 4}, bad_tgt));
    DEBUG_EXPECT_TRUE(!r2.ok());
    if (!r2.ok()) {
        DEBUG_EXPECT_TRUE(r2.message().find("V3TR1018") != std::string::npos);
        std::cout << "[bridge] target 布局不符 ⇒ " << r2.message() << std::endl;
    }
    // 形状失败不推进 assign 计数（校验在 compute 之前）
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == 0);
    // 正常样本：一次调用即成功，assign 恰 +1
    auto ok1 = br.step_sample(pred, target);
    DEBUG_EXPECT_TRUE(ok1.ok());
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == 1);
    // 同一样本再走一次单段：每步仍恰 +1（无状态机、无「重复取梯度」这类拒绝）
    auto ok2 = br.step_sample(pred, target);
    DEBUG_EXPECT_TRUE(ok2.ok());
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == 2);
    if (ok1.ok() && ok2.ok()) {
        DEBUG_EXPECT_TRUE(bit_diff({ok1.value().loss}, {ok2.value().loss}) == 0);
    }

    // 损失类型非法：空类型 / 非 v1 Yolov8Loss 都不能接入
    NetworkConfig empty_type = make_network_config("");
    v3train::LossBridge bre(empty_type, cfg);
    DEBUG_EXPECT_TRUE(!bre.valid());
    if (!bre.valid()) {
        DEBUG_EXPECT_TRUE(bre.error().find("V3TR1015") != std::string::npos);
        std::cout << "[bridge] 损失类型为空 ⇒ " << bre.error() << std::endl;
    }
    NetworkConfig mse_type = make_network_config("mse");
    v3train::LossBridge brm(mse_type, cfg);
    DEBUG_EXPECT_TRUE(!brm.valid());
    if (!brm.valid()) {
        DEBUG_EXPECT_TRUE(brm.error().find("V3TR1015") != std::string::npos);
        std::cout << "[bridge] 非 v1 损失类型 ⇒ " << brm.error() << std::endl;
    }
    // det 输出 value 名为空
    v3train::LossBridgeConfig bad_cfg = cfg;
    bad_cfg.det_value.clear();
    v3train::LossBridge brv(net, bad_cfg);
    DEBUG_EXPECT_TRUE(!brv.valid());
    if (!brv.valid()) {
        DEBUG_EXPECT_TRUE(brv.error().find("V3TR1016") != std::string::npos);
        std::cout << "[bridge] det value 名为空 ⇒ " << brv.error() << std::endl;
    }
}

// ── ⑥ 配置与强制口径冲突：只记诊断不报错，强制语义仍生效（C2 的钉子）──────────
// 覆盖 loss_bridge.cpp 构造里「配置写了别的 assigner_type / denom_scope 时记诊断
// 而非报错」这条分支：调用方配置被如实记录，但传给 v1 setup 的仍是强制值（sample）。
DEBUG_TEST_F(loss_bridge_fixture, conflict_diagnostics_keep_forced_semantics) {
    NetworkConfig net = make_network_config();
    net.loss.params["assigner_type"] = std::string("task_aligned");
    net.loss.params["denom_scope"] = std::string("batch");
    v3train::LossBridgeConfig cfg;
    cfg.det_value = kDetValue;
    cfg.img_size = kImg;
    v3train::LossBridge br(net, cfg);
    // 冲突不是错误：桥照常可用，且不报任何错误码
    DEBUG_EXPECT_TRUE(br.valid());
    DEBUG_EXPECT_TRUE(br.error().empty());
    if (!br.valid()) {
        std::cout << "[bridge] 冲突配置构造失败: " << br.error() << std::endl;
        return;
    }
    // ① 两条冲突诊断都被记下（config_notes 是桥的只读诊断接口）
    bool noted_assigner = false;
    bool noted_scope = false;
    for (const auto& n : br.config_notes()) {
        std::cout << "[bridge] conflict note: " << n << std::endl;
        if (n.find("assigner_type") != std::string::npos &&
            n.find("task_aligned") != std::string::npos) {
            noted_assigner = true;
        }
        if (n.find("denom_scope") != std::string::npos &&
            n.find("batch") != std::string::npos) {
            noted_scope = true;
        }
    }
    DEBUG_EXPECT_TRUE(noted_assigner);
    DEBUG_EXPECT_TRUE(noted_scope);
    // ② 强制语义不被调用方配置改写：v1 实例读回仍是 sample / cqglw_taa
    DEBUG_EXPECT_TRUE(br.denom_scope() == std::string("sample"));
    DEBUG_EXPECT_TRUE(br.assigner_type() == std::string("cqglw_taa"));
    // 派生表里落给 v1 setup 的也是强制值（诊断不改写它）
    const auto& p = br.derived_params();
    auto it_scope = p.find("denom_scope");
    auto it_assigner = p.find("assigner_type");
    DEBUG_EXPECT_TRUE(it_scope != p.end());
    DEBUG_EXPECT_TRUE(it_assigner != p.end());
    if (it_scope != p.end() && std::any_cast<std::string>(&it_scope->second) != nullptr) {
        DEBUG_EXPECT_TRUE(std::any_cast<std::string>(it_scope->second) == std::string("sample"));
    }
    if (it_assigner != p.end() && std::any_cast<std::string>(&it_assigner->second) != nullptr) {
        DEBUG_EXPECT_TRUE(std::any_cast<std::string>(it_assigner->second) ==
                          std::string("cqglw_taa"));
    }
    // ③ 冲突配置下跑一步也要成功（batch 配置不会把桥打回两遍协议）
    auto reg = make_reg();
    const Ir ir = make_ir();
    auto trn = v3train::compile_train(ir, reg, base_opts(), train_opts());
    DEBUG_ASSERT_TRUE(check_plan(trn, "conflict"));
    if (!trn.ok()) return;
    init_weights(trn.value().plan);
    v3run::TrainSession ses(trn.value());
    DEBUG_ASSERT_TRUE(ses.valid());
    if (!ses.valid()) return;
    auto fw = ses.forward({make_input(3)});
    DEBUG_ASSERT_TRUE(fw.ok());
    if (!fw.ok()) return;
    auto st = br.step_sample(fw.value()[0], make_target(3));
    DEBUG_EXPECT_TRUE(st.ok());
    DEBUG_EXPECT_TRUE(br.assign_invoke_count() == 1);
    std::cout << "[bridge] conflict 配置 assigner_type=task_aligned denom_scope=batch"
              << " ⇒ 读回 denom_scope=" << br.denom_scope()
              << " assigner_type=" << br.assigner_type()
              << " notes=" << br.config_notes().size() << " valid=" << br.valid()
              << " step=" << (st.ok() ? "ok" : st.message()) << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;
    // 真实 det 标注资产缺失：默认返回 77（CTest SKIP_RETURN_CODE 记 Skipped，既非通过
    // 也非失败）；MYLIB_REQUIRE_ASSETS 置位时改返回失败码。口径同 asset_skip.h。
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets({dataset_path_ref()}, /*verbose=*/false));
}
