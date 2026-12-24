// bench_train_perf.cpp - T5 训练提速 bench（zhizhiworkroom 固定协议）
//
// 方案：docs/compose/plans/2026-12-18-v3执行器GPU批处理加速与批次预览.md §6 T5。
//
// 固定协议（改口径须在检查点登记）：
//   数据集：examples/model/res/datasets/zhizhiworkroom（train 8 张 / val 2 张）
//   取样：train 划分前 8 个，不洗牌（shuffle=false）
//   画布 img_size=640，batch=8（默认，8 张一整个缺省批；--batch 10 可手传做 T5 连续性对照），
//   seed=42，yolov8n 预设，
//   operator_fusion=false，detect_head num_classes=数据集类别数，sgd momentum=0.937
//   weight_decay=0.0005，lr_scheduler=none，warmup_epochs=0，evaluate_val=false，
//   log=false，device=dx12（RHI），epochs 缺省 5
//   读数：每个 epoch 的 EpochStats::seconds 与 ms/图（= epoch_s * 1000 / samples），
//   丢弃第一个 epoch（首轮含 shader/权重首次上传冷启动）后的中位数与全部原始值；
//   另打印 gpu_stats 汇总与 dispatch 次数增量。
//
// 三臂在同一进程内顺序执行（同窗口 A/B）：
//   batch     —— DX12 缺省（MYLIB_V3_TRAIN_BATCH 未设，批化节拍）
//   persample —— DX12 逐样本 GPU 常驻档（MYLIB_V3_TRAIN_BATCH=0）
//   cpu       —— CPU 臂（device=CPU，缺省批化节拍；MYLIB_V3_TRAIN_BATCH 未设）
// T13 fp16 开关（显式开启才走，库侧缺省仍 fp32）：臂名加 `_fp16` 后缀即把
//   TrainOptions.autocast=true（路线 A：存储 fp16 + 计算 fp32；CPU 臂为 no-op）。
//   同进程 A/B 例：`--arms batch,batch_fp16`（同窗 off/on 配对，epoch0 各自丢弃），
//   `--arms cpu,cpu_fp16` 验证 CPU no-op，`--arms persample_fp16` 逐样本 fp16。
// 进程级开关（归因用，须跨进程切换；未设=开）：
//   MYLIB_V3_TRAIN_CMD_BATCH=0 / MYLIB_V3_TRAIN_GRAD_EPILOGUE=0
//
// 运行（构建后；无参只打印协议，CTest 登记用）：
//   build\tests\Release\neural_network\bench_train_perf.exe [--arms batch,persample]
//       [--epochs 5] [--take 8] [--batch 8] [--breakdown]
// --breakdown：逐样本 GPU 档下单独计时 forward / backward 两段（同源样本、零 dPred），
//   用于算子/内核层归因；不参与训练损失读数。
// --ab-env NAME[,NAME...]：同进程配对 A/B，按迭代/轮次奇偶交替把列出的 env 置 "0"/"1"。
//   · 与 --breakdown 同用：强制 MYLIB_V3_TRAIN_BATCH=0（逐样本臂），按迭代奇偶交替，
//     打印 [bench-ab] 的 fwd/bwd 中位（n_each≈10）——内核级归因，不是 batch8 门协议。
//   · 不带 --breakdown：对非 CPU 臂按 epoch 交替，epoch0 丢弃、其余按 epoch 奇偶配对，
//     打印 [bench-ab] 的 ms_per_img 中位（batch 臂即 batch8 端到端同窗配对门协议）。
//     例：--arms batch --epochs 9 --ab-env MYLIB_V3_C2F_BWD_RESIDENT,MYLIB_V3_C2F_BWD_ADD_INPLACE,MYLIB_V3_C2F_BWD_SLICE_FIXED,MYLIB_V3_C2F_BWD_SANITIZE
// 退出码：0 = 跑完；1 = 硬失败。
//
// 说明：本 bench 不读图（C10），数据由 DetectDataset 解码；证据只取日志/读数。

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/compute_shader.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace AI::neural_network;

namespace v1data = ::AI::neural_network::data;
namespace v3run = ::AI::neural_network::v3::run;
namespace v3train = ::AI::neural_network::v3::train;

namespace {

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (!pool.is_initialized()) pool.init();
}

bool dx12_ready() {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() && !ctx.initialize(rhi::backend_type::directx12)) {
        std::cerr << "[bench] initialize(directx12) 失败: " << ctx.last_error() << std::endl;
        return false;
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        std::cerr << "[bench] 后端不是 directx12" << std::endl;
        return false;
    }
    return true;
}

struct bench_args {
    std::vector<std::string> arms = {"batch", "persample"};
    int epochs = 5;
    std::size_t take = 8;
    std::size_t batch = 8;
    int img = 640;
    bool breakdown = false;
    std::string dataset = "examples/model/res/datasets/zhizhiworkroom";
    // T5 同进程 A/B：--breakdown 下按迭代奇偶交替该环境变量的 "0"/"1"（配对消噪）；
    // 不带 --breakdown 时按 epoch 奇偶交替（batch 臂 = batch8 端到端配对）。
    // 支持逗号分隔多个 env 名（整组同开/同关）；空 = 不切换。
    std::string ab_env;
};

// T13：臂名后缀 `_fp16` 表示 TrainOptions.autocast=true（显式 fp16 存储开关；
// 缺省臂名不带后缀 = fp32）。base 名校验/切换环境变量用去掉后缀的名字。
// T14：后缀 `_fp16a` 表示 autocast=true 且路线 A（MYLIB_V3_FP16_NATIVE=0 钉住，
// 存储 fp16 + 计算 fp32），用于同进程 route B（`_fp16`）vs route A（`_fp16a`）A/B。
bool arm_has_fp16a(const std::string& arm) {
    return arm.size() > 6 && arm.compare(arm.size() - 6, 6, "_fp16a") == 0;
}
bool arm_has_fp16(const std::string& arm) {
    if (arm_has_fp16a(arm)) return true;
    return arm.size() > 5 && arm.compare(arm.size() - 5, 5, "_fp16") == 0;
}
std::string arm_base_name(const std::string& arm) {
    if (arm_has_fp16a(arm)) return arm.substr(0, arm.size() - 6);
    return arm_has_fp16(arm) ? arm.substr(0, arm.size() - 5) : arm;
}

bool parse_args(int argc, char** argv, bench_args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string k(argv[i]);
        auto next = [&](std::string& dst) {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        std::string v;
        if (k == "--arms") {
            if (!next(v)) return false;
            a.arms.clear();
            std::string cur;
            for (char c : v) {
                if (c == ',') {
                    if (!cur.empty()) a.arms.push_back(cur);
                    cur.clear();
                } else {
                    cur.push_back(c);
                }
            }
            if (!cur.empty()) a.arms.push_back(cur);
        } else if (k == "--epochs") {
            if (!next(v)) return false;
            a.epochs = std::atoi(v.c_str());
        } else if (k == "--take") {
            if (!next(v)) return false;
            a.take = static_cast<std::size_t>(std::strtoul(v.c_str(), nullptr, 10));
        } else if (k == "--batch") {
            if (!next(v)) return false;
            a.batch = static_cast<std::size_t>(std::strtoul(v.c_str(), nullptr, 10));
        } else if (k == "--img") {
            if (!next(v)) return false;
            a.img = std::atoi(v.c_str());
        } else if (k == "--dataset") {
            if (!next(v)) return false;
            a.dataset = v;
        } else if (k == "--breakdown") {
            a.breakdown = true;
        } else if (k == "--ab-env") {
            if (!next(v)) return false;
            a.ab_env = v;
        } else {
            std::cerr << "[bench] 未知参数: " << k << std::endl;
            return false;
        }
    }
    if (a.epochs <= 0 || a.take == 0 || a.batch == 0 || a.img <= 0 || a.arms.empty()) return false;
    for (const auto& arm : a.arms) {
        const std::string base = arm_base_name(arm);
        if (base != "batch" && base != "persample" && base != "cpu") {
            std::cerr << "[bench] 未知臂: " << arm << std::endl;
            return false;
        }
    }
    return true;
}

std::string env_or_unset(const char* name) {
    const char* e = std::getenv(name);
    return (e == nullptr) ? std::string("<unset>") : std::string(e);
}

// --ab-env 支持逗号分隔的 env 名列表：value 为 "0"/"1" 时逐个设置，"" 时逐个清除。
void set_env_csv(const std::string& names, const char* value) {
    std::size_t pos = 0;
    while (pos <= names.size()) {
        const std::size_t comma = names.find(',', pos);
        const std::string name = names.substr(
            pos, (comma == std::string::npos) ? std::string::npos : comma - pos);
        if (!name.empty()) _putenv_s(name.c_str(), value);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

double median_of(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return (n % 2 == 1) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

}  // namespace

int main(int argc, char** argv) {
    bench_args a;
    if (argc <= 1) {
        std::cout << "[bench] T5 训练提速 bench（协议：zhizhiworkroom train 8 / batch 8 / "
                     "img 640 / yolov8n / seed 42 / epochs 5 / A/B: batch vs persample vs cpu）"
                  << std::endl;
        return 0;
    }
    if (!parse_args(argc, argv, a)) return 2;

    std::cout << "[bench] env MYLIB_V3_TRAIN_BATCH=" << env_or_unset("MYLIB_V3_TRAIN_BATCH")
              << " MYLIB_V3_TRAIN_CMD_BATCH=" << env_or_unset("MYLIB_V3_TRAIN_CMD_BATCH")
              << " MYLIB_V3_TRAIN_GRAD_EPILOGUE=" << env_or_unset("MYLIB_V3_TRAIN_GRAD_EPILOGUE")
              << " MYLIB_V3_TRAIN_GPU_BWD=" << env_or_unset("MYLIB_V3_TRAIN_GPU_BWD")
              << std::endl;

    namespace fs = std::filesystem;
    const fs::path ds_dir(a.dataset);
    const fs::path ann = ds_dir / "annotations" / "instances.json";
    const fs::path imgs = ds_dir / "images";
    auto dsr = v1data::DetectDataset::load_coco(ann.string(), imgs.string(), "", a.img, 8);
    if (!dsr.ok()) {
        std::cerr << "[bench] 数据集加载失败: " << dsr.message() << std::endl;
        return 1;
    }
    auto ds = std::move(dsr).value();
    auto train_idx = ds.indices_by_split("train");
    if (train_idx.empty()) {
        train_idx.resize(ds.size());
        for (std::size_t i = 0; i < train_idx.size(); ++i) train_idx[i] = i;
    }
    if (train_idx.size() > a.take) train_idx.resize(a.take);
    std::cout << "[bench] dataset_size=" << ds.size() << " classes=" << ds.class_names().size()
              << " take=" << train_idx.size() << std::endl;
    if (train_idx.empty()) {
        std::cerr << "[bench] 训练样本为空" << std::endl;
        return 1;
    }

    auto parsed = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!parsed.ok()) {
        std::cerr << "[bench] 预设解析失败: " << parsed.message() << std::endl;
        return 1;
    }
    NetworkConfig net = std::move(parsed).value();
    net.operator_fusion = false;
    const int nc = static_cast<int>(ds.class_names().size());
    const int nc_use = nc > 0 ? nc : ds.num_classes();
    if (nc_use <= 0) {
        std::cerr << "[bench] 数据集类别数为 0" << std::endl;
        return 1;
    }
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc_use;
    }

    ensure_pool();
    if (!dx12_ready()) return 1;
    {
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
        std::cout << "[bench-device] gpu_name=\"" << info.device_name << "\" info_ok="
                  << (info_ok ? "true" : "false")
                  << " feature_level=" << info.feature_level
                  << " backend=" << compute::backend_label(ctx.backend())
                  << " cpu_threads=" << std::thread::hardware_concurrency() << std::endl;
    }

    if (a.breakdown) {
        // 逐样本 GPU 档的 forward / backward 分段计时（零 dPred，不计入训练读数）。
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "0");
        v3train::TrainerOptions opts;
        opts.train = v3train::sample_scope_train_config();
        opts.train.epochs = 1;
        opts.train.batch_size = a.batch;
        opts.train.seed = 42;
        opts.train.optimizer = "sgd";
        opts.train.momentum = 0.937f;
        opts.train.weight_decay = 0.0005f;
        opts.train.lr_scheduler_type = "none";
        opts.train.warmup_epochs = 0;
        opts.train.log = false;
        opts.train.log_every = 0;
        opts.train.save_every = 0;
        opts.train.evaluate_val = false;
        opts.train.device = compute::compute_device::RHI;
        opts.img_size = a.img;
        opts.shuffle = false;
        opts.max_train_samples = train_idx.size();
        auto tr = v3train::Trainer::create(net, ds, opts.train, opts);
        if (!tr.ok() || !tr.value()->valid()) {
            std::cerr << "[bench] breakdown Trainer 创建失败" << std::endl;
            return 1;
        }
        // Trainer::session() 只读；bench 需要驱动 forward/backward，对象本身非 const
        auto* sess = const_cast<v3run::TrainSession*>(tr.value()->session());
        auto sample = ds.get(train_idx[0]);
        if (!sample.ok()) {
            std::cerr << "[bench] 取样本失败: " << sample.message() << std::endl;
            return 1;
        }
        Tensor input = std::move(sample).value().input;
        if (input.ndim() == 3) input = input.unsqueeze(0);
        const auto& tp = sess->plan();
        const std::string det_val = tp.losses.empty() ? std::string() : tp.losses.front().pred_value;
        auto* disp = compute::compute_context::instance().dispatcher();
        // 21 次：首轮含 shader 编译等冷启动，平均后冷启动摊薄到 ~1/21，逐节点读数近似稳态
        // --ab-env：按迭代奇偶交替 "0"/"1"（同进程配对 A/B，消除跨进程功率/负载漂移）
        std::vector<double> ab0_bwd, ab1_bwd, ab0_fwd, ab1_fwd;
        for (int it = 0; it < 21; ++it) {
            if (!a.ab_env.empty()) {
                set_env_csv(a.ab_env, (it % 2 == 0) ? "0" : "1");
            }
            const auto d0 = disp ? disp->dispatch_count() : 0;
            const auto t0 = std::chrono::steady_clock::now();
            auto fw = sess->forward({input});
            const auto t1 = std::chrono::steady_clock::now();
            if (!fw.ok()) {
                std::cerr << "[bench] breakdown forward 失败: " << fw.message() << std::endl;
                return 1;
            }
            std::size_t det_idx = 0;
            for (std::size_t i = 0; i < tp.plan.outputs.size(); ++i) {
                if (tp.plan.outputs[i] == det_val) {
                    det_idx = i;
                    break;
                }
            }
            const size_t fw_n = det_idx < fw.value().size() ? fw.value()[det_idx].size() : 0;
            const auto* slot = sess->grad_slot("grad/" + det_val);
            const std::size_t dn =
                (slot != nullptr && (slot->dynamic || slot->count == 0)) ? fw_n
                                                                          : (slot ? slot->count : 0);
            std::vector<float> dpred(dn, 0.0f);
            auto inj = sess->inject_dpred(det_val, dpred);
            const auto t2 = std::chrono::steady_clock::now();
            if (!inj.ok()) {
                std::cerr << "[bench] breakdown inject 失败: " << inj.message() << std::endl;
                return 1;
            }
            const auto d1 = disp ? disp->dispatch_count() : 0;
            auto bw = sess->backward();
            const auto t3 = std::chrono::steady_clock::now();
            if (!bw.ok()) {
                std::cerr << "[bench] breakdown backward 失败: " << bw.message() << std::endl;
                return 1;
            }
            const auto d2 = disp ? disp->dispatch_count() : 0;
            auto ms = [](auto x, auto y) {
                return std::chrono::duration<double, std::milli>(y - x).count();
            };
            std::cout << "[bench-breakdown] iter=" << it << " fwd_ms=" << ms(t0, t1)
                      << " inject_ms=" << ms(t1, t2) << " bwd_ms=" << ms(t2, t3)
                      << " fwd_dispatches=" << (d1 - d0) << " bwd_dispatches=" << (d2 - d1)
                      << " fw_elems=" << fw_n << " dpred=" << dn
                      << (a.ab_env.empty() ? "" : ((it % 2 == 0) ? " ab=0" : " ab=1")) << std::endl;
            if (!a.ab_env.empty()) {
                if (it % 2 == 0) {
                    ab0_fwd.push_back(ms(t0, t1));
                    ab0_bwd.push_back(ms(t2, t3));
                } else {
                    ab1_fwd.push_back(ms(t0, t1));
                    ab1_bwd.push_back(ms(t2, t3));
                }
            }
        }
        if (!a.ab_env.empty()) {
            std::cout << "[bench-ab] env=" << a.ab_env
                      << " n_each=" << ab0_bwd.size()
                      << " fwd_median_ms off=" << median_of(ab0_fwd)
                      << " on=" << median_of(ab1_fwd)
                      << " bwd_median_ms off=" << median_of(ab0_bwd)
                      << " on=" << median_of(ab1_bwd)
                      << " bwd_first_off=" << (ab0_bwd.empty() ? 0.0 : ab0_bwd.front())
                      << " bwd_first_on=" << (ab1_bwd.empty() ? 0.0 : ab1_bwd.front())
                      << std::endl;
            set_env_csv(a.ab_env, "");
        }
        _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
        return 0;
    }

    for (const auto& arm : a.arms) {
        // 臂切换：逐样本臂显式 env=0；批化/CPU 臂恢复未设（缺省批化）。
        // `_fp16` 后缀臂只影响 TrainOptions.autocast（显式开关），不改批节拍。
        const bool arm_fp16 = arm_has_fp16(arm);
        const std::string base_arm = arm_base_name(arm);
        if (base_arm == "persample") {
            _putenv_s("MYLIB_V3_TRAIN_BATCH", "0");
        } else {
            _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
        }
        const bool cpu_arm = (base_arm == "cpu");
        v3train::TrainerOptions opts;
        opts.train = v3train::sample_scope_train_config();
        opts.train.epochs = a.epochs;
        opts.train.batch_size = a.batch;
        opts.train.seed = 42;
        opts.train.optimizer = "sgd";
        opts.train.momentum = 0.937f;
        opts.train.weight_decay = 0.0005f;
        opts.train.lr_scheduler_type = "none";
        opts.train.warmup_epochs = 0;
        opts.train.log = false;
        opts.train.log_every = 0;
        opts.train.save_every = 0;
        opts.train.evaluate_val = false;
        opts.train.device = cpu_arm ? compute::compute_device::CPU
                                    : compute::compute_device::RHI;
        // T13：显式 fp16 开关（缺省 false = fp32）；CPU 臂 fp16 由库侧 no-op。
        opts.train.autocast = arm_fp16;
        opts.img_size = a.img;
        opts.shuffle = false;
        opts.max_train_samples = train_idx.size();

        // T14：`_fp16a` 臂在 Trainer 创建前钉路线 A（Trainer init 读该 env 并钉 legacy）；
        // 其余臂清除，避免污染同进程后续臂。创建后即清除，路线由 Trainer 的 RAII 持有。
        _putenv_s("MYLIB_V3_FP16_NATIVE", arm_has_fp16a(arm) ? "0" : "");
        auto tr = v3train::Trainer::create(net, ds, opts.train, opts);
        _putenv_s("MYLIB_V3_FP16_NATIVE", "");
        if (!tr.ok() || !tr.value()->valid()) {
            std::cerr << "[bench] Trainer 创建失败: "
                      << (tr.ok() ? tr.value()->error() : tr.message()) << std::endl;
            return 1;
        }
        auto* disp = compute::compute_context::instance().dispatcher();
        const auto disp0 = disp ? disp->dispatch_count() : 0;
        const auto wall0 = std::chrono::steady_clock::now();
        // 非 breakdown 下的 --ab-env：非 CPU 臂按 epoch 交替 env（epoch0 作冷启动丢弃），
        // 同一 Trainer 对象 / 同进程配对，消跨进程功率与负载漂移；CPU 臂不做 GPU 开关 A/B。
        const bool ab_epoch = !a.ab_env.empty() && !cpu_arm;
        std::vector<v3train::EpochStats> epoch_stats;
        if (ab_epoch) {
            for (int ep = 0; ep < a.epochs; ++ep) {
                set_env_csv(a.ab_env, (ep % 2 == 0) ? "0" : "1");
                auto er = tr.value()->train_epoch(ep);
                if (!er.ok()) {
                    std::cerr << "[bench] train_epoch 失败: " << er.message() << std::endl;
                    return 1;
                }
                epoch_stats.push_back(er.value());
            }
            set_env_csv(a.ab_env, "");
        } else {
            auto fit = tr.value()->fit();
            if (!fit.ok()) {
                std::cerr << "[bench] fit 失败: " << fit.message() << std::endl;
                return 1;
            }
            epoch_stats = fit.value();
        }
        const auto wall1 = std::chrono::steady_clock::now();
        const double wall_s = std::chrono::duration<double>(wall1 - wall0).count();
        const auto disp1 = disp ? disp->dispatch_count() : 0;
        std::vector<double> ms_per_img, ab0_ms, ab1_ms;
        double warm_ms_per_img = 0.0;
        for (const auto& es : epoch_stats) {
            const double ms = es.seconds * 1000.0 / static_cast<double>(es.train_samples);
            if (es.epoch == 0) {
                warm_ms_per_img = ms;
            } else {
                ms_per_img.push_back(ms);
                if (ab_epoch) {
                    if (es.epoch % 2 == 0) ab0_ms.push_back(ms);
                    else ab1_ms.push_back(ms);
                }
            }
            std::cout << "[bench-epoch] arm=" << arm << " epoch=" << es.epoch
                      << " epoch_s=" << es.seconds << " samples=" << es.train_samples
                      << " batches=" << es.batches << " ms_per_img=" << ms
                      << " loss=" << es.train_loss
                      << (ab_epoch ? ((es.epoch % 2 == 0) ? " ab=0" : " ab=1") : "")
                      << std::endl;
        }
        const double med = median_of(ms_per_img);
        std::cout << "[bench-summary] arm=" << arm << " wall_s=" << wall_s
                  << " cold_ms_per_img=" << warm_ms_per_img << " median_ms_per_img=" << med
                  << " dispatch_total=" << (disp1 - disp0)
                  << " autocast=" << (tr.value()->autocast_active() ? 1 : 0)
                  << " loss_scale_enabled=" << (tr.value()->loss_scale_enabled() ? 1 : 0)
                  << " loss_scale=" << tr.value()->loss_scale()
                  << " skipped_steps=" << tr.value()->skipped_steps()
                  << " gpu=" << tr.value()->gpu_stats().summary() << std::endl;
        if (ab_epoch) {
            std::cout << "[bench-ab] env=" << a.ab_env << " arm=" << arm
                      << " mode=epoch-paired n_each=" << ab0_ms.size()
                      << " ms_per_img_median off=" << median_of(ab0_ms)
                      << " on=" << median_of(ab1_ms)
                      << " (epoch0 warmup dropped; off=env 0, on=env 1)" << std::endl;
        }
    }
    _putenv_s("MYLIB_V3_TRAIN_BATCH", "");
    return 0;
}
