// test_epoch_event_cost.cpp - T6-R0：epoch 级周期事件实测 + batch 摊薄对照
//
// 目的（负载报告第 7/8 条可行性评估）：
//   1) 周期事件强制开启测真值：在探针同参（YOLOV8N/bs=1/img640/lr0.01+warmup3+cosine/seed42）
//      基础上强制打开 export_cfg（json+onnx best）、save_every 检查点、val_interval 验证+
//      可视化，跑 30 轮；读 dag_trainer 细键 epoch_ckpt_save / epoch_best_export /
//      epoch_val / epoch_vis / epoch_misc（嵌套独占口径，自动从 epoch_misc 扣除）。
//   2) batch 摊薄：同网络同后端，zhizhiworkroom 10 图数据集，bs=1/2/4 微型对照，
//      报 per-sample 每步耗时与摊薄收益（固定每步成本：fence/拆批/权重重传/epoch 事件）。
//
// 数据集：examples/yolov8_demo/res/datasets/zhizhiworkroom.ndjson（10 图，nc=1，
//   真 val 集（zhizhi 实测 8train/2val；val 路径在空 val 集时才回退 train 抽样，
//   见 dag_trainer.cpp:2038——本数据集不触发回退）。
//
// 测量输出：固定前缀 [t6r0-evt] / [t6r0-batch] 的 key=value 行（Select-String 可 grep）。
// 注意：不改两次保存语义本身；本测试只经既有 TrainConfig/export_cfg 强制开启事件。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

// 关键：dag_trainer.h 必须在 dag_builder.h 之前，确保 loss_registry.h 先解析 ::runtime
#include "debug/test.hpp"
#include "rhi/force_register_all.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "thread/pool.hpp"
#include "message/print.hpp"

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <cmath>
#include <chrono>
#include <filesystem>

namespace nn = AI::neural_network;
using nn::compute::compute_device;

// 强制拉入算子/损失翻译单元（静态注册）
[[maybe_unused]] static void* force_operator_registration = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::ConcatOperator cc; (void)cc;
    nn::operators::UpsampleOperator u; (void)u;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::SPPFOperator sppf_op; (void)sppf_op;
    nn::operators::DetectHeadOperator d; (void)d;
    return nullptr;
}();

namespace {

// 多图检测数据集（10 图，nc=1；本机已带本地 images/ 子目录）
const std::string kMultiNdjson =
    "examples/yolov8_demo/res/datasets/zhizhiworkroom.ndjson";
constexpr int kEventEpochs = 30;     // 事件分项表：与 T1 基线同轮数
constexpr size_t kImgSize = 640;     // 与 benchmark/基线对齐

// batch 对照：10 图 → bs=1:10 批/轮、bs=2:5 批、bs=4:3 批（末批 2 样本）；
// 3 轮足以进稳态（ep0 初始化），控制总时长
constexpr int kBatchEpochs = 3;

} // namespace

class epoch_event_cost_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        nn::ensure_built_in_registered();
    }
    void tear_down() override {}
};

static mylib::result<std::shared_ptr<nn::data::Dataset>> load_multi_image_ds() {
    nn::data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = kMultiNdjson;
    ds_cfg.img_size = static_cast<int>(kImgSize);
    ds_cfg.download_images = true;  // 本地已有 images/ 时不下载
    return nn::registry::DatasetRegistry::create(ds_cfg);
}

static uint64_t seg_ms(const char* key) {
    const auto seg = nn::diagnostics::gpu_segment_ms();
    auto it = seg.find(key);
    return it == seg.end() ? 0ull : it->second;
}

// ── Q1：epoch 事件强制开启 30 轮（导出+检查点+val+可视化全开）──
static bool run_epoch_event_probe(rhi::backend_type bt, compute_device dev,
                                  const char* backend_name,
                                  const std::shared_ptr<nn::data::Dataset>& ds) {
    auto& ctx = nn::compute::compute_context::instance();
    if (ctx.available() && ctx.backend() != bt) ctx.shutdown();
    if (!ctx.initialize(bt)) {
        print(MES::_err, "[t6r0-evt] {} GPU 上下文初始化失败: {}",
              backend_name, ctx.last_error());
        return false;
    }

    nn::diagnostics::reset_gpu_telemetry();
    rhi::reset_fence_wait_count();
    if (ctx.available() && ctx.dispatcher()) ctx.dispatcher()->reset_uav_barrier_count();

    auto config = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    if (!config.ok()) {
        print(MES::_err, "[t6r0-evt] 配置解析失败: {}", config.message());
        return false;
    }
    config.value().operator_fusion = false;

    nn::training::DAGTrainer trainer;
    auto build_res = trainer.build(config.value(), ds.get());
    if (!build_res.ok()) {
        print(MES::_err, "[t6r0-evt] DAG 构建失败: {}", build_res.message());
        return false;
    }

    // 产物目录收口到 build/（不入库）
    const auto out_root = std::filesystem::path("build") / "t6r0_evt_out" / backend_name;
    std::filesystem::create_directories(out_root / "ckpt");
    std::filesystem::create_directories(out_root / "export");
    std::filesystem::create_directories(out_root / "vis");

    nn::training::TrainConfig cfg;
    cfg.epochs = kEventEpochs;
    cfg.batch_size = 1;
    cfg.learning_rate = 0.01f;
    cfg.seed = 42;
    cfg.lr_scheduler_type = "cosine";
    cfg.warmup_epochs = 3;
    cfg.warmup_lr = 0.001f;
    cfg.final_lr = 0.0001f;
    cfg.device = dev;
    cfg.model_name = "t6r0_evt";
    cfg.checkpoint_dir = (out_root / "ckpt").string();
    cfg.save_every = 1;                 // 每轮 JSON 检查点
    cfg.val_interval = 1;               // 每轮 val（zhizhi 真 val 2 张；空 val 集才会回退 train 抽样）
    cfg.val_samples = 4;                // 每轮抽 4 张（zhizhi 全集 10）
    cfg.vis_dir = (out_root / "vis").string();
    // 强制导出：json+onnx。首轮 metric 必创新低（best_metric 初值 +inf）；
    // 训练早期几乎每轮创新低 ⇒ best_export 高频触发，可测真值。
    cfg.export_cfg.enabled = true;
    cfg.export_cfg.formats = {"json", "onnx"};
    cfg.export_cfg.export_best = true;
    cfg.export_cfg.export_on_finish = true;

    const auto run_t0 = std::chrono::steady_clock::now();
    auto rr = trainer.run(*ds, cfg);
    const auto run_t1 = std::chrono::steady_clock::now();
    const auto total_run_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(run_t1 - run_t0).count());
    if (!rr.ok()) {
        print(MES::_err, "[t6r0-evt] 训练失败: {}", rr.message());
        return false;
    }

    // 细键分项（嵌套独占口径：epoch_misc 已扣除子键）
    const uint64_t ckpt = seg_ms("epoch_ckpt_save");
    const uint64_t best = seg_ms("epoch_best_export");
    const uint64_t val  = seg_ms("epoch_val");
    const uint64_t vis  = seg_ms("epoch_vis");
    const uint64_t emisc = seg_ms("epoch_misc");
    const auto seg = nn::diagnostics::gpu_segment_ms();
    uint64_t seg_sum = 0;
    for (const auto& kv : seg) seg_sum += kv.second;
    const uint64_t rem = total_run_ms > seg_sum ? total_run_ms - seg_sum : 0ull;

    // 导出/检查点体量（export_dir=checkpoint_dir，best 恒定路径；扫 ckpt 目录）
    uintmax_t json_bytes = 0, onnx_bytes = 0, ckpt_bytes = 0;
    for (const auto& p : std::filesystem::directory_iterator(out_root / "ckpt")) {
        if (!p.is_regular_file()) continue;
        const auto name = p.path().filename().string();
        const auto ext = p.path().extension().string();
        if (name.find("_best") != std::string::npos) {
            if (ext == ".json") json_bytes = p.file_size();
            else if (ext == ".onnx") onnx_bytes = p.file_size();
        } else if (name.rfind("epoch_", 0) == 0 && ext == ".json") {
            ckpt_bytes += p.file_size();
        }
    }

    print(MES::_inf,
          "[t6r0-evt] backend={} total_run_ms={} seg_sum_ms={} remainder_ms={} "
          "epoch_ckpt_save_ms={} epoch_best_export_ms={} epoch_val_ms={} "
          "epoch_vis_ms={} epoch_misc_ms={} "
          "per_ep_ckpt_ms={:.1f} per_ep_best_ms={:.1f} per_ep_val_ms={:.1f} "
          "per_ep_vis_ms={:.1f} per_ep_emisc_ms={:.1f} "
          "val_losses={} exported_files={} best_json_bytes={} best_onnx_bytes={} "
          "ckpt_total_bytes={}",
          backend_name, total_run_ms, seg_sum, rem,
          ckpt, best, val, vis, emisc,
          static_cast<double>(ckpt) / kEventEpochs,
          static_cast<double>(best) / kEventEpochs,
          static_cast<double>(val) / kEventEpochs,
          static_cast<double>(vis) / kEventEpochs,
          static_cast<double>(emisc) / kEventEpochs,
          rr.value().val_losses.size(),
          rr.value().exported_files.size(),
          json_bytes, onnx_bytes, ckpt_bytes);
    if (!rr.value().losses.empty()) {
        print(MES::_inf, "[t6r0-evt] backend={} first_loss={:.4f} last_loss={:.4f}",
              backend_name, rr.value().losses.front(), rr.value().losses.back());
    }
    return true;
}

// ── Q3：batch 摊薄对照（同数据集同网络，仅 batch_size 变）──
static bool run_batch_arm(rhi::backend_type bt, compute_device dev,
                          const char* backend_name, size_t batch_size,
                          const std::shared_ptr<nn::data::Dataset>& ds) {
    auto& ctx = nn::compute::compute_context::instance();
    if (ctx.available() && ctx.backend() != bt) ctx.shutdown();
    if (!ctx.initialize(bt)) {
        print(MES::_err, "[t6r0-batch] {} GPU 上下文初始化失败: {}",
              backend_name, ctx.last_error());
        return false;
    }

    nn::diagnostics::reset_gpu_telemetry();
    rhi::reset_fence_wait_count();
    if (ctx.available() && ctx.dispatcher()) ctx.dispatcher()->reset_uav_barrier_count();

    auto config = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    if (!config.ok()) {
        print(MES::_err, "[t6r0-batch] 配置解析失败: {}", config.message());
        return false;
    }
    config.value().operator_fusion = false;

    nn::training::DAGTrainer trainer;
    // num_classes=auto：build 传 DetectDataset 时自动推断 nc=1（zhizhi class 0）
    auto build_res = trainer.build(config.value(), ds.get());
    if (!build_res.ok()) {
        print(MES::_err, "[t6r0-batch] DAG 构建失败: {}", build_res.message());
        return false;
    }

    nn::training::TrainConfig cfg;
    cfg.epochs = kBatchEpochs;
    cfg.batch_size = batch_size;
    cfg.learning_rate = 0.01f;
    cfg.seed = 42;
    cfg.lr_scheduler_type = "cosine";
    cfg.warmup_epochs = 1;  // 短跑：warmup 压到 1 轮，避免 warmup 段 lr 差异混淆
    cfg.warmup_lr = 0.001f;
    cfg.final_lr = 0.0001f;
    cfg.device = dev;
    // 事件全关（对照固定每步成本的「裸训练」侧）：export/val/ckpt 不开
    cfg.export_cfg.enabled = false;
    cfg.val_interval = 0;
    cfg.save_every = 0;

    const auto run_t0 = std::chrono::steady_clock::now();
    auto rr = trainer.run(*ds, cfg);
    const auto run_t1 = std::chrono::steady_clock::now();
    const auto total_run_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(run_t1 - run_t0).count());
    if (!rr.ok()) {
        print(MES::_err, "[t6r0-batch] 训练失败: {}", rr.message());
        return false;
    }

    const auto obs = nn::diagnostics::gpu_observation_snapshot();
    const size_t n_samples = ds->size();
    const size_t steps_per_ep = (n_samples + batch_size - 1) / batch_size;
    const double total_steps = static_cast<double>(steps_per_ep) * kBatchEpochs;
    const double total_sample_passes = static_cast<double>(n_samples) * kBatchEpochs;
    const double ms_per_step = total_run_ms / total_steps;
    const double ms_per_sample = total_run_ms / total_sample_passes;

    print(MES::_inf,
          "[t6r0-batch] backend={} bs={} epochs={} n_samples={} steps_per_ep={} "
          "total_run_ms={} ms_per_step={:.1f} ms_per_sample={:.1f} "
          "fence_wait_batch_tail={} weight_reupload_count={} "
          "seg_prologue_ms={} seg_compute_ms={} seg_close_drain_ms={} "
          "seg_opt_step_ms={} last_loss={:.4f}",
          backend_name, batch_size, kBatchEpochs, n_samples, steps_per_ep,
          total_run_ms, ms_per_step, ms_per_sample,
          rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail),
          obs.weight_reupload_count,
          nn::diagnostics::gpu_segment_ms().count("prologue_upload")
              ? nn::diagnostics::gpu_segment_ms().at("prologue_upload") : 0ull,
          nn::diagnostics::gpu_segment_ms().count("compute_batch")
              ? nn::diagnostics::gpu_segment_ms().at("compute_batch") : 0ull,
          nn::diagnostics::gpu_segment_ms().count("close_drain")
              ? nn::diagnostics::gpu_segment_ms().at("close_drain") : 0ull,
          nn::diagnostics::gpu_segment_ms().count("opt_step")
              ? nn::diagnostics::gpu_segment_ms().at("opt_step") : 0ull,
          rr.value().losses.empty() ? -1.f : rr.value().losses.back());
    return true;
}

// ── 用例：30 轮事件强制开启（GL 优先；失败不拦 DX12 用例）──
DEBUG_TEST_F(epoch_event_cost_fixture, epoch_events_force_on_gl) {
    auto ds_res = load_multi_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[t6r0-evt] 加载数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());
    print(MES::_inf, "[t6r0-evt] 数据集 size() = {}", ds->size());

    const bool ok = run_epoch_event_probe(rhi::backend_type::opengl, compute_device::RHI,
                                          "opengl", ds);
    DEBUG_EXPECT_TRUE(ok);
}

DEBUG_TEST_F(epoch_event_cost_fixture, epoch_events_force_on_dx12) {
    auto ds_res = load_multi_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[t6r0-evt] 加载数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());

    const bool ok = run_epoch_event_probe(rhi::backend_type::directx12, compute_device::RHI,
                                          "directx12", ds);
    DEBUG_EXPECT_TRUE(ok);
}

// ── 用例：batch 摊薄三档（GL）──
DEBUG_TEST_F(epoch_event_cost_fixture, batch_amortize_bs1_bs2_bs4_gl) {
    auto ds_res = load_multi_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[t6r0-batch] 加载数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());
    DEBUG_EXPECT_TRUE(ds->size() >= 4);  // 任务前提：多图 ≥4

    for (size_t bs : {size_t(1), size_t(2), size_t(4)}) {
        const bool ok = run_batch_arm(rhi::backend_type::opengl, compute_device::RHI,
                                      "opengl", bs, ds);
        DEBUG_EXPECT_TRUE(ok);
        if (!ok) return;
    }
}

// ── 用例：batch 摊薄三档（DX12）──
DEBUG_TEST_F(epoch_event_cost_fixture, batch_amortize_bs1_bs2_bs4_dx12) {
    auto ds_res = load_multi_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[t6r0-batch] 加载数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());
    DEBUG_EXPECT_TRUE(ds->size() >= 4);

    for (size_t bs : {size_t(1), size_t(2), size_t(4)}) {
        const bool ok = run_batch_arm(rhi::backend_type::directx12, compute_device::RHI,
                                      "directx12", bs, ds);
        DEBUG_EXPECT_TRUE(ok);
        if (!ok) return;
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
