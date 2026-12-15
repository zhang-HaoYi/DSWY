// t17_lr_sweep.cpp - 方案 1（sample 分母单段）的学习率标定探针（不进 ctest）
//
// 为什么需要它：损失桥改用 denom_scope=sample 后，dPred 不再乘 1/nb，一个批的参数
// 梯度是各样本之和而不是批均值 ⇒ 同一 lr 的等效步长放大约 nb 倍。原 batch 口径下
// 可用的 lr 会发散或走坏，必须重新标定，并把可收敛值写进默认（trainer.h 的
// kSampleScopeLr / sample_scope_train_config()）。
//
// 口径：真实 det 数据集（2 类 crop/weed + 真实 jpg），DetectDataset::load_coco 把
// images_dir 指到真实图目录；每个 (lr, batch) 臂跑 3 epoch、96 个训练样本、无 val、
// 无 lr 调度、SGD（momentum=0, weight_decay=0, max_grad_norm=10 与缺省同档），
// 打印逐 epoch 样本均值损失与该 epoch 的首/末批损失，并做有限性检查。
// 判定「可收敛」= 末 epoch 均值 < 首 epoch 均值 且 全程无 NaN/Inf。
//
// 构建与运行（目标 EXCLUDE_FROM_ALL，不进默认构建）：
//   cmake --build build --config Release --target t17_lr_sweep
//   build\tests\Release\neural_network\t17_lr_sweep.exe [annotations.json] [images_dir]

#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/train/trainer.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;
namespace v1data = AI::neural_network::data;
namespace v3train = AI::neural_network::v3::train;
namespace v3run = AI::neural_network::v3::run;

namespace {

constexpr int kNc = 2;      // 真实数据集类别数（crop/weed）
constexpr int kRegMax = 16;
constexpr int kImg = 64;
constexpr int kTrainSamples = 96;   // 每个臂的取样上限（0 = 全量训练划分）
int g_epochs = 3;                   // argv[3] 可覆盖（默认 3，与质量门同档）

std::string locate_rel(const std::string& rel) {
    namespace fs = std::filesystem;
    std::vector<fs::path> cands;
    cands.emplace_back(rel);
    for (int up = 1; up <= 6; ++up) {
        fs::path p;
        for (int i = 0; i < up; ++i) p /= "..";
        p /= rel;
        cands.push_back(p);
    }
    for (const auto& c : cands) {
        std::error_code ec;
        if (fs::exists(c, ec) && !ec) return c.string();
    }
    return std::string();
}

// 与 test_v3_trainer.cpp 的 make_net 同一几何（conv2d 下采样 + detect_head）
NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t17_lr_sweep";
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
    net.operators.push_back(conv("stem", 3, 8, 2));   // 64 -> 32
    net.operators.push_back(conv("p3", 8, 8, 2));     // 32 -> 16
    net.operators.push_back(conv("p4", 8, 8, 2));     // 16 -> 8
    net.operators.push_back(conv("p5", 8, 8, 2));     // 8  -> 4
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

v3train::TrainOptions base_cfg(float lr, std::size_t batch) {
    v3train::TrainOptions cfg;
    cfg.epochs = g_epochs;
    cfg.batch_size = batch;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.seed = 11;
    cfg.optimizer = "sgd";
    cfg.lr = lr;
    cfg.momentum = 0.0;
    cfg.weight_decay = 0.0;
    cfg.max_grad_norm = 10.0;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0;
    cfg.final_lr = 0.0001;
    cfg.device = AI::neural_network::compute::compute_device::CPU;
    return cfg;
}

struct arm_reading {
    float lr = 0.0f;
    std::size_t batch = 0;
    std::vector<float> epoch_mean;
    std::vector<float> epoch_first_batch;
    std::vector<float> epoch_last_batch;
    bool finite = true;
    bool converged = false;
    std::string error;
};

arm_reading run_arm(v1data::DetectDataset& ds, float lr, std::size_t batch) {
    arm_reading r;
    r.lr = lr;
    r.batch = batch;
    v3train::TrainerOptions opts;
    opts.train = base_cfg(lr, batch);
    opts.img_size = kImg;
    opts.shuffle = true;
    opts.max_train_samples = static_cast<std::size_t>(kTrainSamples);
    opts.max_val_samples = 0;
    opts.train.evaluate_val = false;
    opts.train.log = false;
    v3train::Trainer tr(make_net(), ds, opts);
    if (!tr.valid()) {
        r.error = tr.error();
        return r;
    }
    auto fit = tr.fit();
    if (!fit.ok()) {
        r.error = fit.message();
        return r;
    }
    for (const auto& st : fit.value()) {
        r.epoch_mean.push_back(st.train_loss);
        if (st.batch_losses.empty()) {
            r.epoch_first_batch.push_back(st.train_loss);
            r.epoch_last_batch.push_back(st.train_loss);
        } else {
            r.epoch_first_batch.push_back(st.batch_losses.front());
            r.epoch_last_batch.push_back(st.batch_losses.back());
        }
        if (!std::isfinite(st.train_loss)) r.finite = false;
        for (float v : st.batch_losses) {
            if (!std::isfinite(v)) r.finite = false;
        }
    }
    // 参数有限性也检查：lr 过大时损失可能短暂有限但权重已爆
    for (const auto& kv : tr.parameter_snapshot()) {
        for (float v : kv.second) {
            if (!std::isfinite(v)) {
                r.finite = false;
                break;
            }
        }
    }
    r.converged = r.finite && r.epoch_mean.size() >= 2 &&
                  r.epoch_mean.back() < r.epoch_mean.front();
    return r;
}

}  // namespace

int main(int argc, char** argv) {
    ensure_built_in_registered();
    std::string ann = (argc > 1) ? argv[1]
                                 : locate_rel(
                                       "examples/model/res/datasets/"
                                       "weeds-and-crop-detection-v20v1iyolov8/annotations/"
                                       "instances.json");
    std::string img = (argc > 2) ? argv[2]
                                 : locate_rel(
                                       "examples/model/res/datasets/"
                                       "weeds-and-crop-detection-v20v1iyolov8/images");
    if (argc > 3) {
        const int e = std::atoi(argv[3]);
        if (e > 0) g_epochs = e;
    }
    if (ann.empty() || img.empty()) {
        std::cout << "[lr-sweep] 找不到数据集资产（annotations='" << ann << "' images='"
                  << img << "'），请在仓库根或 build 目录下运行，或用两个参数显式指定"
                  << std::endl;
        return 2;
    }
    std::cout << "[lr-sweep] annotations=" << ann << std::endl;
    std::cout << "[lr-sweep] images_dir=" << img << std::endl;
    auto dsr = v1data::DetectDataset::load_coco(ann, img, /*split_filter=*/"", kImg,
                                                /*cache_size=*/16);
    if (!dsr.ok()) {
        std::cout << "[lr-sweep] 数据集加载失败: " << dsr.message() << std::endl;
        return 2;
    }
    auto ds = std::move(dsr).value();
    const auto train_idx = ds.indices_by_split("train");
    std::cout << "[lr-sweep] 数据集 size=" << ds.size() << " class_names="
              << ds.class_names().size() << " train 划分=" << train_idx.size()
              << " 每臂取样上限=" << kTrainSamples << " epochs=" << g_epochs
              << " 建议默认 kSampleScopeLr=" << v3train::kSampleScopeLr << std::endl;

    const std::vector<float> lrs = {0.2f, 0.1f, 0.05f, 0.02f, 0.01f, 0.005f};
    const std::vector<std::size_t> batches = {1, 4, 16};
    std::vector<arm_reading> all;
    for (std::size_t batch : batches) {
        for (float lr : lrs) {
            arm_reading r = run_arm(ds, lr, batch);
            all.push_back(r);
            if (!r.error.empty()) {
                std::cout << "[lr-sweep] lr=" << lr << " batch=" << batch
                          << " 运行失败: " << r.error << std::endl;
                continue;
            }
            std::cout << "[lr-sweep] lr=" << std::setw(8) << lr << " batch=" << batch
                      << " loss:";
            for (std::size_t i = 0; i < r.epoch_mean.size(); ++i) {
                std::cout << " e" << i << "=" << r.epoch_mean[i];
            }
            std::cout << " | 首批=" << (r.epoch_first_batch.empty() ? -1.0f
                                                                    : r.epoch_first_batch.front())
                      << " 末批=" << (r.epoch_last_batch.empty() ? -1.0f
                                                                 : r.epoch_last_batch.back())
                      << " finite=" << (r.finite ? 1 : 0)
                      << " 收敛=" << (r.converged ? 1 : 0) << std::endl;
        }
    }

    // 汇总表：lr × batch 两条臂的首末 epoch 均值
    std::cout << std::endl;
    std::cout << "[lr-sweep] 汇总（首 epoch 均值 -> 末 epoch 均值，收敛判据 = 末 < 首 且 finite）"
              << std::endl;
    for (float lr : lrs) {
        std::cout << "[lr-sweep] lr=" << std::setw(8) << lr;
        for (std::size_t batch : batches) {
            const arm_reading* hit = nullptr;
            for (const auto& r : all) {
                if (r.lr == lr && r.batch == batch) hit = &r;
            }
            std::cout << " | batch=" << batch << ": ";
            if (hit == nullptr || !hit->error.empty()) {
                std::cout << "FAIL(" << (hit == nullptr ? "missing" : hit->error) << ")";
                continue;
            }
            if (hit->epoch_mean.empty()) {
                std::cout << "no-epochs";
                continue;
            }
            std::cout << hit->epoch_mean.front() << " -> " << hit->epoch_mean.back()
                      << (hit->converged ? " [收敛]" : " [未收敛]");
        }
        std::cout << std::endl;
    }
    return 0;
}



