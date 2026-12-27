// train_profile_probe.cpp - T8 训练调试层开态性能采证探针（2026-12-16 追加）
//
// 目的：在 MYLIB_V3_PROFILE=1（连带 RHI_DEBUG_ENABLE）的开态下对真实训练跑 CPU / DX12
// 两臂，落盘 v3_train_profile.{csv,stages.csv,json} 与（DX12）v3_train_gpu.csv，
// 供上游生成性能图与 debug 层开销证据。不改任何生产头/生产库/缓存。
//
// 协议：数据集 examples/model/res/datasets/123（1 张图），取其 train 划分第 1 张；
//       img=640、batch=1、seed=42、epochs=1、yolov8n 预设、operator_fusion=false、
//       detect_head num_classes 按数据集类别数显式钉住（1）、lr_scheduler=none、
//       sgd momentum=0.937 wd=0.0005（sample_scope_train_config 的 lr=0.02）。
//       CPU 臂缺省批化（本探针协议 batch=1，逐样本语义天然成立）；DX12 臂自 T3 起
//       批化放行（V3TR1030 不再产出），batch=1 同样按逐样本语义执行；如需显式逐样本
//       档可置 MYLIB_V3_TRAIN_BATCH=0。退出码：0 = 正常跑完；1 = 硬失败。
//
// 定向（不进 ctest、不进默认构建）：
//   cmake --build build --config Release --target train_profile_probe
//   build\tests\Release\neural_network\train_profile_probe.exe
//       --dataset examples/model/res/datasets/123 --out build/profile_evidence/cpu_123
//       --device cpu [--batch 1] [--img 640] [--epochs 1] [--seed 42]
// （DX12 臂：--device dx12；设备由本程序按 bench 配方建立并打印证据行）

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/train_profile.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/debug/rhi_debug_config.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "runtime/thread_pool.hpp"
#include "debug/debug_config.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#if !MYLIB_V3_PROFILE
#  error "train_profile_probe 必须以 MYLIB_V3_PROFILE=1 编译（目标级 COMPILE_DEFS）"
#endif

using namespace AI::neural_network;

namespace v1data = ::AI::neural_network::data;
namespace v3train = ::AI::neural_network::v3::train;
namespace v3run = ::AI::neural_network::v3::run;
namespace v3prof = ::AI::neural_network::v3::train_profile;

namespace {

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) pool.init();
}

// 与 bench_train_baseline.cpp:399-416 同口径：force_register_all → 已初始化则复用 →
// 否则 initialize(directx12)；再硬校验 backend 真为 directx12（GL 回退不算 DX12）。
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
                  << compute::backend_label(ctx.backend()) << "）" << std::endl;
        return false;
    }
    return true;
}

// 与 bench_train_baseline.cpp:420-441 同形的六项证据（available/backend/device/
// 适配器名/feature_level/队列/SSBO 上限）。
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

struct args_t {
    std::string dataset = "examples/model/res/datasets/123";
    std::string out = "build/profile_evidence/cpu_123";
    std::string device = "cpu";
    std::size_t batch = 1;
    int img = 640;
    int epochs = 1;
    unsigned seed = 42;
    std::size_t take = 1;
};

bool parse_args(int argc, char** argv, args_t& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string k(argv[i]);
        auto next = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        std::string v;
        if (k == "--dataset") {
            if (!next(a.dataset)) return false;
        } else if (k == "--out") {
            if (!next(a.out)) return false;
        } else if (k == "--device") {
            if (!next(a.device)) return false;
        } else if (k == "--batch") {
            if (!next(v)) return false;
            a.batch = static_cast<std::size_t>(std::strtoul(v.c_str(), nullptr, 10));
        } else if (k == "--img") {
            if (!next(v)) return false;
            a.img = std::atoi(v.c_str());
        } else if (k == "--epochs") {
            if (!next(v)) return false;
            a.epochs = std::atoi(v.c_str());
        } else if (k == "--seed") {
            if (!next(v)) return false;
            a.seed = static_cast<unsigned>(std::strtoul(v.c_str(), nullptr, 10));
        } else if (k == "--take") {
            if (!next(v)) return false;
            a.take = static_cast<std::size_t>(std::strtoul(v.c_str(), nullptr, 10));
        } else {
            std::cerr << "[probe] 未知参数: " << k << std::endl;
            return false;
        }
    }
    if (a.batch == 0 || a.img <= 0 || a.epochs <= 0 || a.take == 0) return false;
    if (a.device != "cpu" && a.device != "dx12") return false;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    args_t a;
    if (!parse_args(argc, argv, a)) {
        std::cerr << "[probe] 参数错误；用法: train_profile_probe --dataset <dir> --out <dir> "
                     "--device cpu|dx12 [--batch 1] [--img 640] [--epochs 1] [--seed 42] [--take 1]"
                  << std::endl;
        return 2;
    }

    std::cout << "[probe] compile-time MYLIB_V3_PROFILE=" << MYLIB_V3_PROFILE
              << " MYLIB_DEBUG_PROFILE=" << MYLIB_DEBUG_PROFILE
              << " RHI_DEBUG_ENABLE=" << RHI_DEBUG_ENABLE << std::endl;
    std::cout << "[probe] args dataset=" << a.dataset << " out=" << a.out
              << " device=" << a.device << " batch=" << a.batch << " img=" << a.img
              << " epochs=" << a.epochs << " seed=" << a.seed << " take=" << a.take
              << " MYLIB_V3_TRAIN_BATCH="
              << (std::getenv("MYLIB_V3_TRAIN_BATCH") ? std::getenv("MYLIB_V3_TRAIN_BATCH")
                                                      : "<unset>")
              << std::endl;

    namespace fs = std::filesystem;
    const fs::path ds_dir(a.dataset);
    const fs::path ann = ds_dir / "annotations" / "instances.json";
    const fs::path imgs = ds_dir / "images";
    std::error_code ec;
    fs::create_directories(a.out, ec);

    auto dsr = v1data::DetectDataset::load_coco(ann.string(), imgs.string(), /*split_filter=*/"",
                                                static_cast<std::size_t>(a.img),
                                                /*cache_size=*/8);
    if (!dsr.ok()) {
        std::cerr << "[probe] 数据集加载失败: " << dsr.message() << std::endl;
        return 1;
    }
    auto ds = std::move(dsr).value();
    auto train_idx = ds.indices_by_split("train");
    if (train_idx.empty()) {
        train_idx.resize(ds.size());
        for (std::size_t i = 0; i < train_idx.size(); ++i) train_idx[i] = i;
    }
    if (train_idx.size() > a.take) train_idx.resize(a.take);
    std::cout << "[probe] dataset_size=" << ds.size()
              << " classes=" << ds.class_names().size()
              << " take=" << train_idx.size() << " annotations=" << ann.string() << std::endl;
    if (train_idx.empty()) {
        std::cerr << "[probe] 训练样本为空" << std::endl;
        return 1;
    }

    auto parsed = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!parsed.ok()) {
        std::cerr << "[probe] 预设解析失败: " << parsed.message() << std::endl;
        return 1;
    }
    NetworkConfig net = std::move(parsed).value();
    net.operator_fusion = false;
    const int nc = static_cast<int>(ds.class_names().size());
    const int nc_use = nc > 0 ? nc : ds.num_classes();
    if (nc_use <= 0) {
        std::cerr << "[probe] 数据集类别数为 0，无法钉 num_classes" << std::endl;
        return 1;
    }
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc_use;
    }
    std::cout << "[probe] net=yolov8n preset operator_fusion=false detect_head.nc=" << nc_use
              << std::endl;

    v3train::TrainerOptions opts;
    opts.train = v3train::sample_scope_train_config();
    opts.train.epochs = a.epochs;
    opts.train.batch_size = a.batch;
    opts.train.seed = a.seed;
    opts.train.optimizer = "sgd";
    opts.train.momentum = 0.937f;
    opts.train.weight_decay = 0.0005f;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.log = false;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.evaluate_val = false;
    opts.train.device = (a.device == "dx12") ? compute::compute_device::RHI
                                             : compute::compute_device::CPU;
    opts.img_size = a.img;
    opts.shuffle = false;
    opts.max_train_samples = train_idx.size();
    if (a.device == "dx12") {
        opts.gpu_diag_csv = (fs::path(a.out) / "v3_train_gpu.csv").string();
    }

    ensure_pool();

    const bool dx12 = (a.device == "dx12");
    if (dx12) {
        if (!dx12_device_ready()) return 1;
        print_dx12_evidence("pre_v3");
    }

    auto tr = v3train::Trainer::create(net, ds, opts.train, opts);
    if (!tr.ok()) {
        std::cerr << "[probe] Trainer::create 失败: " << tr.message() << std::endl;
        return 1;
    }
    if (!tr.value()->valid()) {
        std::cerr << "[probe] Trainer 无效: " << tr.value()->error() << std::endl;
        return 1;
    }
    if (const v3train::TrainPlan* plan = tr.value()->plan()) {
        std::cout << "[probe] plan forward_nodes=" << plan->forward_node_count
                  << " backward_order=" << plan->plan.backward_order.size()
                  << " nc=" << tr.value()->num_classes() << " reg_max=" << tr.value()->reg_max()
                  << " img=" << tr.value()->img_size() << std::endl;
    }

    double wall_s = 0.0;
    std::vector<v3train::EpochStats> hist;
    {
        v3prof::layer prof(a.out.c_str());
        const auto t0 = std::chrono::steady_clock::now();
        auto fit = tr.value()->fit();
        const auto t1 = std::chrono::steady_clock::now();
        if (!fit.ok()) {
            std::cerr << "[probe] fit 失败: " << fit.message() << std::endl;
            return 1;
        }
        wall_s = std::chrono::duration<double>(t1 - t0).count();
        hist = std::move(fit).value();
        if (prof.flush_now() != 0) {
            std::cerr << "[probe] profile 产物 flush 失败" << std::endl;
            return 1;
        }
    }

    std::uint64_t nan_grad = 0;
    std::size_t nan_batches = 0;
    for (const auto& es : hist) {
        nan_grad += es.nan_grad_count;
        nan_batches += es.nan_batches;
        std::cout << "[v3-epoch] arm=" << a.device << " epoch=" << es.epoch
                  << " train_loss=" << es.train_loss << " epoch_s=" << es.seconds
                  << " batches=" << es.batches << " samples=" << es.train_samples
                  << " lr=" << es.lr << std::endl;
    }
    std::cout << "[v3-nan] arm=" << a.device << " nan_grad_count=" << nan_grad
              << " nan_batches=" << nan_batches
              << " epochs=" << hist.size() << std::endl;

    if (dx12) {
        print_dx12_evidence("post_v3");
        std::cout << "[v3-gpu-evidence] " << tr.value()->gpu_stats().summary() << std::endl;
        std::cout << "[probe] gpu_diag_csv=" << opts.gpu_diag_csv
                  << " (TrainSession 析构/写盘为库内行为)" << std::endl;
    }
    {
        const auto& bs = tr.value()->session()->batch_stats();
        std::cout << "[v3-batch-evidence] " << bs.summary()
                  << " env_MYLIB_V3_TRAIN_BATCH="
                  << (v3run::TrainSession::batch_enabled() ? "1" : "0") << std::endl;
    }
    std::cout << "[probe][summary] arm=" << a.device << " wall_s=" << wall_s
              << " samples=" << (hist.empty() ? 0 : hist.back().train_samples)
              << " train_loss=" << (hist.empty() ? 0.0f : hist.back().train_loss)
              << " out=" << a.out << std::endl;
    return 0;
}
