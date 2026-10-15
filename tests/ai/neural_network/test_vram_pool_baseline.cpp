// test_vram_pool_baseline.cpp - 训练期显存水位 + 缓冲池统计逐 epoch 基线探针
//
// 目标（配合「GPU 负载不均衡 / 显存占用」两份审查报告的验证方法）：
//   在真实单图检测数据集（examples/ai_cli/tools/res/datasets/123.ndjson，1 类）上：
//   GL / DX12 各跑 30 轮 DAGTrainer 单端 GPU 训练（不做 CPU 对照），
//   训练前采 1 次（epoch=0 基线），训练中经 TrainConfig::on_epoch_end 每轮采 1 次。
//   每次采样输出一行固定前缀 [vram-baseline] 的 key=value 日志（Select-String 可稳定 grep）。
//
// 观测重点：
//   - 池 stats_summary 的 bytes 是否随训练单调爬升
//   - epoch 末（步末释放后）显存水位是否回落
//   - segment_ms / fence_wait_batch_tail / weight_reupload_count 累计增量
//
// 训练参数与 test_gpu_cpu_benchmark.cpp 的 run_train_bench 对齐
// （YOLOV8N_JSON、operator_fusion=false、epochs=30、bs=1、img 640、
//   lr 0.01 + warmup3 + cosine + seed42），保证与既有基线可比。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

// 关键：dag_trainer.h 必须在 dag_builder.h 之前，确保 loss_registry.h 先解析 ::runtime
#include "debug/test.hpp"
#include "rhi/force_register_all.h"
#include "rhi/buffer_pool.h"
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

// 真实单图检测数据集（相对仓库根目录，测试从仓库根运行）
const std::string kNdjsonPath = "examples/ai_cli/tools/res/datasets/123.ndjson";
constexpr int kEpochs = 30;         // 训练轮数（与 test_gpu_cpu_benchmark 对齐）
constexpr size_t kImgSize = 640;    // letterbox 目标尺寸（与 benchmark 对齐，loss 基线可比）

} // namespace

class vram_pool_baseline_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        nn::ensure_built_in_registered();
    }
    void tear_down() override {}
};

// 加载真实单图数据集（NDJSON→DetectDataset，num_classes=1）
static mylib::result<std::shared_ptr<nn::data::Dataset>> load_single_image_ds() {
    nn::data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = kNdjsonPath;
    ds_cfg.img_size = static_cast<int>(kImgSize);
    ds_cfg.download_images = true;
    return nn::registry::DatasetRegistry::create(ds_cfg);
}

// 单次水位采样：一行 [vram-baseline] key=value（查询失败字段打 -1，池未接入打 none）。
// 池摘要自带空格，加引号保证 value 边界；print 走 std::cout+flush，重定向落盘可靠。
static void sample_vram(const char* backend, int epoch) {
    auto& ctx = nn::compute::compute_context::instance();
    double used_mb = -1.0, total_mb = -1.0;
    int pct = -1;
    nn::compute::compute_context::vram_info vi;
    if (ctx.query_vram(vi)) {
        used_mb = static_cast<double>(vi.used_bytes) / (1024.0 * 1024.0);
        total_mb = static_cast<double>(vi.total_bytes) / (1024.0 * 1024.0);
        pct = vi.usage_pct;
    }
    std::string pool = "none";
    if (auto bp = ctx.buffer_pool()) {
        std::string summary = bp->stats_summary();
        if (!summary.empty()) pool = "\"" + summary + "\"";
    }
    const auto obs = nn::diagnostics::gpu_observation_snapshot();
    auto seg = [&obs](const char* key) -> uint64_t {
        auto it = obs.segment_ms.find(key);
        return it == obs.segment_ms.end() ? 0ull : it->second;
    };
    const uint64_t fence_bt = rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail);
    print(MES::_inf,
          "[vram-baseline] backend={} epoch={} vram_used_mb={:.1f} vram_total_mb={:.1f} "
          "vram_pct={} pool={} "
          "seg_prologue_upload_ms={} seg_compute_batch_ms={} seg_close_drain_ms={} "
          "seg_terminal_dl_ms={} seg_grad_epilogue_ms={} seg_cpu_taa_loss_ms={} "
          "seg_opt_step_ms={} fence_wait_batch_tail={} weight_reupload_count={}",
          backend, epoch, used_mb, total_mb, pct, pool,
          seg("prologue_upload"), seg("compute_batch"), seg("close_drain"),
          seg("terminal_dl"), seg("grad_epilogue"), seg("cpu_taa_loss"),
          seg("opt_step"), fence_bt, obs.weight_reupload_count);
}

// 30 轮单端 GPU 训练 + 逐 epoch 水位采样
static bool run_train_probe(rhi::backend_type bt, compute_device dev,
                            const char* backend_name,
                            const std::shared_ptr<nn::data::Dataset>& ds) {
    auto& ctx = nn::compute::compute_context::instance();
    // 单例跨用例复用：上一用例残留别的后端时先关掉，否则 initialize 静默忽略 preferred
    if (ctx.available() && ctx.backend() != bt) ctx.shutdown();
    if (!ctx.initialize(bt)) {
        print(MES::_err, "[vram-baseline] {} GPU 上下文初始化失败: {}",
              backend_name, ctx.last_error());
        return false;
    }

    // 开跑前清零观测（照抄 benchmark：本段计数从 0 起累计）
    nn::diagnostics::reset_gpu_telemetry();
    rhi::reset_fence_wait_count();
    if (ctx.available() && ctx.dispatcher()) ctx.dispatcher()->reset_uav_barrier_count();

    auto config = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    if (!config.ok()) {
        print(MES::_err, "[vram-baseline] 配置解析失败: {}", config.message());
        return false;
    }
    // 与 run_train_bench 对齐：训练端关算子融合，独立 conv/bn/silu 全链 GPU
    config.value().operator_fusion = false;

    nn::training::DAGTrainer trainer;
    auto build_res = trainer.build(config.value(), ds.get());
    if (!build_res.ok()) {
        print(MES::_err, "[vram-baseline] DAG 构建失败: {}", build_res.message());
        return false;
    }

    nn::training::TrainConfig cfg;
    cfg.epochs = kEpochs;
    cfg.batch_size = 1;
    // 训练超参与 test_gpu_cpu_benchmark 对齐（lr 0.01 + warmup3 + cosine → final 0.0001）
    cfg.learning_rate = 0.01f;
    cfg.seed = 42;
    cfg.lr_scheduler_type = "cosine";
    cfg.warmup_epochs = 3;
    cfg.warmup_lr = 0.001f;
    cfg.final_lr = 0.0001f;
    cfg.device = dev;

    int hook_fired = 0;
    cfg.on_epoch_end = [&](int done_epochs) {
        ++hook_fired;
        sample_vram(backend_name, done_epochs);
    };

    // epoch=0：训练前基线
    sample_vram(backend_name, 0);

    // ── R9 收口诊断：trainer.run 外层墙钟（含 run 内初始化/收尾）──
    const auto run_t0 = std::chrono::steady_clock::now();
    auto rr = trainer.run(*ds, cfg);
    const auto run_t1 = std::chrono::steady_clock::now();
    const auto total_run_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(run_t1 - run_t0).count());
    if (!rr.ok()) {
        print(MES::_err, "[vram-baseline] 训练失败: {}", rr.message());
        return false;
    }
    if (hook_fired != kEpochs) {
        print(MES::_err, "[vram-baseline] on_epoch_end 触发次数异常: {} != {}",
              hook_fired, kEpochs);
        return false;
    }
    // 首/末轮 loss 参考行（独立前缀，不污染 [vram-baseline] 计数）；
    // GL 末轮发散为已知基线现象，本探针不断言收敛
    if (!rr.value().losses.empty()) {
        print(MES::_inf, "[vram-summary] backend={} first_loss={:.4f} last_loss={:.4f}",
              backend_name, rr.value().losses.front(), rr.value().losses.back());
    }
    // ── R9 归因收口行：total_run − Σ全部分段键 = remainder ──
    // remainder ≈ run() 内 epoch 循环之外的初始化/收尾时间（权重初始化、批次加载、
    // 末段统计等）；新旧分段键把 epoch 循环拆得越全，remainder 占比越小。
    {
        const auto seg = nn::diagnostics::gpu_segment_ms();
        uint64_t seg_sum = 0;
        for (const auto& kv : seg) seg_sum += kv.second;
        const uint64_t rem = total_run_ms > seg_sum ? total_run_ms - seg_sum : 0ull;
        const double rem_pct = total_run_ms > 0
            ? 100.0 * static_cast<double>(rem) / static_cast<double>(total_run_ms)
            : 0.0;
        auto get = [&seg](const char* k) -> uint64_t {
            auto it = seg.find(k);
            return it == seg.end() ? 0ull : it->second;
        };
        print(MES::_inf,
              "[vram-attr] backend={} total_run_ms={} seg_sum_ms={} "
              "remainder_ms={} remainder_pct={:.1f} "
              "seg_fwd_overhead_ms={} seg_bwd_overhead_ms={} "
              "seg_batch_cpu_misc_ms={} seg_epoch_misc_ms={} "
              "seg_bwd_prologue_ms={} seg_bwd_gpu_core_ms={} "
              "seg_bwd_cpu_path_ms={} seg_bwd_drain_ms={} "
              "seg_bwd_grad_fetch_ms={} seg_bwd_old_channel_ms={} "
              "seg_bwd_cpu_compute_ms={}",
              backend_name, total_run_ms, seg_sum, rem, rem_pct,
              get("fwd_overhead"), get("bwd_overhead"),
              get("batch_cpu_misc"), get("epoch_misc"),
              get("bwd_prologue"), get("bwd_gpu_core"),
              get("bwd_cpu_path"), get("bwd_drain"),
              get("bwd_grad_fetch"), get("bwd_old_channel"),
              get("bwd_cpu_compute"));
    }
    return true;
}

DEBUG_TEST_F(vram_pool_baseline_fixture, train_30_epochs_gl) {
    auto ds_res = load_single_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[vram-baseline] 加载真实数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());
    print(MES::_inf, "[vram-summary] 真实单图检测数据集 size() = {}", ds->size());

    const bool ok = run_train_probe(rhi::backend_type::opengl, compute_device::RHI,
                                    "opengl", ds);
    DEBUG_EXPECT_TRUE(ok);
}

DEBUG_TEST_F(vram_pool_baseline_fixture, train_30_epochs_dx12) {
    auto ds_res = load_single_image_ds();
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[vram-baseline] 加载真实数据集失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());
    print(MES::_inf, "[vram-summary] 真实单图检测数据集 size() = {}", ds->size());

    const bool ok = run_train_probe(rhi::backend_type::directx12, compute_device::RHI,
                                    "directx12", ds);
    DEBUG_EXPECT_TRUE(ok);
}

int main(int argc, char** argv) {
    // 传入 init 返回的 config：不传则 --debug_filter/--debug_list_tests 被静默忽略
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
