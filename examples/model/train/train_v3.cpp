// examples/model/train/train_v3.cpp
// [T5-B] v3 训练体：model 交付程序的 v3 训练引擎实现。
//
// 定位与边界：
// - v1（DAGTrainer）训练路径冻结，仅作数据导出/功能基线；本文件是新后端 v3 在 demo
//   侧的接线，训练语义全部落在库侧 v3::train::Trainer（配置 -> IR -> train 计划 ->
//   TrainSession + LossBridge），本文件只做「配置映射 + 产物落盘」。
// - 产物 ONNX-only：<name>.onnx（结构 + 训练后权重，走 T4 的标准域导出链路）+
//   class_name.txt（与 v1 同格式：逐行类名）；不写 _config.json（v3 弃用）。
// - 设备一期固定 CPU：v3 训练 GPU 路径属方案 T8，未落地前不静默换设备，只告警。
// - 不虚构 v1 语义：v1 训练体的网络解析优先级（配置文件 > 显式预设 > model_name 匹配 >
//   默认预设）在本文件独立实现，而不是抽公共函数——v1 训练体冻结，抽公共会改动其代码。

#include "train/train_v3.h"

#include "app_config.h"
#include "train/train_presets.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/registry/registry.h"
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

// app 配置 -> v3 TrainOptions 的映射表（字段语义与 v1 TrainConfig 同值；
// 起点取 sample_scope_train_config()：sample 口径没有批分母，lr 默认值按该口径标定）。
v3train::TrainOptions map_train_options(const TrainAppConfig& app_cfg,
                                        const std::string& out_dir) {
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
    cfg.evaluate_val = app_cfg.val_interval > 0;
    // 一期固定 CPU（GPU 训练属方案 T8）；momentum / max_grad_norm / seed 沿用
    // TrainOptions 缺省（0.937 / 10.0 / 42），demo 无对应配置项，不另造开关
    cfg.device = compute::compute_device::CPU;
    return cfg;
}

// 类别名清单（与 v1 训练体同格式：每行一个，按 class id 升序）
void write_class_names(const std::string& dir, const std::vector<std::string>& names) {
    if (names.empty()) {
        LOG_WARN("[v3] 数据集未提供类别名元数据，跳过写出 class_name.txt");
        return;
    }
    const std::string path = dir + "/class_name.txt";
    std::ofstream ofs(path, std::ios::trunc | std::ios::binary);
    if (!ofs.is_open()) {
        LOG_WARN("[v3] 类别名写出失败（无法打开）: {}", path);
        return;
    }
    for (const auto& n : names) ofs << n << "\n";
    LOG_INFO("[v3] 类别名已写出: {} ({} 类)", path, names.size());
}

}  // namespace

void run_training_v3(TrainAppConfig& app_cfg) {
    using namespace AI::neural_network;
    LOG_INFO("[v3] 训练引擎=V3（新训练后端；产物 ONNX-only，不写 _config.json）");

    // 内置算子/组件注册（与 v1 训练同一前置；幂等）
    ensure_built_in_registered();

    if (app_cfg.gpu_backend != GpuBackendType::None) {
        LOG_WARN("[v3] 训练一期只支持 CPU 执行；当前设备={}，本次按 CPU 执行（GPU 训练属 T8）",
                 device_to_string(app_cfg.gpu_backend));
    }
    LOG_INFO("[v3] 可视化/导出格式配置项属于 v1 路径；v3 产物固定为 ONNX-only，不消费这两项");

    // 网络结构（与 v1 同优先级解析）
    NetworkConfig net_config;
    if (!resolve_network_config(app_cfg, net_config)) return;

    // 数据集（与 v1 同一份 DatasetConfig 口径）
    net_config.dataset.type = "ndjson";
    net_config.dataset.path = app_cfg.dataset_path;
    net_config.dataset.img_size = 640;
    net_config.dataset.cache_size = 32;
    net_config.dataset.download_images = true;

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

    write_class_names(out_dir, dataset.value()->class_names());

    // 训练配置与训练器装配
    const v3train::TrainOptions train_cfg = map_train_options(app_cfg, out_dir);
    v3train::TrainerOptions trainer_opts;
    trainer_opts.train = train_cfg;
    trainer_opts.img_size = net_config.dataset.img_size;
    trainer_opts.shuffle = true;

    auto trainer_r = v3train::Trainer::create(net_config, *dataset.value(), train_cfg, trainer_opts);
    if (!trainer_r.ok()) {
        LOG_ERROR("[v3] 构造训练器失败: {}", trainer_r.message());
        return;
    }
    std::unique_ptr<v3train::Trainer> trainer = std::move(trainer_r).value();

    LOG_INFO("[v3] 开始训练: {} 轮, 批大小={}, 优化器={}, lr={}, seed=42",
             train_cfg.epochs, train_cfg.batch_size, train_cfg.optimizer, train_cfg.lr);
    auto fit_r = trainer->fit();
    if (!fit_r.ok()) {
        LOG_ERROR("[v3] 训练失败: {}", fit_r.message());
        return;
    }
    if (!fit_r.value().empty()) {
        const auto& last = fit_r.value().back();
        LOG_INFO("[v3] 训练完成: 完成轮次={} 末轮 train_loss={:.6f} steps={}",
                 trainer->completed_epochs(), last.train_loss, trainer->steps());
    }

    // ── 产物导出：标准 ONNX（结构 + 训练后权重）──────────────────────────────
    // rule_set_version 与 bitmap 声明取编译侧事实（导出端不编造）。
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

    const std::string onnx_path = out_dir + "/" + app_cfg.model_name + ".onnx";
    v3front::OnnxExportReport report;
    auto export_r = trainer->save_onnx(onnx_path, eopts, &report);
    if (!export_r.ok()) {
        LOG_ERROR("[v3] 导出 ONNX 失败: {}", export_r.message());
        return;
    }
    LOG_INFO("[v3] 导出报告: nodes={} initializers={} elements={} outputs={} custom_nodes={}",
             report.nodes, report.initializers, report.elements, report.outputs,
             report.custom_nodes);
    LOG_INFO("[v3] 导出件: {}", onnx_path);
    LOG_INFO("[v3] 产物: ONNX-only（.onnx + class_name.txt；不写 _config.json），目录: {}", out_dir);
}

}  // namespace app
