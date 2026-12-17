// test_trainer_onnx_export.cpp - T5-B：v3 训练产物的 ONNX-only 出口（Trainer::save_onnx）
//
// 覆盖（与 T5-B 质量门对应）：
//   ① one_epoch_export_and_onnx_only_roundtrip：
//      小网 + 合成数据集（max_train_samples=8）跑 1 epoch ⇒ 产物目录只有
//      <name>.onnx 与 class_name.txt（无 _config.json）⇒
//      lower_onnx_file → compile → bind_frontend_weights 回读 ⇒ 前向与训练计划前向对拍。
//   ② save_onnx_io_failure_is_deterministic：
//      导出目标父路径是普通文件 ⇒ 走 mylib::result 确定性失败（消息带 V3TR1027）。
//   ③ save_onnx_weight_name_mismatch_is_deterministic：
//      计划侧前向节点名与结构 IR 名不一致（权重名不匹配）⇒ 导出失败且消息带
//      V3TR1027 与底层 V3C1032，不抛出异常、不落盘半成品。
//
// 说明：本用例只消费库侧入口（Trainer::fit / Trainer::save_onnx），不复制 demo 的训练实现；
// demo 侧只做配置映射与落盘，形态由 examples/model/train/train_v3.cpp 承载。

#include "debug/test.hpp"

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "mylib/result.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v3 = ::AI::neural_network::v3;
namespace v3c = ::AI::neural_network::v3::compile;
namespace v3f = ::AI::neural_network::v3::frontend;
namespace v3r = ::AI::neural_network::v3::registry;
namespace v3run = ::AI::neural_network::v3::run;
namespace v3train = ::AI::neural_network::v3::train;

namespace {

// ─── 与 test_v3_trainer 同几何的小网：画布 64，stride 4/8/16，nc=2，reg_max=16 ───
// 结构取 v3 ONNX 前端可识别的 CBS（conv→bn→silu）三连 + detect_head：回读必须走
// 自家 matcher 的支持面（裸 conv 顶层节点不被识别，属前端既有支持面边界）。
constexpr int kNc = 2;
constexpr int kRegMax = 16;
constexpr int kImg = 64;
constexpr std::size_t kTrainSamples = 12;
constexpr std::size_t kMaxTrainSamples = 8;
constexpr std::size_t kBatch = 4;

NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t5b_onnx_export_synth";
    net.version = "1.0";
    net.operator_fusion = false;  // 与 v1 训练配置同款：训练态不融合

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
    auto bn = [](const std::string& name, int ch) {
        OperatorConfig op;
        op.type = "batch_norm";
        op.name = name;
        op.params["num_features"] = ch;
        return op;
    };
    auto silu = [](const std::string& name) {
        OperatorConfig op;
        op.type = "silu";
        op.name = name;
        return op;
    };

    net.operators.push_back(conv("stem", 3, 8, 2));
    net.operators.push_back(bn("stem_bn", 8));
    net.operators.push_back(silu("stem_silu"));
    net.operators.push_back(conv("p3", 8, 8, 2));
    net.operators.push_back(bn("p3_bn", 8));
    net.operators.push_back(silu("p3_silu"));
    net.operators.push_back(conv("p4", 8, 8, 2));
    net.operators.push_back(bn("p4_bn", 8));
    net.operators.push_back(silu("p4_silu"));
    net.operators.push_back(conv("p5", 8, 8, 2));
    net.operators.push_back(bn("p5_bn", 8));
    net.operators.push_back(silu("p5_silu"));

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

    net.connections.push_back({"stem", "stem_bn", -1});
    net.connections.push_back({"stem_bn", "stem_silu", -1});
    net.connections.push_back({"stem_silu", "p3", -1});
    net.connections.push_back({"p3", "p3_bn", -1});
    net.connections.push_back({"p3_bn", "p3_silu", -1});
    net.connections.push_back({"p3_silu", "p4", -1});
    net.connections.push_back({"p4", "p4_bn", -1});
    net.connections.push_back({"p4_bn", "p4_silu", -1});
    net.connections.push_back({"p4_silu", "p5", -1});
    net.connections.push_back({"p5", "p5_bn", -1});
    net.connections.push_back({"p5_bn", "p5_silu", -1});
    net.connections.push_back({"p3_silu", "detect", -1});
    net.connections.push_back({"p4_silu", "detect", -1});
    net.connections.push_back({"p5_silu", "detect", -1});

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

// 合成数据集：确定性伪图像 + 固定单框标注（与 test_v3_trainer 的 stub 同口径）
class stub_dataset final : public data::Dataset {
public:
    std::size_t size() const override { return kTrainSamples; }

    mylib::result<data::Sample> get(std::size_t index) const override {
        if (index >= kTrainSamples) {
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

    std::vector<std::size_t> indices_by_split(const std::string& split) const override {
        if (split == "train") {
            std::vector<std::size_t> out;
            for (std::size_t i = 0; i < kTrainSamples; ++i) out.push_back(i);
            return out;
        }
        return {};  // 无 val 划分 ⇒ Trainer 跳过验证
    }

    const std::vector<std::string>& class_names() const override { return names_; }

private:
    std::vector<std::string> names_ = {"crop", "weed"};
};

v3train::TrainOptions make_train_cfg() {
    v3train::TrainOptions cfg = v3train::sample_scope_train_config();
    cfg.epochs = 1;
    cfg.batch_size = kBatch;
    cfg.seed = 11;
    cfg.optimizer = "sgd";
    cfg.momentum = 0.0;
    cfg.weight_decay = 0.0;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0;
    cfg.final_lr = 0.0;
    cfg.log = false;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.evaluate_val = false;
    cfg.device = compute::compute_device::CPU;
    return cfg;
}

v3train::TrainerOptions make_trainer_opts() {
    v3train::TrainerOptions opts;
    opts.train = make_train_cfg();
    opts.img_size = kImg;
    opts.max_train_samples = kMaxTrainSamples;
    opts.shuffle = true;
    return opts;
}

v3r::Registry make_registry() {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    return reg;
}

v3r::Registry make_onnx_registry() {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    return reg;
}

float max_abs_diff(const Tensor& a, const Tensor& b) {
    if (a.size() != b.size()) return -1.0f;
    float m = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const float d = std::fabs(a.values()[i] - b.values()[i]);
        if (!std::isfinite(d)) return 1e30f;
        m = std::max(m, d);
    }
    return m;
}

std::string dir_inventory(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.is_regular_file()) names.push_back(e.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    std::string out;
    for (const auto& n : names) out += (out.empty() ? "" : ",") + n;
    return out;
}

// 导出目标目录（每次运行先清空）：放系统临时目录，不入库
std::filesystem::path fresh_out_dir(const std::string& leaf) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "mylib_t5b_trainer_onnx" / leaf;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

// 与 demo 侧产物同格式的类别名清单（逐行类名）
void write_class_names(const std::filesystem::path& dir,
                       const std::vector<std::string>& names) {
    std::ofstream ofs(dir / "class_name.txt", std::ios::trunc | std::ios::binary);
    for (const auto& n : names) ofs << n << "\n";
}

}  // namespace

// ── ① 训练 → 导出 ONNX-only → 回读闭环 ──────────────────────────────────────
DEBUG_TEST(trainer_onnx_export, one_epoch_export_and_onnx_only_roundtrip) {
    stub_dataset ds;
    const std::filesystem::path out_dir = fresh_out_dir("closed_loop");
    const std::string model_name = "t5b_synth_det";
    write_class_names(out_dir, ds.class_names());

    auto trainer_r = v3train::Trainer::create(make_net(), ds, make_train_cfg(), make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    auto trainer = std::move(trainer_r).value();
    DEBUG_ASSERT_TRUE(trainer->valid());

    auto fit_r = trainer->fit();
    if (!fit_r.ok()) std::cout << "[t5b] fit fail: " << fit_r.message() << std::endl;
    DEBUG_ASSERT_TRUE(fit_r.ok());
    DEBUG_ASSERT_EQ(trainer->completed_epochs(), 1);
    DEBUG_ASSERT_TRUE(!trainer->history().empty());
    // 取样上限生效：1 epoch 的批数 = ceil(8 / 4) = 2
    DEBUG_ASSERT_EQ(trainer->history().front().batches, static_cast<std::size_t>(2));
    const float train_loss = trainer->history().front().train_loss;
    std::cout << "[t5b] epoch1 train_loss=" << train_loss
              << " batches=" << trainer->history().front().batches
              << " steps=" << trainer->steps() << std::endl;

    // 导出：opts 按编译结果填（rule_set_version / bitmap 来自计划，导出端不编造）
    const v3r::Registry reg = make_registry();
    v3f::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, kImg, kImg};
    eopts.rule_set_version = reg.rule_set_version();
    const v3train::TrainPlan* plan = trainer->plan();
    DEBUG_ASSERT_TRUE(plan != nullptr);
    eopts.bitmap_version = plan->plan.bitmap_version;
    eopts.bitmap_hash = plan->plan.bitmap_version;

    const std::filesystem::path onnx_path = out_dir / (model_name + ".onnx");
    v3f::OnnxExportReport report;
    auto ex = trainer->save_onnx(onnx_path, eopts, &report);
    if (!ex.ok()) std::cout << "[t5b] save_onnx fail: " << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.ok());
    DEBUG_ASSERT_TRUE(std::filesystem::exists(onnx_path));

    // ONNX-only 产物清单：只有 .onnx + class_name.txt，没有 _config.json
    const std::string inventory = dir_inventory(out_dir);
    std::cout << "[t5b] inventory=" << inventory
              << " bytes=" << std::filesystem::file_size(onnx_path) << std::endl;
    // 目录清单按文件名升序（dir_inventory 排序）：class_name.txt 先于 <name>.onnx
    DEBUG_ASSERT_TRUE(inventory == "class_name.txt," + model_name + ".onnx");
    DEBUG_ASSERT_FALSE(std::filesystem::exists(out_dir / (model_name + "_config.json")));

    // 标准域导出：无自定义节点；report 计数非空
    DEBUG_ASSERT_EQ(report.custom_nodes, static_cast<std::size_t>(0));
    DEBUG_ASSERT_GT(report.nodes, static_cast<std::size_t>(0));
    DEBUG_ASSERT_GT(report.initializers, static_cast<std::size_t>(0));
    DEBUG_ASSERT_GT(report.elements, static_cast<std::size_t>(0));
    DEBUG_ASSERT_EQ(report.outputs, static_cast<std::size_t>(1));
    std::cout << "[t5b] export nodes=" << report.nodes
              << " init=" << report.initializers << " elems=" << report.elements
              << " custom=" << report.custom_nodes << " ir_hash=" << report.ir_hash << std::endl;

    // 回读：ONNX → IR → plan → bind_frontend_weights → 前向
    const v3r::Registry onnx_reg = make_onnx_registry();
    v3f::FrontendDiagnostics diag;
    auto imported = v3f::lower_onnx_file(onnx_path, &onnx_reg, &diag);
    if (!imported.ok()) std::cout << "[t5b] lower_onnx_file: " << imported.message() << std::endl;
    DEBUG_ASSERT_TRUE(imported.ok());

    auto plan2_r = v3c::compile(imported.value().ir, onnx_reg, {});
    DEBUG_ASSERT_TRUE(plan2_r.ok());
    v3::ExecPlan plan2 = std::move(plan2_r).value();
    auto bind2 = v3f::bind_frontend_weights(plan2, imported.value().weights);
    if (!bind2.ok()) std::cout << "[t5b] bind: " << bind2.message() << std::endl;
    DEBUG_ASSERT_TRUE(bind2.ok());

    // 同一确定性输入喂两条路径：训练计划的整节点前向 与 回读计划的前向
    const std::size_t plane = static_cast<std::size_t>(kImg) * static_cast<std::size_t>(kImg);
    core::aligned_vector<float> px(3 * plane, 0.0f);
    for (std::size_t i = 0; i < px.size(); ++i) {
        px[i] = static_cast<float>((i * 7) % 53) / 53.0f - 0.5f;
    }
    Tensor input({1, 3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)}, px);

    // 参考臂取 eval 语义：训练计划的算子缺省是训练态（BN 用批统计），而回读计划按 infer
    // 变体编译即 eval（BN 用 running 统计）。比较同一组权重的前向，必须先把训练计划算子
    // 置 eval（与推理加载同口径），BN running 统计取训练后的值。
    for (auto& op : plan->plan.operators) {
        if (op) op->set_training(false);
    }

    v3run::TrainSession ref(*plan);
    DEBUG_ASSERT_TRUE(ref.valid());
    auto out_ref = ref.forward({input});
    if (!out_ref.ok()) std::cout << "[t5b] ref forward: " << out_ref.message() << std::endl;
    DEBUG_ASSERT_TRUE(out_ref.ok());

    v3run::Interpreter interp2(plan2);
    auto out2 = interp2.forward({input});
    if (!out2.ok()) std::cout << "[t5b] readback forward: " << out2.message() << std::endl;
    DEBUG_ASSERT_TRUE(out2.ok());

    DEBUG_ASSERT_EQ(out_ref.value().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_EQ(out2.value().size(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_EQ(out_ref.value()[0].size(), out2.value()[0].size());
    const float max_abs = max_abs_diff(out_ref.value()[0], out2.value()[0]);
    std::cout << "[t5b] readback forward len=" << out2.value()[0].size()
              << " max_abs=" << max_abs << std::endl;
    DEBUG_ASSERT_TRUE(max_abs >= 0.0f);
    DEBUG_ASSERT_LE(max_abs, 0.0f);  // 导出/回读为无损搬运：同权重同输入逐位相同

    // 清理（产物只在 temp 下，库里不留）
    std::error_code ec;
    std::filesystem::remove_all(out_dir, ec);
}

// ── ② 导出失败走确定性错误码（V3TR1027），不抛异常 ──────────────────────────
DEBUG_TEST(trainer_onnx_export, save_onnx_io_failure_is_deterministic) {
    stub_dataset ds;
    auto trainer_r = v3train::Trainer::create(make_net(), ds, make_train_cfg(), make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    auto trainer = std::move(trainer_r).value();

    // 父路径是普通文件 ⇒ 打开目标必然失败
    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "mylib_t5b_trainer_onnx";
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    const std::filesystem::path blocker = base / "blocked_parent";
    { std::ofstream f(blocker, std::ios::trunc | std::ios::binary); f << "x"; }

    v3f::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, kImg, kImg};
    auto ex = trainer->save_onnx(blocker / "out.onnx", eopts, nullptr);
    DEBUG_ASSERT_FALSE(ex.ok());
    std::cout << "[t5b] io failure message=" << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.message().find("V3TR1027") != std::string::npos);

    std::filesystem::remove_all(base, ec);
}

// ── ③ 权重名不匹配必须确定性失败（V3TR1027 + 底层 V3C1032），不落盘半成品 ──
DEBUG_TEST(trainer_onnx_export, save_onnx_weight_name_mismatch_is_deterministic) {
    stub_dataset ds;
    auto trainer_r = v3train::Trainer::create(make_net(), ds, make_train_cfg(), make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    auto trainer = std::move(trainer_r).value();
    DEBUG_ASSERT_TRUE(trainer->plan() != nullptr);

    // 权重包由计划节点名生成，结构 IR 仍持原名：改写计划侧前向节点名即可构造
    // 权重名不匹配，导出端按名查权重包必然缺失（底层 V3C1032）。
    auto* plan = const_cast<v3train::TrainPlan*>(trainer->plan());
    DEBUG_ASSERT_TRUE(plan->forward_node_count > 0);
    for (std::size_t i = 0; i < plan->forward_node_count; ++i) {
        plan->plan.nodes[i].name = "t5b_mismatch_" + std::to_string(i);
    }

    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "mylib_t5b_weight_mismatch";
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    const std::filesystem::path onnx_path = base / "out.onnx";
    std::filesystem::remove(onnx_path, ec);

    v3f::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, kImg, kImg};
    auto ex = trainer->save_onnx(onnx_path, eopts, nullptr);
    DEBUG_ASSERT_FALSE(ex.ok());
    std::cout << "[t5b] weight mismatch message=" << ex.message() << std::endl;
    DEBUG_ASSERT_TRUE(ex.message().find("V3TR1027") != std::string::npos);
    DEBUG_ASSERT_TRUE(ex.message().find("V3C1032") != std::string::npos);
    DEBUG_ASSERT_FALSE(std::filesystem::exists(onnx_path));

    std::filesystem::remove_all(base, ec);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
