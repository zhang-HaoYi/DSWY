// test_v3_save_artifacts.cpp - T2：v3 训练产物落盘清单（Artifacts 全链路）
//
// 覆盖（与 T2 质量门对应）：
//   ① full_artifact_inventory_without_config_json：
//      小网 + 合成数据集跑 1 epoch，走与 demo（examples/model/train/train_v3.cpp）
//      同一循环（train_epoch + Artifacts::on_epoch + Artifacts::finalize）⇒
//      目录清单恰为 class_name.txt + <name>.onnx + <name>_best.onnx +
//      <name>_final.onnx + validation/ + visualization/，且无 <name>_config.json；
//      validation/epoch_1/val_epoch_1.png 按轮产出且无逐样本探针图；
//      visualization/ 十件（loss/lr/pr/f1 的 csv+png、confusion_matrix.png、
//      summary.png）齐全；loss_curve.csv / lr_curve.csv 的数值与 Trainer::history()
//      的实际读数逐项一致（抽样核对，不造假数据）。
//   ② main_export_failure_is_deterministic：
//      产物目录是普通文件 ⇒ finalize 主产物导出确定性失败，消息带 V3TR1027
//      （底层 V3C* 细节在括号内），且不落任何半成品。
//
// 与 test_trainer_onnx_export 的分工：该用例钉住 Trainer::save_onnx 单件出口
// （清单只有 class_name.txt + <name>.onnx，无 _config.json）；本用例钉住 demo 侧
// 全套产物清单，两者断言不重叠、不冲突。
//
// 说明：本用例只消费库侧入口（Trainer + Artifacts），不复制 demo 的落盘实现。

#include "debug/test.hpp"

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/train/artifacts.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "mylib/result.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v3r = ::AI::neural_network::v3::registry;
namespace v3c = ::AI::neural_network::v3::compile;
namespace v3f = ::AI::neural_network::v3::frontend;
namespace v3train = ::AI::neural_network::v3::train;

namespace {

// ─── 与 test_trainer_onnx_export 同几何的小网（画布 64，stride 4/8/16，nc=2）───
constexpr int kNc = 2;
constexpr int kRegMax = 16;
constexpr int kImg = 64;
constexpr std::size_t kTrainSamples = 12;
constexpr std::size_t kBatch = 4;

NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t2_save_artifacts_synth";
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

// 合成数据集：确定性伪图像 + 固定单框标注（与 test_trainer_onnx_export 同口径；
// 只有 train 划分 ⇒ 同时覆盖「val 空回退训练集抽样」的预览取样路径）
class stub_dataset final : public data::Dataset {
public:
    // with_val=false：无 val 划分（既有 T2 用例覆盖 val 空回退路径）；
    // with_val=true：末 2 个样本为 val 划分（T5 验证间隔/best 门控用例）。
    explicit stub_dataset(bool with_val = false) : with_val_(with_val) {}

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
        std::vector<std::size_t> out;
        if (split == "train") {
            const std::size_t end = with_val_ ? kTrainSamples - 2 : kTrainSamples;
            for (std::size_t i = 0; i < end; ++i) out.push_back(i);
        } else if (split == "val" && with_val_) {
            for (std::size_t i = kTrainSamples - 2; i < kTrainSamples; ++i) out.push_back(i);
        }
        return out;  // 无 val 划分 ⇒ 空（覆盖 val 空回退路径）
    }

    const std::vector<std::string>& class_names() const override { return names_; }

private:
    bool with_val_ = false;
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
    cfg.save_every = 0;   // 0 = 不落检查点 ⇒ 目录清单不掺 .ckpt
    cfg.evaluate_val = true;
    cfg.device = compute::compute_device::CPU;
    return cfg;
}

v3train::TrainerOptions make_trainer_opts() {
    v3train::TrainerOptions opts;
    opts.train = make_train_cfg();
    opts.img_size = kImg;
    opts.shuffle = true;
    return opts;
}

v3f::OnnxExportOptions make_export_opts(const v3train::Trainer& trainer) {
    ::AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3f::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, kImg, kImg};
    eopts.rule_set_version = reg.rule_set_version();
    const v3train::TrainPlan* plan = trainer.plan();
    if (plan != nullptr) {
        eopts.bitmap_version = plan->plan.bitmap_version;
        eopts.bitmap_hash = plan->plan.bitmap_version;
    }
    return eopts;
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

std::vector<char> read_file_bytes(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

std::filesystem::path fresh_out_dir(const std::string& leaf) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "mylib_t2_save_artifacts" / leaf;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void write_class_names(const std::filesystem::path& dir,
                       const std::vector<std::string>& names) {
    std::ofstream ofs(dir / "class_name.txt", std::ios::trunc | std::ios::binary);
    for (const auto& n : names) ofs << n << "\n";
}

// 读 CSV 首行表头 + 首个数据行（TrainingVisualizer::save_csv 格式：逗号分隔、
// 数值 std::fixed << setprecision(6)）
bool first_csv_row(const std::filesystem::path& path, std::vector<float>& out) {
    std::ifstream f(path);
    if (!f.is_open()) return false;
    std::string header;
    std::string row;
    if (!std::getline(f, header)) return false;
    if (!std::getline(f, row)) return false;
    std::istringstream ss(row);
    std::string cell;
    out.clear();
    while (std::getline(ss, cell, ',')) {
        try {
            out.push_back(std::stof(cell));
        } catch (...) {
            return false;
        }
    }
    return !out.empty();
}

}  // namespace

// ── ① 全套产物清单（demo 同循环）+ 曲线数值抽样一致 ───────────────────────────
DEBUG_TEST(v3_save_artifacts, full_artifact_inventory_without_config_json) {
    stub_dataset ds;
    const std::filesystem::path out_dir = fresh_out_dir("closed_loop");
    const std::string model_name = "t2_synth_det";
    write_class_names(out_dir, ds.class_names());

    const v3train::TrainOptions train_cfg = make_train_cfg();
    auto trainer_r = v3train::Trainer::create(make_net(), ds, train_cfg, make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    auto trainer = std::move(trainer_r).value();
    DEBUG_ASSERT_TRUE(trainer->valid());

    v3train::ArtifactsOptions art_opts;
    art_opts.out_dir = out_dir.string();
    art_opts.model_name = model_name;
    art_opts.write_validation = true;
    art_opts.write_visualization = true;
    v3train::Artifacts artifacts(art_opts, make_export_opts(*trainer));

    // 与 demo 同一循环：逐轮 train_epoch + 每轮产物钩子 + 收尾
    for (int e = trainer->completed_epochs(); e < train_cfg.epochs; ++e) {
        auto epoch_r = trainer->train_epoch(e);
        if (!epoch_r.ok()) {
            std::cout << "[t2] train_epoch fail: " << epoch_r.message() << std::endl;
        }
        DEBUG_ASSERT_TRUE(epoch_r.ok());
        artifacts.on_epoch(*trainer, epoch_r.value());
    }
    auto fin = artifacts.finalize(*trainer, nullptr);
    if (!fin.ok()) std::cout << "[t2] finalize fail: " << fin.message() << std::endl;
    DEBUG_ASSERT_TRUE(fin.ok());
    DEBUG_ASSERT_EQ(trainer->completed_epochs(), 1);

    // ── 目录清单恰为约定集合（文件名升序）且无 _config.json ──
    const std::string inventory = dir_inventory(out_dir);
    const std::string expect_files =
        "class_name.txt," + model_name + ".onnx," + model_name + "_best.onnx," +
        model_name + "_final.onnx";
    std::cout << "[t2] inventory=" << inventory << std::endl;
    DEBUG_ASSERT_TRUE(inventory == expect_files);
    DEBUG_ASSERT_FALSE(std::filesystem::exists(out_dir / (model_name + "_config.json")));

    // ── 子目录与三件 ONNX 非空 ──
    DEBUG_ASSERT_TRUE(std::filesystem::is_directory(out_dir / "validation"));
    DEBUG_ASSERT_TRUE(std::filesystem::is_directory(out_dir / "visualization"));
    for (const auto& suffix : {".onnx", "_best.onnx", "_final.onnx"}) {
        const auto p = out_dir / (model_name + suffix);
        DEBUG_ASSERT_TRUE(std::filesystem::exists(p));
        DEBUG_ASSERT_GT(std::filesystem::file_size(p), static_cast<std::uintmax_t>(0));
    }

    // ── validation/epoch_1/val_epoch_1.png 按轮产出，且无逐样本探针图 ──
    const auto epoch_dir = out_dir / "validation" / "epoch_1";
    const auto val_png = epoch_dir / "val_epoch_1.png";
    DEBUG_ASSERT_TRUE(std::filesystem::exists(val_png));
    DEBUG_ASSERT_GT(std::filesystem::file_size(val_png), static_cast<std::uintmax_t>(0));
    {
        int png_count = 0;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(epoch_dir, ec)) {
            if (e.is_regular_file() && e.path().extension() == ".png") ++png_count;
        }
        DEBUG_ASSERT_EQ(png_count, 1);  // 只留拼图，无 val_epoch_1_s*.png
    }

    // ── visualization/ 十件齐全（loss/lr/pr/f1 的 csv+png + 混淆矩阵 + summary）──
    const auto vis_dir = out_dir / "visualization";
    for (const char* name : {"loss_curve.csv", "loss_curve.png", "lr_curve.csv",
                             "lr_curve.png", "pr_curve.csv", "pr_curve.png",
                             "f1_curve.csv", "f1_curve.png", "confusion_matrix.png",
                             "summary.png"}) {
        const auto p = vis_dir / name;
        if (!std::filesystem::exists(p)) {
            std::cout << "[t2] missing visualization file: " << name << std::endl;
        }
        DEBUG_ASSERT_TRUE(std::filesystem::exists(p));
        DEBUG_ASSERT_GT(std::filesystem::file_size(p), static_cast<std::uintmax_t>(0));
    }

    // ── 曲线数值与训练实际读数抽样一致（loss / lr，CSV 固定 6 位小数 ⇒ 容差 1e-6）──
    const auto& history = trainer->history();
    DEBUG_ASSERT_EQ(history.size(), static_cast<std::size_t>(1));
    std::vector<float> loss_row;
    DEBUG_ASSERT_TRUE(first_csv_row(vis_dir / "loss_curve.csv", loss_row));
    DEBUG_ASSERT_EQ(loss_row.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_EQ(loss_row[0], 1.0f);  // epoch 列 1-based
    DEBUG_ASSERT_LE(std::fabs(loss_row[1] - history.front().train_loss), 1.0e-6f);
    std::vector<float> lr_row;
    DEBUG_ASSERT_TRUE(first_csv_row(vis_dir / "lr_curve.csv", lr_row));
    DEBUG_ASSERT_EQ(lr_row.size(), static_cast<std::size_t>(2));
    DEBUG_ASSERT_LE(std::fabs(lr_row[1] - history.front().lr), 1.0e-6f);
    std::cout << "[t2] loss csv=" << loss_row[1]
              << " history=" << history.front().train_loss
              << " lr csv=" << lr_row[1] << " history=" << history.front().lr
              << std::endl;

    std::error_code ec;
    std::filesystem::remove_all(out_dir, ec);
}

// ── ② 主产物导出失败：确定性 V3TR1027，不落半成品 ────────────────────────────
DEBUG_TEST(v3_save_artifacts, main_export_failure_is_deterministic) {
    stub_dataset ds;
    auto trainer_r = v3train::Trainer::create(make_net(), ds, make_train_cfg(),
                                              make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    auto trainer = std::move(trainer_r).value();
    DEBUG_ASSERT_TRUE(trainer->valid());

    // 产物目录是普通文件 ⇒ 主产物打开必然失败（同 test_trainer_onnx_export ② 手法）
    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "mylib_t2_save_artifacts";
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    const std::filesystem::path blocker = base / "blocked_out_dir";
    std::filesystem::remove(blocker, ec);
    {
        std::ofstream f(blocker, std::ios::trunc | std::ios::binary);
        f << "x";
    }

    v3train::ArtifactsOptions art_opts;
    art_opts.out_dir = blocker.string();
    art_opts.model_name = "t2_blocked";
    art_opts.write_validation = true;
    art_opts.write_visualization = true;
    v3train::Artifacts artifacts(art_opts, make_export_opts(*trainer));

    auto fin = artifacts.finalize(*trainer, nullptr);
    DEBUG_ASSERT_FALSE(fin.ok());
    std::cout << "[t2] blocked finalize message=" << fin.message() << std::endl;
    DEBUG_ASSERT_TRUE(fin.message().find("V3TR1027") != std::string::npos);
    DEBUG_ASSERT_FALSE(std::filesystem::exists(blocker / "t2_blocked.onnx"));

    std::filesystem::remove_all(base, ec);
}

// ── ③ T5：验证间隔门控验证图/best（有 val 划分、interval=2、4 epoch）────────────
// 只在 1-based 第 2/4 轮（epoch 1/3）写验证图并参与 best；第 1/3 轮（epoch 0/2）即使
// train_loss 更低也不得覆盖 best（_best.onnx 字节不变），首个验证轮之前不产 _best。
DEBUG_TEST(v3_save_artifacts, validation_interval_gates_images_and_best) {
    stub_dataset ds(/*with_val=*/true);
    const std::filesystem::path out_dir = fresh_out_dir("val_interval");
    const std::string model_name = "t5_val_gate";

    v3train::TrainOptions train_cfg = make_train_cfg();
    train_cfg.epochs = 4;
    train_cfg.val_interval = 2;
    auto trainer_r =
        v3train::Trainer::create(make_net(), ds, train_cfg, make_trainer_opts());
    DEBUG_ASSERT_TRUE(trainer_r.ok());
    if (!trainer_r.ok()) return;
    auto trainer = std::move(trainer_r).value();
    DEBUG_ASSERT_TRUE(trainer->valid());

    v3train::ArtifactsOptions art_opts;
    art_opts.out_dir = out_dir.string();
    art_opts.model_name = model_name;
    art_opts.write_validation = true;
    art_opts.write_visualization = false;
    art_opts.val_interval = 2;
    v3train::Artifacts artifacts(art_opts, make_export_opts(*trainer));

    const auto best_path = out_dir / (model_name + "_best.onnx");
    std::vector<char> best_bytes;
    bool had_best = false;
    int non_due_checked = 0;
    for (int e = 0; e < train_cfg.epochs; ++e) {
        auto epoch_r = trainer->train_epoch(e);
        DEBUG_ASSERT_TRUE(epoch_r.ok());
        if (!epoch_r.ok()) break;
        const v3train::EpochStats& stats = epoch_r.value();
        const bool due = ((e + 1) % art_opts.val_interval) == 0;
        DEBUG_EXPECT_TRUE(stats.has_val == due);
        DEBUG_EXPECT_TRUE(stats.val_available);
        artifacts.on_epoch(*trainer, stats);

        const auto epoch_png =
            out_dir / "validation" / ("epoch_" + std::to_string(e + 1)) /
            ("val_epoch_" + std::to_string(e + 1) + ".png");
        const bool best_exists = std::filesystem::exists(best_path);
        if (!due) {
            // 非验证轮：不写验证图；best 不被 train_loss 覆盖（首个验证轮前不存在）
            ++non_due_checked;
            DEBUG_EXPECT_TRUE(!std::filesystem::exists(epoch_png));
            if (!had_best) {
                DEBUG_EXPECT_TRUE(!best_exists);
            } else {
                DEBUG_EXPECT_TRUE(best_exists);
                DEBUG_EXPECT_TRUE(read_file_bytes(best_path) == best_bytes);
            }
        } else {
            DEBUG_EXPECT_TRUE(std::filesystem::exists(epoch_png));
            DEBUG_EXPECT_TRUE(best_exists);
            best_bytes = read_file_bytes(best_path);
            had_best = true;
        }
        std::cout << "[t5] epoch " << (e + 1) << " due=" << (due ? 1 : 0)
                  << " has_val=" << (stats.has_val ? 1 : 0)
                  << " val_loss=" << (stats.has_val ? stats.val_loss : -1.0f)
                  << " best_exists=" << (best_exists ? 1 : 0) << std::endl;
    }
    DEBUG_EXPECT_TRUE(non_due_checked == 2);
    DEBUG_EXPECT_TRUE(had_best);
    // 到期轮各有一张验证图，非到期轮没有目录
    for (int e = 1; e <= 4; ++e) {
        const auto dir = out_dir / "validation" / ("epoch_" + std::to_string(e));
        const bool due = (e % 2) == 0;
        DEBUG_EXPECT_TRUE(std::filesystem::exists(dir) == due);
    }
    std::error_code ec;
    std::filesystem::remove_all(out_dir, ec);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
