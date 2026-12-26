// examples/model/train/train_v3.cpp
// [T5-B] v3 训练体：model 交付程序的 v3 训练引擎实现。
//
// 定位与边界：
// - v1（DAGTrainer）训练路径冻结，仅作数据导出/功能基线；本文件是新后端 v3 在 demo
//   侧的接线，训练语义全部落在库侧 v3::train::Trainer（配置 -> IR -> train 计划 ->
//   TrainSession + LossBridge），本文件只做「配置映射 + 产物落盘」。
// - 产物（T2 落盘对齐 v1，去掉 _config.json）：<name>.onnx + <name>_best.onnx +
//   <name>_final.onnx 快照、class_name.txt（与 v1 同口径：T3 起经库侧
//   class_entries 写扩展条目格式，无关键点元数据时为旧纯类名逐行格式）、
//   validation/epoch_N/val_epoch_N.png 每轮验证拼图、visualization/ 曲线
//   （loss/lr/pr/f1 的 csv+png）与混淆矩阵与 summary.png；全部由库侧
//   v3::train::Artifacts 落盘（本文件只做配置映射与目录定位），测试
//   tests/ai/neural_network/v3/test_v3_save_artifacts.cpp 钉住产物清单。
//   不写 _config.json（v3 弃用，用户裁定）。
// - 设备（T8-5）：CPU 与 RHI-DX12 可选；DX12 由 v3 Trainer/TrainSession 建立设备，失败
//   给确定性错误码 V3TR1028 硬失败，不静默改跑 CPU；OpenGL 不支持 v3 训练，确定性拒绝。
//   批节拍（T3 解除两道门）：device=RHI 缺省走批维栈化节拍，本文件不再强制关批；
//   逐样本逃生开关保留——环境变量 MYLIB_V3_TRAIN_BATCH=0 时逐样本训练（库侧每批读 env）。
// - 不虚构 v1 语义：v1 训练体的网络解析优先级（配置文件 > 显式预设 > model_name 匹配 >
//   默认预设）在本文件独立实现，而不是抽公共函数——v1 训练体冻结，抽公共会改动其代码。

#include "train/train_v3.h"

#include "app_config.h"
#include "train/train_common.h"
#include "train/train_presets.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_entries_dataset.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/train/artifacts.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "message/print.hpp"
#include "mylib/result.hpp"

namespace v3train = ::AI::neural_network::v3::train;
namespace v3front = ::AI::neural_network::v3::frontend;
namespace v3compile = ::AI::neural_network::v3::compile;
namespace v3registry = ::AI::neural_network::v3::registry;
namespace v3run = ::AI::neural_network::v3::run;

namespace app {

namespace {

using namespace AI::neural_network;

// 网络结构解析：与 v1 训练体同优先级（配置文件 > 显式选择的预设 > model_name 匹配 >
// 默认预设回退）。日志文本按 v3 前缀重写，语义逐条对齐。
bool resolve_network_config(const TrainAppConfig& app_cfg, NetworkConfig& net_config) {
    if (!app_cfg.network_config_path.empty()) {
        LOG_INFO("[v3] 从文件加载网络配置: {}", app_cfg.network_config_path);
        auto r = ConfigParser::parse_network(app_cfg.network_config_path);
        if (!r.ok()) {
            LOG_ERROR("[v3] 解析网络配置失败: {}（{}）", app_cfg.network_config_path, r.message());
            return false;
        }
        net_config = r.value();
        return true;
    }

    // 显式选择优先于 model_name：model_name 只是输出名称
    const bool explicit_preset = !app_cfg.selected_preset_name.empty();
    const std::string want = explicit_preset ? app_cfg.selected_preset_name : app_cfg.model_name;
    for (const auto& preset : MODEL_PRESETS) {
        if (preset.name != want) continue;
        LOG_INFO("[v3] 使用预设模型: {}", preset.name);
        auto r = ConfigParser::parse_json(preset.json_config);
        if (!r.ok()) {
            LOG_ERROR("[v3] 解析预设配置失败: {}", r.message());
            return false;
        }
        net_config = r.value();
        return true;
    }

    if (MODEL_PRESETS.empty()) {
        LOG_ERROR("[v3] 未找到匹配的预设: {} 且无可用预设", want);
        return false;
    }
    if (explicit_preset) {
        LOG_WARN("[v3] 用户选择的预设 '{}' 不存在，网络结构回退默认预设: {}",
                 app_cfg.selected_preset_name, MODEL_PRESETS[0].name);
    } else {
        LOG_WARN("[v3] 未找到匹配的预设 '{}', 网络结构使用默认预设: {}",
                 app_cfg.model_name, MODEL_PRESETS[0].name);
    }
    auto r = ConfigParser::parse_json(MODEL_PRESETS[0].json_config);
    if (!r.ok()) {
        LOG_ERROR("[v3] 解析默认预设配置失败: {}", r.message());
        return false;
    }
    net_config = r.value();
    return true;
}

// app 设备枚举 -> v3 TrainOptions.device（T8-5）。OpenGL 明确拒绝（v3 训练只接 CPU 与
// DX12），不做静默降级；DX12 的设备建立与硬校验由 Trainer/TrainSession 负责（失败码
// V3TR1028），这里只做枚举映射。
bool resolve_train_device(const TrainAppConfig& app_cfg, compute::compute_device& out) {
    switch (app_cfg.gpu_backend) {
        case GpuBackendType::None:
            out = compute::compute_device::CPU;
            return true;
        case GpuBackendType::DirectX12:
            out = compute::compute_device::RHI;
            return true;
        case GpuBackendType::OpenGL:
            LOG_ERROR("[v3] v3 训练只支持 CPU 与 RHI-DX12，不支持 RHI-OpenGL；请改选 DX12 或 CPU（本次不启动训练）");
            return false;
    }
    LOG_ERROR("[v3] 未知计算设备取值，拒绝启动训练");
    return false;
}

// 批节拍开关说明（T3）：缺省批化由库侧 TrainSession::batch_enabled() 每批读环境变量
// MYLIB_V3_TRAIN_BATCH 决定（未设或非 0 = 批化，0 = 逐样本）。本文件不改写该环境变量：
// 逐样本逃生开关因此天然保留，用户置 0 即回到改动前的逐样本节拍。

// app 配置 -> v3 TrainOptions 的映射表（字段语义与 v1 TrainConfig 同值；
// 起点取 sample_scope_train_config()：sample 口径没有批分母，lr 默认值按该口径标定）。
v3train::TrainOptions map_train_options(const TrainAppConfig& app_cfg,
                                        const std::string& out_dir,
                                        compute::compute_device device) {
    v3train::TrainOptions cfg = v3train::sample_scope_train_config();
    cfg.epochs = app_cfg.epochs;
    cfg.batch_size = static_cast<std::size_t>(app_cfg.batch_size);
    cfg.optimizer = app_cfg.optimizer;
    cfg.lr = static_cast<double>(app_cfg.learning_rate);
    cfg.weight_decay = static_cast<double>(app_cfg.weight_decay);
    cfg.lr_scheduler_type = app_cfg.lr_scheduler_type;
    cfg.warmup_epochs = app_cfg.warmup_epochs;
    cfg.warmup_lr = static_cast<double>(app_cfg.warmup_lr);
    cfg.final_lr = static_cast<double>(app_cfg.final_lr);
    cfg.log_every = app_cfg.log_every;
    cfg.save_every = app_cfg.save_every;
    cfg.checkpoint_dir = out_dir;
    cfg.log = true;
    // T13：混合精度与动态 loss scale 真实映射到 v3（此前 V3 静默忽略 app_cfg.autocast，
    // 同一菜单项只对 v1 生效）。库侧 TrainOptions 缺省 false 不改；CPU/非 DX12 由
    // Trainer 打告警 no-op/拒绝，主权重/优化器/BN 统计/loss 保持 fp32。
    cfg.autocast = app_cfg.autocast;
    cfg.loss_scale_init = app_cfg.loss_scale_init;
    cfg.loss_scale_growth_interval = app_cfg.loss_scale_growth_interval;
    cfg.evaluate_val = app_cfg.val_interval > 0;
    // T5：v1 语义的验证间隔（app_config.val_interval 缺省 10）显式映射到库侧；
    // evaluate_val 仍是总开关，val_interval<=0 时两者同时关闭验证。
    cfg.val_interval = app_cfg.val_interval;
    // T4 批次预览：与 v1 同款链路——菜单项16 只翻转 app_cfg.vis_enabled，v1 在
    // examples/model/train/train_common.cpp:61-62 消费，v3 在本函数消费（同一字段
    // 同时作用两个引擎）。缺省值同 v1 dag_trainer.h:82-83（库侧 false/1，这里按
    // vis_enabled 缺省 true 映射为每批预览）。
    cfg.visualize = app_cfg.vis_enabled;
    cfg.visualize_every = app_cfg.vis_enabled ? 1 : 0;
    // 设备由调用方按 app_cfg.gpu_backend 解析（T8-5：CPU / RHI-DX12）；
    // momentum / max_grad_norm / seed 沿用 TrainOptions 缺省（0.937 / 10.0 / 42），
    // demo 无对应配置项，不另造开关
    cfg.device = device;
    return cfg;
}

// 类别条目清单（与 v1 训练体同口径：T3 起共用库侧 class_entries 构造与序列化；
// 有关键点元数据的 DSWY 数据集写扩展格式，其余保持旧纯类名逐行格式）
void write_class_names(const std::string& dir, const data::Dataset& dataset) {
    const ClassEntries entries = class_entries_from_dataset(dataset);
    if (entries.entries.empty()) {
        LOG_WARN("[v3] 数据集未提供类别名元数据，跳过写出 class_name.txt");
        return;
    }
    const std::string path = dir + "/class_name.txt";
    auto write_r = save_class_entries_file(path, entries);
    if (!write_r.ok()) {
        LOG_WARN("[v3] 类别名写出失败: {}", write_r.message());
        return;
    }
    LOG_INFO("[v3] 类别名已写出: {} ({} 类)", path, entries.entries.size());
}

}  // namespace

void run_training_v3(TrainAppConfig& app_cfg) {
    using namespace AI::neural_network;
    LOG_INFO("[v3] 训练引擎=V3（新训练后端；产物为 ONNX 三件套 + class_name.txt + "
             "validation/ + visualization/，不写 _config.json）");

    // 内置算子/组件注册（与 v1 训练同一前置；幂等）
    ensure_built_in_registered();

    // 计算设备（T8-5）：CPU / RHI-DX12；OpenGL 确定性拒绝，不静默改跑 CPU。
    compute::compute_device device = compute::compute_device::CPU;
    if (!resolve_train_device(app_cfg, device)) return;
    LOG_INFO("[v3] 导出格式配置项属于 v1 路径；v3 产物为 ONNX（<name>/ _best/ _final）"
             "三件套，不消费导出格式项");

    // 批节拍（T3）：device=RHI 不再强制关批——缺省走批维栈化节拍（forward_batch 一次吃整批）。
    // 逐样本逃生开关保留：环境变量 MYLIB_V3_TRAIN_BATCH=0 时 Trainer 每批读到 0 即逐样本，
    // 与改动前行为逐位一致；本文件只读该 env 做日志说明，不改写它。
    if (device == compute::compute_device::RHI) {
        const char* batch_env = std::getenv("MYLIB_V3_TRAIN_BATCH");
        const bool per_sample =
            (batch_env != nullptr && std::string(batch_env) == std::string("0"));
        LOG_INFO("[v3] 计算设备: {} -> RHI（DX12）；批节拍：{}（MYLIB_V3_TRAIN_BATCH=0 可切回逐样本）",
                 device_to_string(app_cfg.gpu_backend),
                 per_sample ? "逐样本（env 显式关批）" : "批化（缺省）");
    } else {
        LOG_INFO("[v3] 计算设备: {}", device_to_string(app_cfg.gpu_backend));
    }

    // 网络结构（与 v1 同优先级解析）
    NetworkConfig net_config;
    if (!resolve_network_config(app_cfg, net_config)) return;

    // 数据集（与 v1 同一份 DatasetConfig 口径）：完整目录/instances.json 走 dswy 语义，
    // 其余形态保持 ndjson 原路径（T5 库代码去 ndjson 依赖不在此改）。
    configure_dataset(net_config, app_cfg);

    LOG_INFO("[v3] 创建数据集...");
    auto dataset = registry::DatasetRegistry::create(net_config.dataset);
    if (!dataset.ok()) {
        LOG_ERROR("[v3] 创建数据集失败: {}", dataset.message());
        return;
    }
    LOG_INFO("[v3] 数据集加载成功，样本数: {}", dataset.value()->size());

    // 产物目录 = res/models/<model_name>（v1 的模型保存目录同址；只是不写 _config.json）
    const std::string out_dir = get_resource_path("res/models") + "/" + app_cfg.model_name;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
        LOG_ERROR("[v3] 创建产物目录失败: {}（{}）", out_dir, ec.message());
        return;
    }
    LOG_INFO("[v3] 产物目录: {}", out_dir);

    write_class_names(out_dir, *dataset.value());

    // 训练配置与训练器装配
    const v3train::TrainOptions train_cfg = map_train_options(app_cfg, out_dir, device);
    v3train::TrainerOptions trainer_opts;
    trainer_opts.train = train_cfg;
    trainer_opts.img_size = net_config.dataset.img_size;
    trainer_opts.shuffle = true;

    auto trainer_r = v3train::Trainer::create(net_config, *dataset.value(), train_cfg, trainer_opts);
    if (!trainer_r.ok()) {
        if (device == compute::compute_device::RHI) {
            LOG_ERROR("[v3] 构造训练器失败: {}（DX12 设备建立失败即终止，不静默回退 CPU）",
                      trainer_r.message());
        } else {
            LOG_ERROR("[v3] 构造训练器失败: {}", trainer_r.message());
        }
        return;
    }
    std::unique_ptr<v3train::Trainer> trainer = std::move(trainer_r).value();

    LOG_INFO("[v3] 开始训练: {} 轮, 批大小={}, 优化器={}, lr={}, seed=42, 设备={}",
             train_cfg.epochs, train_cfg.batch_size, train_cfg.optimizer, train_cfg.lr,
             device == compute::compute_device::CPU ? "CPU" : "RHI");
    // T13：让「V3 是否走 fp16」可见（V3 不再静默忽略 UI 的 autocast 项）。
    if (train_cfg.autocast) {
        if (device == compute::compute_device::CPU) {
            LOG_WARN("[v3] 混合精度 autocast=开启，但设备为 CPU：库侧 no-op（保持 fp32）");
        } else {
            LOG_INFO("[v3] 混合精度 autocast=开启：路线 B（native half 计算，缺省；"
                     "env MYLIB_V3_FP16_NATIVE=0 或 RHI_FP16_LEGACY_FP32=1 回退路线 A）；"
                     "loss_scale_init={}, growth_interval={}",
                     train_cfg.loss_scale_init, train_cfg.loss_scale_growth_interval);
        }
    } else {
        LOG_INFO("[v3] 混合精度 autocast=关闭（fp32 缺省路径）");
    }

    // ── 产物落盘器（T2）：对齐 v1 去掉 _config.json 的全套产物 ────────────────
    // <name>.onnx / <name>_best.onnx / <name>_final.onnx 快照、
    // validation/epoch_N/val_epoch_N.png 每轮验证拼图、
    // visualization/ 曲线（loss/lr/pr/f1 的 csv+png）与混淆矩阵与 summary.png。
    // 导出选项先按编译事实填好（计划在装配期已就绪），best 快照与收尾共用同一份。
    std::string rule_set_version;
    {
        v3registry::Registry reg;
        v3compile::ensure_builtin_registered(reg);
        rule_set_version = reg.rule_set_version();
    }
    v3front::OnnxExportOptions eopts;
    const int img = trainer->img_size() > 0 ? trainer->img_size()
                                            : net_config.dataset.img_size;
    eopts.input_dims = {1, 3, static_cast<std::int64_t>(img),
                        static_cast<std::int64_t>(img)};
    eopts.rule_set_version = rule_set_version;
    if (const v3train::TrainPlan* plan = trainer->plan()) {
        eopts.bitmap_version = plan->plan.bitmap_version;
        // bitmap.version 本身即 fnv1a64_hex ⇒ 缺省与 version 同值（导出端不重算）
        eopts.bitmap_hash = plan->plan.bitmap_version;
    }

    v3train::ArtifactsOptions art_opts;
    art_opts.out_dir = out_dir;
    art_opts.model_name = app_cfg.model_name;
    art_opts.val_conf = 0.25f;               // v1 TrainConfig.val_conf 同值
    art_opts.val_preview_samples = 4;        // v1 TrainConfig.val_samples 同值
    // 验证图开关与 v1 同门（v1 由 val_interval>0 控制 val 可视化）；
    // visualization/ 主开关接可视化总开关（v1 vis_cfg.enabled 同义），曲线缺省全开
    art_opts.write_validation = app_cfg.val_interval > 0;
    // T5：验证图/指标只在验证轮触发（与库侧 Trainer 的 val_interval 同源）
    art_opts.val_interval = app_cfg.val_interval;
    art_opts.write_visualization = app_cfg.vis_enabled;
    v3train::Artifacts artifacts(art_opts, eopts);

    // 逐轮训练 + 每轮产物钩子（与 Trainer::fit 同一循环语义：从已完成轮次跑到
    // 配置轮数；差异只在于每轮追加验证拼图与 best 快照判定）
    for (int e = trainer->completed_epochs(); e < train_cfg.epochs; ++e) {
        auto epoch_r = trainer->train_epoch(e);
        if (!epoch_r.ok()) {
            LOG_ERROR("[v3] 训练失败: {}", epoch_r.message());
            return;
        }
        artifacts.on_epoch(*trainer, epoch_r.value());
    }
    if (!trainer->history().empty()) {
        const auto& last = trainer->history().back();
        LOG_INFO("[v3] 训练完成: 完成轮次={} 末轮 train_loss={:.6f} steps={}",
                 trainer->completed_epochs(), last.train_loss, trainer->steps());
    }

    // ── 产物收尾：标准 ONNX（结构 + 训练后权重）+ _final 快照 + visualization/ ──
    // 导出失败走确定性 LOG_ERROR（消息保留 V3TR1027 与底层 V3C* 细节），不静默。
    v3front::OnnxExportReport report;
    auto export_r = artifacts.finalize(*trainer, &report);
    if (!export_r.ok()) {
        LOG_ERROR("[v3] 导出 ONNX 失败: {}", export_r.message());
        return;
    }
    LOG_INFO("[v3] 导出报告: nodes={} initializers={} elements={} outputs={} custom_nodes={}",
             report.nodes, report.initializers, report.elements, report.outputs,
             report.custom_nodes);
    LOG_INFO("[v3] 导出件: {}",
             out_dir + "/" + app_cfg.model_name + ".onnx");
    LOG_INFO("[v3] 产物: ONNX（<name>.onnx + _best/_final 快照）+ class_name.txt + "
             "validation/ + visualization/；不写 _config.json，目录: {}", out_dir);
}

}  // namespace app
