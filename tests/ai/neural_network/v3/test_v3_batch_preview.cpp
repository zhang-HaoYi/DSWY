// test_v3_batch_preview.cpp - T4 批次预览（v3 训练循环接入 v1 批图像预览）验收用例
//
// 覆盖（与 T4 质量门逐条对应）：
//   ① gate_off_never_fires：开关关态（visualize=false）恒不触发且不推进游标 ——
//      关态零开销（无拷贝、无绘制、无窗口调用）的可测载体
//   ② gate_every_zero_is_off：visualize_every<=0 同样是关闭态
//   ③ gate_every_three_modulo：visualize_every=3 每 3 批取模触发一次（第 0/3/6 批）
//   ④ gate_every_one_each_batch：visualize_every=1 每批触发（v1 缺省逐批语义）
//   ⑤ trainer_default_off_zero_fire：整训关态（缺省配置跑完 fit）触发计数恒 0
//   ⑥ trainer_every_three_fires：开态降频在真实训练循环内的计数 == ceil(总批数/3)，
//      并对照 visualize_every=1 的逐批计数 == 总批数
//   ⑦ escape_path_preview_fires：MYLIB_V3_TRAIN_BATCH=0 逐样本逃生路径同样出图
//      （触发计数与批化路径同口径）
//   ⑧ trainer_destroy_closes_window（T4 修复轮）：训练器析构确定性销毁「训练样本」
//      窗口（退出段 0xC0000409 的修复行为钉住：窗口不得带进进程退出段）
//
// 触发计数语义：触发即计数，窗口绘制失败不回滚（preview_fire_count 只反映触发）。
// 预览数据取自 CPU 侧批数据，路径零 GPU readback（grep 断言在质量门侧完成）。

#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/force_register_all.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#endif

using namespace AI::neural_network;

namespace v1data = ::AI::neural_network::data;
namespace v3train = ::AI::neural_network::v3::train;

namespace {

// ─── 小网几何：画布 64，三尺度 stride 4/8/16（与 test_v3_trainer 同款可训小网）──
constexpr int kNc = 2;
constexpr int kRegMax = 16;
constexpr int kImg = 64;

NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t4_batch_preview_synth";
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

// 合成数据集（与 test_v3_trainer 的 stub 同法：确定性伪图像 + 固定单框标注）
class stub_dataset final : public v1data::Dataset {
public:
    stub_dataset(std::size_t n, int img, int nc, std::vector<std::string> names)
        : n_(n), img_(img), nc_(nc), names_(std::move(names)) {}

    std::size_t size() const override { return n_; }

    mylib::result<v1data::Sample> get(std::size_t index) const override {
        if (index >= n_) {
            return mylib::result<v1data::Sample>::failure(
                mylib::error_code::invalid_argument, "stub_dataset: 下标越界");
        }
        const std::size_t plane = static_cast<std::size_t>(img_) * static_cast<std::size_t>(img_);
        core::aligned_vector<float> px(3 * plane, 0.0f);
        for (std::size_t i = 0; i < px.size(); ++i) {
            px[i] = static_cast<float>((index * 29 + i * 7) % 97) / 96.0f;
        }
        v1data::Sample s;
        s.input = Tensor({3, static_cast<std::size_t>(img_), static_cast<std::size_t>(img_)},
                         px);
        core::aligned_vector<float> tgt = {0.0f, 0.25f, 0.25f, 0.75f, 0.75f};
        s.target = Tensor({1, 5}, tgt);
        return mylib::result<v1data::Sample>::success(std::move(s));
    }

    std::vector<std::size_t> indices_by_split(const std::string&) const override { return {}; }

    const std::vector<std::string>& class_names() const override { return names_; }

private:
    std::size_t n_ = 0;
    int img_ = 0;
    int nc_ = 0;
    std::vector<std::string> names_;
};

// 训练配置：无验证、无日志、无检查点，只留批次预览开关做观察面
v3train::TrainerOptions make_opts(int epochs, std::size_t batch) {
    v3train::TrainerOptions opts;
    opts.train.epochs = epochs;
    opts.train.batch_size = batch;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.log = false;
    opts.train.evaluate_val = false;
    opts.val_split = std::string();
    opts.train.seed = 11;
    opts.train.optimizer = "sgd";
    opts.train.lr = 0.05;
    opts.train.momentum = 0.0;
    opts.train.weight_decay = 0.0;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.device = ::AI::neural_network::compute::compute_device::CPU;
    opts.img_size = kImg;
    opts.shuffle = true;
    return opts;
}

// MYLIB_V3_TRAIN_BATCH 逃生开关的可移植设置（置 "" 等价于未设 = 批化缺省）
void set_batch_env(const char* value) {
#ifdef _WIN32
    _putenv_s("MYLIB_V3_TRAIN_BATCH", value);
#else
    if (value == nullptr || value[0] == '\0') {
        unsetenv("MYLIB_V3_TRAIN_BATCH");
    } else {
        setenv("MYLIB_V3_TRAIN_BATCH", value, 1);
    }
#endif
}

// 跑一段训练并返回触发计数（批数 = ceil(n/batch)，游标跨 epoch 连续）
std::uint64_t run_fit_fire_count(std::size_t n, std::size_t batch, int epochs,
                                 bool visualize, int visualize_every) {
    stub_dataset ds(n, kImg, kNc, {"crop", "weed"});
    auto opts = make_opts(epochs, batch);
    opts.train.visualize = visualize;
    opts.train.visualize_every = visualize_every;
    v3train::Trainer tr(make_net(), ds, opts);
    if (!tr.valid()) {
        std::cout << "[preview] 构造失败: " << tr.error() << std::endl;
        return static_cast<std::uint64_t>(-1);
    }
    auto fit = tr.fit();
    if (!fit.ok()) {
        std::cout << "[preview] fit 失败: " << fit.message() << std::endl;
        return static_cast<std::uint64_t>(-1);
    }
    std::cout << "[preview] n=" << n << " batch=" << batch << " epochs=" << epochs
              << " visualize=" << (visualize ? 1 : 0) << " every=" << visualize_every
              << " 批数/epoch=" << tr.train_batches().size()
              << " 触发=" << tr.preview_fire_count() << std::endl;
    return tr.preview_fire_count();
}

constexpr std::uint64_t kFail = static_cast<std::uint64_t>(-1);

}  // namespace

// ── ① 关态：恒不触发且不推进游标 ──────────────────────────────────────────────
DEBUG_TEST(v3_batch_preview, gate_off_never_fires) {
    v3train::BatchPreviewGate gate;
    gate.enabled = false;
    gate.every = 1;
    int fires = 0;
    for (int i = 0; i < 10; ++i) {
        if (gate.tick()) ++fires;
    }
    DEBUG_EXPECT_EQ(fires, 0);
    DEBUG_EXPECT_TRUE(gate.cursor == 0);
    std::cout << "[preview] 关态 10 tick: fires=" << fires << " cursor=" << gate.cursor
              << std::endl;
}

// ── ② visualize_every<=0 同为关闭态 ───────────────────────────────────────────
DEBUG_TEST(v3_batch_preview, gate_every_zero_is_off) {
    v3train::BatchPreviewGate gate;
    gate.enabled = true;
    gate.every = 0;
    int fires = 0;
    for (int i = 0; i < 5; ++i) {
        if (gate.tick()) ++fires;
    }
    DEBUG_EXPECT_EQ(fires, 0);
    DEBUG_EXPECT_TRUE(gate.cursor == 0);
    // 负值同理
    gate.every = -3;
    for (int i = 0; i < 5; ++i) {
        if (gate.tick()) ++fires;
    }
    DEBUG_EXPECT_EQ(fires, 0);
    DEBUG_EXPECT_TRUE(gate.cursor == 0);
}

// ── ③ 每 3 批取模触发一次（第 0/3/6 批）──────────────────────────────────────
DEBUG_TEST(v3_batch_preview, gate_every_three_modulo) {
    v3train::BatchPreviewGate gate;
    gate.enabled = true;
    gate.every = 3;
    std::vector<std::uint64_t> fired_at;
    for (std::uint64_t i = 0; i < 9; ++i) {
        if (gate.tick()) fired_at.push_back(i);
    }
    DEBUG_EXPECT_EQ(fired_at.size(), static_cast<std::size_t>(3));
    if (fired_at.size() == 3) {
        DEBUG_EXPECT_TRUE(fired_at[0] == 0);
        DEBUG_EXPECT_TRUE(fired_at[1] == 3);
        DEBUG_EXPECT_TRUE(fired_at[2] == 6);
    }
    DEBUG_EXPECT_TRUE(gate.cursor == 9);
    std::cout << "[preview] every=3 9 tick 触发位=";
    for (auto at : fired_at) std::cout << at << ",";
    std::cout << std::endl;
}

// ── ④ 每批触发（v1 缺省逐批语义）─────────────────────────────────────────────
DEBUG_TEST(v3_batch_preview, gate_every_one_each_batch) {
    v3train::BatchPreviewGate gate;
    gate.enabled = true;
    gate.every = 1;
    int fires = 0;
    for (int i = 0; i < 9; ++i) {
        if (gate.tick()) ++fires;
    }
    DEBUG_EXPECT_EQ(fires, 9);
    DEBUG_EXPECT_TRUE(gate.cursor == 9);
}

// ── ⑤ 整训关态（缺省配置）：触发计数恒 0（零绘制零窗口的运行态断言）──────────
DEBUG_TEST(v3_batch_preview, trainer_default_off_zero_fire) {
    const std::uint64_t fires = run_fit_fire_count(10, 3, 2, /*visualize=*/false, 1);
    DEBUG_EXPECT_TRUE(fires == 0);
}

// ── ⑥ 开态降频：真实训练循环内触发计数 == ceil(总批数/3)，对照逐批档 == 总批数 ──
DEBUG_TEST(v3_batch_preview, trainer_every_three_fires) {
    // n=10 batch=3 ⇒ 每 epoch 4 批；2 epoch 共 8 批 ⇒ every=3 触发位 0/3/6 ⇒ 3 次
    const std::uint64_t fires_every3 = run_fit_fire_count(10, 3, 2, true, 3);
    const std::uint64_t fires_every1 = run_fit_fire_count(10, 3, 2, true, 1);
    DEBUG_EXPECT_TRUE(fires_every3 != kFail);
    DEBUG_EXPECT_TRUE(fires_every1 != kFail);
    DEBUG_EXPECT_TRUE(fires_every3 == 3);
    DEBUG_EXPECT_TRUE(fires_every1 == 8);
    std::cout << "[preview] 降频断言: every3=" << fires_every3 << " (期望 3) every1="
              << fires_every1 << " (期望 8)" << std::endl;
}

// ── ⑦ 逐样本逃生路径（MYLIB_V3_TRAIN_BATCH=0）同样出图 ────────────────────────
DEBUG_TEST(v3_batch_preview, escape_path_preview_fires) {
    set_batch_env("0");
    const std::uint64_t fires = run_fit_fire_count(10, 3, 2, true, 1);
    set_batch_env("");
    DEBUG_EXPECT_TRUE(fires != kFail);
    DEBUG_EXPECT_TRUE(fires == 8);
    std::cout << "[preview] 逐样本逃生路径触发=" << fires << " (期望 8)" << std::endl;
}

// ── ⑧ 析构确定性销毁预览窗口（T4 修复轮：退出段 0xC0000409 的修复行为）──────────
// 开态整训会真实开出「训练样本」窗口；训练器离开作用域（析构）后窗口必须已不存在，
// 不得带进进程退出段（退出期 HighGUI onexit 清理派发窗口消息会触发本机第三方消息
// 钩子异常而致命退出）。窗口状态用 OpenCV 自身的窗口名表查询（与 imshow 同一名字
// 键，不依赖系统窗口标题的编码形态）；无头环境开窗失败（打开=0）时仅验证析构不
// 抛出、窗口断言跳过。
DEBUG_TEST(v3_batch_preview, trainer_destroy_closes_window) {
#ifdef USE_OPENCV
    stub_dataset ds(10, kImg, kNc, {"crop", "weed"});
    auto opts = make_opts(2, 3);
    opts.train.visualize = true;
    opts.train.visualize_every = 1;
    bool opened = false;
    bool still_there = false;
    {
        v3train::Trainer tr(make_net(), ds, opts);
        DEBUG_EXPECT_TRUE(tr.valid());
        if (tr.valid()) {
            auto fit = tr.fit();
            DEBUG_EXPECT_TRUE(fit.ok());
            DEBUG_EXPECT_TRUE(tr.preview_fire_count() == 8);
            try {
                opened = cv::getWindowProperty("训练样本", cv::WND_PROP_VISIBLE) >= 1.0;
            } catch (const cv::Exception&) {
                opened = false;
            }
        }
    }
    if (opened) {
        try {
            still_there = cv::getWindowProperty("训练样本", cv::WND_PROP_VISIBLE) >= 1.0;
        } catch (const cv::Exception&) {
            still_there = false;
        }
        DEBUG_EXPECT_FALSE(still_there);
    }
    std::cout << "[preview] 析构窗口收口: 打开=" << (opened ? 1 : 0)
              << " 析构后仍存在=" << (still_there ? 1 : 0) << std::endl;
#endif
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
