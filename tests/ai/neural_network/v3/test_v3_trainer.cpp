// test_v3_trainer.cpp - T3 生产训练器（v3::train::Trainer）的验收用例
//
// 覆盖（与 T3 质量门逐条对应）：
//   ① batch_order_matches_v1_dataloader：批次序与每批样本下标与 v1 DataLoader 逐位一致
//      （洗牌同一算法：mt19937(seed) + std::shuffle，顺序切块，末批不足整批保留）
//   ② synthetic_epoch_and_lr_schedule：合成小网跑多 epoch，loss 总体下降；LR 按
//      LRScheduler 在 epoch 起点推进；优化器步数 = 批数 × epoch 数
//   ③ same_seed_bitwise_reproducible：同 seed 两个实例的每批 loss 与最终参数逐位相同
//   ④ checkpoint_resume_bitwise：无状态 SGD 断点续训位精确（epoch2 与直跑逐位相同）
//   ⑤ checkpoint_stateful_refused：有状态优化器（动量）续训被确定性拒绝（V3TR1025）
//   ⑥ error_paths_are_deterministic：配置/图/样本/epoch 范围等错误路径的错误码
//   ⑦ nc_auto_resolved_from_dataset：nc=auto 由数据集类别名解析（缺则不猜）
//   ⑧ real_dataset_train_epochs：真实 det 数据集（真实 jpg + 真实标注）跑多 epoch，
//      登记首末批 loss 与首末 epoch 均值；真实图取证用占位噪声公式反证（输入不得等于
//      占位噪声）。资产缺失时 main 返回 77（CTest 记 Skipped）。
//
// 说明：本文件不使用 v1 DAGTrainer 的任何代码路径作参照（除 data::DataLoader 的顺序
// 语义与 v1 训练配置字段含义），T3 的语义基准是 v1 的口径而不是 v1 的实现。

#include "debug/test.hpp"

#include "../asset_skip.h"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
// 包含顺序有约束：dag_trainer.h 会拉进 registry/loss_registry.h，后者在
// AI::neural_network 内写非限定的 runtime::registry::TypeRegistry ⇒ 任何先声明
// AI::neural_network::runtime 的头（runtime/dag_builder.h）必须在它之后包含，
// 否则内层 runtime 命名空间会遮蔽全局 ::runtime。本测试仍用 v1 DAGTrainer 做对照臂，
// 故这条约束留在本文件（v3 生产头已不再包含 dag_trainer.h）。
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "message/print.hpp"
#include "rhi/force_register_all.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v1data = ::AI::neural_network::data;
namespace v1train = ::AI::neural_network::training;
namespace v3train = ::AI::neural_network::v3::train;
namespace v3run = ::AI::neural_network::v3::run;

namespace {

// ─── 小网几何：画布 64，三尺度 stride 4/8/16 ⇒ 16x16 + 8x8 + 4x4 = 336 锚点 ───
constexpr int kNc = 2;      // 与真实数据集 class_names（crop/weed）一致
constexpr int kRegMax = 16;
constexpr int kImg = 64;
constexpr int kDetCh = kNc + 4 * kRegMax;                       // 66
constexpr std::size_t kAnchors = 16 * 16 + 8 * 8 + 4 * 4;        // 336
constexpr std::size_t kPred = kAnchors * static_cast<std::size_t>(kDetCh);  // 22176

// 三尺度 det 小网（conv2d 下采样链 + detect_head），全部经 NetworkConfig 驱动
NetworkConfig make_net(const std::string& nc_value = std::string()) {
    NetworkConfig net;
    net.name = "t3_trainer_synth";
    net.version = "1.0";
    // 训练态不融合：与 v1 训练配置 operator_fusion=false 同款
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
    net.operators.push_back(conv("stem", 3, 8, 2));   // 64 -> 32
    net.operators.push_back(conv("p3", 8, 8, 2));     // 32 -> 16 (stride 4)
    net.operators.push_back(conv("p4", 8, 8, 2));     // 16 -> 8  (stride 8)
    net.operators.push_back(conv("p5", 8, 8, 2));     // 8  -> 4  (stride 16)

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "detect";
    head.params["in_channels_list"] = std::vector<int>{8, 8, 8};
    head.params["reg_max"] = kRegMax;
    head.params["branch_depth"] = 1;
    head.params["block_order"] = std::string("cls_first");
    head.params["strides"] = std::vector<int>{4, 8, 16};
    if (nc_value.empty()) {
        head.params["num_classes"] = kNc;
    } else {
        head.params["num_classes"] = nc_value;  // "auto" 走数据集解析分支
    }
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

// 合成数据集：确定性伪图像（同一个 index 恒得同一张）+ 固定单框标注
// 输入张量首元素编码 index，供「批次序与 v1 DataLoader 一致」用例反向读回样本下标
class stub_dataset final : public v1data::Dataset {
public:
    stub_dataset(std::size_t n, int img, int nc, std::vector<std::string> names,
                 bool with_split)
        : n_(n), img_(img), nc_(nc), names_(std::move(names)), with_split_(with_split) {}

    std::size_t size() const override { return n_; }

    mylib::result<v1data::Sample> get(std::size_t index) const override {
        if (index >= n_) {
            return mylib::result<v1data::Sample>::failure(
                mylib::error_code::invalid_argument, "stub_dataset: 下标越界");
        }
        const std::size_t plane = static_cast<std::size_t>(img_) * static_cast<std::size_t>(img_);
        core::aligned_vector<float> px(3 * plane, 0.0f);
        for (int c = 0; c < 3; ++c) {
            for (int y = 0; y < img_; ++y) {
                for (int x = 0; x < img_; ++x) {
                    const std::size_t off = static_cast<std::size_t>(c) * plane +
                                            static_cast<std::size_t>(y) * static_cast<std::size_t>(img_) +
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
        // 首元素编码 index（仅取证用；训练本身不使用该约定）
        px[0] = static_cast<float>(index);

        v1data::Sample s;
        s.input = Tensor({3, static_cast<std::size_t>(img_), static_cast<std::size_t>(img_)},
                         px);
        core::aligned_vector<float> tgt = {0.0f, 0.25f, 0.25f, 0.75f, 0.75f};
        s.target = Tensor({1, 5}, tgt);
        return mylib::result<v1data::Sample>::success(std::move(s));
    }

    std::vector<std::size_t> indices_by_split(const std::string& split) const override {
        if (!with_split_) return {};
        std::vector<std::size_t> out;
        if (split == "train") {
            for (std::size_t i = 0; i + 2 < n_; ++i) out.push_back(i);
        } else if (split == "val") {
            for (std::size_t i = (n_ >= 2 ? n_ - 2 : 0); i < n_; ++i) out.push_back(i);
        }
        return out;
    }

    const std::vector<std::string>& class_names() const override { return names_; }

    int num_classes() const { return nc_; }

private:
    std::size_t n_ = 0;
    int img_ = 0;
    int nc_ = 0;
    std::vector<std::string> names_;
    bool with_split_ = false;
};

// 训练配置（v3 自有的 train::TrainOptions，字段语义与 v1 TrainConfig 同值）
v3train::TrainOptions make_train_cfg(int epochs, std::size_t batch) {
    v3train::TrainOptions cfg;
    cfg.epochs = epochs;
    cfg.batch_size = batch;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.seed = 11;
    cfg.optimizer = "sgd";
    cfg.lr = 0.05;
    cfg.momentum = 0.0;  // 无状态 SGD：断点续训位精确的前提
    cfg.weight_decay = 0.0;
    cfg.max_grad_norm = 10.0;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0;
    cfg.final_lr = 0.0001;
    cfg.device = ::AI::neural_network::compute::compute_device::CPU;
    return cfg;
}

v3train::TrainerOptions make_opts(int epochs, std::size_t batch, bool with_val = false) {
    v3train::TrainerOptions opts;
    opts.train = make_train_cfg(epochs, batch);
    opts.img_size = kImg;
    opts.shuffle = true;
    opts.max_train_samples = 0;
    opts.max_val_samples = 0;
    opts.train.log = false;
    opts.train.evaluate_val = with_val;
    opts.val_split = with_val ? "val" : std::string();
    return opts;
}

// ─── F1/F2 取证：含 batch_norm 的小网与 BN running 统计探针 ──────────────────
// 用独立的 batch_norm 节点（不用 conv_bn_silu 复合算子）：复合算子的推理态前向走融合
// 单 pass，其 CPU 反向没有子链缓存（conv_bn_silu_operator.cpp:612-620 明确拒绝），
// 故「同一小网在 eval 态跑训练步」的对照臂只有在独立 batch_norm 上才可达。
NetworkConfig make_bn_net() {
    NetworkConfig net = make_net();
    OperatorConfig bn;
    bn.type = "batch_norm";
    bn.name = "bn1";
    bn.params["num_features"] = 8;
    net.operators.insert(net.operators.begin() + 1, bn);      // stem 之后
    OperatorConfig bn5 = bn;
    bn5.name = "bn5";
    net.operators.insert(net.operators.end() - 1, bn5);       // p5 之后、detect 之前
    net.connections.clear();
    net.connections.push_back({"stem", "bn1", -1});
    net.connections.push_back({"bn1", "p3", -1});
    net.connections.push_back({"p3", "p4", -1});
    net.connections.push_back({"p4", "p5", -1});
    net.connections.push_back({"p5", "bn5", -1});
    // detect_head 的三个输入端口序：p3(stride 4)、p4(stride 8)、bn5(stride 16)
    net.connections.push_back({"p3", "detect", -1});
    net.connections.push_back({"p4", "detect", -1});
    net.connections.push_back({"bn5", "detect", -1});
    return net;
}

struct bn_probe {
    std::string label;
    ::AI::neural_network::operators::BatchNormOperator* bn = nullptr;
};

// 按计划节点找 BN 实例（独立算子直接取；复合算子递归取子链里的 BN）
std::vector<bn_probe> collect_bn_probes(const v3train::TrainPlan& plan) {
    std::vector<bn_probe> out;
    const auto& ops = plan.plan.operators;
    const auto& nodes = plan.plan.nodes;
    for (std::size_t i = 0; i < ops.size() && i < nodes.size(); ++i) {
        if (!ops[i]) continue;
        if (nodes[i].op_key == "batch_norm") {
            auto* bn = dynamic_cast<::AI::neural_network::operators::BatchNormOperator*>(
                ops[i].get());
            if (bn != nullptr) out.push_back({nodes[i].name + "(batch_norm)", bn});
            continue;
        }
        auto* comp = dynamic_cast<::AI::neural_network::operators::CompositeOperator*>(
            ops[i].get());
        if (comp == nullptr) continue;
        for (const auto& sub : comp->sub_operators()) {
            auto* bn = dynamic_cast<::AI::neural_network::operators::BatchNormOperator*>(
                sub.get());
            if (bn != nullptr) {
                out.push_back({nodes[i].name + "(" + nodes[i].op_key + ".bn)", bn});
            }
        }
    }
    return out;
}

struct bn_stat {
    std::vector<float> mean;
    std::vector<float> var;
    bool training = false;
};

bn_stat snapshot_bn(const bn_probe& p) {
    bn_stat s;
    s.mean.assign(p.bn->running_mean().begin(), p.bn->running_mean().end());
    s.var.assign(p.bn->running_var().begin(), p.bn->running_var().end());
    s.training = p.bn->training();
    return s;
}

std::vector<bn_stat> snapshot_bns(const std::vector<bn_probe>& probes) {
    std::vector<bn_stat> out;
    out.reserve(probes.size());
    for (const auto& p : probes) out.push_back(snapshot_bn(p));
    return out;
}

// 统计快照的逐位比较（同维、逐元素 ==，不用容差）
bool bn_stats_bits_equal(const std::vector<bn_stat>& a, const std::vector<bn_stat>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].mean.size() != b[i].mean.size() || a[i].var.size() != b[i].var.size()) {
            return false;
        }
        if (!a[i].mean.empty() &&
            std::memcmp(a[i].mean.data(), b[i].mean.data(),
                        a[i].mean.size() * sizeof(float)) != 0) {
            return false;
        }
        if (!a[i].var.empty() &&
            std::memcmp(a[i].var.data(), b[i].var.data(), a[i].var.size() * sizeof(float)) != 0) {
            return false;
        }
    }
    return true;
}

// 统计变化读数：变化元素数 + 最大绝对差（mean/var 各一组）
struct bn_delta {
    std::size_t changed = 0;
    double max_abs = 0.0;
};

bn_delta diff_bn(const std::vector<float>& a, const std::vector<float>& b) {
    bn_delta d;
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const double diff = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
        if (diff > d.max_abs) d.max_abs = diff;
        if (a[i] != b[i]) ++d.changed;
    }
    return d;
}

std::vector<float> flatten_batches(const std::vector<v3train::EpochStats>& hist) {
    std::vector<float> out;
    for (const auto& st : hist) {
        out.insert(out.end(), st.batch_losses.begin(), st.batch_losses.end());
    }
    return out;
}

bool bits_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

bool params_bits_equal(
    const std::vector<std::pair<std::string, std::vector<float>>>& a,
    const std::vector<std::pair<std::string, std::vector<float>>>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) return false;
        if (!bits_equal(a[i].second, b[i].second)) return false;
    }
    return true;
}

// 真实数据集路径解析（口径同 test_train_loss_bridge：SOURCE_DIR 在非 ASCII 仓库路径下
// 会被 MSVC 命令行编码破坏，故优先按运行期可解析位置找）
std::string locate_rel(const std::string& rel) {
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

const std::string& real_annotations() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/annotations/"
        "instances.json");
    return p;
}

const std::string& real_images_dir() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/images");
    return p;
}

// 占位噪声公式（与 DetectDataset::generate_placeholder 逐语句同源）：真实图被成功读取时
// 输入绝不可能等于该公式，故用它反证「用的是真实图像而不是占位噪声」
float placeholder_value(std::size_t index, int c, int h, int w, int img) {
    (void)img;
    return static_cast<float>((index * 31 + static_cast<std::size_t>(c) * 17 +
                               static_cast<std::size_t>(h) * 7 +
                               static_cast<std::size_t>(w) * 3) %
                              256) /
           255.0f;
}

bool is_placeholder(const Tensor& input, std::size_t index, int img) {
    const auto& v = input.values();
    if (v.size() != static_cast<std::size_t>(3) * static_cast<std::size_t>(img) *
                         static_cast<std::size_t>(img)) {
        return false;
    }
    for (int c = 0; c < 3; ++c) {
        for (int y = 0; y < img; ++y) {
            for (int x = 0; x < img; ++x) {
                const std::size_t off = static_cast<std::size_t>(c) * static_cast<std::size_t>(img) *
                                            static_cast<std::size_t>(img) +
                                        static_cast<std::size_t>(y) * static_cast<std::size_t>(img) +
                                        static_cast<std::size_t>(x);
                if (v[off] != placeholder_value(index, c, y, x, img)) return false;
            }
        }
    }
    return true;
}

}  // namespace

class trainer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
};

// ── ① 批次序与 v1 DataLoader 逐位一致 ────────────────────────────────────────
DEBUG_TEST_F(trainer_fixture, batch_order_matches_v1_dataloader) {
    stub_dataset ds(10, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    const std::size_t batch = 4;
    v3train::Trainer tr(make_net(), ds, make_opts(1, batch));
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer] 构造失败: " << tr.error() << std::endl;
        return;
    }
    // v1 DataLoader 参照侧：同 batch_size / shuffle / seed
    v1data::DataLoader loader(batch, /*shuffle=*/true, 11);
    auto ref = loader.load_batches(ds);
    DEBUG_ASSERT_TRUE(ref.ok());
    if (!ref.ok()) return;
    const auto& ref_batches = ref.value();
    DEBUG_EXPECT_TRUE(ref_batches.size() == tr.train_batches().size());
    if (ref_batches.size() != tr.train_batches().size()) return;

    std::size_t mismatched = 0;
    for (std::size_t b = 0; b < ref_batches.size(); ++b) {
        const auto& idxs = tr.train_batches()[b];
        if (ref_batches[b].inputs.size() != idxs.size()) {
            ++mismatched;
            continue;
        }
        for (std::size_t k = 0; k < idxs.size(); ++k) {
            // 参照侧输入的 data()[0] 编码了样本下标（stub 的编码约定）
            const float encoded = ref_batches[b].inputs[k].data()[0];
            if (static_cast<std::size_t>(encoded) != idxs[k]) {
                ++mismatched;
                std::cout << "[trainer] 批 " << b << " 第 " << k << " 个样本序不一致: 参照 "
                          << static_cast<std::size_t>(encoded) << " / 训练器 " << idxs[k]
                          << std::endl;
            }
        }
    }
    DEBUG_EXPECT_TRUE(mismatched == 0);
    std::cout << "[trainer] 批次序对拍: batches=" << ref_batches.size()
              << " batch_size=" << batch << " seed=11 mismatches=" << mismatched
              << " 首批下标=";
    for (std::size_t k = 0; k < tr.train_batches()[0].size(); ++k) {
        std::cout << tr.train_batches()[0][k] << (k + 1 == tr.train_batches()[0].size() ? "" : ",");
    }
    std::cout << std::endl;
}

// ── ② 多 epoch：loss 总体下降 + LR 推进 + 步数 ───────────────────────────────
DEBUG_TEST_F(trainer_fixture, synthetic_epoch_and_lr_schedule) {
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/true);
    auto opts = make_opts(4, 4, /*with_val=*/true);
    opts.train.lr_scheduler_type = "cosine";
    opts.train.final_lr = 0.001f;
    opts.train.warmup_epochs = 1;
    opts.train.warmup_lr = 0.01f;
    v3train::Trainer tr(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer] 构造失败: " << tr.error() << std::endl;
        return;
    }
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) {
        std::cout << "[trainer] fit 失败: " << fit.message() << std::endl;
        return;
    }
    const auto& hist = fit.value();
    DEBUG_EXPECT_TRUE(hist.size() == 4);
    if (hist.size() != 4) return;
    std::cout << "[trainer] 合成 4 epoch:";
    for (const auto& st : hist) {
        std::cout << " e" << st.epoch << " train=" << st.train_loss << " val=" << st.val_loss
                  << " lr=" << st.lr << " (" << st.seconds << "s)";
    }
    std::cout << std::endl;
    // loss 总体下降（末 epoch 均值 < 首 epoch 均值）
    DEBUG_EXPECT_TRUE(hist.back().train_loss < hist.front().train_loss);
    // LR 推进口径（LRScheduler）：warmup 轮从 warmup_lr 线性升到 initial_lr（epoch0 是
    // 热身起点，epoch1 衔接初始 lr），之后按 cosine 单调下降
    DEBUG_EXPECT_TRUE(hist[0].lr < hist[1].lr);
    DEBUG_EXPECT_TRUE(hist[1].lr == static_cast<float>(opts.train.lr));
    DEBUG_EXPECT_TRUE(hist.back().lr <= hist[1].lr);
    DEBUG_EXPECT_TRUE(hist[3].lr < hist[2].lr);
    // 步数 = 批数 × epoch 数（每批一次 optimizer step）
    const std::size_t batches_per_epoch = tr.train_batches().size();
    DEBUG_EXPECT_TRUE(tr.steps() == batches_per_epoch * 4);
    // val 有读数（stub 的 val 划分 2 个样本）
    DEBUG_EXPECT_TRUE(hist.front().has_val);
    DEBUG_EXPECT_TRUE(hist.front().val_samples == 2);
    std::cout << "[trainer] 步数=" << tr.steps() << " 批数/epoch=" << batches_per_epoch
              << " val_samples=" << hist.front().val_samples << std::endl;
}

// ── ③ 同 seed 两次运行 loss 序列与参数逐位相同 ───────────────────────────────
DEBUG_TEST_F(trainer_fixture, same_seed_bitwise_reproducible) {
    stub_dataset ds(9, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts = make_opts(3, 3);
    v3train::Trainer a(make_net(), ds, opts);
    v3train::Trainer b(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(a.valid() && b.valid());
    if (!a.valid() || !b.valid()) return;
    auto fa = a.fit();
    auto fb = b.fit();
    DEBUG_ASSERT_TRUE(fa.ok() && fb.ok());
    if (!fa.ok() || !fb.ok()) return;
    const std::vector<float> la = flatten_batches(fa.value());
    const std::vector<float> lb = flatten_batches(fb.value());
    DEBUG_EXPECT_TRUE(la.size() == lb.size());
    DEBUG_EXPECT_TRUE(bits_equal(la, lb));
    DEBUG_EXPECT_TRUE(params_bits_equal(a.parameter_snapshot(), b.parameter_snapshot()));
    // 逐值给出证据（首个不同位置）
    std::size_t first_diff = la.size();
    double max_abs = 0.0;
    for (std::size_t i = 0; i < std::min(la.size(), lb.size()); ++i) {
        const double d = std::fabs(static_cast<double>(la[i]) - static_cast<double>(lb[i]));
        if (d > max_abs) max_abs = d;
        if (d != 0.0 && first_diff == la.size()) first_diff = i;
    }
    std::cout << "[trainer] 同 seed 对拍: loss 元素=" << la.size()
              << " first_diff=" << (first_diff == la.size() ? -1
                                                            : static_cast<long long>(first_diff))
              << " max_abs=" << max_abs
              << " params_bit_equal=" << params_bits_equal(a.parameter_snapshot(),
                                                           b.parameter_snapshot())
              << " 首值=" << (la.empty() ? 0.0f : la.front())
              << " 末值=" << (la.empty() ? 0.0f : la.back());
    if (!la.empty()) {
        std::cout << " 首值位模式=" << std::hex
                  << *reinterpret_cast<const unsigned int*>(&la.front()) << std::dec;
    }
    std::cout << std::endl;
    DEBUG_EXPECT_TRUE(first_diff == la.size());
    DEBUG_EXPECT_TRUE(max_abs == 0.0);
}

// ── ④ 参数级恢复位精确 + 位精确续训被确定性拒绝（V3TR1025）───────────────
DEBUG_TEST_F(trainer_fixture, checkpoint_restore_and_refuse_exact_resume) {
    stub_dataset ds(9, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts = make_opts(2, 3);
    const std::filesystem::path ckpt = std::filesystem::path("v3_trainer_ckpt_test.bin");
    std::error_code rm_ec;
    std::filesystem::remove(ckpt, rm_ec);

    // 直跑 2 epoch（作为「直跑」参照，仅用于量化续训差异，不作为位精确门）
    v3train::Trainer straight(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(straight.valid());
    if (!straight.valid()) return;
    auto fs = straight.fit();
    DEBUG_ASSERT_TRUE(fs.ok() && fs.value().size() == 2);
    if (!fs.ok() || fs.value().size() != 2) return;

    // 分跑：1 epoch → 存 → 新实例载入
    v3train::Trainer staged(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(staged.valid());
    if (!staged.valid()) return;
    auto e0 = staged.train_epoch(0);
    DEBUG_ASSERT_TRUE(e0.ok());
    if (!e0.ok()) return;
    const auto saved_params = staged.parameter_snapshot();
    auto saved = staged.save_checkpoint(ckpt);
    DEBUG_ASSERT_TRUE(saved.ok());
    if (!saved.ok()) {
        std::cout << "[trainer] 保存失败: " << saved.message() << std::endl;
        return;
    }
    v3train::Trainer resumed(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(resumed.valid());
    if (!resumed.valid()) return;
    auto info = resumed.load_checkpoint(ckpt);
    DEBUG_ASSERT_TRUE(info.ok());
    if (!info.ok()) {
        std::cout << "[trainer] 载入失败: " << info.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(info.value().completed_epochs == 1);
    DEBUG_EXPECT_TRUE(info.value().steps == staged.steps());
    DEBUG_EXPECT_TRUE(info.value().stateful_optimizer == false);
    // 参数级恢复位精确（这是本类真实提供的续训能力）
    DEBUG_EXPECT_TRUE(info.value().exact_resume == false);
    DEBUG_EXPECT_TRUE(!info.value().note.empty());
    DEBUG_EXPECT_TRUE(params_bits_equal(saved_params, resumed.parameter_snapshot()));
    std::cout << "[trainer] 参数级恢复: epoch=" << info.value().completed_epochs
              << " steps=" << info.value().steps << " params=" << info.value().parameters
              << " 元素=" << info.value().parameter_elements
              << " params_bit_equal="
              << params_bits_equal(saved_params, resumed.parameter_snapshot())
              << " exact_resume=" << info.value().exact_resume << std::endl;

    // GPU 权重缓存契约：load_checkpoint 直接写 value() 必须推进 Parameter::version，否则
    // GPU 续训首步命中载入前的旧权重。另建一个训练器，载入前后逐参数比对 version 单调递增。
    {
        v3train::Trainer version_probe(make_net(), ds, opts);
        DEBUG_ASSERT_TRUE(version_probe.valid());
        if (version_probe.valid()) {
            const auto before_versions = [&version_probe]() {
                std::vector<std::uint64_t> vs;
                for (Parameter* p : version_probe.session()->parameters()) {
                    vs.push_back(p != nullptr ? p->version() : 0);
                }
                return vs;
            }();
            auto probe_info = version_probe.load_checkpoint(ckpt);
            DEBUG_EXPECT_TRUE(probe_info.ok());
            if (probe_info.ok()) {
                const auto after_versions = [&version_probe]() {
                    std::vector<std::uint64_t> vs;
                    for (Parameter* p : version_probe.session()->parameters()) {
                        vs.push_back(p != nullptr ? p->version() : 0);
                    }
                    return vs;
                }();
                std::size_t bumped = 0;
                for (std::size_t i = 0;
                     i < std::min(before_versions.size(), after_versions.size()); ++i) {
                    if (after_versions[i] > before_versions[i]) ++bumped;
                }
                std::cout << "[trainer] load_checkpoint version: params="
                          << before_versions.size() << " bumped=" << bumped << std::endl;
                DEBUG_EXPECT_TRUE(!before_versions.empty());
                DEBUG_EXPECT_TRUE(bumped == before_versions.size());
            }
        }
    }

    // 位精确续训：确定性拒绝，且不应用任何参数（参数快照不变）
    const auto before_refuse = resumed.parameter_snapshot();
    auto exact = resumed.load_checkpoint(ckpt, /*exact_resume=*/true);
    DEBUG_EXPECT_TRUE(!exact.ok());
    const std::string msg = exact.ok() ? std::string() : exact.message();
    DEBUG_EXPECT_TRUE(msg.find(v3train::kErrTrainerCheckpoint) != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("位精确续训不支持") != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("CQGLW-TAA") != std::string::npos);
    DEBUG_EXPECT_TRUE(params_bits_equal(before_refuse, resumed.parameter_snapshot()));
    std::cout << "[trainer] 位精确续训拒绝: " << msg << std::endl;

    // 非位精确的表现登记（只打印，不作门）：从参数继续训练 vs 直跑的 epoch1 批损失差
    auto fr = resumed.fit();
    DEBUG_ASSERT_TRUE(fr.ok());
    if (fr.ok() && fr.value().size() == 2) {
        const std::vector<float>& l_straight = fs.value()[1].batch_losses;
        const std::vector<float>& l_resumed = fr.value()[1].batch_losses;
        double max_abs = 0.0;
        for (std::size_t i = 0; i < std::min(l_straight.size(), l_resumed.size()); ++i) {
            max_abs = std::max(max_abs,
                               std::fabs(static_cast<double>(l_straight[i]) -
                                         static_cast<double>(l_resumed[i])));
        }
        std::cout << "[trainer] 从参数继续 vs 直跑 epoch1: 直跑末批="
                  << (l_straight.empty() ? 0.0f : l_straight.back())
                  << " 续跑末批=" << (l_resumed.empty() ? 0.0f : l_resumed.back())
                  << " max_abs_batch_loss_diff=" << max_abs
                  << " loss_bit_equal=" << bits_equal(l_straight, l_resumed)
                  << "（非 0 属已登记边界：分配器 EMA 状态不在检查点内）" << std::endl;
        // 边界本身要被钉住：位精确续训不支持 ⇒ 差异存在（若将来支持了，这条会失败并提醒更新文档）
        DEBUG_EXPECT_TRUE(!bits_equal(l_straight, l_resumed));
    }
    std::filesystem::remove(ckpt, rm_ec);
}

// ── ⑤ 有状态优化器续训被确定性拒绝（V3TR1025）────────────────────────────────
DEBUG_TEST_F(trainer_fixture, checkpoint_stateful_refused) {
    stub_dataset ds(6, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts = make_opts(1, 3);
    opts.train.momentum = 0.937f;  // SGD + 动量 ⇒ 有状态
    const std::filesystem::path ckpt = std::filesystem::path("v3_trainer_ckpt_stateful.bin");
    std::error_code rm_ec;
    std::filesystem::remove(ckpt, rm_ec);

    v3train::Trainer writer(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(writer.valid());
    if (!writer.valid()) return;
    auto e0 = writer.train_epoch(0);
    DEBUG_ASSERT_TRUE(e0.ok());
    if (!e0.ok()) return;
    // 保存本身照常可用（参数是可用产物），但会记录有状态标志
    auto saved = writer.save_checkpoint(ckpt);
    DEBUG_EXPECT_TRUE(saved.ok());

    v3train::Trainer reader(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(reader.valid());
    if (!reader.valid()) return;
    auto info = reader.load_checkpoint(ckpt);
    DEBUG_EXPECT_TRUE(!info.ok());
    const std::string msg = info.ok() ? std::string() : info.message();
    const bool has_code = msg.find(v3train::kErrTrainerCheckpoint) != std::string::npos;
    const bool has_reason = msg.find("有状态优化器") != std::string::npos;
    const bool has_detail = msg.find("动量") != std::string::npos;
    DEBUG_EXPECT_TRUE(has_code);
    DEBUG_EXPECT_TRUE(has_reason);
    DEBUG_EXPECT_TRUE(has_detail);
    std::cout << "[trainer] 有状态续训拒绝: " << msg << std::endl;
    std::filesystem::remove(ckpt, rm_ec);
}

// ── ⑥ 错误路径的确定性错误码 ────────────────────────────────────────────────
DEBUG_TEST_F(trainer_fixture, error_paths_are_deterministic) {
    stub_dataset ds(6, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto expect_code = [](bool ok, const std::string& error, const std::string& code,
                          const char* tag) {
        const bool matched = !ok && error.find(code) != std::string::npos;
        std::cout << "[trainer] " << tag << " ⇒ " << (ok ? std::string("<构造成功>") : error)
                  << (matched ? "  [命中 " + code + "]" : "  [未命中 " + code + "]") << std::endl;
        return matched;
    };

    // ① batch_size = 0
    {
        auto opts = make_opts(1, 3);
        opts.train.batch_size = 0;
        v3train::Trainer tr(make_net(), ds, opts);
        DEBUG_EXPECT_TRUE(expect_code(tr.valid(), tr.error(), v3train::kErrTrainerConfig,
                                      "batch_size=0"));
    }
    // ② epochs < 0
    {
        auto opts = make_opts(1, 3);
        opts.train.epochs = -1;
        v3train::Trainer tr(make_net(), ds, opts);
        DEBUG_EXPECT_TRUE(expect_code(tr.valid(), tr.error(), v3train::kErrTrainerConfig,
                                      "epochs=-1"));
    }
    // ③ 非 CPU 设备：T8 一期起 RHI 是受支持设备（不再是配置错误）。
    // 本档口径改为「要么装配成功，要么给确定性错误码且不静默降级成 CPU」：
    //   · 有 DX12 的机器上会真建设备并装配成功（valid()==true），设备证据行走 info 日志；
    //   · 无 DX12/后端不是 dx12 的机器上必须失败，且失败必须来自设备建立（V3TR 前缀），
    //     绝不能「报成功却跑在 CPU 上」。
    {
        auto opts = make_opts(1, 3);
        opts.train.device = ::AI::neural_network::compute::compute_device::RHI;
        v3train::Trainer tr(make_net(), ds, opts);
        if (!tr.valid()) {
            DEBUG_EXPECT_TRUE(tr.error().find("V3TR") != std::string::npos);
            std::cout << "[t8] device=RHI 装配失败（预期于无 DX12 环境）: " << tr.error()
                      << std::endl;
        } else {
            DEBUG_EXPECT_TRUE(tr.device() ==
                              ::AI::neural_network::compute::compute_device::RHI);
            DEBUG_EXPECT_TRUE(tr.gpu_stats().device_ready);
        }
    }
    // ④ 无 detect_head
    {
        NetworkConfig net = make_net();
        net.operators.pop_back();  // 去掉 detect_head
        net.connections.pop_back();
        net.connections.pop_back();
        net.connections.pop_back();
        v3train::Trainer tr(net, ds, make_opts(1, 3));
        DEBUG_EXPECT_TRUE(expect_code(tr.valid(), tr.error(), v3train::kErrTrainerGraph,
                                      "无 detect_head"));
    }
    // ⑤ num_classes=auto 且数据集无类别名（不许猜）
    {
        stub_dataset no_cls(6, kImg, kNc, {}, /*with_split=*/false);
        v3train::Trainer tr(make_net("auto"), no_cls, make_opts(1, 3));
        DEBUG_EXPECT_TRUE(expect_code(tr.valid(), tr.error(), v3train::kErrTrainerGraph,
                                      "auto 且无类别名"));
    }
    // ⑥ 画布与样本不符（构造成功，首样本失败）
    {
        auto opts = make_opts(1, 3);
        opts.img_size = 32;  // 数据集的样本仍是 64x64
        v3train::Trainer tr(make_net(), ds, opts);
        DEBUG_ASSERT_TRUE(tr.valid());
        if (tr.valid()) {
            auto e = tr.train_epoch(0);
            DEBUG_EXPECT_TRUE(!e.ok());
            const std::string msg = e.ok() ? std::string() : e.message();
            DEBUG_EXPECT_TRUE(msg.find(v3train::kErrTrainerSample) != std::string::npos);
            std::cout << "[trainer] 画布不符 ⇒ " << msg << std::endl;
        }
    }
    // ⑦ epoch 超出范围（构造成功，入口校验）
    {
        v3train::Trainer tr(make_net(), ds, make_opts(1, 3));
        DEBUG_ASSERT_TRUE(tr.valid());
        if (tr.valid()) {
            auto e = tr.train_epoch(5);
            DEBUG_EXPECT_TRUE(!e.ok());
            const std::string msg = e.ok() ? std::string() : e.message();
            DEBUG_EXPECT_TRUE(msg.find(v3train::kErrTrainerConfig) != std::string::npos);
            std::cout << "[trainer] epoch 越界 ⇒ " << msg << std::endl;
        }
    }
    // ⑧ 检查点优化器键不一致
    {
        auto opts = make_opts(1, 3);
        const std::filesystem::path ckpt = std::filesystem::path("v3_trainer_ckpt_key.bin");
        std::error_code rm_ec;
        std::filesystem::remove(ckpt, rm_ec);
        v3train::Trainer sgdt(make_net(), ds, opts);
        DEBUG_ASSERT_TRUE(sgdt.valid());
        if (sgdt.valid()) {
            DEBUG_ASSERT_TRUE(sgdt.train_epoch(0).ok());
            DEBUG_ASSERT_TRUE(sgdt.save_checkpoint(ckpt).ok());
            auto opts2 = opts;
            opts2.train.optimizer = "adamw";
            v3train::Trainer adamtr(make_net(), ds, opts2);
            DEBUG_ASSERT_TRUE(adamtr.valid());
            if (adamtr.valid()) {
                auto info = adamtr.load_checkpoint(ckpt);
                DEBUG_EXPECT_TRUE(!info.ok());
                const std::string msg = info.ok() ? std::string() : info.message();
                DEBUG_EXPECT_TRUE(msg.find(v3train::kErrTrainerCheckpoint) != std::string::npos);
                DEBUG_EXPECT_TRUE(msg.find("优化器键不一致") != std::string::npos);
                std::cout << "[trainer] 优化器键不一致 ⇒ " << msg << std::endl;
            }
        }
        std::filesystem::remove(ckpt, rm_ec);
    }
    // ⑨ 检查点文件不存在
    {
        v3train::Trainer tr(make_net(), ds, make_opts(1, 3));
        DEBUG_ASSERT_TRUE(tr.valid());
        if (tr.valid()) {
            auto info = tr.load_checkpoint(std::filesystem::path("v3_trainer_no_such.bin"));
            DEBUG_EXPECT_TRUE(!info.ok());
            const std::string msg = info.ok() ? std::string() : info.message();
            DEBUG_EXPECT_TRUE(msg.find(v3train::kErrTrainerCheckpoint) != std::string::npos);
            std::cout << "[trainer] 检查点不存在 ⇒ " << msg << std::endl;
        }
    }
}

// ── ⑦ nc=auto 由数据集类别名解析 ─────────────────────────────────────────────
DEBUG_TEST_F(trainer_fixture, nc_auto_resolved_from_dataset) {
    stub_dataset ds(6, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    v3train::Trainer tr(make_net("auto"), ds, make_opts(1, 3));
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer] auto 解析失败: " << tr.error() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(tr.num_classes() == kNc);
    DEBUG_EXPECT_TRUE(tr.class_names().size() == static_cast<std::size_t>(kNc));
    // det 布局：nc + 4*reg_max 通道 × 336 锚点
    DEBUG_EXPECT_TRUE(tr.bridge() != nullptr);
    if (tr.bridge() != nullptr) {
        DEBUG_EXPECT_TRUE(tr.bridge()->expected_pred_size() == kPred);
    }
    DEBUG_EXPECT_TRUE(tr.plan() != nullptr);
    std::cout << "[trainer] nc=auto ⇒ nc=" << tr.num_classes() << " reg_max=" << tr.reg_max()
              << " img=" << tr.img_size() << " strides=" << tr.strides()[0] << "/"
              << tr.strides()[1] << "/" << tr.strides()[2] << " pred_size="
              << (tr.bridge() != nullptr ? tr.bridge()->expected_pred_size() : 0)
              << " det_value=" << tr.det_value() << " params=" << tr.parameter_count()
              << " param_elements=" << tr.parameter_elements() << std::endl;
}

// ── F1：训练前向确实跑在算子训练态（BN running 统计会变）+ eval 态反证 ───────
DEBUG_TEST_F(trainer_fixture, bn_training_mode_updates_running_stats) {
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts = make_opts(3, 4);

    // ── 训练态臂：计划自带训练态语义（compile_train 置位），BN 统计必须变 ──
    v3train::Trainer tr(make_bn_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer][F1] 含 BN 小网构造失败: " << tr.error() << std::endl;
        return;
    }
    const std::vector<bn_probe> probes = collect_bn_probes(*tr.plan());
    DEBUG_EXPECT_TRUE(probes.size() == 2);
    if (probes.size() != 2) {
        std::cout << "[trainer][F1] BN 探针个数=" << probes.size() << "（期望 2）" << std::endl;
        return;
    }
    // 计划语义：构造完成后算子即训练态（不需要调用方再切）
    for (const auto& p : probes) {
        DEBUG_EXPECT_TRUE(p.bn->training());
    }
    const std::vector<bn_stat> before = snapshot_bns(probes);
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) {
        std::cout << "[trainer][F1] fit 失败: " << fit.message() << std::endl;
        return;
    }
    const std::vector<bn_stat> after = snapshot_bns(probes);
    const auto& hist = fit.value();
    DEBUG_EXPECT_TRUE(hist.back().train_loss < hist.front().train_loss);
    for (const auto& p : probes) {
        DEBUG_EXPECT_TRUE(p.bn->training());
    }
    // BN running 统计数值确实变化（逐位比较 + 给出变化元素数与最大绝对差）
    for (std::size_t i = 0; i < probes.size(); ++i) {
        const bn_delta dm = diff_bn(before[i].mean, after[i].mean);
        const bn_delta dv = diff_bn(before[i].var, after[i].var);
        DEBUG_EXPECT_TRUE(dm.changed > 0);
        DEBUG_EXPECT_TRUE(dv.changed > 0);
        std::cout << "[trainer][F1] " << probes[i].label << " training=" << before[i].training
                  << "->" << probes[i].bn->training() << " mean[" << before[i].mean[0] << " -> "
                  << after[i].mean[0] << "] 变化元素=" << dm.changed << "/" << after[i].mean.size()
                  << " max_abs=" << dm.max_abs << " var[" << before[i].var[0] << " -> "
                  << after[i].var[0] << "] 变化元素=" << dv.changed << "/" << after[i].var.size()
                  << " max_abs=" << dv.max_abs << std::endl;
    }
    std::cout << "[trainer][F1] 训练态臂: train_loss " << hist.front().train_loss << " -> "
              << hist.back().train_loss << " steps=" << tr.steps() << std::endl;

    // ── 反证臂：同一小网先整表置 eval 态，再跑同样步数 ⇒ 统计必须逐位不变 ──
    v3train::Trainer tr_eval(make_bn_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr_eval.valid());
    if (!tr_eval.valid()) return;
    for (auto& op : tr_eval.plan()->plan.operators) {
        if (op) op->set_training(false);
    }
    const std::vector<bn_probe> probes_eval = collect_bn_probes(*tr_eval.plan());
    DEBUG_EXPECT_TRUE(probes_eval.size() == 2);
    if (probes_eval.size() != 2) return;
    for (const auto& p : probes_eval) {
        DEBUG_EXPECT_TRUE(!p.bn->training());
    }
    const std::vector<bn_stat> eval_before = snapshot_bns(probes_eval);
    auto fit_eval = tr_eval.fit();
    DEBUG_ASSERT_TRUE(fit_eval.ok());
    if (!fit_eval.ok()) {
        std::cout << "[trainer][F1] eval 臂 fit 失败: " << fit_eval.message() << std::endl;
        return;
    }
    const std::vector<bn_stat> eval_after = snapshot_bns(probes_eval);
    DEBUG_EXPECT_TRUE(bn_stats_bits_equal(eval_before, eval_after));
    for (std::size_t i = 0; i < probes_eval.size(); ++i) {
        const bn_delta dm = diff_bn(eval_before[i].mean, eval_after[i].mean);
        const bn_delta dv = diff_bn(eval_before[i].var, eval_after[i].var);
        std::cout << "[trainer][F1] eval 对照 " << probes_eval[i].label
                  << " training=" << eval_before[i].training << " mean 变化元素=" << dm.changed
                  << " max_abs=" << dm.max_abs << " var 变化元素=" << dv.changed
                  << " max_abs=" << dv.max_abs << std::endl;
    }
    std::cout << "[trainer][F1] eval 对照臂: train_loss " << fit_eval.value().front().train_loss
              << " -> " << fit_eval.value().back().train_loss
              << " steps=" << tr_eval.steps() << " 统计逐位不变="
              << bn_stats_bits_equal(eval_before, eval_after) << std::endl;
}

// ── F2：验证路径切 eval 并复原（val 不污染 BN 统计、训练态不遗留）───────────
DEBUG_TEST_F(trainer_fixture, val_switches_eval_and_restores_training) {
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/true);
    auto opts_val = make_opts(2, 4, /*with_val=*/true);
    auto opts_no_val = opts_val;
    opts_no_val.train.evaluate_val = false;
    opts_no_val.val_split.clear();

    v3train::Trainer with_val(make_bn_net(), ds, opts_val);
    v3train::Trainer no_val(make_bn_net(), ds, opts_no_val);
    DEBUG_ASSERT_TRUE(with_val.valid() && no_val.valid());
    if (!with_val.valid() || !no_val.valid()) {
        std::cout << "[trainer][F2] 构造失败: " << with_val.error() << " / " << no_val.error()
                  << std::endl;
        return;
    }
    const std::vector<bn_probe> pv = collect_bn_probes(*with_val.plan());
    const std::vector<bn_probe> pn = collect_bn_probes(*no_val.plan());
    DEBUG_EXPECT_TRUE(pv.size() == 2 && pn.size() == 2);
    if (pv.size() != 2 || pn.size() != 2) return;
    const std::vector<bn_stat> before_val = snapshot_bns(pv);

    auto fv = with_val.fit();
    auto fn = no_val.fit();
    DEBUG_ASSERT_TRUE(fv.ok() && fn.ok());
    if (!fv.ok() || !fn.ok()) return;
    const std::vector<bn_stat> after_val = snapshot_bns(pv);
    const std::vector<bn_stat> after_no = snapshot_bns(pn);

    // val 确实跑了（每轮读回 val 样本读数）
    DEBUG_EXPECT_TRUE(!fv.value().empty() && fv.value().front().has_val);
    DEBUG_EXPECT_TRUE(fv.value().front().val_samples == 2);
    // 训练态不遗留：val 之后算子回到训练态
    for (const auto& p : pv) {
        DEBUG_EXPECT_TRUE(p.bn->training());
    }
    // val 不污染 BN 统计：带 val 与不带 val 的两条训练臂统计逐位相同
    //（若 val 走了训练态前向，两个 val 样本会各自 EMA 一次 ⇒ 统计必然不同）
    DEBUG_EXPECT_TRUE(bn_stats_bits_equal(after_val, after_no));
    for (std::size_t i = 0; i < pv.size() && i < pn.size(); ++i) {
        const bn_delta dm = diff_bn(after_val[i].mean, after_no[i].mean);
        const bn_delta dv = diff_bn(after_val[i].var, after_no[i].var);
        std::cout << "[trainer][F2] " << pv[i].label << " 带 val/不带 val: mean[" << before_val[i].mean[0]
                  << " -> " << after_val[i].mean[0] << "] 差值元素=" << dm.changed
                  << " max_abs=" << dm.max_abs << " var 差值元素=" << dv.changed
                  << " max_abs=" << dv.max_abs << " training=" << (pv[i].bn->training() ? 1 : 0)
                  << std::endl;
    }
    std::cout << "[trainer][F2] 训练态复原=1 统计未污染=" << bn_stats_bits_equal(after_val, after_no)
              << " val_loss=" << fv.value().front().val_loss
              << " val_samples=" << fv.value().front().val_samples << std::endl;
}

// ── F4（R1 2026-12-12 返工）：单次前向 + BN running 每批更新次数 == 批样本数 ──
// 两遍协议时代这里每样本前向两次（A 段 + C 段重新前向），故一批的 forward 次数是 2N、
// BN running EMA 每批也是 2N 次。改成 sample 口径单段后，一次前向同时产出 loss 与
// dPred，两个读数都必须回落到 N。本用例用「恰 1 批」的取样把「每批」变成可断言的数：
//   臂 A：4 样本 / batch 4 ⇒ 1 批 ⇒ forward 增量 4、每个 BN 的 running 更新增量 4、步数 1
//   臂 B：4 样本 / batch 1 ⇒ 4 批 ⇒ 每批 1 个样本 ⇒ 两个增量合计各 4（每批 == 批样本数）
DEBUG_TEST_F(trainer_fixture, single_forward_per_sample) {
    // env-hermetic：本用例的断言口径钉死在批化档（env=1）。测试进程外部可能设了
    // MYLIB_V3_TRAIN_BATCH=0（逐样本档），那会让臂 A 的 forward 次数变 4、乘积断言失败。
    // 进入时记录原值并强制置 1，离开时恢复，保证无论外部环境如何都稳定。
    const char* env_before = std::getenv("MYLIB_V3_TRAIN_BATCH");
    const std::string env_saved = (env_before == nullptr) ? std::string() : std::string(env_before);
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "1");

    struct arm_result {
        std::uint64_t forward_calls = 0;
        std::vector<std::uint64_t> bn_updates;
        std::uint64_t steps = 0;
        std::size_t samples = 0;
        float first_batch = 0.0f;
        float last_batch = 0.0f;
    };
    auto run_arm = [](std::size_t samples, std::size_t batch) -> arm_result {
        arm_result out;
        stub_dataset ds(samples, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
        auto opts = make_opts(1, batch);
        v3train::Trainer tr(make_bn_net(), ds, opts);
        if (!tr.valid()) {
            std::cout << "[trainer][F4] 构造失败: " << tr.error() << std::endl;
            DEBUG_EXPECT_TRUE(tr.valid());
            return out;
        }
        const auto probes = collect_bn_probes(*tr.plan());
        std::vector<std::uint64_t> before;
        before.reserve(probes.size());
        for (const auto& p : probes) before.push_back(p.bn->running_update_count());
        const std::uint64_t fwd_before = tr.session()->forward_calls();
        auto fit = tr.fit();
        DEBUG_EXPECT_TRUE(fit.ok());
        if (!fit.ok()) {
            std::cout << "[trainer][F4] fit 失败: " << fit.message() << std::endl;
            return out;
        }
        out.forward_calls = tr.session()->forward_calls() - fwd_before;
        out.bn_updates.reserve(probes.size());
        for (std::size_t i = 0; i < probes.size(); ++i) {
            out.bn_updates.push_back(probes[i].bn->running_update_count() - before[i]);
        }
        out.steps = tr.steps();
        out.samples = samples;
        if (!fit.value().empty() && !fit.value().front().batch_losses.empty()) {
            out.first_batch = fit.value().front().batch_losses.front();
            out.last_batch = fit.value().front().batch_losses.back();
        }
        return out;
    };

    const arm_result a = run_arm(4, 4);
    const arm_result b = run_arm(4, 1);
    for (const arm_result* r : {&a, &b}) {
        std::cout << "[trainer][F4] 样本=" << r->samples << " forward 次数=" << r->forward_calls
                  << " BN running 更新次数=";
        for (std::size_t i = 0; i < r->bn_updates.size(); ++i) {
            std::cout << (i == 0 ? "" : ",") << r->bn_updates[i];
        }
        std::cout << " steps=" << r->steps << " loss 首批=" << r->first_batch
                  << " 末批=" << r->last_batch << std::endl;
    }
    // A1 批维栈化后的 R1 门改登记：forward_calls × batch_size == 样本数。
    // 改前口径是「forward_calls == 样本数」（一次前向一图）。批化后一次前向吃整批，
    // 故臂 A（4 样本 / batch 4）的 forward 次数落到 1；臂 B（4 样本 / batch 1）仍是 4。
    // 两臂的乘积都恒等于样本数 4，这就是新的可断言口径。
    // BN running 更新次数仍必须是 4（每样本恰一次 EMA）——批化没有改变这条语义。
    DEBUG_EXPECT_TRUE(a.forward_calls * 4 == 4);
    DEBUG_EXPECT_TRUE(a.bn_updates.size() == 2);
    for (std::uint64_t v : a.bn_updates) DEBUG_EXPECT_TRUE(v == 4);
    DEBUG_EXPECT_TRUE(a.steps == 1);
    // 臂 B：4 批各 1 样本 ⇒ 前向 4 次、每个 BN 更新 4 次（每批 == 批样本数 == 1）
    DEBUG_EXPECT_TRUE(b.forward_calls * 1 == 4);
    DEBUG_EXPECT_TRUE(b.bn_updates.size() == 2);
    for (std::uint64_t v : b.bn_updates) DEBUG_EXPECT_TRUE(v == 4);
    DEBUG_EXPECT_TRUE(b.steps == 4);

    // 恢复进入时的环境值：原本未设则清空，原本有值则原样写回。
    if (env_saved.empty()) {
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
    } else {
        _putenv_s("MYLIB_V3_TRAIN_BATCH", env_saved.c_str());
    }
}


// ─── F5 取证：v1 DAGTrainer 的权重读数（经 v1 检查点 + CheckpointIO 回填）────────
// 为什么不直接读 DAGTrainer 内部：它不暴露参数视图（dag_trainer.h:275-284 全私有）。
// 走 v1 自己的产物链路（dag_trainer.cpp:2644-2656 每个 epoch 存 CheckpointMetadata +
// CheckpointIO::save）再用 CheckpointIO::load_into 回填到同构 DAGBuilder 实例上读数，
// 权重来源仍是 v1 训练器本身，不复制 v1 的任何训练逻辑。
struct v1_weights {
    std::vector<std::string> names;
    std::vector<std::string> types;
    std::vector<std::vector<std::vector<float>>> params;  // [op][param][元素]
};

// v1 对照臂的配置仍然是 v1 的 TrainConfig：本测试要用它驱动 DAGTrainer 做 F5 对拍，
// 属测试侧的对照依赖，v3 生产代码已不依赖该头（见 v3/train/train_plan.h）。
v1train::TrainConfig make_v1_cfg(std::size_t batch, float lr, float max_grad_norm,
                                 const std::string& dir) {
    v1train::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = batch;
    cfg.log_every = 0;
    cfg.save_every = 1;  // 每 epoch 存一份（1 epoch ⇒ epoch_1.json）
    cfg.checkpoint_dir = dir;
    cfg.seed = 11;
    cfg.optimizer = "sgd";
    cfg.learning_rate = lr;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;
    cfg.max_grad_norm = max_grad_norm;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0f;
    cfg.final_lr = 0.0001f;
    cfg.device = ::AI::neural_network::compute::compute_device::CPU;
    return cfg;
}

bool run_v1_one_epoch(const NetworkConfig& net, v1data::Dataset& ds, std::size_t batch, float lr,
                      float max_grad_norm, const std::filesystem::path& dir, v1_weights& out) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    ::AI::neural_network::training::DAGTrainer v1;
    auto built = v1.build(net);
    if (!built.ok()) {
        std::cout << "[trainer][F5] v1 build 失败: " << built.message() << std::endl;
        return false;
    }
    auto cfg = make_v1_cfg(batch, lr, max_grad_norm, dir.string());
    auto ran = v1.run(ds, cfg);
    if (!ran.ok() || !ran.value().ok) {
        std::cout << "[trainer][F5] v1 run 失败: "
                  << (ran.ok() ? ran.value().message : ran.message()) << std::endl;
        return false;
    }
    // 同构 DAGBuilder 只为承接 CheckpointIO 的按位置回填（不初始化、不训练）
    auto dag = ::AI::neural_network::runtime::DAGBuilder::build(net);
    if (!dag.ok()) {
        std::cout << "[trainer][F5] DAGBuilder 失败: " << dag.message() << std::endl;
        return false;
    }
    auto& ops = dag.value()->operators;
    auto loaded = ::AI::neural_network::CheckpointIO::load_into(
        (dir / "epoch_1.json").string(), ops);
    if (!loaded.ok()) {
        std::cout << "[trainer][F5] load_into 失败: " << loaded.message() << std::endl;
        return false;
    }
    out.names = dag.value()->operator_names;
    for (auto& op : ops) {
        out.types.push_back(op ? op->type() : std::string());
        std::vector<std::vector<float>> ps;
        if (op) {
            for (auto* prm : op->parameters()) {
                if (prm == nullptr) continue;
                const auto& v = prm->value().values();
                ps.emplace_back(v.begin(), v.end());
            }
        }
        out.params.push_back(std::move(ps));
    }
    return true;
}

std::vector<std::vector<float>> trainer_flat_params(const v3train::Trainer& tr) {
    std::vector<std::vector<float>> out;
    for (const auto& kv : tr.parameter_snapshot()) out.push_back(kv.second);
    return out;
}

std::vector<std::vector<float>> v1_flat_params(const v1_weights& w) {
    std::vector<std::vector<float>> out;
    for (const auto& op : w.params) {
        for (const auto& p : op) out.push_back(p);
    }
    return out;
}

// 逐参数差异明细（定位差异落在哪些参数上：是梯度口径还是单点数值噪声）
void print_param_diffs(const char* tag, const std::vector<std::vector<float>>& a,
                       const std::vector<std::vector<float>>& b, const v1_weights& v1) {
    if (a.size() != b.size()) {
        std::cout << "[trainer][F5] " << tag << " 参数个数不同 " << a.size() << " vs "
                  << b.size() << std::endl;
        return;
    }
    std::size_t op_index = 0;
    std::size_t param_in_op = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::size_t diff = 0;
        double max_abs = 0.0;
        const std::size_t n = std::min(a[i].size(), b[i].size());
        for (std::size_t k = 0; k < n; ++k) {
            if (a[i][k] != b[i][k]) ++diff;
            max_abs = std::max(max_abs, std::fabs(static_cast<double>(a[i][k]) -
                                                  static_cast<double>(b[i][k])));
        }
        if (diff != 0) {
            std::string owner = "op_" + std::to_string(op_index);
            if (op_index < v1.types.size()) owner += "(" + v1.types[op_index] + ")";
            std::cout << "[trainer][F5] " << tag << " 参数 " << i << " [" << owner << ".param"
                      << param_in_op << "] elems=" << a[i].size() << " diff=" << diff
                      << " max_abs=" << max_abs << std::endl;
        }
        ++param_in_op;
        if (op_index < v1.params.size() && param_in_op >= v1.params[op_index].size()) {
            ++op_index;
            param_in_op = 0;
        }
    }
}

// 位级对拍读数：参数个数/元素数/不一致元素数/最大绝对差
struct param_parity {
    std::size_t params_a = 0;
    std::size_t params_b = 0;
    std::size_t size_mismatch = 0;
    std::size_t elements = 0;
    std::size_t diff = 0;
    double max_abs = 0.0;
};

param_parity compare_flat(const std::vector<std::vector<float>>& a,
                          const std::vector<std::vector<float>>& b) {
    param_parity r;
    r.params_a = a.size();
    r.params_b = b.size();
    if (a.size() != b.size()) {
        r.size_mismatch = (a.size() > b.size() ? a.size() : b.size());
        return r;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) {
            ++r.size_mismatch;
            continue;
        }
        r.elements += a[i].size();
        for (std::size_t k = 0; k < a[i].size(); ++k) {
            if (a[i][k] != b[i][k]) ++r.diff;
            r.max_abs = std::max(r.max_abs, std::fabs(static_cast<double>(a[i][k]) -
                                                      static_cast<double>(b[i][k])));
        }
    }
    return r;
}

// ── F5：参数梯度口径（nb=1 / nb>1 的实测读数；不用「非位级」含糊表述）──────────
// 三档读数（同一小网、同一 seed、同一初始化；初始化逐位相同是本用例的硬门）：
//   ① nb=1 + 关梯度裁剪：两侧都是单样本反向。实测：初始化 memcmp 相同（diff=0），
//      一步后 472/3758 个参数元素差 1~2 ULP（max_abs=5.96e-08）——即「nb=1 就位级
//      相同」这一预期被实测否证：v1 走 DAG 路由整批一次反向、v3 走 plan 槽逐样本
//      反向，两条驱动链的舍入不同。登记读数，不设位级门。
//   ② nb=1 + 开裁剪（max_grad_norm=10，与缺省训练配置同档）：只登记 max_abs。裁剪把
//      位移压小到参数 ULP 以下，读数 diff=0 不具区分力（不是位级相同的证明）。
//   ③ nb=4 + 关裁剪：梯度口径已不是同一个量——v3 的 loss 桥用 sample 分母（批内求和），
//      v1 的 DAGTrainer 用批均值（dPred 乘 1/nb）。故本档把 v1 的学习率乘 nb，让两侧
//      意图相同的更新（v3: lr·Σg；v1: (lr·nb)·(1/nb)Σg）可比；仍登记 max_abs，不设位级门
//      （批维归约分组不同，位级相同结构性不可达）。
DEBUG_TEST_F(trainer_fixture, param_grad_parity_vs_v1_by_batch_size) {
    namespace fs = std::filesystem;
    const fs::path root = fs::path("v3_trainer_f5_v1");
    std::error_code rm_ec;
    fs::remove_all(root, rm_ec);
    auto finish = [&root, &rm_ec]() { fs::remove_all(root, rm_ec); };

    // ── ① nb=1 + 关裁剪 ──
    stub_dataset ds1(1, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts1 = make_opts(1, 1);
    opts1.train.max_grad_norm = 0.0f;          // 关裁剪：隔离梯度口径本身
    v3train::Trainer tr1(make_net(), ds1, opts1);
    DEBUG_ASSERT_TRUE(tr1.valid());
    if (!tr1.valid()) {
        std::cout << "[trainer][F5] v3 构造失败: " << tr1.error() << std::endl;
        return;
    }
    const auto v3_init = trainer_flat_params(tr1);
    auto fit1 = tr1.fit();
    DEBUG_ASSERT_TRUE(fit1.ok());
    if (!fit1.ok()) {
        std::cout << "[trainer][F5] v3 训练失败: " << fit1.message() << std::endl;
        return;
    }
    const auto v3_after = trainer_flat_params(tr1);

    v1_weights w_init, w_after;
    // lr=0 的 v1 一跑 = v1 的初始化权重（step 不改变参数）
    const bool ok_init = run_v1_one_epoch(make_net(), ds1, 1, 0.0f, 0.0f, root / "init", w_init);
    const bool ok_after =
        run_v1_one_epoch(make_net(), ds1, 1, 0.05f, 0.0f, root / "step_noclip", w_after);
    DEBUG_ASSERT_TRUE(ok_init && ok_after);
    if (!ok_init || !ok_after) {
        finish();
        return;
    }
    const auto v1_init = v1_flat_params(w_init);
    const auto v1_after = v1_flat_params(w_after);
    const param_parity init_cmp = compare_flat(v3_init, v1_init);
    const param_parity nb1_cmp = compare_flat(v3_after, v1_after);
    std::cout << "[trainer][F5] v1 算子 " << w_init.types.size() << " 个（";
    for (std::size_t i = 0; i < w_init.types.size(); ++i) {
        std::cout << w_init.types[i] << (i + 1 == w_init.types.size() ? "" : ",");
    }
    std::cout << "）v3 参数 " << v3_init.size() << " v1 参数 " << v1_init.size() << std::endl;
    // 硬门：初始化权重必须逐位相同（同权重同输入是任何后续比较的前提）
    DEBUG_EXPECT_TRUE(init_cmp.diff == 0 && init_cmp.size_mismatch == 0);
    DEBUG_EXPECT_TRUE(nb1_cmp.elements == init_cmp.elements);
    const param_parity step_cmp = compare_flat(v3_init, v3_after);
    std::cout << "[trainer][F5] nb=1 关裁剪: 初始化对拍 params=" << init_cmp.params_a << "/"
              << init_cmp.params_b << " elems=" << init_cmp.elements
              << " diff=" << init_cmp.diff << " max_abs=" << init_cmp.max_abs
              << " | 一步后对拍 elems=" << nb1_cmp.elements << " diff=" << nb1_cmp.diff
              << " max_abs=" << nb1_cmp.max_abs << " 位级相同="
              << ((nb1_cmp.diff == 0 && nb1_cmp.size_mismatch == 0) ? 1 : 0)
              << " v3 本步位移 max_abs=" << step_cmp.max_abs
              << " v3_train_loss=" << (fit1.value().empty() ? -1.0f : fit1.value().front().train_loss)
              << std::endl;
    print_param_diffs("nb=1 关裁剪", v3_after, v1_after, w_after);

    // ── ② nb=1 + 开裁剪（max_grad_norm=10，与缺省训练配置同档）：只登记读数 ──
    v3train::Trainer tr1c(make_net(), ds1, make_opts(1, 1));
    DEBUG_ASSERT_TRUE(tr1c.valid());
    v1_weights w_nb1_clip;
    bool ok_nb1_clip = tr1c.valid() &&
                       tr1c.fit().ok() &&
                       run_v1_one_epoch(make_net(), ds1, 1, 0.05f, 10.0f, root / "step_clip",
                                        w_nb1_clip);
    DEBUG_ASSERT_TRUE(ok_nb1_clip);
    if (ok_nb1_clip) {
        const param_parity clip_cmp =
            compare_flat(trainer_flat_params(tr1c), v1_flat_params(w_nb1_clip));
        const param_parity clip_step = compare_flat(v3_init, trainer_flat_params(tr1c));
        std::cout << "[trainer][F5] nb=1 开裁剪（只登记，不设位级门）: elems="
                  << clip_cmp.elements << " diff=" << clip_cmp.diff
                  << " max_abs=" << clip_cmp.max_abs
                  << " v3 本步位移 max_abs=" << clip_step.max_abs
                  << "（位移被裁剪压小 ⇒ 1~2 ULP 的差异在参数 ULP 以下，diff=0 不具区分力）"
                  << std::endl;
    }

    // ── ③ nb=4 + 关裁剪：梯度口径不同（v3 求和 / v1 批均值），把 v1 的 lr 乘 nb 对齐意图，
    //    再登记 max_abs（不设位级门：批维归约分组不同）──
    stub_dataset ds4(4, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto opts4 = make_opts(1, 4);
    opts4.train.max_grad_norm = 0.0f;
    v3train::Trainer tr4(make_net(), ds4, opts4);
    DEBUG_ASSERT_TRUE(tr4.valid());
    if (!tr4.valid()) {
        finish();
        return;
    }
    auto fit4 = tr4.fit();
    DEBUG_ASSERT_TRUE(fit4.ok());
    if (!fit4.ok()) {
        finish();
        return;
    }
    const auto v3_nb4 = trainer_flat_params(tr4);
    v1_weights w_nb4;
    // v1 侧等效 lr = 0.05 * nb：v1 更新 = (0.05*nb)·(1/nb)Σg = 0.05·Σg，与 v3 同意图
    const float v1_nb4_lr = 0.05f * static_cast<float>(4);
    const bool ok_nb4 =
        run_v1_one_epoch(make_net(), ds4, 4, v1_nb4_lr, 0.0f, root / "nb4", w_nb4);
    DEBUG_ASSERT_TRUE(ok_nb4);
    if (!ok_nb4) {
        finish();
        return;
    }
    const param_parity nb4_cmp = compare_flat(v3_nb4, v1_flat_params(w_nb4));
    std::cout << "[trainer][F5] nb=4 关裁剪（只登记，不设位级门）: v1 等效 lr=" << v1_nb4_lr
              << " elems=" << nb4_cmp.elements
              << " diff=" << nb4_cmp.diff << " max_abs=" << nb4_cmp.max_abs
              << " 位级相同=" << ((nb4_cmp.diff == 0 && nb4_cmp.size_mismatch == 0) ? 1 : 0)
              << "（v3 逐样本求和、v1 批均值 × nb 等效 lr；批维归约分组不同）"
              << " v3_train_loss=" << (fit4.value().empty() ? -1.0f : fit4.value().front().train_loss)
              << std::endl;
    finish();
}

// ── ⑨ A2 修复轮根因锁定：Trainer 装配后首次 GPU 前向必须使用初始化后的权重 ──────
// 背景：Trainer::init 第 8 步 set_device(RHI) 会把构造缺省权重上传并绑定版本；第 9 步
// init_params 只写 value() 不推进版本。若初始化后不 touch，GPU 参数缓存一直停留在
// 初始化前权重，表现为 GPU 前向全零、反向 NaN。本用例锁行为：同配置、同 seed 的两个
// Trainer（仅计算设备不同 ⇒ 权重初始化逐位相同，各自持有独立计划/算子实例），
// CPU 训练器与 RHI 训练器各自做「装配后首次前向」，两者 det 输出按既有 parity 容差
// （无 NaN、max_rel <= 5e-2）对拍。DX12 不可用时不做静默跳过：降级为白盒断言
// 「构造完成后参数版本已推进」（init_params 后 touch 的契约），避免无设备环境假绿。
DEBUG_TEST_F(trainer_fixture, first_forward_uses_initialized_weights_on_rhi) {
    ::rhi::force_register_all();
    auto& ctx = ::AI::neural_network::compute::compute_context::instance();
    if (!ctx.available() &&
        !ctx.initialize(::rhi::backend_type::directx12)) {
        std::cout << "[trainer][A2-lock] DX12 不可用（initialize(directx12) 失败: "
                  << ctx.last_error() << "）→ 降级为 CPU 白盒版本断言" << std::endl;
    } else if (!ctx.available() ||
               ctx.backend() != ::rhi::backend_type::directx12) {
        std::cout << "[trainer][A2-lock] DX12 不可用（后端不是 directx12: "
                  << ::AI::neural_network::compute::backend_label(ctx.backend())
                  << "）→ 降级为 CPU 白盒版本断言" << std::endl;
    }
    if (!ctx.available() || ctx.backend() != ::rhi::backend_type::directx12) {
        stub_dataset wb_ds(4, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
        v3train::Trainer wb_tr(make_net(), wb_ds, make_opts(1, 2));
        DEBUG_ASSERT_TRUE(wb_tr.valid());
        if (!wb_tr.valid()) return;
        const auto& wb_params = wb_tr.session()->parameters();
        std::size_t wb_locked = 0;
        for (Parameter* p : wb_params) {
            if (p != nullptr && p->version() > 0) ++wb_locked;
        }
        std::cout << "[trainer][A2-lock] 白盒版本断言: params=" << wb_params.size()
                  << " version_gt_0=" << wb_locked << std::endl;
        DEBUG_EXPECT_TRUE(!wb_params.empty());
        DEBUG_EXPECT_TRUE(wb_locked == wb_params.size());
        return;
    }
    stub_dataset ds(4, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
    auto cpu_opts = make_opts(1, 2);
    // 两侧同 seed / 同 batch / 同 net：仅 device 不同
    auto rhi_opts = cpu_opts;
    rhi_opts.train.device = ::AI::neural_network::compute::compute_device::RHI;

    auto sample = ds.get(0);
    DEBUG_ASSERT_TRUE(sample.ok());
    if (!sample.ok()) return;
    Tensor x = sample.value().input;
    if (x.ndim() == 3) x = x.unsqueeze(0);

    // CPU 参考训练器：装配后首次前向
    v3train::Trainer cpu_tr(make_net(), ds, cpu_opts);
    DEBUG_ASSERT_TRUE(cpu_tr.valid());
    if (!cpu_tr.valid()) return;
    v3train::Trainer& cpu_mut = cpu_tr;
    auto ref = const_cast<v3run::TrainSession&>(*cpu_mut.session()).forward({x});
    DEBUG_ASSERT_TRUE(ref.ok());
    if (!ref.ok()) return;

    // RHI 训练器：装配后首次前向（此前未跑过任何前向；若初始权重未 touch，
    // 这里用的仍是 GPU 参数缓存里初始化前的旧权重，输出必然与 CPU 参考不一致）
    v3train::Trainer rhi_tr(make_net(), ds, rhi_opts);
    DEBUG_ASSERT_TRUE(rhi_tr.valid());
    if (!rhi_tr.valid()) {
        std::cout << "[trainer][A2-lock] RHI 装配失败: " << rhi_tr.error() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(rhi_tr.gpu_stats().device_ready);
    v3train::Trainer& rhi_mut = rhi_tr;
    auto got = const_cast<v3run::TrainSession&>(*rhi_mut.session()).forward({x});
    DEBUG_ASSERT_TRUE(got.ok());
    if (!got.ok()) {
        std::cout << "[trainer][A2-lock] 首次 GPU 前向失败: " << got.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(got.value().size() == ref.value().size());
    for (std::size_t i = 0; i < std::min(got.value().size(), ref.value().size()); ++i) {
        const Tensor& a = got.value()[i];
        const Tensor& b = ref.value()[i];
        DEBUG_EXPECT_TRUE(a.shape() == b.shape());
        if (a.shape() != b.shape()) continue;
        std::size_t nan_c = 0;
        double max_abs = 0.0, max_rel = 0.0;
        for (std::size_t k = 0; k < std::min(a.size(), b.size()); ++k) {
            const double av = static_cast<double>(a.data()[k]);
            const double bv = static_cast<double>(b.data()[k]);
            if (!std::isfinite(av)) ++nan_c;
            const double d = std::fabs(av - bv);
            max_abs = std::max(max_abs, d);
            max_rel = std::max(max_rel, d / std::max(std::fabs(bv), 1e-6));
        }
        std::cout << "[trainer][A2-lock] 首次 GPU 前向 vs CPU: elems=" << a.size()
                  << " max_abs=" << max_abs << " max_rel=" << max_rel
                  << " nan=" << nan_c << std::endl;
        DEBUG_EXPECT_TRUE(nan_c == 0);
        DEBUG_EXPECT_TRUE(max_rel <= 5e-2);
    }
}

// ── ⑧ 真实 det 数据集：真实 jpg + 真实标注跑多 epoch ────────────────────────
DEBUG_TEST_F(trainer_fixture, real_dataset_train_epochs) {
    namespace fs = std::filesystem;
    if (!fs::exists(test_assets::fs_path_utf8(real_annotations())) ||
        !fs::exists(test_assets::fs_path_utf8(real_images_dir()))) {
        std::cout << "[trainer] 真实数据集资产缺失，本用例不执行断言（main 记 Skipped）"
                  << std::endl;
        return;
    }
    auto dsr = v1data::DetectDataset::load_coco(test_assets::fs_path_utf8(real_annotations()),
                                               test_assets::fs_path_utf8(real_images_dir()),
                                               /*split_filter=*/"", kImg, /*cache_size=*/8);
    DEBUG_ASSERT_TRUE(dsr.ok());
    if (!dsr.ok()) {
        std::cout << "[trainer] 数据集加载失败: " << dsr.message() << std::endl;
        return;
    }
    auto ds = std::move(dsr).value();
    std::cout << "[trainer] 真实数据集: size=" << ds.size()
              << " class_names=" << ds.class_names().size()
              << " images_dir=" << ds.images_dir().string() << std::endl;
    DEBUG_EXPECT_TRUE(ds.size() > 0);
    DEBUG_EXPECT_TRUE(ds.class_names().size() == 2);

    // 真实图取证：训练划分前 8 个样本里，输入不得等于占位噪声公式
    const auto train_idx = ds.indices_by_split("train");
    DEBUG_ASSERT_TRUE(!train_idx.empty());
    if (train_idx.empty()) return;
    std::size_t real_count = 0;
    std::size_t probed = 0;
    for (std::size_t k = 0; k < train_idx.size() && probed < 8; ++k, ++probed) {
        auto s = ds.get(train_idx[k]);
        if (!s.ok()) continue;
        if (!is_placeholder(s.value().input, train_idx[k], kImg)) ++real_count;
    }
    DEBUG_EXPECT_TRUE(probed > 0);
    DEBUG_EXPECT_TRUE(real_count >= 7);
    std::cout << "[trainer] 真实图取证: 探针 " << probed << " 个样本，非占位噪声 " << real_count
              << " 个" << std::endl;

    // nc=auto（顺势钉住 auto 分支走真实数据集类别名解析）
    auto opts = make_opts(3, 2, /*with_val=*/true);
    opts.max_train_samples = 32;
    opts.max_val_samples = 8;
    opts.train.lr_scheduler_type = "cosine";
    opts.train.final_lr = 0.001f;
    v3train::Trainer tr(make_net("auto"), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer] 真实数据构造失败: " << tr.error() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(tr.num_classes() == 2);
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) {
        std::cout << "[trainer] 真实数据训练失败: " << fit.message() << std::endl;
        return;
    }
    const auto& hist = fit.value();
    DEBUG_EXPECT_TRUE(hist.size() == 3);
    if (hist.empty()) return;
    const std::vector<float> all = flatten_batches(hist);
    DEBUG_ASSERT_TRUE(!all.empty());
    if (all.empty()) return;
    const float first_batch = all.front();
    const float last_batch = all.back();
    std::cout << "[trainer] 真实数据 3 epoch（每轮 " << hist.front().train_samples
              << " 样本 / " << hist.front().batches << " 批）:" << std::endl;
    for (const auto& st : hist) {
        std::cout << "[trainer]   epoch " << st.epoch << ": train_loss=" << st.train_loss
                  << " val_loss=" << (st.has_val ? st.val_loss : -1.0f)
                  << " val_samples=" << st.val_samples << " lr=" << st.lr
                  << " 耗时=" << st.seconds << "s" << std::endl;
    }
    std::cout << "[trainer] 真实数据 loss 取证: 第 1 批=" << first_batch << " 末批=" << last_batch
              << " 首 epoch 均值=" << hist.front().train_loss
              << " 末 epoch 均值=" << hist.back().train_loss
              << " 批 loss 序列长度=" << all.size() << std::endl;
    // loss 总体下降（末 epoch 均值 < 首 epoch 均值；单批不要求单调）
    DEBUG_EXPECT_TRUE(hist.back().train_loss < hist.front().train_loss);
    DEBUG_EXPECT_TRUE(hist.front().has_val);
    // 每 epoch 都有真实 val 读数
    DEBUG_EXPECT_TRUE(hist.front().val_samples == 8);
}

// ── T5：val_interval 与 val_loss 可见性 ─────────────────────────────────────
// 7 epoch / interval=3 ⇒ 仅 1-based 第 3、6 轮（epoch 2、5）走验证并给出有限 val_loss；
// 其余轮 has_val=false 且 val_loss 保持缺省 0；val_available 始终为真（具备验证数据）。
DEBUG_TEST_F(trainer_fixture, val_interval_gates_val_epochs) {
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/true);
    auto opts = make_opts(7, 4, /*with_val=*/true);
    opts.train.val_interval = 3;
    v3train::Trainer tr(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[trainer][T5] 构造失败: " << tr.error() << std::endl;
        return;
    }
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) {
        std::cout << "[trainer][T5] fit 失败: " << fit.message() << std::endl;
        return;
    }
    const auto& hist = fit.value();
    DEBUG_EXPECT_TRUE(hist.size() == 7);
    if (hist.size() != 7) return;
    for (std::size_t i = 0; i < hist.size(); ++i) {
        const bool due = ((i + 1) % 3) == 0;
        DEBUG_EXPECT_TRUE(hist[i].has_val == due);
        DEBUG_EXPECT_TRUE(hist[i].val_available);
        if (due) {
            DEBUG_EXPECT_TRUE(std::isfinite(hist[i].val_loss));
            DEBUG_EXPECT_TRUE(hist[i].val_samples == 2);
        } else {
            DEBUG_EXPECT_TRUE(hist[i].val_loss == 0.0f);
            DEBUG_EXPECT_TRUE(hist[i].val_samples == 0);
        }
        std::cout << "[trainer][T5] epoch " << hist[i].epoch
                  << " has_val=" << (hist[i].has_val ? 1 : 0)
                  << " val_available=" << (hist[i].val_available ? 1 : 0)
                  << " val_loss=" << (hist[i].has_val ? hist[i].val_loss : -1.0f)
                  << " val_samples=" << hist[i].val_samples << std::endl;
    }
}

// val_interval=0 关闭验证（即使 evaluate_val=true 且有 val 划分）：无 val、val_available=false。
DEBUG_TEST_F(trainer_fixture, val_interval_zero_disables_val) {
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/true);
    auto opts = make_opts(2, 4, /*with_val=*/true);
    opts.train.val_interval = 0;
    v3train::Trainer tr(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) return;
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) return;
    const auto& hist = fit.value();
    DEBUG_EXPECT_TRUE(hist.size() == 2);
    for (const auto& st : hist) {
        DEBUG_EXPECT_TRUE(!st.has_val);
        DEBUG_EXPECT_TRUE(!st.val_available);
        DEBUG_EXPECT_TRUE(st.val_samples == 0);
    }
    std::cout << "[trainer][T5] val_interval=0: has_val=0, has_any_val="
              << (hist.size() > 0 && hist.front().has_val ? 1 : 0) << std::endl;
}

// 库侧缺省 val_interval=1 保留既有每 epoch 验证行为（make_train_cfg 不显式设置）。
DEBUG_TEST_F(trainer_fixture, val_interval_default_is_one) {
    v3train::TrainOptions cfg;
    DEBUG_EXPECT_TRUE(cfg.val_interval == 1);
    stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/true);
    auto opts = make_opts(2, 4, /*with_val=*/true);
    v3train::Trainer tr(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) return;
    auto fit = tr.fit();
    DEBUG_ASSERT_TRUE(fit.ok());
    if (!fit.ok()) return;
    for (const auto& st : fit.value()) {
        DEBUG_EXPECT_TRUE(st.has_val);
        DEBUG_EXPECT_TRUE(std::isfinite(st.val_loss));
        DEBUG_EXPECT_TRUE(st.val_samples == 2);
    }
}

// ── T5：YOLOv8 风格输出辅助函数（解析/格式化）与训练输出门控 ────────────────
DEBUG_TEST_F(trainer_fixture, trainlog_parse_and_format) {
    // v1 Yolov8Loss::format_loss_batch() 的实际文本形态（std::to_string 6 位小数）
    const auto ok = v3train::trainlog::parse_loss_window(
        "loss 47.274700 (box=7.500000 cls=0.250000 dfl=1.500000 pos=0.000000 "
        "negHi=0.000000 negMax=0.000000)");
    DEBUG_EXPECT_TRUE(ok.parsed);
    DEBUG_EXPECT_TRUE(ok.box == 7.5f);
    DEBUG_EXPECT_TRUE(ok.cls == 0.25f);
    DEBUG_EXPECT_TRUE(ok.dfl == 1.5f);
    // 缺值/缺键 ⇒ parsed=false（调用方退化显示 ?），不崩不伪造
    const auto bad = v3train::trainlog::parse_loss_window("loss 1.0 (box= cls=0.2 dfl=0.3)");
    DEBUG_EXPECT_TRUE(!bad.parsed);
    const auto bad2 = v3train::trainlog::parse_loss_window("loss 1.0 (cls=0.2 dfl=0.3)");
    DEBUG_EXPECT_TRUE(!bad2.parsed);
    const auto empty = v3train::trainlog::parse_loss_window("");
    DEBUG_EXPECT_TRUE(!empty.parsed);

    DEBUG_EXPECT_TRUE(v3train::trainlog::progress_bar(32, 57) == "#####-----");
    DEBUG_EXPECT_TRUE(v3train::trainlog::progress_bar(57, 57) == "##########");
    DEBUG_EXPECT_TRUE(v3train::trainlog::progress_bar(0, 0) == "----------");
    DEBUG_EXPECT_TRUE(v3train::trainlog::format_duration(65.0) == "01:05");
    DEBUG_EXPECT_TRUE(v3train::trainlog::format_duration(-3.0) == "00:00");

    v3train::trainlog::BatchLine line;
    line.epoch = 15;
    line.epochs = 100;
    line.gpu_mem = "13.7G";
    line.has_loss = true;
    line.box = 1.054f;
    line.cls = 0.965f;
    line.dfl = 1.025f;
    line.instances = 221;
    line.img_size = 640;
    line.done = 32;
    line.total = 57;
    line.elapsed_seconds = 10.96;
    const std::string text = v3train::trainlog::format_batch_line(line);
    DEBUG_EXPECT_TRUE(text.find("[trainer] 15/100  13.7G  1.054  0.965  1.025  221  640: ") == 0);
    DEBUG_EXPECT_TRUE(text.find("56%|#####-----| 32/57 [") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("0.34s/it]") != std::string::npos);
    line.has_loss = false;
    const std::string degraded = v3train::trainlog::format_batch_line(line);
    DEBUG_EXPECT_TRUE(degraded.find("?  ?  ?") != std::string::npos);
    const std::string header = v3train::trainlog::format_epoch_header();
    DEBUG_EXPECT_TRUE(header.find("Epoch") != std::string::npos);
    DEBUG_EXPECT_TRUE(header.find("GPU_mem") != std::string::npos);
    DEBUG_EXPECT_TRUE(header.find("box_loss") != std::string::npos);
    std::cout << "[trainer][T5] header=" << header << std::endl;
    std::cout << "[trainer][T5] batch line=" << text << std::endl;
}

// 训练输出门控：log=true/log_every=1 时每 epoch 一行头 + 每批一行（含进度/速率/实例数）；
// log_every=0 时不得产生批行（也不产头行）。捕获 MES::print 输出（不依赖控制台颜色）。
DEBUG_TEST_F(trainer_fixture, trainlog_batch_lines_gated_by_log_every) {
    auto run_and_capture = [](int log_every) {
        stub_dataset ds(12, kImg, kNc, {"crop", "weed"}, /*with_split=*/false);
        auto opts = make_opts(1, 4, /*with_val=*/false);
        opts.train.log = true;
        opts.train.log_every = log_every;
        std::vector<std::string> lines;
        {
            struct guard {
                std::vector<std::string>* out;
                std::function<void(MES::print_type, const std::string&)> prev;
                guard(std::vector<std::string>* o) : out(o), prev(MES::get_output_callback()) {
                    MES::set_output_callback([o](MES::print_type, const std::string& s) {
                        o->push_back(s);
                    });
                }
                ~guard() { MES::set_output_callback(prev); }
            } g(&lines);
            v3train::Trainer tr(make_net(), ds, opts);
            if (!tr.valid()) return lines;
            auto fit = tr.fit();
            if (!fit.ok()) {
                std::cout << "[trainer][T5] fit 失败: " << fit.message() << std::endl;
            }
        }
        return lines;
    };

    const auto with_lines = run_and_capture(1);
    int headers = 0;
    int batch_lines = 0;
    bool instances_seen = false;
    for (const auto& s : with_lines) {
        if (s.find("[trainer]") == std::string::npos) continue;
        if (s.find("GPU_mem") != std::string::npos) ++headers;
        if (s.find("s/it]") != std::string::npos) {
            ++batch_lines;
            if (s.find("  4  64: ") != std::string::npos) instances_seen = true;
            std::cout << "[trainer][T5] batch-line: " << s << std::endl;
        }
    }
    // 12 样本 / batch 4 = 3 批，每批 4 个 GT 框，画布 64
    DEBUG_EXPECT_TRUE(headers == 1);
    DEBUG_EXPECT_TRUE(batch_lines == 3);
    DEBUG_EXPECT_TRUE(instances_seen);

    const auto no_lines = run_and_capture(0);
    int no_headers = 0;
    int no_batch_lines = 0;
    for (const auto& s : no_lines) {
        if (s.find("GPU_mem") != std::string::npos) ++no_headers;
        if (s.find("s/it]") != std::string::npos) ++no_batch_lines;
    }
    DEBUG_EXPECT_TRUE(no_headers == 0);
    DEBUG_EXPECT_TRUE(no_batch_lines == 0);
    std::cout << "[trainer][T5] log_every=1 headers=" << headers << " batch_lines=" << batch_lines
              << " | log_every=0 headers=" << no_headers
              << " batch_lines=" << no_batch_lines << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets({real_annotations(), real_images_dir()}, /*verbose=*/false));
}
