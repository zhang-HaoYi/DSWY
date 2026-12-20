// examples/model/train/train_common.cpp
// 训练公共辅助：TrainConfig 构建、配置摘要、NetworkConfig 序列化与 num_classes resolve。

#include "train/train_common.h"

#include "app_config.h"

#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <sstream>

#include <nlohmann/json.hpp>

#include "message/print.hpp"
#include "UI/Terminal/control/interactive_menu.h"
#include "UI/Terminal/control/text_input.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/compute/compute_context.h"
#include "rhi/force_register_all.h"
#include "thread/pool.hpp"
#include "mylib/result.hpp"
#include "network/network.hpp"

using namespace AI::neural_network;
using namespace AI::neural_network::training;
namespace app {

void configure_dataset(NetworkConfig& cfg, const TrainAppConfig& app_cfg) {
    namespace fs = std::filesystem;
    const std::string& path = app_cfg.dataset_path;
    std::error_code ec;
    bool dswy = false;
    if (fs::is_regular_file(path, ec) || fs::is_directory(path, ec)) {
        const fs::path p(path);
        // 完整目录：path 为目录且含 annotations/instances.json；或 path 直接指向 instances.json。
        if (fs::is_directory(p, ec)) {
            dswy = fs::is_regular_file(p / "annotations" / "instances.json", ec);
        } else if (p.filename() == "instances.json") {
            dswy = true;
        }
    }
    cfg.dataset.type = dswy ? "dswy" : "ndjson";
    cfg.dataset.path = path;
    cfg.dataset.img_size = 640;
    cfg.dataset.cache_size = 32;
    cfg.dataset.download_images = true;
}

/// 构建 TrainConfig
TrainConfig build_train_config(const TrainAppConfig& app_cfg) {
    TrainConfig cfg;
    cfg.epochs = app_cfg.epochs;
    cfg.batch_size = app_cfg.batch_size;
    cfg.device = (app_cfg.gpu_backend == GpuBackendType::None)
        ? compute::compute_device::CPU
        : compute::compute_device::RHI;
    cfg.learning_rate = app_cfg.learning_rate;
    cfg.weight_decay = app_cfg.weight_decay;
    cfg.optimizer = app_cfg.optimizer;
    cfg.lr_scheduler_type = app_cfg.lr_scheduler_type;
    cfg.warmup_epochs = app_cfg.warmup_epochs;
    cfg.warmup_lr = app_cfg.warmup_lr;
    cfg.final_lr = app_cfg.final_lr;
    cfg.save_every = app_cfg.save_every;
    cfg.checkpoint_dir = app_cfg.checkpoint_dir;
    cfg.log_every = app_cfg.log_every;
    cfg.val_interval = app_cfg.val_interval;
    cfg.test_on_finish = app_cfg.test_on_finish;
    cfg.autocast = app_cfg.autocast;   // 混合精度透传（缺省 false = 现状位级一致）
    cfg.model_name = app_cfg.model_name;
    cfg.visualize = app_cfg.vis_enabled;
    cfg.visualize_every = app_cfg.vis_enabled ? 1 : 0;

    // 可视化
    cfg.vis_cfg.enabled = app_cfg.vis_enabled;
    cfg.vis_cfg.output_dir = app_cfg.vis_dir;
    cfg.vis_cfg.loss_curve.enabled = app_cfg.loss_curve_enabled;
    cfg.vis_cfg.accuracy_curve.enabled = false;  // 检测任务没有简单的 accuracy 指标
    cfg.vis_cfg.confusion_matrix.enabled = app_cfg.confusion_matrix_enabled;
    cfg.vis_cfg.pr_curve.enabled = app_cfg.pr_curve_enabled;
    cfg.vis_cfg.f1_curve.enabled = app_cfg.f1_curve_enabled;
    // C11 探针图片禁令：model 关闭逐样本 PNG 落盘（只留 val_epoch_N.png 拼图与曲线）
    cfg.vis_cfg.per_sample_dump = app_cfg.vis_per_sample_enabled;

    // 导出
    cfg.export_cfg.enabled = app_cfg.export_enabled;
    cfg.export_cfg.export_on_finish = true;
    if (app_cfg.export_onnx) cfg.export_cfg.formats.push_back("onnx");
    if (app_cfg.export_json) cfg.export_cfg.formats.push_back("json");
    if (app_cfg.export_yaml) cfg.export_cfg.formats.push_back("yaml");

    return cfg;
}

/// 构建训练配置摘要文本（供确认菜单展示，不走控制台日志输出）
std::string build_config_summary(const TrainAppConfig& app_cfg) {
    std::ostringstream oss;
    oss << "\n============ 训练配置摘要 ============\n";
    oss << "模型名称:   " << app_cfg.model_name << "\n";
    oss << "网络配置:   " << (app_cfg.network_config_path.empty() ? "(预设)" : basename_of(app_cfg.network_config_path)) << "\n";
    oss << "数据集:     " << (app_cfg.dataset_path.empty() ? "(未设置)" : basename_of(app_cfg.dataset_path)) << "\n";
    oss << "训练轮数:   " << app_cfg.epochs << "\n";
    oss << "批大小:     " << app_cfg.batch_size << "\n";
    oss << "计算设备:   " << device_to_string(app_cfg.gpu_backend) << "\n";
    oss << "混合精度:   " << (app_cfg.autocast ? "开启 (fp16 autocast)" : "关闭");
    // CPU 设备下 autocast 仅告警 no-op（库层 DAGTrainer::run 已打 _war），摘要提前可见
    if (app_cfg.autocast && app_cfg.gpu_backend == GpuBackendType::None)
        oss << "（CPU 下 no-op，仅 GPU 生效）";
    oss << "\n";
    oss << "学习率:     " << app_cfg.learning_rate << " → " << app_cfg.final_lr << "\n";
    oss << "优化器:     " << app_cfg.optimizer << "\n";
    oss << "LR调度:     " << app_cfg.lr_scheduler_type << "\n";
    oss << "可视化:     " << (app_cfg.vis_enabled ? "开启" : "关闭") << "\n";
    oss << "导出格式:   ";
    if (app_cfg.export_onnx) oss << "ONNX ";
    if (app_cfg.export_json) oss << "JSON ";
    if (app_cfg.export_yaml) oss << "YAML ";
    if (!app_cfg.export_onnx && !app_cfg.export_json && !app_cfg.export_yaml) oss << "无";
    oss << "\n";
    oss << "========================================\n";
    return oss.str();
}

// ==================== NetworkConfig 落盘（推理侧结构回读来源） ====================

// 薄封装：序列化已下沉库内 ConfigParser::to_json（json_to_config 的逆操作，
// 字段口径一一对应，含 operator_fusion；同时供 ONNX mylib_config 共用）。
// 保留本函数避免改动 demo 内多处调用面。
std::string serialize_network_config(const NetworkConfig& cfg) {
    auto r = ConfigParser::to_json(cfg);
    if (!r.ok()) {
        LOG_ERROR("网络结构配置序列化失败: {}", r.message());
        return "";
    }
    return r.value();
}

// 解析 detect_head 的 num_classes 参数为整数（"auto"/-1/负数视为 auto 占位，返回 -1）
int read_detect_num_classes(const OperatorConfig& op) {
    auto it = op.params.find("num_classes");
    if (it == op.params.end()) return -1;
    if (auto* p = std::any_cast<int>(&it->second))     return *p;
    if (auto* p = std::any_cast<double>(&it->second))  return static_cast<int>(*p);
    if (auto* p = std::any_cast<std::string>(&it->second)) {
        if (*p == "auto") return -1;
        try { return std::stoi(*p); } catch (...) { return -1; }
    }
    return -1;
}

// 把 detect_head 的 num_classes="auto" 替换为数据集实际类别数（resolve 语义与
// DAGTrainer::build 内部一致：dag_trainer.cpp L115-144）。demo 侧独立实现，不动库。
void resolve_detect_num_classes(NetworkConfig& cfg, int actual_nc) {
    for (auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        auto it = op.params.find("num_classes");
        if (it != op.params.end()) {
            // nc="auto" 或 nc=-1 意为 auto：从数据集推断（与 DAGTrainer::build 同口径）
            bool is_auto = false;
            if (auto* i = std::any_cast<int>(&it->second))      is_auto = (*i == -1);
            else if (auto* s = std::any_cast<std::string>(&it->second)) is_auto = (*s == "auto");
            else if (auto* d = std::any_cast<double>(&it->second)) is_auto = (*d < 0);
            if (is_auto) {
                it->second = actual_nc;
                LOG_INFO("网络配置 resolve: detect_head num_classes 'auto' → {} (从数据集推断)", actual_nc);
            }
        }
    }
}

} // namespace app
