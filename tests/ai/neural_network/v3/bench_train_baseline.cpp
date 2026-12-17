// bench_train_baseline.cpp - T6 三臂训练基线 + X4 执行形态 + X6 拷贝读数 + D 自产模型
//
// 方案：docs/compose/plans/2026-12-12-v3执行器train变体生产化.md §6 T6。
//
// 测量协议（固定；T7/T8 沿用同一口径，改动须在检查点登记）：
//   数据集：examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8
//           （instances.json + images，真实 jpg/标注）
//   取样：数据集 train 划分（Dataset::indices_by_split("train")）的
//         前 128 个，顺序即数据集内部样本序，不洗牌
//   画布 img_size=640，batch=4，seed=42，epochs=1
//   网络：yolov8n 预设（AI/neural_network/config/yolov8_presets.h 的 YOLOV8N_JSON，
//         与 examples/model 交付程序的 MODEL_PRESETS[0] 同一份字符串）
//   三臂：v1 CPU / v1 DX12（device=RHI）/ v3 CPU，各自 1 epoch × 3 次
//   读数：epoch 墙钟、ms/image（= 总时长 / 样本数）、s/epoch；3 次原始值 + 中位 + 极差
//
// 协议偏差（必读，已登记进 T6 检查点）：
//   · v1 的批序由 v1 DataLoader 固定 shuffle=true（dag_trainer.cpp:677，v1 冻结，
//     没有关闭开关）⇒ v1 臂 shuffle=true；v3 臂按协议 shuffle=false。批序不影响
//     单图耗时口径。
//   · v1 CPU 的输入加载（DataLoader::load_batches）在计时区间内（epoch 墙钟口径
//     含数据加载），与 v3 的逐样本 get 口径同属「含数据」。
//
// v1dx12 臂（本臂唯一需要设备前建的一臂）：
//   dag_trainer.cpp:707 的 use_gpu 只看 cfg.device == compute_device::RHI，不查
//   compute_context 是否 available ⇒ 设备缺失时 GPU 分支整段被跳过、计算静默落在
//   CPU，读数与 CPU 臂逐位相同且不报错（T6 那次 v1dx12 读数无效就是这个原因）。
//   故本臂在训练前按 examples/model/train/start_training.cpp:59-81 的 v1 训练体写法
//   真建设备（force_register_all → 复用或 initialize(directx12)），并逐行打印
//   [dx12-evidence] 证据（available/backend/device/适配器名，测量前与测量后各一次）。
//   缺证据行或 backend 不是 directx12 ⇒ 本臂读数无效，不得登记为 DX12。
//   两臂唯一差异 = 计算设备：autocast 恒 false（fp32），operator_fusion 恒 false，
//   batch=4、128 图；与 fp16 口径（batch=10/fp16）的读数不可相除。
//
// v3dx12 臂（T8 一期追加）：设备前置与证据行同 v1dx12 臂；与 v3cpu 臂的唯一差异 =
//   计算设备（opts.train.device）。训练后打印 [v3-gpu-evidence] 一行路由/回退计数，
//   并把独立产物写 build\t8_gpu\v3_train_gpu_bench_v3dx12.csv。
//
// 运行（build 工具构建，定向 target）：
//   cmake --build build --config Release --target bench_train_baseline
//   build\tests\Release\neural_network\bench_train_baseline.exe <mode> [runs]
//   mode = probe | v1cpu | v1dx12 | v3cpu | v3dx12 | copies | selfprod
//   无参 = 只打印协议与数据集信息（不跑训练，CTest 注册用）
//
// 为什么 v1 臂要走本程序：v1 的 CLI/配置面没有「样本数上限」，无法把一次训练限制在
// 128 张；本程序用 Dataset 子集包装器把同一批 128 张交给 v1 DAGTrainer，其余配置口径
// 与 examples/model 的 v1 训练体一致。

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "rhi/force_register_all.h"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v1data = ::AI::neural_network::data;
namespace v1train = ::AI::neural_network::training;
namespace v3 = ::AI::neural_network::v3;
namespace v3run = ::AI::neural_network::v3::run;
namespace v3train = ::AI::neural_network::v3::train;

namespace {

// ── 固定协议参数 ─────────────────────────────────────────────────────────────
constexpr std::size_t kProtocolSamples = 128;
constexpr int kProtocolImg = 640;
constexpr std::size_t kProtocolBatch = 4;
constexpr unsigned kProtocolSeed = 42;
constexpr int kProtocolEpochs = 1;

// T8 修复轮 B1（方案 :199 趋势门）：缺省协议不变（1 epoch）。环境变量 MYLIB_T8_EPOCHS
// 只覆盖 v3 两臂的 epoch 数（用于多 epoch loss 曲线取证），不改变任何训练语义、不改
// v1 臂（v1 固定 kProtocolEpochs）、不改缺省协议行。非法值或未设 = 缺省 1。
int protocol_epochs() {
    const char* raw = std::getenv("MYLIB_T8_EPOCHS");
    if (raw == nullptr || raw[0] == '\0') return kProtocolEpochs;
    char* end = nullptr;
    const long v = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || v < 1 || v > 100) return kProtocolEpochs;
    return static_cast<int>(v);
}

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
    return cands.front().string();
}

const std::string& dataset_annotations() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/annotations/"
        "instances.json");
    return p;
}

const std::string& dataset_images() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/images");
    return p;
}

// ── 128 张子集包装器（v1 臂用；v3 臂用 max_train_samples 达到同一子集）──────────
class subset_dataset final : public v1data::Dataset {
public:
    subset_dataset(const v1data::Dataset& base, std::vector<std::size_t> map)
        : base_(base), map_(std::move(map)) {}

    std::size_t size() const override { return map_.size(); }

    mylib::result<v1data::Sample> get(std::size_t index) const override {
        if (index >= map_.size()) {
            return mylib::result<v1data::Sample>::failure(
                mylib::error_code::invalid_argument, "subset_dataset: 下标越界");
        }
        return base_.get(map_[index]);
    }

    std::vector<std::size_t> indices_by_split(const std::string& split) const override {
        if (split != "train") return {};
        std::vector<std::size_t> out(map_.size());
        std::iota(out.begin(), out.end(), std::size_t(0));
        return out;
    }

    const std::vector<std::string>& class_names() const override {
        return base_.class_names();
    }

private:
    const v1data::Dataset& base_;
    std::vector<std::size_t> map_;
};

struct loaded_data {
    std::unique_ptr<v1data::DetectDataset> ds;
    std::vector<std::size_t> train_idx;  // train 划分前 N 个（数据集内部顺序）
};

loaded_data load_real_dataset(std::size_t samples) {
    loaded_data out;
    auto dsr = v1data::DetectDataset::load_coco(dataset_annotations(), dataset_images(),
                                                /*split_filter=*/"", kProtocolImg,
                                                /*cache_size=*/8);
    if (!dsr.ok()) {
        std::cerr << "[baseline] 数据集加载失败: " << dsr.message() << std::endl;
        return out;
    }
    out.ds = std::make_unique<v1data::DetectDataset>(std::move(dsr).value());
    out.train_idx = out.ds->indices_by_split("train");
    if (out.train_idx.empty()) {
        out.train_idx.resize(out.ds->size());
        std::iota(out.train_idx.begin(), out.train_idx.end(), std::size_t(0));
    }
    if (out.train_idx.size() > samples) out.train_idx.resize(samples);
    return out;
}

NetworkConfig load_yolov8n(int nc) {
    auto r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!r.ok()) {
        std::cerr << "[baseline] 预设解析失败: " << r.message() << std::endl;
        return NetworkConfig();
    }
    NetworkConfig net = std::move(r).value();
    // 训练态不融合（v1/v3 训练配置同款）；预设的 detect_head num_classes 是 auto，
    // 这里按数据集类别名显式钉住（与 test_yolov8_batch_train 的做法一致：不依赖
    // build 期的数据集推断分支）。
    net.operator_fusion = false;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc;
    }
    return net;
}

v3train::TrainerOptions make_v3_opts(int epochs, bool shuffle, compute::compute_device dev,
                                     const std::string& gpu_diag_csv = std::string()) {
    v3train::TrainerOptions opts;
    opts.train = v3train::sample_scope_train_config();
    opts.train.epochs = epochs;
    opts.train.batch_size = kProtocolBatch;
    opts.train.seed = static_cast<unsigned>(kProtocolSeed);
    opts.train.optimizer = "sgd";
    opts.train.momentum = 0.937f;
    opts.train.weight_decay = 0.0005f;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.log = false;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.evaluate_val = false;
    // T8 一期：v3dx12 臂的唯一变量 = 计算设备（其余与 v3cpu 臂逐字相同）
    opts.train.device = dev;
    opts.img_size = kProtocolImg;
    opts.shuffle = shuffle;
    opts.max_train_samples = kProtocolSamples;
    opts.gpu_diag_csv = gpu_diag_csv;
    return opts;
}

v1train::TrainConfig make_v1_cfg(compute::compute_device dev) {
    v1train::TrainConfig cfg;
    cfg.epochs = kProtocolEpochs;
    cfg.batch_size = kProtocolBatch;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.seed = kProtocolSeed;
    cfg.optimizer = "sgd";
    cfg.learning_rate = 0.02f;
    cfg.momentum = 0.937f;
    cfg.weight_decay = 0.0005f;
    cfg.max_grad_norm = 10.0f;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0f;
    cfg.final_lr = 0.0f;
    cfg.device = dev;
    cfg.val_interval = 0;
    cfg.visualize = false;
    cfg.test_on_finish = false;
    cfg.report_cfg.enabled = false;
    cfg.autocast = false;
    return cfg;
}

struct arm_result {
    bool ok = false;
    double seconds = 0.0;
    std::size_t samples = 0;
    float loss = 0.0f;
    std::string note;
};

// 池按需初始化：照交付程序 examples/model/main.cpp:35-38 的生产配方——无参 init，
// 核心线程 = 单源逻辑线程数（runtime::device::logical_thread_count），最大线程数 =
// 2 倍核心（thread_pool.cpp:632），亲和性按默认开启。v1 臂不调本函数：它的池由
// DagBuilder 建立的 RuntimeScheduler::init 建起，同样从逻辑线程数起算（不是 16/32）。
// T6 基线用的是 hw/2 核心、2 倍最大的测量配方（16/32），那是本文件自定的，不是交付
// 程序的配方；T7 的 C2 把它改成生产配方，使 v1 与 v3 两臂在同一套执行面上比较。
void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    pool.init();
}

// 设备前置与证据行（定义在本节之后，v1 臂同源）；v3 臂先声明再调用：
bool dx12_device_ready();
void print_dx12_evidence(const char* stage);

// ── v3 臂 ───────────────────────────────────────────────────────────────────
// dev=RHI（v3dx12 臂）：设备真建与证据行同 v1dx12 臂（同一份 dx12_device_ready /
// print_dx12_evidence），设备没建成即返回失败，绝不把 CPU 读数当 DX12 报数。
arm_result run_v3(const loaded_data& data, bool shuffle,
                  compute::compute_device dev = compute::compute_device::CPU,
                  const std::string& gpu_diag_csv = std::string()) {
    arm_result r;
    ensure_pool();
    if (dev == compute::compute_device::RHI) {
        if (!dx12_device_ready()) {
            r.note = "dx12 设备未建立（见 [dx12-evidence] 行）";
            return r;
        }
        print_dx12_evidence("pre_v3");
    }
    const int nc = static_cast<int>(data.ds->class_names().size());
    NetworkConfig net = load_yolov8n(nc > 0 ? nc : 2);
    if (net.operators.empty()) return r;
    v3train::TrainerOptions opts = make_v3_opts(protocol_epochs(), shuffle, dev, gpu_diag_csv);
    opts.max_train_samples = data.train_idx.size();
    auto tr = v3train::Trainer::create(net, *data.ds, opts.train, opts);
    if (!tr.ok()) {
        r.note = "create: " + tr.message();
        return r;
    }
    if (!tr.value()->valid()) {
        r.note = "invalid: " + tr.value()->error();
        return r;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto fit = tr.value()->fit();
    const auto t1 = std::chrono::steady_clock::now();
    if (!fit.ok()) {
        r.note = "fit: " + fit.message();
        return r;
    }
    r.seconds = std::chrono::duration<double>(t1 - t0).count();
    r.samples = fit.value().empty() ? 0 : fit.value().back().train_samples;
    r.loss = fit.value().empty() ? 0.0f : fit.value().back().train_loss;
    const char* arm_name = (dev == compute::compute_device::RHI) ? "v3dx12" : "v3cpu";
    // 逐 epoch loss 曲线（T8 修复轮 B1）：epoch 日志来自 Trainer::fit 的 EpochStats
    // 历史（fit 内部 train_epoch 逐轮推进学习率/优化器状态，不是重复调用单 epoch）。
    for (const auto& es : fit.value()) {
        std::cout << "[v3-epoch] arm=" << arm_name
                  << " epoch=" << es.epoch
                  << " train_loss=" << es.train_loss
                  << " epoch_s=" << es.seconds
                  << " batches=" << es.batches
                  << " samples=" << es.train_samples
                  << " lr=" << es.lr << std::endl;
    }
    // A2 硬门证据：显式打印 NaN/非有限梯度计数（不只看 loss 数值）。多 epoch 时
    // 是所有 epoch 的累计值（epoch_nan_batches 为含非有限梯度的批次数）。
    if (!fit.value().empty()) {
        std::uint64_t nan_grad = 0;
        std::size_t nan_batches = 0;
        for (const auto& es : fit.value()) {
            nan_grad += es.nan_grad_count;
            nan_batches += es.nan_batches;
        }
        std::cout << "[v3-nan] arm=" << arm_name
                  << " nan_grad_count=" << nan_grad
                  << " nan_batches=" << nan_batches
                  << " samples=" << fit.value().back().train_samples
                  << " epochs=" << fit.value().size() << std::endl;
    }
    if (dev == compute::compute_device::RHI) {
        // 路由/回退计数：GPU 训练有没有真的走 GPU、回退了多少，都以这一行为准
        std::cout << "[v3-gpu-evidence] " << tr.value()->gpu_stats().summary() << std::endl;
        print_dx12_evidence("post_v3");
    }
    // A1 批维栈化证据行：本臂走的是批化还是逐样本、支持集是什么、回退了多少节点。
    // 回退必须非静默——这一行就是它的读数来源（与 [v3-gpu-evidence] 同地位）。
    {
        const auto& bs = tr.value()->session()->batch_stats();
        std::cout << "[v3-batch-evidence] " << bs.summary()
                  << " env_MYLIB_V3_TRAIN_BATCH="
                  << (v3run::TrainSession::batch_enabled() ? "1" : "0") << std::endl;
        std::cout << "[v3-batch-support] "
                  << tr.value()->session()->batch_support_summary() << std::endl;
        // 逐节点回退原因的可读读者：计数之外把每个回退节点的原因列出来，回退不静默。
        {
            const auto& bstats = tr.value()->session()->batch_stats();
            const auto& bnodes = tr.value()->plan()->plan.nodes;
            std::size_t fallback_printed = 0;
            for (std::size_t ni = 0;
                 bstats.batched && ni < bstats.batch_native.size() && ni < bnodes.size(); ++ni) {
                if (bstats.batch_native[ni]) continue;
                const std::string reason =
                    (ni < bstats.batch_reason.size()) ? bstats.batch_reason[ni] : std::string();
                std::cout << "[v3-batch-reason] node=" << ni
                          << " op=" << bnodes[ni].op_key
                          << " reason=" << (reason.empty() ? std::string("<empty>") : reason)
                          << std::endl;
                ++fallback_printed;
            }
            std::cout << "[v3-batch-reason-summary] printed=" << fallback_printed
                      << " batch_fallback_nodes=" << bstats.batch_fallback_nodes << std::endl;
        }
    }
    r.ok = r.samples > 0;
    if (!r.ok) r.note = "0 样本";
    return r;
}

// ── v1 臂 ───────────────────────────────────────────────────────────────────
// DX12 设备真建（v1dx12 臂的唯一前置）：口径照 examples/model/train/
// start_training.cpp:59-81 的 v1 训练体 —— force_register_all，已初始化则复用，否则
// initialize(directx12)；失败即返回 false，本轮不做测量（绝不降级当 DX12 报数）。
// initialize(directx12) 内部允许 dx12->GL 回退，故这里再硬校验一次 backend：
// 回退到 GL 时设备虽在，却不是 DX12，不得登记为 DX12 读数。
bool dx12_device_ready() {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    if (ctx.available()) {
        std::cout << "[dx12-evidence] 上下文已初始化，复用现有设备" << std::endl;
    } else if (!ctx.initialize(rhi::backend_type::directx12)) {
        std::cout << "[dx12-evidence][fail] initialize(directx12) 失败: " << ctx.last_error()
                  << std::endl;
        return false;
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[dx12-evidence][fail] 后端不是 directx12（实际 "
                  << compute::backend_label(ctx.backend())
                  << "）⇒ 本读数不得登记为 DX12" << std::endl;
        return false;
    }
    return true;
}

// 独立于库内日志格式的设备证据（六项）：available、backend、device 指针、适配器名
// （设备自报 device_info 与上下文缓存的 limits 两处）、feature level、队列/SSBO 上限。
void print_dx12_evidence(const char* stage) {
    auto& ctx = compute::compute_context::instance();
    rhi::device_info info{};
    bool info_ok = false;
    if (ctx.device()) {
        try {
            info = ctx.device()->get_device_info();
            info_ok = true;
        } catch (...) {
        }
    }
    std::cout << "[dx12-evidence] stage=" << stage
              << " available=" << (ctx.available() ? "true" : "false")
              << " backend=" << compute::backend_label(ctx.backend())
              << " device=" << (ctx.device() ? "non-null" : "null")
              << " info_ok=" << (info_ok ? "true" : "false")
              << " device_name=\"" << info.device_name << "\""
              << " cached_device_name=\"" << ctx.device_limits().device_name << "\""
              << " feature_level=" << info.feature_level
              << " compute_queue=" << info.compute_queue_count
              << " ssbo=" << info.max_storage_buffer_size << std::endl;
}

arm_result run_v1(const loaded_data& data, compute::compute_device dev) {
    arm_result r;
    const bool dx12_arm = (dev == compute::compute_device::RHI);
    if (dx12_arm) {
        if (!dx12_device_ready()) {
            r.note = "dx12 设备未建立（见 [dx12-evidence] 行）";
            return r;
        }
        print_dx12_evidence("pre");
    }
    const int nc = static_cast<int>(data.ds->class_names().size());
    NetworkConfig net = load_yolov8n(nc > 0 ? nc : 2);
    if (net.operators.empty()) return r;
    subset_dataset sub(*data.ds, data.train_idx);
    v1train::DAGTrainer v1;
    // 传数据集：预设的 num_classes 走 auto 分支，必须由数据集类别名解析（否则
    // detect_head 被 DAGTrainer 以 num_classes=-1 移除，训练在 c2f 反向上失败）
    auto built = v1.build(net, &sub);
    if (!built.ok()) {
        r.note = "build: " + built.message();
        return r;
    }
    const auto cfg = make_v1_cfg(dev);
    const auto t0 = std::chrono::steady_clock::now();
    auto ran = v1.run(sub, cfg);
    const auto t1 = std::chrono::steady_clock::now();
    // 测量后证据：训练全程设备未掉线（available 仍为 true）才算本读数有效
    if (dx12_arm) print_dx12_evidence("post");
    if (!ran.ok()) {
        r.note = "run: " + ran.message();
        return r;
    }
    if (!ran.value().ok) {
        r.note = "run: " + ran.value().message;
        return r;
    }
    r.seconds = std::chrono::duration<double>(t1 - t0).count();
    r.samples = data.train_idx.size();
    r.loss = (!ran.value().losses.empty()) ? ran.value().losses.back() : 0.0f;
    r.ok = true;
    return r;
}

struct arm_stats {
    std::vector<double> seconds;
    std::vector<double> ms_per_image;
    std::vector<float> losses;
};

void print_stats(const char* arm, const arm_stats& st, std::size_t samples) {
    if (st.seconds.empty()) {
        std::cout << "[baseline] arm=" << arm << " 无有效读数" << std::endl;
        return;
    }
    std::vector<double> sorted = st.seconds;
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[sorted.size() / 2];
    const double min_s = sorted.front();
    const double max_s = sorted.back();
    std::vector<double> ms_sorted = st.ms_per_image;
    std::sort(ms_sorted.begin(), ms_sorted.end());
    const double ms_median = ms_sorted[ms_sorted.size() / 2];
    std::cout << "[baseline][summary] arm=" << arm << " samples=" << samples
              << " runs=" << st.seconds.size() << " s_epoch_raw=";
    for (std::size_t i = 0; i < st.seconds.size(); ++i) {
        std::cout << (i ? "," : "") << st.seconds[i];
    }
    std::cout << " s_epoch_median=" << median << " s_epoch_min=" << min_s
              << " s_epoch_max=" << max_s << " spread=" << (max_s - min_s)
              << " ms_image_raw=";
    for (std::size_t i = 0; i < st.ms_per_image.size(); ++i) {
        std::cout << (i ? "," : "") << st.ms_per_image[i];
    }
    std::cout << " ms_image_median=" << ms_median << " losses=";
    for (std::size_t i = 0; i < st.losses.size(); ++i) {
        std::cout << (i ? "," : "") << st.losses[i];
    }
    std::cout << std::endl;
}

int bench_arm(const char* arm, int runs) {
    const std::size_t samples = kProtocolSamples;
    loaded_data data = load_real_dataset(samples);
    if (!data.ds) return 1;
    std::cout << "[baseline] dataset samples=" << data.ds->size()
              << " train_split=" << data.train_idx.size() << " take=" << samples
              << " img=" << kProtocolImg << " batch=" << kProtocolBatch
              << " seed=" << kProtocolSeed << " epochs=" << protocol_epochs() << std::endl;
    arm_stats st;
    const std::string arm_key(arm);
    if (arm_key == "v1dx12") {
        std::cout << "[baseline][note] arm=v1dx12 口径: autocast=false(fp32)、"
                     "operator_fusion=false、batch=" << kProtocolBatch << "、"
                  << samples << " 图；与 v1cpu 臂的唯一差异 = 计算设备。"
                     "本次不是 fp16 口径（batch=10/640/fp16 的约 4.5 s/批读数不可与本次相除）。"
                  << std::endl;
    }
    if (arm_key == "v3dx12") {
        std::cout << "[baseline][note] arm=v3dx12 口径: 与 v3cpu 臂逐字相同的配置，"
                     "唯一差异 = opts.train.device=RHI（fp32，无 autocast，无 fp16）。"
                  << std::endl;
    }
    for (int i = 0; i < runs; ++i) {
        arm_result r;
        const std::string key(arm);
        if (key == "v1cpu") {
            r = run_v1(data, compute::compute_device::CPU);
        } else if (key == "v1dx12") {
            r = run_v1(data, compute::compute_device::RHI);
        } else if (key == "v3cpu") {
            r = run_v3(data, /*shuffle=*/false, compute::compute_device::CPU);
        } else if (key == "v3dx12") {
            // 诊断产物写到 build\t8_gpu\（目录不存在就地创建）。同臂覆盖同名文件：
            // 目录里那一份永远对应「最近一次运行」，调用方负责保留日志。
            std::error_code ec;
            std::filesystem::create_directories("build\\t8_gpu", ec);
            r = run_v3(data, /*shuffle=*/false, compute::compute_device::RHI,
                       "build\\t8_gpu\\v3_train_gpu_bench_v3dx12.csv");
        } else {
            std::cerr << "[baseline] 未知臂: " << arm << std::endl;
            return 2;
        }
        if (!r.ok) {
            std::cout << "[baseline][fail] arm=" << arm << " run=" << (i + 1)
                      << " reason=" << r.note << std::endl;
            continue;
        }
        const double ms = r.seconds * 1000.0 / static_cast<double>(r.samples);
        st.seconds.push_back(r.seconds);
        st.ms_per_image.push_back(ms);
        st.losses.push_back(r.loss);
        std::cout << "[baseline][run] arm=" << arm << " run=" << (i + 1)
                  << " samples=" << r.samples << " epoch_s=" << r.seconds
                  << " ms_per_image=" << ms << " loss=" << r.loss
                  << " epochs=" << ((key == "v3cpu" || key == "v3dx12") ? protocol_epochs()
                                                                        : kProtocolEpochs)
                  << std::endl;
    }
    print_stats(arm, st, samples);
    return st.seconds.empty() ? 1 : 0;
}

// ── X6：det 级深拷贝成本（不改训练路径，只量拷贝本身）─────────────────────────
int bench_copies(int runs) {
    loaded_data data = load_real_dataset(kProtocolSamples);
    if (!data.ds) return 1;
    const int nc = static_cast<int>(data.ds->class_names().size());
    NetworkConfig net = load_yolov8n(nc > 0 ? nc : 2);
    v3train::TrainerOptions opts =
        make_v3_opts(kProtocolEpochs, false, compute::compute_device::CPU);
    opts.max_train_samples = 4;  // 装配计划即可，不跑训练
    auto tr = v3train::Trainer::create(net, *data.ds, opts.train, opts);
    if (!tr.ok() || !tr.value()->valid()) {
        std::cerr << "[copies] Trainer 装配失败（取不到 det 布局）" << std::endl;
        return 1;
    }
    const std::size_t det_size = tr.value()->bridge()->expected_pred_size();
    const double det_mb = static_cast<double>(det_size) * sizeof(float) / (1024.0 * 1024.0);
    std::cout << "[copies] det_elems=" << det_size << " det_MB=" << det_mb
              << " (nc=" << tr.value()->num_classes() << " reg_max=" << tr.value()->reg_max()
              << " img=" << tr.value()->img_size() << ")" << std::endl;

    std::vector<float> src(det_size);
    for (std::size_t i = 0; i < det_size; ++i) {
        src[i] = static_cast<float>((i * 37) % 251) / 251.0f;
    }
    Tensor det({1, det_size}, core::aligned_vector<float>(src.begin(), src.end()));
    const int iters = 20;
    double copy_ms = 0.0;
    double dpred_ms = 0.0;
    for (int r = 0; r < runs; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            Tensor cp = det;  // 与 Trainer::forward_det 的返回同形（整张 det 深拷贝）
            if (cp.size() != det_size) return 1;
        }
        const auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            // 与 LossBridge::step_sample 的 dpred.assign 同形（det 级 float 向量拷贝）
            std::vector<float> dpred(det.values().begin(), det.values().end());
            if (dpred.size() != det_size) return 1;
        }
        const auto t2 = std::chrono::steady_clock::now();
        copy_ms +=
            std::chrono::duration<double>(t1 - t0).count() * 1000.0 / static_cast<double>(iters);
        dpred_ms +=
            std::chrono::duration<double>(t2 - t1).count() * 1000.0 / static_cast<double>(iters);
    }
    copy_ms /= static_cast<double>(runs);
    dpred_ms /= static_cast<double>(runs);
    const double per_sample = copy_ms * 2.0 + dpred_ms;  // 3 处 det 级深拷贝
    std::cout << "[copies][summary] tensor_copy_ms=" << copy_ms
              << " dpred_copy_ms=" << dpred_ms << " per_sample_3copies_ms=" << per_sample
              << " total_128_ms=" << per_sample * static_cast<double>(kProtocolSamples)
              << std::endl;
    return 0;
}

// ── D：v3 训练体产自产模型（小样本 1 epoch）→ ONNX-only ───────────────────────
// 画布取 640：与 examples/model 推理路径强制的 640 输入一致。若用 64 训练再导出，
// 按训练画布推导的 det 布局（scale_sizes）与 640 运行期输出元素数不符，后处理会
// 确定性失败（V3P1001）——那是画布口径问题，不是加载链路问题。
NetworkConfig make_selfprod_net() {
    constexpr int kImg = 640;
    constexpr int kNc = 2;
    constexpr int kRegMax = 16;
    NetworkConfig net;
    net.name = "t6-selfprod";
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
    // 五级 stride-2 下采样链（640 → 320/160/80/40/20）：det 取 stride 8/16/32 三级。
    // 必须用标准 stride：非标准 stride 的 det 布局元数据不随 ONNX 往返（导出侧 4/8/16
    // 的 scale_sizes 在回读后被按 8/16/32 重算），推理端后处理会确定性失败 V3P1001。
    net.operators.push_back(conv("stem", 3, 8, 2));
    net.operators.push_back(bn("stem_bn", 8));
    net.operators.push_back(silu("stem_silu"));
    net.operators.push_back(conv("s4", 8, 8, 2));
    net.operators.push_back(bn("s4_bn", 8));
    net.operators.push_back(silu("s4_silu"));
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
    head.params["strides"] = std::vector<int>{8, 16, 32};
    head.params["num_classes"] = kNc;
    net.operators.push_back(head);
    net.connections.push_back({"stem", "stem_bn", -1});
    net.connections.push_back({"stem_bn", "stem_silu", -1});
    net.connections.push_back({"stem_silu", "s4", -1});
    net.connections.push_back({"s4", "s4_bn", -1});
    net.connections.push_back({"s4_bn", "s4_silu", -1});
    net.connections.push_back({"s4_silu", "p3", -1});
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

int run_selfprod(const std::string& out_root) {
    namespace fs = std::filesystem;
    constexpr int kImg = 640;
    auto dsr = v1data::DetectDataset::load_coco(dataset_annotations(), dataset_images(),
                                                /*split_filter=*/"", kImg,
                                                /*cache_size=*/8);
    if (!dsr.ok()) {
        std::cerr << "[selfprod] 数据集加载失败: " << dsr.message() << std::endl;
        return 1;
    }
    auto ds = std::move(dsr).value();
    auto idx = ds.indices_by_split("train");
    if (idx.empty()) {
        idx.resize(ds.size());
        std::iota(idx.begin(), idx.end(), std::size_t(0));
    }
    if (idx.size() > 4) idx.resize(4);
    subset_dataset sub(ds, idx);
    const std::string name = "t6-selfprod";
    const fs::path dir = fs::path(out_root) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    v3train::TrainerOptions opts;
    opts.train = v3train::sample_scope_train_config();
    opts.train.epochs = 1;
    opts.train.batch_size = 2;
    opts.train.seed = 42;
    opts.train.optimizer = "sgd";
    opts.train.momentum = 0.0f;
    opts.train.weight_decay = 0.0f;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.log = false;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.evaluate_val = false;
    opts.train.device = compute::compute_device::CPU;
    opts.img_size = kImg;
    opts.shuffle = false;
    opts.max_train_samples = 0;

    auto tr = v3train::Trainer::create(make_selfprod_net(), sub, opts.train, opts);
    if (!tr.ok()) {
        std::cerr << "[selfprod] create 失败: " << tr.message() << std::endl;
        return 1;
    }
    if (!tr.value()->valid()) {
        std::cerr << "[selfprod] Trainer 无效: " << tr.value()->error() << std::endl;
        return 1;
    }
    auto fit = tr.value()->fit();
    if (!fit.ok()) {
        std::cerr << "[selfprod] fit 失败: " << fit.message() << std::endl;
        return 1;
    }
    std::cout << "[selfprod] epoch=" << fit.value().front().epoch
              << " train_loss=" << fit.value().front().train_loss
              << " samples=" << fit.value().front().train_samples << std::endl;

    // class_name.txt（与 v1/demo 同格式：逐行类名）
    {
        std::ofstream ofs(dir / "class_name.txt", std::ios::trunc | std::ios::binary);
        for (const auto& n : ds.class_names()) ofs << n << "\n";
    }

    // 导出：registry/计划元数据按编译结果填
    ::AI::neural_network::ensure_built_in_registered();
    v3::registry::Registry reg;
    v3::compile::ensure_builtin_registered(reg);
    v3::frontend::OnnxExportOptions eopts;
    eopts.input_dims = {1, 3, kImg, kImg};
    eopts.rule_set_version = reg.rule_set_version();
    const v3train::TrainPlan* plan = tr.value()->plan();
    if (plan == nullptr) {
        std::cerr << "[selfprod] 计划为空" << std::endl;
        return 1;
    }
    eopts.bitmap_version = plan->plan.bitmap_version;
    eopts.bitmap_hash = plan->plan.bitmap_version;
    v3::frontend::OnnxExportReport report;
    const fs::path onnx_path = dir / (name + ".onnx");
    auto ex = tr.value()->save_onnx(onnx_path, eopts, &report);
    if (!ex.ok()) {
        std::cerr << "[selfprod] save_onnx 失败: " << ex.message() << std::endl;
        return 1;
    }
    std::cout << "[selfprod] artifact dir=" << dir.string()
              << " nodes=" << report.nodes << " init=" << report.initializers
              << " elems=" << report.elements << " custom=" << report.custom_nodes
              << " onnx_bytes=" << fs::file_size(onnx_path, ec) << std::endl;

    // 产物清单（应恰为 class_name.txt + <name>.onnx，无 _config.json）
    std::vector<std::string> names;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.is_regular_file()) names.push_back(e.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    std::cout << "[selfprod] inventory=";
    for (std::size_t i = 0; i < names.size(); ++i) std::cout << (i ? "," : "") << names[i];
    std::cout << std::endl;
    return 0;
}

void print_protocol() {
    std::cout << "protocol: dataset=weeds-and-crop-detection-v20v1iyolov8 take=128(img train split "
                 "first 128) img=640 batch=4 seed=42 epochs=1 net=yolov8n preset\n"
                 "modes: probe | v1cpu | v1dx12 | v3cpu | v3dx12 | copies | selfprod   (arg2=runs, "
                 "default 3; selfprod arg2=out_root); v3 arms only: env MYLIB_T8_EPOCHS=<1..100> "
                 "overrides epoch count for loss-curve evidence (default 1)" << std::endl;
}

}  // namespace

int main(int argc, char** argv) {
    print_protocol();
    if (argc < 2) return 0;
    const std::string mode = argv[1];
    int runs = 3;
    if (argc >= 3 && mode != "selfprod") {
        runs = std::max(1, std::atoi(argv[2]));
    }
    if (mode == "probe") {
        loaded_data data = load_real_dataset(kProtocolSamples);
        if (!data.ds) return 1;
        std::cout << "[probe] dataset size=" << data.ds->size()
                  << " classes=" << data.ds->class_names().size()
                  << " train_take=" << data.train_idx.size()
                  << " annotations=" << dataset_annotations() << std::endl;
        // 单样本取数成本（含真实 jpg 解码 + 640 画布缩放）
        const auto t0 = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < 4 && i < data.train_idx.size(); ++i) {
            auto s = data.ds->get(data.train_idx[i]);
            if (!s.ok()) {
                std::cout << "[probe] get 失败: " << s.message() << std::endl;
                return 1;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        std::cout << "[probe] 4 samples decode_ms="
                  << std::chrono::duration<double>(t1 - t0).count() * 1000.0 << std::endl;
        return 0;
    }
    if (mode == "copies") return bench_copies(std::max(1, runs));
    if (mode == "selfprod") {
        const std::string out = (argc >= 3)
                                    ? std::string(argv[2])
                                    : std::string("examples/model/res/models");
        return run_selfprod(out);
    }
    return bench_arm(mode.c_str(), std::max(1, runs));
}
