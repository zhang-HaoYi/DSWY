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
#include "AI/neural_network/config/yolov8_pose_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/models/class_palette.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/force_register_all.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#endif

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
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

// ── 真实辣椒苗 DSWY 数据（T4B 预览取证：GT 框多色 + GT 关键点）──
std::filesystem::path chili_ann_path() {
    return std::filesystem::u8path(
        std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(
            u8"/examples/model/res/datasets/辣椒苗/annotations/instances.json"));
}
std::filesystem::path chili_images_dir() {
    return std::filesystem::u8path(
        std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(u8"/examples/model/res/datasets/辣椒苗/images"));
}
bool chili_available() {
    std::error_code ec;
    return std::filesystem::exists(chili_ann_path(), ec) &&
           std::filesystem::is_directory(chili_images_dir(), ec);
}

#ifdef USE_OPENCV
cv::Vec3b to_bgr_vec(const ClassColor& c) {
    return cv::Vec3b(c.b, c.g, c.r);
}

bool pixel_is(const cv::Mat& img, int x, int y, const cv::Vec3b& want) {
    if (x < 0 || y < 0 || x >= img.cols || y >= img.rows) return false;
    const cv::Vec3b& p = img.at<cv::Vec3b>(y, x);
    return p[0] == want[0] && p[1] == want[1] && p[2] == want[2];
}
#endif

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

// ── ⑨ 纯 det（非 Dswy）开态预览：只画按类着色的 GT 框，关键点计数恒 0 ──────────
DEBUG_TEST(v3_batch_preview, stub_dataset_has_no_keypoints) {
    stub_dataset ds(10, kImg, kNc, {"crop", "weed"});
    auto opts = make_opts(1, 4);
    opts.train.visualize = true;
    opts.train.visualize_every = 1;
    v3train::Trainer tr(make_net(), ds, opts);
    DEBUG_ASSERT_TRUE(tr.valid());
    if (!tr.valid()) {
        std::cout << "[preview] 构造失败: " << tr.error() << std::endl;
        return;
    }
    auto fit = tr.fit();
    DEBUG_EXPECT_TRUE(fit.ok());
    DEBUG_EXPECT_TRUE(tr.preview_fire_count() > 0);
    DEBUG_EXPECT_EQ(tr.preview_keypoint_count(), static_cast<std::uint64_t>(0));
    std::cout << "[preview] 纯 det stub: 触发=" << tr.preview_fire_count()
              << " 关键点=0 (非 Dswy 数据集)" << std::endl;
}

// ── ⑩ 真实辣椒苗 pose 训练预览：两条节拍都真正把 DSWY 关键点送入绘制层 ─────────
DEBUG_TEST(v3_batch_preview, real_dswy_pose_preview_feeds_keypoints) {
#ifdef USE_OPENCV
    if (!chili_available()) {
        std::cout << "[preview] 辣椒苗数据集缺失，跳过真实 pose 预览用例" << std::endl;
        return;
    }
    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_ASSERT_TRUE(cfg.ok());
    if (!cfg.ok()) return;
    NetworkConfig net = std::move(cfg).value();
    net.operator_fusion = false;
    net.dataset.img_size = kImg;
    auto ds_r = v1data::DswyDataset::load_file(chili_ann_path(), chili_images_dir(), kImg, 8);
    DEBUG_ASSERT_TRUE(ds_r.ok());
    if (!ds_r.ok()) {
        std::cout << "[preview] 辣椒苗数据集加载失败: " << ds_r.message() << std::endl;
        return;
    }
    v1data::DswyDataset dataset = std::move(ds_r).value();

    for (const char* batch_env : {static_cast<const char*>(nullptr), "0"}) {
        if (batch_env == nullptr) {
            set_batch_env("");  // 批化缺省
        } else {
            set_batch_env(batch_env);  // 逐样本逃生
        }
        auto opts = make_opts(1, 4);
        opts.train.visualize = true;
        opts.train.visualize_every = 1;
        opts.train.lr = 0.0005f;
        opts.train_split = std::string("train");
        opts.max_train_samples = 4;
        opts.shuffle = false;
        v3train::Trainer tr(net, dataset, opts);
        DEBUG_ASSERT_TRUE(tr.valid());
        if (!tr.valid()) {
            std::cout << "[preview] pose 训练器构造失败: " << tr.error() << std::endl;
            set_batch_env("");
            return;
        }
        auto fit = tr.fit();
        DEBUG_EXPECT_TRUE(fit.ok());
        if (!fit.ok()) {
            std::cout << "[preview] pose fit 失败: " << fit.message() << std::endl;
        }
        std::cout << "[preview] 真实 pose 节拍="
                  << (batch_env == nullptr ? "批化" : "逐样本")
                  << " 触发=" << tr.preview_fire_count()
                  << " 关键点=" << tr.preview_keypoint_count() << std::endl;
        DEBUG_EXPECT_TRUE(tr.preview_fire_count() >= 1);
        DEBUG_EXPECT_TRUE(tr.preview_keypoint_count() > 0);
    }
    set_batch_env("");
#else
    std::cout << "[preview] 无 OpenCV，跳过真实 pose 预览用例" << std::endl;
#endif
}

// ── ⑪ 真实辣椒苗数据渲染训练预览 PNG（GT 框至少 2 类色 + GT 关键点），并做像素断言 ──
DEBUG_TEST(v3_batch_preview, real_dswy_gt_preview_png) {
#ifdef USE_OPENCV
    if (!chili_available()) {
        std::cout << "[preview] 辣椒苗数据集缺失，跳过真实数据预览 PNG 用例" << std::endl;
        return;
    }
    constexpr int kRealImg = 640;
    constexpr int kRealClasses = 5;
    auto ds_r =
        v1data::DswyDataset::load_file(chili_ann_path(), chili_images_dir(), kRealImg, 8);
    DEBUG_ASSERT_TRUE(ds_r.ok());
    if (!ds_r.ok()) return;
    v1data::DswyDataset dataset = std::move(ds_r).value();

    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;
    std::vector<std::vector<v1data::PreviewKeypoint>> keypoints;
    std::vector<std::vector<std::array<float, 6>>> no_dets;
    for (std::size_t idx = 0; idx < 6 && idx < dataset.size(); ++idx) {
        auto sr = dataset.get(idx);
        if (!sr.ok()) continue;
        auto sample = std::move(sr).value();
        inputs.push_back(v1data::to_batch_inputs({sample.input})[0]);
        targets.push_back(v1data::to_batch_targets({sample.target})[0]);
        no_dets.emplace_back();
        // 与 Trainer 的预览关键点收集同口径（见 trainer.cpp collect_preview_keypoints）
        std::vector<v1data::PreviewKeypoint> one;
        int iw = 0;
        int ih = 0;
        if (dataset.image_size(idx, iw, ih) && iw > 0 && ih > 0) {
            const float scale = static_cast<float>(kRealImg) / static_cast<float>(std::max(iw, ih));
            const float pad_x =
                (static_cast<float>(kRealImg) - static_cast<float>(iw) * scale) * 0.5f;
            const float pad_y =
                (static_cast<float>(kRealImg) - static_cast<float>(ih) * scale) * 0.5f;
            const float* gt = sample.target.data();
            const std::size_t n_gt = sample.target.size() / 5;
            const auto& cats = dataset.meta().categories;
            for (const auto& kp : dataset.keypoints_for_image(idx)) {
                if (kp.from_generic || kp.slot < 0 ||
                    kp.v == v1data::dswy_visibility::absent) {
                    continue;
                }
                if (kp.annotation_index < 0 ||
                    static_cast<std::size_t>(kp.annotation_index) >= n_gt) {
                    continue;
                }
                const int cls = static_cast<int>(
                    gt[static_cast<std::size_t>(kp.annotation_index) * 5]);
                if (cls < 0 || cls >= kRealClasses) continue;
                if (static_cast<std::size_t>(cls) < cats.size() &&
                    (cats[static_cast<std::size_t>(cls)].protected_flag ||
                     cats[static_cast<std::size_t>(cls)].keypoint_slot < 0)) {
                    continue;
                }
                v1data::PreviewKeypoint p;
                p.class_id = cls;
                p.slot = kp.slot;
                p.x = (kp.x * scale + pad_x) / static_cast<float>(kRealImg);
                p.y = (kp.y * scale + pad_y) / static_cast<float>(kRealImg);
                p.visibility = static_cast<float>(static_cast<int>(kp.v));
                p.valid = true;
                one.push_back(p);
            }
        }
        keypoints.push_back(std::move(one));
    }
    DEBUG_ASSERT_TRUE(inputs.size() >= 2);
    if (inputs.size() < 2) return;

    const std::string evidence_dir = std::string(SOURCE_DIR) + "/build/t4b_evidence";
    std::error_code ec;
    std::filesystem::create_directories(evidence_dir, ec);
    const std::string png_path = evidence_dir + "/t4b_batch_preview_chili.png";
    auto canvas =
        v1data::draw_batch_preview(inputs, targets, kRealImg, kRealClasses, keypoints, 1024);
    DEBUG_ASSERT_FALSE(canvas.empty());
    DEBUG_EXPECT_TRUE(cv::imwrite(png_path, canvas));

    auto cells = v1data::render_inference_cells(inputs, targets, no_dets, kRealImg,
                                                kRealClasses, keypoints);
    auto cells_no_kpt =
        v1data::render_inference_cells(inputs, targets, no_dets, kRealImg, kRealClasses, {});
    DEBUG_ASSERT_EQ(cells.size(), inputs.size());
    DEBUG_ASSERT_EQ(cells_no_kpt.size(), inputs.size());

    // GT 框颜色：找至少 2 个不同 class_id，其框左上角像素等于调色板颜色
    std::vector<int> verified_classes;
    for (const auto& t : targets) {
        for (std::size_t b = 0; b * 5 + 4 < t.size(); ++b) {
            const int cls = static_cast<int>(t[b * 5]);
            if (cls < 0 || cls >= kRealClasses) continue;
            if (std::find(verified_classes.begin(), verified_classes.end(), cls) !=
                verified_classes.end()) {
                continue;
            }
            const int x1 = std::max(0, static_cast<int>(t[b * 5 + 1] * kRealImg));
            const int y1 = std::max(0, static_cast<int>(t[b * 5 + 2] * kRealImg));
            const cv::Vec3b want = to_bgr_vec(class_color_at(cls, kRealClasses));
            bool found = false;
            for (std::size_t i = 0; i < cells.size() && !found; ++i) {
                for (int dy = -1; dy <= 1 && !found; ++dy) {
                    for (int dx = -1; dx <= 1 && !found; ++dx) {
                        found = pixel_is(cells[i], x1 + dx, y1 + dy, want);
                    }
                }
            }
            if (found) verified_classes.push_back(cls);
        }
    }
    DEBUG_EXPECT_TRUE(verified_classes.size() >= 2);

    // GT 关键点：找一个"无点渲染不是类色、有点渲染是类色"的中心像素，证明点真的画了
    int verified_keypoints = 0;
    for (std::size_t i = 0; i < keypoints.size(); ++i) {
        for (const auto& kp : keypoints[i]) {
            const int cx = std::clamp(
                static_cast<int>(std::lround(kp.x * static_cast<float>(kRealImg))), 0,
                kRealImg - 1);
            const int cy = std::clamp(
                static_cast<int>(std::lround(kp.y * static_cast<float>(kRealImg))), 0,
                kRealImg - 1);
            const cv::Vec3b want = to_bgr_vec(class_color_at(kp.class_id, kRealClasses));
            if (pixel_is(cells[i], cx, cy, want) &&
                !pixel_is(cells_no_kpt[i], cx, cy, want)) {
                ++verified_keypoints;
            }
        }
    }
    DEBUG_EXPECT_TRUE(verified_keypoints > 0);
    std::cout << "[preview] 真实数据预览 PNG=" << png_path
              << " 样本=" << inputs.size()
              << " 框类别数=" << verified_classes.size()
              << " 关键点类色像素=" << verified_keypoints << std::endl;
#else
    std::cout << "[preview] 无 OpenCV，跳过真实数据预览 PNG 用例" << std::endl;
#endif
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
