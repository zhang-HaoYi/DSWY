// test_v3_train_fp16.cpp - T13/T14：v3 训练 fp16（路线 B native half 缺省 + 路线 A 回退）验收
//
// 覆盖（与方案 §11 T13/T14 质量门对应）：
//   ① precision_scope 嵌套语义：外层 true 不被内层 true/false 的析构打回 false；
//   ② CPU autocast no-op：Trainer(autocast=true, device=CPU) 与 autocast=false 的
//      loss 轨迹与参数快照逐位一致，precision 状态/scaler 未启用、路线未钉住；
//   ③ DX12 fp16 缺省路线 B：Trainer 整 run 内 precision_scope 活跃且
//      rhi::fp16_legacy_fp32 保持 false（经审计的 `_fp16_native` 快路可达）；析构后恢复；
//      并以 env MYLIB_V3_FP16_NATIVE=0 跑路线 A 回退臂：legacy 被钉 true、析构恢复；
//   ④ 单步/单 epoch 对拍：fp16 路线 B 与路线 A 各自 vs fp32 缺省，loss 与参数在既有
//      跨设备相对容差内，GradScaler 启用、缩放/解除后步数正常推进；
//   ⑤ scaler 语义接线：健康步按 growth_interval 增长；超大初值触发非有限梯度丢步
//      （参数不变、loss_scale 减半、steps 不推进）——与 v1 GradScaler 语义一致。
//
// 无 DX12 设备时 ③④⑤ 跳过（打印 skip 行），①②恒跑。

#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/fp16_env.h"
#include "rhi/force_register_all.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v3train = AI::neural_network::v3::train;

namespace {

// ── 小网几何：与原 test_v3_trainer 同配方（conv2d 下采样链 + detect_head）──
constexpr int kNc = 2;
constexpr int kRegMax = 16;
constexpr int kImg = 64;

NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t13_train_fp16_synth";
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
    net.operators.push_back(conv("stem", 3, 8, 2));
    net.operators.push_back(conv("p3", 8, 8, 2));
    net.operators.push_back(conv("p4", 8, 8, 2));
    net.operators.push_back(conv("p5", 8, 8, 2));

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

// 合成数据集：确定性伪图像（同一 index 恒得同一张）+ 固定单框标注。
class stub_dataset final : public data::Dataset {
public:
    explicit stub_dataset(std::size_t n) : n_(n) {}

    std::size_t size() const override { return n_; }

    mylib::result<data::Sample> get(std::size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::invalid_argument, "stub_dataset: 下标越界");
        }
        const std::size_t plane = static_cast<std::size_t>(kImg) * kImg;
        core::aligned_vector<float> px(3 * plane, 0.0f);
        for (int c = 0; c < 3; ++c) {
            for (int y = 0; y < kImg; ++y) {
                for (int x = 0; x < kImg; ++x) {
                    const std::size_t off =
                        static_cast<std::size_t>(c) * plane +
                        static_cast<std::size_t>(y) * kImg + static_cast<std::size_t>(x);
                    px[off] = static_cast<float>((index * 29 + c * 13 + y * 5 + x * 3) % 97) /
                              96.0f;
                }
            }
        }
        data::Sample s;
        s.input = Tensor({3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)},
                         px);
        core::aligned_vector<float> tgt = {0.0f, 0.25f, 0.25f, 0.75f, 0.75f};
        s.target = Tensor({1, 5}, tgt);
        return mylib::result<data::Sample>::success(std::move(s));
    }

    std::vector<std::size_t> indices_by_split(const std::string&) const override { return {}; }

    const std::vector<std::string>& class_names() const override { return names_; }

    int num_classes() const { return kNc; }

private:
    std::size_t n_ = 0;
    std::vector<std::string> names_ = {"crop", "weed"};
};

v3train::TrainerOptions make_opts(std::size_t samples, std::size_t batch, int epochs,
                                  bool autocast, float loss_scale_init,
                                  int growth_interval, compute::compute_device dev) {
    v3train::TrainerOptions opts;
    opts.train = v3train::TrainOptions();
    opts.train.epochs = epochs;
    opts.train.batch_size = batch;
    opts.train.seed = 11;
    opts.train.optimizer = "sgd";
    opts.train.lr = 0.02;
    opts.train.momentum = 0.0;
    opts.train.weight_decay = 0.0;
    opts.train.max_grad_norm = 10.0;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.warmup_lr = 0.0;
    opts.train.final_lr = 0.0001;
    opts.train.log = false;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.evaluate_val = false;
    opts.train.device = dev;
    opts.train.autocast = autocast;
    opts.train.loss_scale_init = loss_scale_init;
    opts.train.loss_scale_growth_interval = growth_interval;
    // 训练集使用全集（无 split）；取样上限由 max_train_samples 控制。
    opts.img_size = kImg;
    opts.shuffle = false;
    opts.max_train_samples = samples;
    return opts;
}

bool dx12_ready(std::string& why) {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() && !ctx.initialize(rhi::backend_type::directx12)) {
        why = "initialize(directx12) 失败: " + ctx.last_error();
        return false;
    }
    if (!ctx.available()) {
        why = "compute_context 不可用";
        return false;
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        why = std::string("后端不是 directx12（实际 ") + compute::backend_label(ctx.backend()) + "）";
        return false;
    }
    return true;
}

std::unique_ptr<v3train::Trainer> make_trainer(const NetworkConfig& net, data::Dataset& ds,
                                               const v3train::TrainerOptions& opts) {
    auto r = v3train::Trainer::create(net, ds, opts.train, opts);
    if (!r.ok()) {
        std::cout << "[t13-fp16] Trainer 创建失败: " << r.message() << std::endl;
        return nullptr;
    }
    std::unique_ptr<v3train::Trainer> tr = std::move(r).value();
    if (!tr->valid()) {
        std::cout << "[t13-fp16] Trainer 无效: " << tr->error() << std::endl;
        return nullptr;
    }
    return tr;
}

struct diff_stats {
    double max_abs = 0.0;
    double max_rel = 0.0;
    double ref_scale = 0.0;
    std::size_t nan = 0;
};

diff_stats compare_params(
    const std::vector<std::pair<std::string, std::vector<float>>>& got,
    const std::vector<std::pair<std::string, std::vector<float>>>& ref) {
    diff_stats d;
    if (got.size() != ref.size()) return d;
    for (std::size_t i = 0; i < got.size(); ++i) {
        if (got[i].second.size() != ref[i].second.size()) continue;
        for (std::size_t k = 0; k < got[i].second.size(); ++k) {
            const double a = static_cast<double>(got[i].second[k]);
            const double b = static_cast<double>(ref[i].second[k]);
            if (!std::isfinite(a)) ++d.nan;
            const double ad = std::fabs(a - b);
            d.max_abs = std::max(d.max_abs, ad);
            d.ref_scale = std::max(d.ref_scale, std::fabs(b));
            const double denom = std::max(std::fabs(b), 1e-6);
            d.max_rel = std::max(d.max_rel, ad / denom);
        }
    }
    return d;
}

}  // namespace

// ── ① precision_scope 嵌套：外层状态不被内层析构破坏 ─────────────────────────
DEBUG_TEST(v3_fp16, precision_scope_nesting) {
    auto& ctx = compute::compute_context::instance();
    DEBUG_EXPECT_TRUE(!ctx.fp16_storage());
    {
        compute::precision_scope outer(true);
        DEBUG_EXPECT_TRUE(ctx.fp16_storage());
        {
            // 内层 activate=false 既有语义是「不置位」，也不得把外层打回 false。
            compute::precision_scope inner_off(false);
            DEBUG_EXPECT_TRUE(ctx.fp16_storage());
        }
        DEBUG_EXPECT_TRUE(ctx.fp16_storage());
        {
            compute::precision_scope inner_on(true);
            DEBUG_EXPECT_TRUE(ctx.fp16_storage());
        }
        DEBUG_EXPECT_TRUE(ctx.fp16_storage());
    }
    DEBUG_EXPECT_TRUE(!ctx.fp16_storage());
    {
        // 外层 false + 内层 true：内层析构恢复到外层 false。
        compute::precision_scope outer_off(false);
        {
            compute::precision_scope inner_on(true);
            DEBUG_EXPECT_TRUE(ctx.fp16_storage());
        }
        DEBUG_EXPECT_TRUE(!ctx.fp16_storage());
    }
    DEBUG_EXPECT_TRUE(!ctx.fp16_storage());
}

// ── ② CPU autocast no-op：与 fp32 缺省逐位一致 ─────────────────────────────
DEBUG_TEST(v3_fp16, cpu_autocast_noop_bitwise) {
    NetworkConfig net = make_net();
    stub_dataset ds(4);
    struct LegacyGuard {
        bool saved;
        ~LegacyGuard() { rhi::fp16_legacy_fp32 = saved; }
    } legacy_guard{rhi::fp16_legacy_fp32};
    rhi::fp16_legacy_fp32 = false;  // 隔离环境变量：CPU no-op 不得把路线 A 钉住/改值

    auto run_cpu = [&](bool autocast,
                       std::vector<float>& losses,
                       std::vector<std::pair<std::string, std::vector<float>>>& params) -> bool {
        v3train::TrainerOptions opts =
            make_opts(4, 2, 2, autocast, 4.0f, 1, compute::compute_device::CPU);
        auto tr = make_trainer(net, ds, opts);
        if (!tr) return false;
        // CPU 下 autocast 必须 no-op：不启用 scaler、不钉路线、不置 fp16 状态。
        DEBUG_EXPECT_TRUE(!tr->autocast_active());
        DEBUG_EXPECT_TRUE(!tr->loss_scale_enabled());
        DEBUG_EXPECT_TRUE(tr->loss_scale() == 1.0f);
        DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);
        DEBUG_EXPECT_TRUE(!compute::compute_context::instance().fp16_storage());
        auto fit = tr->fit();
        if (!fit.ok()) {
            std::cout << "[t13-fp16] CPU fit 失败: " << fit.message() << std::endl;
            return false;
        }
        losses.clear();
        for (const auto& es : fit.value()) {
            losses.push_back(es.train_loss);
            for (float b : es.batch_losses) losses.push_back(b);
        }
        params = tr->parameter_snapshot();
        DEBUG_EXPECT_TRUE(tr->skipped_steps() == 0);
        return true;
    };

    std::vector<float> off_loss, on_loss;
    std::vector<std::pair<std::string, std::vector<float>>> off_params, on_params;
    DEBUG_EXPECT_TRUE(run_cpu(false, off_loss, off_params));
    DEBUG_EXPECT_TRUE(run_cpu(true, on_loss, on_params));
    DEBUG_EXPECT_TRUE(off_loss.size() == on_loss.size());
    std::size_t loss_diff = 0;
    for (std::size_t i = 0; i < std::min(off_loss.size(), on_loss.size()); ++i) {
        if (std::memcmp(&off_loss[i], &on_loss[i], sizeof(float)) != 0) ++loss_diff;
    }
    DEBUG_EXPECT_TRUE(loss_diff == 0);
    DEBUG_EXPECT_TRUE(off_params.size() == on_params.size());
    std::size_t param_diff = 0;
    for (std::size_t i = 0; i < std::min(off_params.size(), on_params.size()); ++i) {
        if (off_params[i].second.size() != on_params[i].second.size()) {
            ++param_diff;
            continue;
        }
        if (!off_params[i].second.empty() &&
            std::memcmp(off_params[i].second.data(), on_params[i].second.data(),
                        off_params[i].second.size() * sizeof(float)) != 0) {
            ++param_diff;
        }
    }
    DEBUG_EXPECT_TRUE(param_diff == 0);
    DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);
    DEBUG_EXPECT_TRUE(!compute::compute_context::instance().fp16_storage());
    std::cout << "[t13-fp16] CPU no-op: loss_values=" << off_loss.size()
              << " loss_diff=" << loss_diff << " param_tensors=" << off_params.size()
              << " param_diff=" << param_diff << std::endl;
}

// ── ③④ DX12 fp16 路线 A：scope/路线钉住 + 与 fp32 默认的单 epoch 对拍 ──────
DEBUG_TEST(v3_fp16, dx12_route_a_epoch_parity) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t13-fp16] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    NetworkConfig net = make_net();
    stub_dataset ds(4);
    struct LegacyGuard {
        bool saved;
        ~LegacyGuard() { rhi::fp16_legacy_fp32 = saved; }
    } legacy_guard{rhi::fp16_legacy_fp32};
    rhi::fp16_legacy_fp32 = false;  // 隔离环境变量以证明路线 A 钉住由 Trainer 建立

    // 先跑 fp32 默认臂并销毁（Trainer 的精度 scope 是整 run 持有的全局状态，两个不同
    // 精度的 Trainer 不能同时存活并交错前向）。
    std::vector<float> ref_losses;
    std::vector<std::pair<std::string, std::vector<float>>> ref_params;
    {
        v3train::TrainerOptions opts =
            make_opts(4, 2, 1, /*autocast=*/false, 0.0f, 0, compute::compute_device::RHI);
        auto tr = make_trainer(net, ds, opts);
        DEBUG_EXPECT_TRUE(tr != nullptr);
        if (!tr) return;
        DEBUG_EXPECT_TRUE(!tr->autocast_active());
        DEBUG_EXPECT_TRUE(!tr->loss_scale_enabled());
        DEBUG_EXPECT_TRUE(!compute::compute_context::instance().fp16_storage());
        auto er = tr->train_epoch(0);
        DEBUG_EXPECT_TRUE(er.ok());
        if (!er.ok()) {
            std::cout << "[t13-fp16] fp32 train_epoch 失败: " << er.message() << std::endl;
            return;
        }
        ref_losses = er.value().batch_losses;
        ref_params = tr->parameter_snapshot();
    }
    DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);

    // fp16 缺省臂（T14 起 = 路线 B native half 白名单）：S=2（缩放被真实应用）；
    // healthy 步不丢步、scale 不增长。
    std::vector<float> got_losses;
    std::vector<std::pair<std::string, std::vector<float>>> got_params;
    {
        v3train::TrainerOptions opts =
            make_opts(4, 2, 1, /*autocast=*/true, /*loss_scale_init=*/2.0f,
                      /*growth_interval=*/100, compute::compute_device::RHI);
        auto tr = make_trainer(net, ds, opts);
        DEBUG_EXPECT_TRUE(tr != nullptr);
        if (!tr) return;
        DEBUG_EXPECT_TRUE(tr->autocast_active());
        DEBUG_EXPECT_TRUE(tr->loss_scale_enabled());
        DEBUG_EXPECT_TRUE(tr->loss_scale() == 2.0f);
        // T14：缺省路线 B（不钉 legacy）；路线 A 由 env MYLIB_V3_FP16_NATIVE=0 回退。
        DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);
        DEBUG_EXPECT_TRUE(compute::compute_context::instance().fp16_storage());
        auto er = tr->train_epoch(0);
        DEBUG_EXPECT_TRUE(er.ok());
        if (!er.ok()) {
            std::cout << "[t13-fp16] fp16 train_epoch 失败: " << er.message() << std::endl;
            return;
        }
        got_losses = er.value().batch_losses;
        got_params = tr->parameter_snapshot();
        DEBUG_EXPECT_TRUE(tr->skipped_steps() == 0);
        DEBUG_EXPECT_TRUE(tr->loss_scale() == 2.0f);
        DEBUG_EXPECT_TRUE(er.value().nan_grad_count == 0);
        std::cout << "[t13-fp16] fp16 设备: " << tr->gpu_stats().summary() << std::endl;
    }
    // 整 run 结束后恢复进入前状态。
    DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);
    DEBUG_EXPECT_TRUE(!compute::compute_context::instance().fp16_storage());

    // T14：路线 A 回退臂（env MYLIB_V3_FP16_NATIVE=0 ⇒ Trainer 钉 legacy=true）仍可达，
    // 且与 fp32 参考在既有容差内（保留 T13 的路线 A 行为与回退能力）。
    std::vector<float> got_a_losses;
    std::vector<std::pair<std::string, std::vector<float>>> got_a_params;
    {
        _putenv_s("MYLIB_V3_FP16_NATIVE", "0");
        v3train::TrainerOptions opts =
            make_opts(4, 2, 1, /*autocast=*/true, /*loss_scale_init=*/2.0f,
                      /*growth_interval=*/100, compute::compute_device::RHI);
        auto tr = make_trainer(net, ds, opts);
        _putenv_s("MYLIB_V3_FP16_NATIVE", "");
        DEBUG_EXPECT_TRUE(tr != nullptr);
        if (!tr) return;
        DEBUG_EXPECT_TRUE(tr->autocast_active());
        DEBUG_EXPECT_TRUE(rhi::fp16_legacy_fp32);
        auto er = tr->train_epoch(0);
        DEBUG_EXPECT_TRUE(er.ok());
        if (!er.ok()) {
            std::cout << "[t13-fp16] fp16 路线 A train_epoch 失败: " << er.message()
                      << std::endl;
            return;
        }
        got_a_losses = er.value().batch_losses;
        got_a_params = tr->parameter_snapshot();
        DEBUG_EXPECT_TRUE(tr->skipped_steps() == 0);
    }
    DEBUG_EXPECT_TRUE(!rhi::fp16_legacy_fp32);
    DEBUG_EXPECT_TRUE(!compute::compute_context::instance().fp16_storage());

    // 对拍：batch loss 与最终参数在既有 GPU 跨设备相对容差（5e-2，下限保护）内。
    auto report_parity = [&](const char* tag, const std::vector<float>& losses,
                             const std::vector<std::pair<std::string, std::vector<float>>>& params) {
        DEBUG_EXPECT_TRUE(losses.size() == ref_losses.size());
        diff_stats ld;
        for (std::size_t i = 0; i < std::min(losses.size(), ref_losses.size()); ++i) {
            const double a = static_cast<double>(losses[i]);
            const double b = static_cast<double>(ref_losses[i]);
            if (!std::isfinite(a)) ++ld.nan;
            ld.max_abs = std::max(ld.max_abs, std::fabs(a - b));
            ld.ref_scale = std::max(ld.ref_scale, std::fabs(b));
            ld.max_rel = std::max(ld.max_rel, std::fabs(a - b) / std::max(std::fabs(b), 1e-6));
        }
        const diff_stats pd = compare_params(params, ref_params);
        std::cout << "[t13-fp16] 对拍(" << tag << ") batch_loss: n=" << losses.size()
                  << " max_abs=" << ld.max_abs << " max_rel=" << ld.max_rel
                  << " ref_scale=" << ld.ref_scale << " nan=" << ld.nan << std::endl;
        std::cout << "[t13-fp16] 对拍(" << tag << ") params: tensors=" << params.size()
                  << " max_abs=" << pd.max_abs << " max_rel=" << pd.max_rel
                  << " ref_scale=" << pd.ref_scale << " nan=" << pd.nan << std::endl;
        DEBUG_EXPECT_TRUE(ld.max_abs <= 5e-2 * (1.0 + ld.ref_scale));
        DEBUG_EXPECT_TRUE(pd.max_abs <= 5e-2 * (1.0 + pd.ref_scale));
        DEBUG_EXPECT_TRUE(ld.nan == 0 && pd.nan == 0);
    };
    report_parity("routeB", got_losses, got_params);
    report_parity("routeA", got_a_losses, got_a_params);
}

// ── ⑤ scaler 接线：健康增长 + 超大初值丢步（参数不变/S 减半/steps 不推进）──
DEBUG_TEST(v3_fp16, dx12_loss_scaler_growth_and_drop) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t13-fp16] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    NetworkConfig net = make_net();

    // (a) 健康增长：S=1、growth_interval=1、1 步 → S 翻倍到 2，steps=1。
    {
        stub_dataset ds(2);
        v3train::TrainerOptions opts =
            make_opts(2, 2, 1, true, /*loss_scale_init=*/1.0f, /*growth_interval=*/1,
                      compute::compute_device::RHI);
        auto tr = make_trainer(net, ds, opts);
        DEBUG_EXPECT_TRUE(tr != nullptr);
        if (!tr) return;
        auto er = tr->train_epoch(0);
        DEBUG_EXPECT_TRUE(er.ok());
        if (!er.ok()) return;
        DEBUG_EXPECT_TRUE(tr->skipped_steps() == 0);
        DEBUG_EXPECT_TRUE(tr->steps() == 1);
        DEBUG_EXPECT_TRUE(tr->loss_scale() == 2.0f);
        std::cout << "[t13-fp16] scaler 增长: steps=" << tr->steps()
                  << " skipped=" << tr->skipped_steps() << " scale=" << tr->loss_scale()
                  << std::endl;
    }

    // (b) 丢步：初值取上限 2^24。dPred ×S 后进 fp16 存储（上限 65504）必然/高度可能
    //     溢出为非有限梯度；GradScaler 应清零梯度、S 减半、跳过 optimizer.step（参数
    //     逐位不变、steps 不前进）。
    {
        stub_dataset ds(1);
        v3train::TrainerOptions opts =
            make_opts(1, 1, 1, true, /*loss_scale_init=*/16777216.0f,
                      /*growth_interval=*/100, compute::compute_device::RHI);
        auto tr = make_trainer(net, ds, opts);
        DEBUG_EXPECT_TRUE(tr != nullptr);
        if (!tr) return;
        const auto before = tr->parameter_snapshot();
        auto er = tr->train_epoch(0);
        DEBUG_EXPECT_TRUE(er.ok());
        if (!er.ok()) return;
        const auto after = tr->parameter_snapshot();
        std::cout << "[t13-fp16] scaler 丢步: steps=" << tr->steps()
                  << " skipped=" << tr->skipped_steps() << " scale=" << tr->loss_scale()
                  << " nan_grad=" << er.value().nan_grad_count << std::endl;
        DEBUG_EXPECT_TRUE(tr->skipped_steps() >= 1);
        DEBUG_EXPECT_TRUE(tr->steps() == 0);
        DEBUG_EXPECT_TRUE(tr->loss_scale() < 16777216.0f);
        // 丢步 ⇒ 参数不被优化器改（位级不变）。
        DEBUG_EXPECT_TRUE(before.size() == after.size());
        std::size_t changed = 0;
        for (std::size_t i = 0; i < std::min(before.size(), after.size()); ++i) {
            if (before[i].second.size() != after[i].second.size()) {
                ++changed;
                continue;
            }
            if (!before[i].second.empty() &&
                std::memcmp(before[i].second.data(), after[i].second.data(),
                            before[i].second.size() * sizeof(float)) != 0) {
                ++changed;
            }
        }
        DEBUG_EXPECT_TRUE(changed == 0);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
