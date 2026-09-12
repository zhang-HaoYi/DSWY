/**
 * @file train_yolov8.cpp
 * @brief 交互式 YOLOv8 训练配置和启动程序
 *
 * 终端引导用户配置所有训练参数，显示可配置选项列表，用户选择修改，然后开始训练。
 * 使用 interactive_menu 和 text_input 控件进行交互。
 */

#include <string>
#include <vector>
#include <filesystem>
#include <iostream>
#include <algorithm>
#include <sstream>

#include "message/print.hpp"
#include "UI/Terminal/control/interactive_menu.h"
#include "UI/Terminal/control/text_input.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/core/config.h"
#include "mylib/result.hpp"

using namespace AI::neural_network;
using namespace AI::neural_network::training;

// ==================== 应用配置结构 ====================

struct TrainAppConfig {
    // 基础参数
    std::string model_name = "yolov8n_custom";
    std::string network_config_path;    // 网络结构配置文件路径（.json / .yaml）
    std::string dataset_path;           // 数据集路径
    std::string checkpoint_dir = "checkpoints";
    std::string vis_dir;

    // 训练超参数（对应 TrainConfig 字段）
    int epochs = 100;
    int batch_size = 16;
    compute::compute_device device = compute::compute_device::CPU;
    float learning_rate = 0.01f;
    float weight_decay = 0.0005f;
    std::string optimizer = "sgd";
    std::string lr_scheduler_type = "cosine";
    int warmup_epochs = 3;
    int save_every = 0;
    int log_every = 10;
    int val_interval = 0;
    bool test_on_finish = false;

    // 可视化配置
    bool vis_enabled = false;
    bool loss_curve_enabled = true;
    bool confusion_matrix_enabled = false;
    bool pr_curve_enabled = false;
    bool f1_curve_enabled = false;

    // 导出配置
    bool export_enabled = false;
    bool export_onnx = true;
    bool export_json = false;
    bool export_yaml = false;
};

// ==================== 资源路径工具 ====================

/// 获取可执行文件所在目录下的相对路径
static std::string get_resource_path(const std::string& relative) {
    auto exe_dir = MES::detail::get_executable_path().parent_path();
    return (exe_dir / relative).string();
}

// ==================== 数据集扫描 ====================

/// 扫描 res/datasets/ 下可用的数据集目录（含 .yaml 或 .ndjson 文件）
static std::vector<std::string> scan_datasets() {
    std::vector<std::string> datasets;
    std::string datasets_dir = get_resource_path("res/datasets");

    if (!std::filesystem::exists(datasets_dir)) {
        // 回退到源码树的 res/dataset
        datasets_dir = get_resource_path("res/dataset");
    }

    if (!std::filesystem::exists(datasets_dir)) {
        return datasets;
    }

    for (const auto& entry : std::filesystem::directory_iterator(datasets_dir)) {
        if (!entry.is_directory()) {
            // 也支持直接指向 .ndjson / .yaml 文件
            auto ext = entry.path().extension().string();
            if (ext == ".ndjson" || ext == ".yaml" || ext == ".json") {
                datasets.push_back(entry.path().string());
            }
            continue;
        }
        // 检查目录下是否含数据集文件
        for (const auto& f : std::filesystem::directory_iterator(entry.path())) {
            auto ext = f.path().extension().string();
            if (ext == ".ndjson" || ext == ".yaml" || ext == ".json") {
                datasets.push_back(entry.path().string());
                break;
            }
        }
    }
    return datasets;
}

// ==================== 网络配置扫描 ====================

/// 扫描 res/ 下可用的网络结构配置文件（.json / .yaml）
static std::vector<std::string> scan_network_configs() {
    std::vector<std::string> configs;
    std::string res_dir = get_resource_path("res");

    if (!std::filesystem::exists(res_dir)) {
        return configs;
    }

    for (const auto& entry : std::filesystem::directory_iterator(res_dir)) {
        if (entry.is_regular_file()) {
            auto ext = entry.path().extension().string();
            if (ext == ".yaml" || ext == ".json") {
                configs.push_back(entry.path().string());
            }
        }
    }
    return configs;
}

// ==================== 项目扫描 ====================

/// 扫描 res/models/ 下已有项目目录
static std::vector<std::string> scan_projects() {
    std::vector<std::string> projects;
    std::string models_dir = get_resource_path("res/models");

    if (!std::filesystem::exists(models_dir)) {
        return projects;
    }

    for (const auto& entry : std::filesystem::directory_iterator(models_dir)) {
        if (entry.is_directory()) {
            projects.push_back(entry.path().filename().string());
        }
    }
    return projects;
}

// ==================== 辅助工具函数 ====================

/// 设备枚举转字符串
static std::string device_to_string(compute::compute_device dev) {
    switch (dev) {
        case compute::compute_device::CPU: return "CPU";
        case compute::compute_device::RHI:  return "RHI (GPU)";
        default: return "Unknown";
    }
}

/// 字符串转设备枚举
static compute::compute_device string_to_device(const std::string& s) {
    if (s == "1" || s == "rhi" || s == "RHI" || s == "GPU" || s == "gpu")
        return compute::compute_device::RHI;
    return compute::compute_device::CPU;
}

/// bool 转字符串
static std::string bool_to_string(bool v) {
    return v ? "[x] Yes" : "[ ] No";
}

/// 切换 bool
static bool toggle_bool(bool v) {
    return !v;
}

/// 路径末尾文件名
static std::string basename_of(const std::string& path) {
    return std::filesystem::path(path).filename().string();
}

// ==================== 参数配置菜单 ====================

static void config_menu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("Training Parameters Configuration");
        menu.set_subtitle("Select a parameter to modify");

        // 构建参数列表
        menu.add_item(ui::menu_item(1, "Model Name: " + app_cfg.model_name,
                                    "Model name for output directory"));
        menu.add_item(ui::menu_item(2, "Network Config: " +
                                    (app_cfg.network_config_path.empty()
                                        ? "(not set)"
                                        : basename_of(app_cfg.network_config_path)),
                                    "Network architecture config file (.yaml/.json)"));
        menu.add_item(ui::menu_item(3, "Dataset: " +
                                    (app_cfg.dataset_path.empty()
                                        ? "(not set)"
                                        : basename_of(app_cfg.dataset_path)),
                                    "Training dataset directory"));
        menu.add_item(ui::menu_item(4, "Epochs: " + std::to_string(app_cfg.epochs),
                                    "Training epochs (default: 100)"));
        menu.add_item(ui::menu_item(5, "Batch Size: " + std::to_string(app_cfg.batch_size),
                                    "Batch size (default: 16)"));
        menu.add_item(ui::menu_item(6, "Device: " + device_to_string(app_cfg.device),
                                    "Compute device: 0=CPU, 1=RHI(GPU)"));
        menu.add_item(ui::menu_item(7, "Learning Rate: " + std::to_string(app_cfg.learning_rate),
                                    "Initial learning rate (default: 0.01)"));
        menu.add_item(ui::menu_item(8, "Weight Decay: " + std::to_string(app_cfg.weight_decay),
                                    "Weight decay (default: 0.0005)"));
        menu.add_item(ui::menu_item(9, "Optimizer: " + app_cfg.optimizer,
                                    "Optimizer: sgd / adam / adamw"));
        menu.add_item(ui::menu_item(10, "LR Scheduler: " + app_cfg.lr_scheduler_type,
                                    "Scheduler: cosine / step / exponential / none"));
        menu.add_item(ui::menu_item(11, "Warmup Epochs: " + std::to_string(app_cfg.warmup_epochs),
                                    "Warmup epochs (default: 3)"));
        menu.add_item(ui::menu_item(12, "Save Every: " + std::to_string(app_cfg.save_every) +
                                    (app_cfg.save_every == 0 ? " (disabled)" : ""),
                                    "Checkpoint save interval (0=disabled, default: 0)"));
        menu.add_item(ui::menu_item(13, "Checkpoint Dir: " + app_cfg.checkpoint_dir,
                                    "Checkpoint output directory"));
        menu.add_item(ui::menu_item(14, "Log Every: " + std::to_string(app_cfg.log_every),
                                    "Log print interval per N batches (default: 10)"));
        menu.add_item(ui::menu_item(15, "Val Interval: " + std::to_string(app_cfg.val_interval) +
                                    (app_cfg.val_interval == 0 ? " (disabled)" : ""),
                                    "Validation interval (0=disabled, default: 0)"));
        menu.add_item(ui::menu_item(16, "Test on Finish: " + bool_to_string(app_cfg.test_on_finish),
                                    "Run test evaluation after training"));
        menu.add_item(ui::menu_item(17, "Visualization: " + bool_to_string(app_cfg.vis_enabled),
                                    "Enable training visualization"));
        menu.add_item(ui::menu_item(18, "Loss Curve: " + bool_to_string(app_cfg.loss_curve_enabled),
                                    "Save loss curve during visualization"));
        menu.add_item(ui::menu_item(19, "Confusion Matrix: " + bool_to_string(app_cfg.confusion_matrix_enabled),
                                    "Save confusion matrix"));
        menu.add_item(ui::menu_item(20, "PR Curve: " + bool_to_string(app_cfg.pr_curve_enabled),
                                    "Save Precision-Recall curve"));
        menu.add_item(ui::menu_item(21, "F1 Curve: " + bool_to_string(app_cfg.f1_curve_enabled),
                                    "Save F1 curve"));

        std::string export_str;
        export_str += app_cfg.export_onnx ? "onnx " : "";
        export_str += app_cfg.export_json ? "json " : "";
        export_str += app_cfg.export_yaml ? "yaml " : "";
        if (export_str.empty()) export_str = "(none)";
        menu.add_item(ui::menu_item(22, "Export Formats: " + export_str,
                                    "Model export formats (multi-select)"));
        menu.add_item(ui::menu_item(0, "[Back to Main Menu]",
                                    "Return to main menu"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        int choice = result.selected_id;

        if (choice == 0) break;

        // ---- 文本输入类参数 ----
        if (choice == 1) {
            // Model Name
            auto& ui_mgr = terminal::terminal_ui_manager::instance();
            auto sz = ui_mgr.get_terminal_size();
            std::string new_name = ui::terminal::input_text(
                "Enter model name:", app_cfg.model_name);
            if (!new_name.empty()) {
                app_cfg.model_name = new_name;
                LOG_INFO("Model name set to: {}", new_name);
            }
        }
        else if (choice == 2) {
            // Network Config — 从扫描列表选择
            auto configs = scan_network_configs();
            ui::interactive_menu sub_menu;
            sub_menu.set_title("Select Network Config");
            sub_menu.set_subtitle("Choose architecture config file");

            for (size_t i = 0; i < configs.size(); ++i) {
                sub_menu.add_item(ui::menu_item(static_cast<int>(i + 1),
                    basename_of(configs[i]), configs[i]));
            }
            if (configs.empty()) {
                // 手动输入
                sub_menu.add_item(ui::menu_item(1, "(no configs found, enter manually)"));
            }
            sub_menu.add_item(ui::menu_item(0, "[Back]"));

            auto sub_result = sub_menu.run();
            if (sub_result.action == ui::menu_action::selected) {
                if (sub_result.selected_id == 0) {
                    // back
                } else if (configs.empty()) {
                    auto path = ui::terminal::input_text("Enter config path:",
                        app_cfg.network_config_path);
                    if (!path.empty()) app_cfg.network_config_path = path;
                } else {
                    int idx = sub_result.selected_id - 1;
                    if (idx >= 0 && idx < static_cast<int>(configs.size())) {
                        app_cfg.network_config_path = configs[idx];
                        LOG_INFO("Network config: {}", configs[idx]);
                    }
                }
            }
        }
        else if (choice == 3) {
            // Dataset — 从扫描列表选择
            auto datasets = scan_datasets();
            ui::interactive_menu sub_menu;
            sub_menu.set_title("Select Dataset");
            sub_menu.set_subtitle("Choose training dataset");

            for (size_t i = 0; i < datasets.size(); ++i) {
                sub_menu.add_item(ui::menu_item(static_cast<int>(i + 1),
                    basename_of(datasets[i]), datasets[i]));
            }
            if (datasets.empty()) {
                sub_menu.add_item(ui::menu_item(1, "(no datasets found, enter manually)"));
            }
            sub_menu.add_item(ui::menu_item(0, "[Back]"));

            auto sub_result = sub_menu.run();
            if (sub_result.action == ui::menu_action::selected) {
                if (sub_result.selected_id == 0) {
                    // back
                } else if (datasets.empty()) {
                    auto path = ui::terminal::input_text("Enter dataset path:",
                        app_cfg.dataset_path);
                    if (!path.empty()) app_cfg.dataset_path = path;
                } else {
                    int idx = sub_result.selected_id - 1;
                    if (idx >= 0 && idx < static_cast<int>(datasets.size())) {
                        app_cfg.dataset_path = datasets[idx];
                        LOG_INFO("Dataset: {}", datasets[idx]);
                    }
                }
            }
        }
        else if (choice == 4) {
            // Epochs
            auto val = ui::terminal::input_text("Enter epochs:",
                std::to_string(app_cfg.epochs));
            if (!val.empty()) {
                try { app_cfg.epochs = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 5) {
            // Batch Size
            auto val = ui::terminal::input_text("Enter batch size:",
                std::to_string(app_cfg.batch_size));
            if (!val.empty()) {
                try { app_cfg.batch_size = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 6) {
            // Device
            ui::interactive_menu dev_menu;
            dev_menu.set_title("Select Device");
            dev_menu.add_item(ui::menu_item(0, "CPU", "Pure CPU execution (SIMD GEMM)"));
            dev_menu.add_item(ui::menu_item(1, "RHI (GPU)", "GPU via RHI compute shaders"));
            auto dev_result = dev_menu.run();
            if (dev_result.action == ui::menu_action::selected) {
                app_cfg.device = (dev_result.selected_id == 1)
                    ? compute::compute_device::RHI
                    : compute::compute_device::CPU;
                LOG_INFO("Device: {}", device_to_string(app_cfg.device));
            }
        }
        else if (choice == 7) {
            // Learning Rate
            auto val = ui::terminal::input_text("Enter learning rate:",
                std::to_string(app_cfg.learning_rate));
            if (!val.empty()) {
                try { app_cfg.learning_rate = std::stof(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 8) {
            // Weight Decay
            auto val = ui::terminal::input_text("Enter weight decay:",
                std::to_string(app_cfg.weight_decay));
            if (!val.empty()) {
                try { app_cfg.weight_decay = std::stof(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 9) {
            // Optimizer
            ui::interactive_menu opt_menu;
            opt_menu.set_title("Select Optimizer");
            opt_menu.add_item(ui::menu_item(0, "sgd", "Stochastic Gradient Descent"));
            opt_menu.add_item(ui::menu_item(1, "adam", "Adam optimizer"));
            opt_menu.add_item(ui::menu_item(2, "adamw", "AdamW optimizer"));
            auto opt_result = opt_menu.run();
            if (opt_result.action == ui::menu_action::selected) {
                const char* names[] = {"sgd", "adam", "adamw"};
                int idx = opt_result.selected_id;
                if (idx >= 0 && idx <= 2) {
                    app_cfg.optimizer = names[idx];
                    LOG_INFO("Optimizer: {}", app_cfg.optimizer);
                }
            }
        }
        else if (choice == 10) {
            // LR Scheduler
            ui::interactive_menu sched_menu;
            sched_menu.set_title("Select LR Scheduler");
            sched_menu.add_item(ui::menu_item(0, "cosine", "Cosine annealing"));
            sched_menu.add_item(ui::menu_item(1, "step", "Step decay"));
            sched_menu.add_item(ui::menu_item(2, "exponential", "Exponential decay"));
            sched_menu.add_item(ui::menu_item(3, "none", "Constant learning rate"));
            auto sched_result = sched_menu.run();
            if (sched_result.action == ui::menu_action::selected) {
                const char* names[] = {"cosine", "step", "exponential", "none"};
                int idx = sched_result.selected_id;
                if (idx >= 0 && idx <= 3) {
                    app_cfg.lr_scheduler_type = names[idx];
                    LOG_INFO("LR Scheduler: {}", app_cfg.lr_scheduler_type);
                }
            }
        }
        else if (choice == 11) {
            // Warmup Epochs
            auto val = ui::terminal::input_text("Enter warmup epochs:",
                std::to_string(app_cfg.warmup_epochs));
            if (!val.empty()) {
                try { app_cfg.warmup_epochs = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 12) {
            // Save Every
            auto val = ui::terminal::input_text("Enter save interval (0=disabled):",
                std::to_string(app_cfg.save_every));
            if (!val.empty()) {
                try { app_cfg.save_every = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 13) {
            // Checkpoint Dir
            auto val = ui::terminal::input_text("Enter checkpoint directory:",
                app_cfg.checkpoint_dir);
            if (!val.empty()) app_cfg.checkpoint_dir = val;
        }
        else if (choice == 14) {
            // Log Every
            auto val = ui::terminal::input_text("Enter log interval:",
                std::to_string(app_cfg.log_every));
            if (!val.empty()) {
                try { app_cfg.log_every = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 15) {
            // Val Interval
            auto val = ui::terminal::input_text("Enter validation interval (0=disabled):",
                std::to_string(app_cfg.val_interval));
            if (!val.empty()) {
                try { app_cfg.val_interval = std::stoi(val); }
                catch (...) { LOG_ERROR("Invalid number: {}", val); }
            }
        }
        else if (choice == 16) {
            app_cfg.test_on_finish = toggle_bool(app_cfg.test_on_finish);
            LOG_INFO("Test on finish: {}", bool_to_string(app_cfg.test_on_finish));
        }
        else if (choice == 17) {
            app_cfg.vis_enabled = toggle_bool(app_cfg.vis_enabled);
            LOG_INFO("Visualization: {}", bool_to_string(app_cfg.vis_enabled));
        }
        else if (choice == 18) {
            app_cfg.loss_curve_enabled = toggle_bool(app_cfg.loss_curve_enabled);
            LOG_INFO("Loss curve: {}", bool_to_string(app_cfg.loss_curve_enabled));
        }
        else if (choice == 19) {
            app_cfg.confusion_matrix_enabled = toggle_bool(app_cfg.confusion_matrix_enabled);
            LOG_INFO("Confusion matrix: {}", bool_to_string(app_cfg.confusion_matrix_enabled));
        }
        else if (choice == 20) {
            app_cfg.pr_curve_enabled = toggle_bool(app_cfg.pr_curve_enabled);
            LOG_INFO("PR curve: {}", bool_to_string(app_cfg.pr_curve_enabled));
        }
        else if (choice == 21) {
            app_cfg.f1_curve_enabled = toggle_bool(app_cfg.f1_curve_enabled);
            LOG_INFO("F1 curve: {}", bool_to_string(app_cfg.f1_curve_enabled));
        }
        else if (choice == 22) {
            // Export Formats — multi-select 子菜单
            while (true) {
                ui::interactive_menu exp_menu;
                exp_menu.set_title("Export Formats (toggle)");
                exp_menu.add_item(ui::menu_item(1, "ONNX: " + bool_to_string(app_cfg.export_onnx),
                                                "ONNX model format"));
                exp_menu.add_item(ui::menu_item(2, "JSON: " + bool_to_string(app_cfg.export_json),
                                                "JSON model format"));
                exp_menu.add_item(ui::menu_item(3, "YAML: " + bool_to_string(app_cfg.export_yaml),
                                                "YAML model format"));
                exp_menu.add_item(ui::menu_item(0, "[Done]"));

                auto exp_result = exp_menu.run();
                if (exp_result.action != ui::menu_action::selected) break;
                if (exp_result.selected_id == 0) break;

                if (exp_result.selected_id == 1) app_cfg.export_onnx = toggle_bool(app_cfg.export_onnx);
                else if (exp_result.selected_id == 2) app_cfg.export_json = toggle_bool(app_cfg.export_json);
                else if (exp_result.selected_id == 3) app_cfg.export_yaml = toggle_bool(app_cfg.export_yaml);
            }
        }
    }
}

// ==================== 构建 TrainConfig ====================

static TrainConfig build_train_config(const TrainAppConfig& app_cfg) {
    TrainConfig cfg;
    cfg.epochs = app_cfg.epochs;
    cfg.batch_size = static_cast<size_t>(app_cfg.batch_size);
    cfg.device = app_cfg.device;
    cfg.learning_rate = app_cfg.learning_rate;
    cfg.weight_decay = app_cfg.weight_decay;
    cfg.optimizer = app_cfg.optimizer;
    cfg.lr_scheduler_type = app_cfg.lr_scheduler_type;
    cfg.warmup_epochs = app_cfg.warmup_epochs;
    cfg.save_every = app_cfg.save_every;
    cfg.checkpoint_dir = app_cfg.checkpoint_dir;
    cfg.log_every = app_cfg.log_every;
    cfg.val_interval = app_cfg.val_interval;
    cfg.test_on_finish = app_cfg.test_on_finish;
    cfg.model_name = app_cfg.model_name;
    cfg.vis_dir = app_cfg.vis_dir;

    // 可视化
    cfg.vis_cfg.enabled = app_cfg.vis_enabled;
    cfg.vis_cfg.loss_curve.enabled = app_cfg.loss_curve_enabled;
    cfg.vis_cfg.confusion_matrix.enabled = app_cfg.confusion_matrix_enabled;
    cfg.vis_cfg.pr_curve.enabled = app_cfg.pr_curve_enabled;
    cfg.vis_cfg.f1_curve.enabled = app_cfg.f1_curve_enabled;

    // 导出
    cfg.export_cfg.enabled = app_cfg.export_enabled ||
                             app_cfg.export_onnx || app_cfg.export_json || app_cfg.export_yaml;
    if (app_cfg.export_onnx) cfg.export_cfg.formats.push_back("onnx");
    if (app_cfg.export_json) cfg.export_cfg.formats.push_back("json");
    if (app_cfg.export_yaml) cfg.export_cfg.formats.push_back("yaml");

    return cfg;
}

// ==================== 配置确认摘要 ====================

static void print_config_summary(const TrainAppConfig& app_cfg) {
    std::ostringstream oss;
    oss << "\n========== Training Configuration ==========\n";
    oss << "  Model Name      : " << app_cfg.model_name << "\n";
    oss << "  Network Config  : "
         << (app_cfg.network_config_path.empty() ? "(auto)" : app_cfg.network_config_path) << "\n";
    oss << "  Dataset         : "
         << (app_cfg.dataset_path.empty() ? "(not set)" : app_cfg.dataset_path) << "\n";
    oss << "  Epochs          : " << app_cfg.epochs << "\n";
    oss << "  Batch Size      : " << app_cfg.batch_size << "\n";
    oss << "  Device          : " << device_to_string(app_cfg.device) << "\n";
    oss << "  Learning Rate   : " << app_cfg.learning_rate << "\n";
    oss << "  Weight Decay    : " << app_cfg.weight_decay << "\n";
    oss << "  Optimizer       : " << app_cfg.optimizer << "\n";
    oss << "  LR Scheduler    : " << app_cfg.lr_scheduler_type << "\n";
    oss << "  Warmup Epochs   : " << app_cfg.warmup_epochs << "\n";
    oss << "  Save Every      : " << app_cfg.save_every
         << (app_cfg.save_every == 0 ? " (disabled)" : "") << "\n";
    oss << "  Checkpoint Dir  : " << app_cfg.checkpoint_dir << "\n";
    oss << "  Log Every       : " << app_cfg.log_every << "\n";
    oss << "  Val Interval    : " << app_cfg.val_interval
         << (app_cfg.val_interval == 0 ? " (disabled)" : "") << "\n";
    oss << "  Test on Finish  : " << (app_cfg.test_on_finish ? "Yes" : "No") << "\n";
    oss << "  Visualization   : " << (app_cfg.vis_enabled ? "Yes" : "No") << "\n";
    oss << "  Loss Curve      : " << (app_cfg.loss_curve_enabled ? "Yes" : "No") << "\n";
    oss << "  Confusion Matrix: " << (app_cfg.confusion_matrix_enabled ? "Yes" : "No") << "\n";
    oss << "  PR Curve        : " << (app_cfg.pr_curve_enabled ? "Yes" : "No") << "\n";
    oss << "  F1 Curve        : " << (app_cfg.f1_curve_enabled ? "Yes" : "No") << "\n";
    oss << "  Export Formats  : ";
    if (app_cfg.export_onnx) oss << "onnx ";
    if (app_cfg.export_json) oss << "json ";
    if (app_cfg.export_yaml) oss << "yaml ";
    if (!app_cfg.export_onnx && !app_cfg.export_json && !app_cfg.export_yaml) oss << "(none)";
    oss << "\n";
    oss << "============================================\n";
    LOG_INFO("{}", oss.str());
}

// ==================== 开始训练 ====================

static void start_training(TrainAppConfig& app_cfg) {
    // 检查必要参数
    if (app_cfg.network_config_path.empty()) {
        LOG_ERROR("Network config not set! Please set it in parameters.");
        return;
    }
    if (app_cfg.dataset_path.empty()) {
        LOG_ERROR("Dataset path not set! Please set it in parameters.");
        return;
    }

    // 确认对话
    print_config_summary(app_cfg);

    // 确认启动
    ui::interactive_menu confirm_menu;
    confirm_menu.set_title("Start Training?");
    confirm_menu.add_item(ui::menu_item(1, "Start Training", "Begin YOLOv8 training"));
    confirm_menu.add_item(ui::menu_item(2, "Back to Config", "Review parameters"));
    confirm_menu.add_item(ui::menu_item(0, "Cancel", "Return to main menu"));

    auto confirm = confirm_menu.run();
    if (confirm.action != ui::menu_action::selected || confirm.selected_id != 1) {
        return;
    }

    LOG_INFO("Loading network config from: {}", app_cfg.network_config_path);

    // 解析网络配置
    auto config_result = ConfigParser::parse_network(app_cfg.network_config_path);
    if (!config_result.ok()) {
        LOG_ERROR("Failed to parse network config: {}", app_cfg.network_config_path);
        return;
    }
    NetworkConfig net_config = config_result.value();

    // 构建训练配置
    TrainConfig train_cfg = build_train_config(app_cfg);

    // 设置数据集路径
    net_config.dataset.path = app_cfg.dataset_path;

    LOG_INFO("Building DAG trainer...");
    DAGTrainer trainer;

    auto build_result = trainer.build(net_config);
    if (!build_result.ok()) {
        LOG_ERROR("Failed to build DAG trainer!");
        return;
    }

    LOG_INFO("Starting training: {} epochs, batch_size={}", train_cfg.epochs, train_cfg.batch_size);

    auto train_result = trainer.run(train_cfg);

    if (train_result.ok()) {
        LOG_INFO("Training completed! Final loss: {:.6f}", train_result.final_loss);
        LOG_INFO("Total time: {:.1f}s", train_result.timing.total_seconds);

        if (!train_result.exported_files.empty()) {
            LOG_INFO("Exported files:");
            for (const auto& f : train_result.exported_files) {
                LOG_INFO("  - {}", f);
            }
        }
    } else {
        LOG_ERROR("Training failed: {}", train_result.message);
    }
}

// ==================== 新建项目 ====================

static void create_new_project(TrainAppConfig& app_cfg) {
    ui::interactive_menu proj_menu;
    proj_menu.set_title("Create New Project");
    proj_menu.set_subtitle("Create a new model output directory");
    proj_menu.add_item(ui::menu_item(1, "Create with custom name"));
    proj_menu.add_item(ui::menu_item(2, "Use current model name: " + app_cfg.model_name));
    proj_menu.add_item(ui::menu_item(0, "[Back]"));

    auto result = proj_menu.run();
    if (result.action != ui::menu_action::selected) return;

    std::string project_name;
    if (result.selected_id == 1) {
        project_name = ui::terminal::input_text("Enter project name:", app_cfg.model_name);
        if (project_name.empty()) return;
    } else if (result.selected_id == 2) {
        project_name = app_cfg.model_name;
    } else {
        return;
    }

    std::string project_dir = get_resource_path("res/models/" + project_name);

    if (std::filesystem::exists(project_dir)) {
        LOG_WARN("Project directory already exists: {}", project_dir);
        ui::interactive_menu exist_menu;
        exist_menu.set_title("Project Exists");
        exist_menu.add_item(ui::menu_item(1, "Use existing directory"));
        exist_menu.add_item(ui::menu_item(0, "[Cancel]"));
        auto exist_result = exist_menu.run();
        if (exist_result.action != ui::menu_action::selected || exist_result.selected_id != 1) {
            return;
        }
    } else {
        std::error_code ec;
        std::filesystem::create_directories(project_dir, ec);
        if (ec) {
            LOG_ERROR("Failed to create directory: {} ({})", project_dir, ec.message());
            return;
        }
        LOG_INFO("Created project directory: {}", project_dir);
    }

    // 更新配置
    app_cfg.model_name = project_name;
    app_cfg.checkpoint_dir = project_dir;
    LOG_INFO("Project '{}' ready! Checkpoint dir: {}", project_name, project_dir);
}

// ==================== 主菜单 ====================

static void main_menu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("YOLOv8 Interactive Training");
        menu.set_subtitle("Configure and launch YOLOv8 model training");
        menu.add_item(ui::menu_item(1, "Start Training",
                                    "Launch training with current configuration"));
        menu.add_item(ui::menu_item(2, "Configure Parameters",
                                    "Modify training hyperparameters and options"));
        menu.add_item(ui::menu_item(3, "New Project",
                                    "Create a new model output directory"));
        menu.add_item(ui::menu_item(0, "Exit",
                                    "Exit the program"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1:
                start_training(app_cfg);
                break;
            case 2:
                config_menu(app_cfg);
                break;
            case 3:
                create_new_project(app_cfg);
                break;
            case 0:
            default:
                return;
        }
    }
}

// ==================== main ====================

int main() {
    LOG_INFO("YOLOv8 Interactive Training Program");
    LOG_INFO("====================================");

    TrainAppConfig app_cfg;
    main_menu(app_cfg);

    LOG_INFO("Goodbye!");
    return 0;
}
