/**
 * @file train_yolov8.cpp
 * @brief 交互式 YOLOv8 训练配置和启动程序（中文界面）
 *
 * 终端引导用户配置所有训练参数，显示可配置选项列表，用户选择修改，然后开始训练。
 * 使用 interactive_menu 和 text_input 控件进行交互。
 */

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

// stb_image 实现宏（仅在本源文件定义一次）
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

using namespace AI::neural_network;
using namespace AI::neural_network::training;

// GPU 后端类型（用于选择 GL 或 DX12）
enum class GpuBackendType {
    None,       // CPU
    OpenGL,     // RHI-OpenGL
    DirectX12   // RHI-DX12
};

// ==================== 预设模型定义 ====================

struct ModelPreset {
    std::string name;
    std::string description;
    const char* json_config;
};

static const std::vector<ModelPreset> MODEL_PRESETS = {
    // 官方参数版实测 ~2.46M(nc=1)/~2.49M(nc=80)——库浅 detect 头比 ultralytics
    // 完整头的 3.2M 小，故标签取 ~2.5M；"最快"归窄通道 small
    {"yolov8n", "Nano (~2.5M params, 官方参数)", yolov8::presets::YOLOV8N_JSON},
    // 窄通道快速版：与 yolov8n 仅 operators 段（通道/重复数）不同，loss 等库特殊配置一致
    {"yolov8small", "Small 窄通道版 (~0.2M params, 最快)", yolov8::presets::YOLOV8_SMALL_JSON},
};

// ==================== 应用配置结构 ====================

struct TrainAppConfig {
    // 基础参数
    std::string model_name = "yolov8n";  // 默认使用 yolov8n 预设
    std::string selected_preset_name;   // 用户显式选择的网络预设名（空=未选择过，回退按 model_name 匹配）
    std::string network_config_path;    // 网络结构配置文件路径（.json / .yaml）
    std::string dataset_path;           // 数据集路径
    std::string checkpoint_dir;         // 检查点目录（空=自动生成）
    std::string vis_dir;                // 可视化目录（空=自动生成）

    // 训练超参数
    int epochs = 100;
    int batch_size = 16;
    GpuBackendType gpu_backend = GpuBackendType::DirectX12;  // GPU 后端选择
    float learning_rate = 0.01f;
    float weight_decay = 0.0005f;
    std::string optimizer = "sgd";
    std::string lr_scheduler_type = "cosine";
    int warmup_epochs = 3;
    float warmup_lr = 0.001f;
    float final_lr = 0.0001f;
    int save_every = 0;
    int log_every = 1;  // 默认每轮输出日志
    int val_interval = 10;  // 默认每10轮验证一次
    bool test_on_finish = false;
    bool autocast = true;   // fp16 混合精度训练（demo 默认开启；库层 TrainConfig::autocast 缺省仍为 false）
                            // 仅 GPU 路径生效，CPU 下 no-op——OFF 轨位级铁律由库层缺省保证

    // 可视化配置
    bool vis_enabled = true;   // 默认开启可视化
    bool loss_curve_enabled = true;
    bool confusion_matrix_enabled = true;
    bool pr_curve_enabled = true;
    bool f1_curve_enabled = true;

    // 导出配置
    bool export_enabled = true;  // 默认启用导出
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

/// 扫描 res/datasets/ 下可用的数据集
static std::vector<std::string> scan_datasets() {
    std::vector<std::string> datasets;
    std::string datasets_dir = get_resource_path("res/datasets");

    if (!std::filesystem::exists(datasets_dir)) {
        datasets_dir = get_resource_path("res/dataset");
    }
    if (!std::filesystem::exists(datasets_dir)) {
        return datasets;
    }

    for (const auto& entry : std::filesystem::directory_iterator(datasets_dir)) {
        if (!entry.is_directory()) {
            auto ext = entry.path().extension().string();
            if (ext == ".ndjson" || ext == ".yaml" || ext == ".json") {
                datasets.push_back(entry.path().string());
            }
            continue;
        }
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

/// 扫描 res/ 下可用的网络结构配置文件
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
static std::string device_to_string(GpuBackendType backend) {
    switch (backend) {
        case GpuBackendType::None: return "CPU";
        case GpuBackendType::OpenGL: return "RHI-OpenGL";
        case GpuBackendType::DirectX12: return "RHI-DX12";
        default: return "Unknown";
    }
}

/// 获取文件名（不含路径）
static std::string basename_of(const std::string& path) {
    auto pos = path.find_last_of("/\\");
    return (pos != std::string::npos) ? path.substr(pos + 1) : path;
}

/// 构建 TrainConfig
static TrainConfig build_train_config(const TrainAppConfig& app_cfg) {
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

    // 导出
    cfg.export_cfg.enabled = app_cfg.export_enabled;
    cfg.export_cfg.export_on_finish = true;
    if (app_cfg.export_onnx) cfg.export_cfg.formats.push_back("onnx");
    if (app_cfg.export_json) cfg.export_cfg.formats.push_back("json");
    if (app_cfg.export_yaml) cfg.export_cfg.formats.push_back("yaml");

    return cfg;
}

/// 构建训练配置摘要文本（供确认菜单展示，不走控制台日志输出）
static std::string build_config_summary(const TrainAppConfig& app_cfg) {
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

// ==================== 参数配置菜单 ====================

static void config_menu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("训练参数配置");
        menu.set_subtitle("选择要修改的参数，ESC 返回主菜单");

        menu.add_item(ui::menu_item(1,
            "模型名称",
            "当前: " + app_cfg.model_name));
        menu.add_item(ui::menu_item(2,
            "网络配置 (Network Config)",
            app_cfg.network_config_path.empty() ? "当前: (预设)" : "当前: " + basename_of(app_cfg.network_config_path)));
        menu.add_item(ui::menu_item(3,
            "数据集路径 (Dataset)",
            app_cfg.dataset_path.empty() ? "当前: (未设置)" : "当前: " + basename_of(app_cfg.dataset_path)));
        menu.add_item(ui::menu_item(4,
            "训练轮数 (Epochs)",
            "当前: " + std::to_string(app_cfg.epochs)));
        menu.add_item(ui::menu_item(5,
            "批大小 (Batch Size)",
            "当前: " + std::to_string(app_cfg.batch_size)));
        menu.add_item(ui::menu_item(6,
            "计算设备 (Device)",
            "当前: " + device_to_string(app_cfg.gpu_backend)));
        menu.add_item(ui::menu_item(7,
            "初始学习率 (Learning Rate)",
            "当前: " + std::to_string(app_cfg.learning_rate)));
        menu.add_item(ui::menu_item(8,
            "最终权重衰减 (Weight Decay)",
            "当前: " + std::to_string(app_cfg.weight_decay)));
        menu.add_item(ui::menu_item(9,
            "优化器 (Optimizer)",
            "当前: " + app_cfg.optimizer));
        menu.add_item(ui::menu_item(10,
            "学习率调度器 (LR Scheduler)",
            "当前: " + app_cfg.lr_scheduler_type));
        menu.add_item(ui::menu_item(11,
            "Warmup 轮数",
            "当前: " + std::to_string(app_cfg.warmup_epochs)));
        menu.add_item(ui::menu_item(12,
            "保存间隔 (Save Every)",
            "当前: " + std::to_string(app_cfg.save_every) + " (0=不保存)"));
        menu.add_item(ui::menu_item(13,
            "日志间隔 (Log Every)",
            "当前: " + std::to_string(app_cfg.log_every)));
        menu.add_item(ui::menu_item(14,
            "验证间隔 (Val Interval)",
            "当前: " + std::to_string(app_cfg.val_interval) + " (0=关闭)"));
        menu.add_item(ui::menu_item(15,
            "训练后测试 (Test on Finish)",
            app_cfg.test_on_finish ? "当前: 开启" : "当前: 关闭"));
        menu.add_item(ui::menu_item(16,
            "可视化 (Visualization)",
            app_cfg.vis_enabled ? "当前: 开启" : "当前: 关闭"));
        menu.add_item(ui::menu_item(17,
            "导出格式 (Export)",
            "ONNX:" + std::string(app_cfg.export_onnx ? "是" : "否") +
            " JSON:" + std::string(app_cfg.export_json ? "是" : "否") +
            " YAML:" + std::string(app_cfg.export_yaml ? "是" : "否")));
        menu.add_item(ui::menu_item(18,
            "混合精度 (Autocast)",
            app_cfg.autocast ? "当前: 开启 (fp16)" : "当前: 关闭"));
        menu.add_item(ui::menu_item(0, "[返回主菜单]"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        int choice = result.selected_id;
        if (choice == 0) break;

        if (choice == 1) {
            std::string new_name = ui::terminal::input_text("输入模型名称:", app_cfg.model_name);
            if (!new_name.empty()) app_cfg.model_name = new_name;
        }
        else if (choice == 2) {
            ui::interactive_menu net_menu;
            net_menu.set_title("选择网络配置");
            net_menu.set_subtitle("选择预设模型或自定义配置文件");

            int id = 1;
            for (const auto& preset : MODEL_PRESETS) {
                net_menu.add_item(ui::menu_item(id++, preset.name, preset.description));
            }
            net_menu.add_item(ui::menu_item(id++, "--- 从文件选择 ---", "", false));

            auto configs = scan_network_configs();
            for (size_t i = 0; i < configs.size(); ++i) {
                net_menu.add_item(ui::menu_item(id++, basename_of(configs[i]), configs[i]));
            }
            net_menu.add_item(ui::menu_item(0, "[返回]"));

            auto net_result = net_menu.run();
            if (net_result.action == ui::menu_action::selected && net_result.selected_id > 0) {
                int sel = net_result.selected_id;
                if (sel <= static_cast<int>(MODEL_PRESETS.size())) {
                    // 只切换网络结构预设，不覆盖 model_name：模型名是输出名称，与预设是两个独立概念
                    app_cfg.network_config_path = "";
                    // 记录用户显式选择的预设，训练时按此解析，避免被自定义 model_name 干扰
                    app_cfg.selected_preset_name = MODEL_PRESETS[sel - 1].name;
                    LOG_INFO("已选择预设: {} - {}", MODEL_PRESETS[sel - 1].name, MODEL_PRESETS[sel - 1].description);
                } else {
                    int file_idx = sel - static_cast<int>(MODEL_PRESETS.size()) - 1;
                    if (file_idx >= 0 && file_idx < static_cast<int>(configs.size())) {
                        app_cfg.network_config_path = configs[file_idx];
                        // 配置文件路径优先级高于预设，清空预设选择保持文件优先语义
                        app_cfg.selected_preset_name = "";
                        LOG_INFO("已选择配置文件: {}", basename_of(configs[file_idx]));
                    }
                }
            }
        }
        else if (choice == 3) {
            auto datasets = scan_datasets();
            if (datasets.empty()) {
                std::string path = ui::terminal::input_text("未找到数据集，请手动输入 NDJSON 路径:", "");
                if (!path.empty()) app_cfg.dataset_path = path;
            } else {
                ui::interactive_menu ds_menu;
                ds_menu.set_title("选择数据集");
                for (size_t i = 0; i < datasets.size(); ++i) {
                    ds_menu.add_item(ui::menu_item(static_cast<int>(i + 1), basename_of(datasets[i])));
                }
                ds_menu.add_item(ui::menu_item(0, "[返回]"));

                auto ds_result = ds_menu.run();
                if (ds_result.action == ui::menu_action::selected && ds_result.selected_id > 0) {
                    int idx = ds_result.selected_id - 1;
                    if (idx >= 0 && idx < static_cast<int>(datasets.size())) {
                        app_cfg.dataset_path = datasets[idx];
                        LOG_INFO("已选择数据集: {}", basename_of(datasets[idx]));
                    }
                }
            }
        }
        else if (choice == 4) {
            std::string val = ui::terminal::input_text("输入训练轮数:", std::to_string(app_cfg.epochs));
            if (!val.empty()) app_cfg.epochs = std::stoi(val);
        }
        else if (choice == 5) {
            std::string val = ui::terminal::input_text("输入批大小:", std::to_string(app_cfg.batch_size));
            if (!val.empty()) app_cfg.batch_size = std::stoi(val);
        }
        else if (choice == 6) {
            ui::interactive_menu dev_menu;
            dev_menu.set_title("选择计算设备 (Device)");
            dev_menu.add_item(ui::menu_item(1, "CPU", "纯 CPU 训练 (SIMD GEMM)"));
            dev_menu.add_item(ui::menu_item(2, "RHI-OpenGL", "OpenGL GPU 加速训练"));
            dev_menu.add_item(ui::menu_item(3, "RHI-DX12", "DirectX 12 GPU 加速训练"));
            dev_menu.add_item(ui::menu_item(0, "[返回]"));

            auto dev_result = dev_menu.run();
            if (dev_result.action == ui::menu_action::selected) {
                if (dev_result.selected_id == 1) app_cfg.gpu_backend = GpuBackendType::None;
                else if (dev_result.selected_id == 2) app_cfg.gpu_backend = GpuBackendType::OpenGL;
                else if (dev_result.selected_id == 3) app_cfg.gpu_backend = GpuBackendType::DirectX12;
                // 设备切换与混合精度联动：CPU 下 autocast 为 no-op，即时提示
                if (app_cfg.gpu_backend == GpuBackendType::None && app_cfg.autocast) {
                    LOG_WARN("已切换到 CPU，混合精度将 no-op（仅 GPU 路径生效）");
                }
            }
        }
        else if (choice == 7) {
            std::string val = ui::terminal::input_text("输入初始学习率:", std::to_string(app_cfg.learning_rate));
            if (!val.empty()) app_cfg.learning_rate = std::stof(val);
        }
        else if (choice == 8) {
            std::string val = ui::terminal::input_text("输入权重衰减:", std::to_string(app_cfg.weight_decay));
            if (!val.empty()) app_cfg.weight_decay = std::stof(val);
        }
        else if (choice == 9) {
            ui::interactive_menu opt_menu;
            opt_menu.set_title("选择优化器");
            opt_menu.add_item(ui::menu_item(1, "SGD", "随机梯度下降"));
            opt_menu.add_item(ui::menu_item(2, "Adam", "自适应矩估计"));
            opt_menu.add_item(ui::menu_item(3, "AdamW", "Adam with Weight Decay"));
            opt_menu.add_item(ui::menu_item(0, "[返回]"));

            auto opt_result = opt_menu.run();
            if (opt_result.action == ui::menu_action::selected) {
                if (opt_result.selected_id == 1) app_cfg.optimizer = "sgd";
                else if (opt_result.selected_id == 2) app_cfg.optimizer = "adam";
                else if (opt_result.selected_id == 3) app_cfg.optimizer = "adamw";
            }
        }
        else if (choice == 10) {
            ui::interactive_menu lr_menu;
            lr_menu.set_title("选择学习率调度器");
            lr_menu.add_item(ui::menu_item(1, "cosine", "余弦退火"));
            lr_menu.add_item(ui::menu_item(2, "step", "阶梯衰减"));
            lr_menu.add_item(ui::menu_item(3, "exponential", "指数衰减"));
            lr_menu.add_item(ui::menu_item(4, "none", "固定学习率"));
            lr_menu.add_item(ui::menu_item(0, "[返回]"));

            auto lr_result = lr_menu.run();
            if (lr_result.action == ui::menu_action::selected) {
                if (lr_result.selected_id == 1) app_cfg.lr_scheduler_type = "cosine";
                else if (lr_result.selected_id == 2) app_cfg.lr_scheduler_type = "step";
                else if (lr_result.selected_id == 3) app_cfg.lr_scheduler_type = "exponential";
                else if (lr_result.selected_id == 4) app_cfg.lr_scheduler_type = "none";
            }
        }
        else if (choice == 11) {
            std::string val = ui::terminal::input_text("输入 Warmup 轮数:", std::to_string(app_cfg.warmup_epochs));
            if (!val.empty()) app_cfg.warmup_epochs = std::stoi(val);
        }
        else if (choice == 12) {
            std::string val = ui::terminal::input_text("输入保存间隔 (0=不保存):", std::to_string(app_cfg.save_every));
            if (!val.empty()) app_cfg.save_every = std::stoi(val);
        }
        else if (choice == 13) {
            std::string val = ui::terminal::input_text("输入日志间隔:", std::to_string(app_cfg.log_every));
            if (!val.empty()) app_cfg.log_every = std::stoi(val);
        }
        else if (choice == 14) {
            std::string val = ui::terminal::input_text("输入验证间隔 (0=关闭):", std::to_string(app_cfg.val_interval));
            if (!val.empty()) app_cfg.val_interval = std::stoi(val);
        }
        else if (choice == 15) {
            app_cfg.test_on_finish = !app_cfg.test_on_finish;
            LOG_INFO("训练后测试: {}", app_cfg.test_on_finish ? "开启" : "关闭");
        }
        else if (choice == 16) {
            app_cfg.vis_enabled = !app_cfg.vis_enabled;
            LOG_INFO("可视化: {}", app_cfg.vis_enabled ? "开启" : "关闭");
        }
        else if (choice == 17) {
            ui::interactive_menu exp_menu;
            exp_menu.set_title("选择导出格式");
            exp_menu.add_item(ui::menu_item(1, "ONNX", app_cfg.export_onnx ? "[已选]" : ""));
            exp_menu.add_item(ui::menu_item(2, "JSON", app_cfg.export_json ? "[已选]" : ""));
            exp_menu.add_item(ui::menu_item(3, "YAML", app_cfg.export_yaml ? "[已选]" : ""));
            exp_menu.add_item(ui::menu_item(0, "[确认]"));

            auto exp_result = exp_menu.run();
            if (exp_result.action == ui::menu_action::selected) {
                if (exp_result.selected_id == 1) app_cfg.export_onnx = !app_cfg.export_onnx;
                else if (exp_result.selected_id == 2) app_cfg.export_json = !app_cfg.export_json;
                else if (exp_result.selected_id == 3) app_cfg.export_yaml = !app_cfg.export_yaml;
            }
            app_cfg.export_enabled = app_cfg.export_onnx || app_cfg.export_json || app_cfg.export_yaml;
        }
        else if (choice == 18) {
            ui::interactive_menu ac_menu;
            ac_menu.set_title("混合精度 (Autocast)");
            ac_menu.set_subtitle("主权重 fp32，前向/反向 fp16 存储与计算");
            ac_menu.add_item(ui::menu_item(1, "开启",
                app_cfg.autocast ? "当前: 开启 (fp16)" : ""));
            ac_menu.add_item(ui::menu_item(2, "关闭",
                app_cfg.autocast ? "" : "当前: 关闭"));
            ac_menu.add_item(ui::menu_item(0, "[返回]"));

            auto ac_result = ac_menu.run();
            if (ac_result.action == ui::menu_action::selected) {
                if (ac_result.selected_id == 1) app_cfg.autocast = true;
                else if (ac_result.selected_id == 2) app_cfg.autocast = false;
                LOG_INFO("混合精度 (autocast): {}", app_cfg.autocast ? "开启" : "关闭");
                if (app_cfg.autocast && app_cfg.gpu_backend == GpuBackendType::None) {
                    LOG_WARN("当前计算设备为 CPU，autocast 将 no-op（库层仅 GPU 路径生效）");
                }
            }
        }
    }
}

// ==================== NetworkConfig 落盘（推理侧结构回读来源） ====================

// 把 std::any 参数值转成 nlohmann::json（仅序列化 ConfigParser 支持回读的类型；
// 其余类型告警跳过，保证写出的 JSON 一定能被 parse_network 完整读回）
static nlohmann::json any_param_to_json(const std::string& key, const std::any& v) {
    if (auto* p = std::any_cast<int>(&v))         return nlohmann::json(*p);
    if (auto* p = std::any_cast<double>(&v))      return nlohmann::json(*p);
    if (auto* p = std::any_cast<bool>(&v))        return nlohmann::json(*p);
    if (auto* p = std::any_cast<std::string>(&v)) return nlohmann::json(*p);
    if (auto* p = std::any_cast<std::vector<int>>(&v)) return nlohmann::json(*p);
    LOG_WARN("网络配置参数 '{}' 类型不受 ConfigParser 支持，序列化时跳过", key);
    return nullptr;
}

// 把 NetworkConfig 序列化为可被 ConfigParser::parse_network 完整回读的 JSON 字符串。
// 库内无现成 NetworkConfig→json 序列化（BasicNetwork::serialize 不含 params/connections），
// 故在 demo 内实现；字段口径与 config_parser.cpp 的 json_to_config 解析分支一一对应。
static std::string serialize_network_config(const NetworkConfig& cfg) {
    nlohmann::json j;
    j["name"] = cfg.name;
    j["version"] = cfg.version;

    j["operators"] = nlohmann::json::array();
    for (const auto& op : cfg.operators) {
        nlohmann::json jo;
        jo["type"] = op.type;
        jo["name"] = op.name;
        nlohmann::json jp = nlohmann::json::object();
        for (const auto& [key, val] : op.params) {
            jp[key] = any_param_to_json(key, val);
        }
        jo["params"] = std::move(jp);
        j["operators"].push_back(std::move(jo));
    }

    j["connections"] = nlohmann::json::array();
    for (const auto& conn : cfg.connections) {
        j["connections"].push_back({
            {"from", conn.from}, {"to", conn.to}, {"input_index", conn.input_index}});
    }

    nlohmann::json jl;
    jl["type"] = cfg.loss.type;
    nlohmann::json jlp = nlohmann::json::object();
    for (const auto& [key, val] : cfg.loss.params) {
        if (auto* p = std::any_cast<std::string>(&val))      jlp[key] = *p;
        else if (auto* p = std::any_cast<bool>(&val))        jlp[key] = *p;
        else if (auto* p = std::any_cast<double>(&val))      jlp[key] = *p;
        else if (auto* p = std::any_cast<int>(&val))         jlp[key] = static_cast<double>(*p);
        else LOG_WARN("损失函数参数 '{}' 类型不受 ConfigParser 支持，序列化时跳过", key);
    }
    jl["params"] = std::move(jlp);
    j["loss"] = std::move(jl);

    nlohmann::json jd;
    jd["type"] = cfg.dataset.type;
    jd["path"] = cfg.dataset.path;
    jd["images_dir"] = cfg.dataset.images_dir;
    jd["img_size"] = cfg.dataset.img_size;
    jd["cache_size"] = cfg.dataset.cache_size;
    jd["download_images"] = cfg.dataset.download_images;
    jd["fallback"] = cfg.dataset.fallback;
    j["dataset"] = std::move(jd);

    // operator_fusion 落盘训练侧实际生效值（与 trainer.build(net_config) 传入值一致：
    // GPU 分支置 false，CPU 分支保持默认 true）。ConfigParser 无此解析分支（回读恒 true），
    // 推理侧 run_yolov8 直接用 nlohmann 读该键覆盖，保证 build_dag 融合行为与训练
    // 构建 DAG 时一致，算子数与 ONNX 导出对齐（否则 CPU 训练模型推理硬 false 会
    // 触发 checkpoint_io 节点数校验失败）。
    j["operator_fusion"] = cfg.operator_fusion;

    return j.dump(2);
}

// 解析 detect_head 的 num_classes 参数为整数（"auto"/-1/负数视为 auto 占位，返回 -1）
static int read_detect_num_classes(const OperatorConfig& op) {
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
static void resolve_detect_num_classes(NetworkConfig& cfg, int actual_nc) {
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

// ==================== 开始训练 ====================

static void start_training(TrainAppConfig& app_cfg) {
    LOG_INFO("start_training 被调用");
    LOG_INFO("network_config_path: '{}'", app_cfg.network_config_path);
    LOG_INFO("model_name: '{}'", app_cfg.model_name);
    LOG_INFO("dataset_path: '{}'", app_cfg.dataset_path);

    if (app_cfg.network_config_path.empty() && MODEL_PRESETS.empty()) {
        LOG_ERROR("未设置网络配置！请在参数中设置。");
        return;
    }
    if (app_cfg.dataset_path.empty()) {
        LOG_ERROR("未设置数据集路径！请在参数中设置。");
        return;
    }

    // 确认菜单：配置摘要按行拆分为只读项内嵌展示，操作项位于摘要之后
    ui::interactive_menu confirm_menu;
    confirm_menu.set_title("训练配置确认");
    confirm_menu.set_subtitle("请核对以下配置，选择是否开始训练");

    int summary_count = 0;
    std::istringstream summary_stream(build_config_summary(app_cfg));
    std::string summary_line;
    while (std::getline(summary_stream, summary_line)) {
        // 跳过空行与纯等号装饰线（菜单边框已提供分隔，首个带文字的横幅保留作分节标题）
        if (summary_line.find_first_not_of("= \t") == std::string::npos) continue;
        confirm_menu.add_item(ui::menu_item(-1, "  " + summary_line, "", false));
        ++summary_count;
    }

    confirm_menu.add_item(ui::menu_item(1, "开始训练", "启动 YOLOv8 训练"));
    confirm_menu.add_item(ui::menu_item(2, "返回配置", "检查参数"));
    confirm_menu.add_item(ui::menu_item(0, "取消", "返回主菜单"));
    // 初始选中"开始训练"，避免光标落在只读摘要行上
    confirm_menu.set_selected_index(summary_count);

    auto confirm = confirm_menu.run();
    LOG_INFO("用户选择: action={}, selected_id={}", static_cast<int>(confirm.action), confirm.selected_id);
    if (confirm.action != ui::menu_action::selected || confirm.selected_id != 1) {
        LOG_INFO("用户取消训练");
        return;
    }

    // 注册内置算子（必须在解析配置之前）
    LOG_INFO("注册内置算子...");
    ensure_built_in_registered();

    // 初始化 GPU 后端（如果选择了 GPU）
    if (app_cfg.gpu_backend != GpuBackendType::None) {
        rhi::backend_type backend = (app_cfg.gpu_backend == GpuBackendType::DirectX12)
            ? rhi::backend_type::directx12
            : rhi::backend_type::opengl;

        LOG_INFO("初始化 GPU 后端: {}...", device_to_string(app_cfg.gpu_backend));
        auto& ctx = compute::compute_context::instance();

        // 如果已经初始化过，先关闭
        if (ctx.available()) {
            LOG_INFO("GPU 后端已初始化，跳过");
        } else {
            // 注册 RHI 后端
            rhi::force_register_all();

            if (!ctx.initialize(backend)) {
                LOG_WARN("GPU 后端初始化失败: {}，回退到 CPU", ctx.last_error());
                app_cfg.gpu_backend = GpuBackendType::None;
            } else {
                LOG_INFO("GPU 后端初始化成功: {}", device_to_string(app_cfg.gpu_backend));
            }
        }
    }

    // 解析网络配置
    NetworkConfig net_config;
    if (!app_cfg.network_config_path.empty()) {
        LOG_INFO("从文件加载网络配置: {}", app_cfg.network_config_path);
        auto config_result = ConfigParser::parse_network(app_cfg.network_config_path);
        if (!config_result.ok()) {
            LOG_ERROR("解析网络配置失败: {}", app_cfg.network_config_path);
            return;
        }
        net_config = config_result.value();
    } else {
        // 预设解析优先级：用户显式选择的预设 > 旧行为按 model_name 匹配 > 默认预设回退
        // 显式选择优先于 model_name：model_name 只是输出名称，用户自定义后不应丢弃所选预设
        const bool explicit_preset = !app_cfg.selected_preset_name.empty();
        const std::string preset_name_to_find = explicit_preset ? app_cfg.selected_preset_name : app_cfg.model_name;

        bool found = false;
        for (const auto& preset : MODEL_PRESETS) {
            if (preset.name == preset_name_to_find) {
                LOG_INFO("使用预设模型: {}", preset.name);
                auto config_result = ConfigParser::parse_json(preset.json_config);
                if (!config_result.ok()) {
                    LOG_ERROR("解析预设配置失败: {}", config_result.message());
                    return;
                }
                net_config = config_result.value();
                found = true;
                break;
            }
        }
        if (!found) {
            // 仅用默认预设解析网络结构，不改写 model_name：模型名是用户自定义的输出名称，与预设解耦
            if (!MODEL_PRESETS.empty()) {
                if (explicit_preset) {
                    LOG_WARN("用户选择的预设 '{}' 不存在，网络结构回退默认预设: {}",
                        app_cfg.selected_preset_name, MODEL_PRESETS[0].name);
                } else {
                    LOG_WARN("未找到匹配的预设 '{}', 网络结构使用默认预设: {}", app_cfg.model_name, MODEL_PRESETS[0].name);
                }
                auto config_result = ConfigParser::parse_json(MODEL_PRESETS[0].json_config);
                if (!config_result.ok()) {
                    LOG_ERROR("解析默认预设配置失败: {}", config_result.message());
                    return;
                }
                net_config = config_result.value();
            } else {
                LOG_ERROR("未找到匹配的预设: {} 且无可用预设", preset_name_to_find);
                return;
            }
        }
    }

    // GPU 训练：关闭算子自动融合，保留独立 conv/bn/silu 算子，
    // 使其各自的 GPU forward+backward 全链贯通（融合算子尚无配套 GPU backward）。
    if (app_cfg.gpu_backend != GpuBackendType::None) {
        net_config.operator_fusion = false;
    }

    // 设置数据集配置（通过 config.dataset 驱动）
    net_config.dataset.type = "ndjson";
    net_config.dataset.path = app_cfg.dataset_path;
    net_config.dataset.img_size = 640;
    net_config.dataset.cache_size = 32;
    net_config.dataset.download_images = true;

    // 创建数据集
    LOG_INFO("创建数据集...");
    auto dataset = registry::DatasetRegistry::create(net_config.dataset);
    if (!dataset.ok()) {
        LOG_ERROR("创建数据集失败: {}", dataset.message());
        return;
    }
    LOG_INFO("数据集加载成功，样本数: {}", dataset.value()->size());

    // 自动生成 checkpoint_dir 和 vis_dir（如果未指定）
    std::string models_dir = get_resource_path("res/models");
    if (app_cfg.checkpoint_dir.empty()) {
        app_cfg.checkpoint_dir = models_dir + "/" + app_cfg.model_name;
    }
    if (app_cfg.vis_dir.empty()) {
        app_cfg.vis_dir = models_dir + "/" + app_cfg.model_name + "/visualization";
    }

    // 确保目录存在
    std::error_code ec;
    std::filesystem::create_directories(app_cfg.checkpoint_dir, ec);
    std::filesystem::create_directories(app_cfg.vis_dir, ec);

    LOG_INFO("模型保存目录: {}", app_cfg.checkpoint_dir);
    LOG_INFO("可视化目录: {}", app_cfg.vis_dir);

    // 写出类别名清单（每行一个，按 class id 升序），供推理侧 load_class_names 读取；
    // 数据集无类别名元数据时跳过（推理侧回退显示 cls 数值）
    {
        const auto& cls_names = dataset.value()->class_names();
        if (!cls_names.empty()) {
            std::ofstream cnf(app_cfg.checkpoint_dir + "/class_name.txt",
                              std::ios::trunc | std::ios::binary);
            if (cnf.is_open()) {
                for (const auto& cn : cls_names) cnf << cn << "\n";
                LOG_INFO("类别名已写出: {} ({} 类)",
                         app_cfg.checkpoint_dir + "/class_name.txt", cls_names.size());
            } else {
                LOG_WARN("类别名写出失败（无法打开）: {}",
                         app_cfg.checkpoint_dir + "/class_name.txt");
            }
        } else {
            LOG_WARN("数据集未提供类别名元数据，跳过写出 class_name.txt");
        }
    }

    // 构建训练配置
    TrainConfig train_cfg = build_train_config(app_cfg);

    LOG_INFO("正在构建 DAG 训练器...");
    DAGTrainer trainer;
    auto build_result = trainer.build(net_config, dataset.value().get());
    if (!build_result.ok()) {
        LOG_ERROR("构建 DAG 训练器失败: {}", build_result.message());
        return;
    }

    // 落盘 resolved 的网络结构配置：<model_name>_config.json。
    // 供推理侧（run_yolov8）读回 build_dag 还原网络结构——ONNX 只含权重不含结构，
    // 无此文件则推理侧无法知道算子拓扑。resolve 语义与 DAGTrainer::build 内部一致
    // （detect_head 的 num_classes="auto" → 数据集实际类别数）。
    {
        NetworkConfig resolved_cfg = net_config;
        if (auto* detect_ds = dynamic_cast<const data::DetectDataset*>(dataset.value().get())) {
            int actual_nc = detect_ds->num_classes();
            if (actual_nc > 0) {
                resolve_detect_num_classes(resolved_cfg, actual_nc);
            } else {
                LOG_WARN("数据集类别数为 0，detect_head num_classes 保持原值写出");
            }
        } else {
            LOG_WARN("数据集非 DetectDataset，跳过 num_classes resolve，按原始配置写出");
        }

        const std::string cfg_path = app_cfg.checkpoint_dir + "/" + app_cfg.model_name + "_config.json";
        {
            std::ofstream ofs(cfg_path, std::ios::trunc | std::ios::binary);
            if (ofs.is_open()) {
                ofs << serialize_network_config(resolved_cfg);
                LOG_INFO("网络结构配置已写出: {}", cfg_path);
            } else {
                LOG_ERROR("网络结构配置写出失败（无法打开）: {}（推理侧 run_yolov8 将无法加载该模型）", cfg_path);
            }
        }

        // roundtrip 自证：写出后立即 parse_network 回读，逐条比对 connections 三元组
        // （from/to/input_index）+ 算子数 + detect_head num_classes + operator_fusion，
        // 保证训练侧写出的 JSON 能被推理侧完整还原（任务验收项）
        auto rt = ConfigParser::parse_network(cfg_path);
        if (!rt.ok()) {
            LOG_ERROR("网络配置 roundtrip 回读失败: {}", rt.message());
        } else {
            const NetworkConfig& back = rt.value();
            bool ops_ok = back.operators.size() == resolved_cfg.operators.size();
            bool conns_ok = back.connections.size() == resolved_cfg.connections.size();
            size_t bad_conn = static_cast<size_t>(-1);
            if (conns_ok) {
                for (size_t i = 0; i < back.connections.size(); ++i) {
                    const auto& a = resolved_cfg.connections[i];
                    const auto& b = back.connections[i];
                    if (a.from != b.from || a.to != b.to || a.input_index != b.input_index) {
                        conns_ok = false;
                        bad_conn = i;
                        break;
                    }
                }
            }
            int orig_nc = -1, back_nc = -1;
            for (const auto& op : resolved_cfg.operators) {
                if (op.type == "detect_head") { orig_nc = read_detect_num_classes(op); break; }
            }
            for (const auto& op : back.operators) {
                if (op.type == "detect_head") { back_nc = read_detect_num_classes(op); break; }
            }
            bool nc_ok = (orig_nc == back_nc);
            // operator_fusion：ConfigParser 无解析分支（parse_network 回读恒 true），
            // 故不经 parse_network，直接用 nlohmann 读刚写出的 JSON 中该键（与推理侧
            // run_yolov8 同一访问路径）参与 roundtrip 比对
            bool back_fusion = true, fusion_key_exists = false;
            {
                std::ifstream jf(cfg_path, std::ios::binary);
                if (jf.is_open()) {
                    auto j = nlohmann::json::parse(jf, nullptr, false);
                    if (!j.is_discarded() && j.is_object() && j.contains("operator_fusion") &&
                        j["operator_fusion"].is_boolean()) {
                        back_fusion = j["operator_fusion"].get<bool>();
                        fusion_key_exists = true;
                    }
                }
            }
            bool fusion_ok = fusion_key_exists && (back_fusion == resolved_cfg.operator_fusion);
            if (ops_ok && conns_ok && nc_ok && fusion_ok) {
                LOG_INFO("网络配置 roundtrip 自证通过: 算子数={} 连接数={} num_classes={} operator_fusion={}",
                         back.operators.size(), back.connections.size(), back_nc, back_fusion);
            } else {
                if (!conns_ok && bad_conn != static_cast<size_t>(-1)) {
                    LOG_ERROR("config roundtrip 自证失败: 连接[{}]三元组不符 (from/to/input_index {}→{} {}→{} {}→{})",
                              bad_conn,
                              resolved_cfg.connections[bad_conn].from, back.connections[bad_conn].from,
                              resolved_cfg.connections[bad_conn].to, back.connections[bad_conn].to,
                              resolved_cfg.connections[bad_conn].input_index, back.connections[bad_conn].input_index);
                }
                if (!fusion_ok && !fusion_key_exists) {
                    LOG_ERROR("config roundtrip 自证失败: 落盘 JSON 缺少 operator_fusion 键（写出 {})",
                              resolved_cfg.operator_fusion);
                }
                LOG_ERROR("config roundtrip 自证失败: 算子数 {}→{} 连接数 {}→{} num_classes {}→{} operator_fusion {}→{}",
                          resolved_cfg.operators.size(), back.operators.size(),
                          resolved_cfg.connections.size(), back.connections.size(),
                          orig_nc, back_nc,
                          resolved_cfg.operator_fusion, back_fusion);
            }
        }
    }

    LOG_INFO("开始训练: {} 轮, 批大小={}, log_every={}", train_cfg.epochs, train_cfg.batch_size, train_cfg.log_every);
    LOG_INFO("训练配置: lr={}, optimizer={}, device={}", train_cfg.learning_rate, train_cfg.optimizer,
        train_cfg.device == compute::compute_device::CPU ? "CPU" : "RHI");

    auto train_result = trainer.run(*dataset.value(), train_cfg);

    if (train_result.ok()) {
        const auto& tr = train_result.value();
        LOG_INFO("训练完成！最终损失: {:.6f}", tr.final_loss);
        LOG_INFO("总耗时: {:.1f}s", tr.timing.total_seconds);

        if (!tr.exported_files.empty()) {
            LOG_INFO("导出文件:");
            for (const auto& f : tr.exported_files) {
                LOG_INFO("  - {}", f);
            }
        }
    } else {
        LOG_ERROR("训练失败: {}", train_result.message());
    }
}

// ==================== 新建项目 ====================

static void create_new_project(TrainAppConfig& app_cfg) {
    ui::interactive_menu proj_menu;
    proj_menu.set_title("新建项目");
    proj_menu.set_subtitle("创建新的模型输出目录");
    proj_menu.add_item(ui::menu_item(1, "自定义名称创建"));
    proj_menu.add_item(ui::menu_item(2, "使用当前模型名: " + app_cfg.model_name));
    proj_menu.add_item(ui::menu_item(0, "[返回]"));

    auto result = proj_menu.run();
    if (result.action != ui::menu_action::selected) return;

    std::string project_name;
    if (result.selected_id == 1) {
        project_name = ui::terminal::input_text("输入项目名称:", app_cfg.model_name);
    } else if (result.selected_id == 2) {
        project_name = app_cfg.model_name;
    }

    if (project_name.empty()) return;

    std::string models_dir = get_resource_path("res/models");
    std::string project_dir = models_dir + "/" + project_name;

    if (std::filesystem::exists(project_dir)) {
        LOG_WARN("项目目录已存在: {}", project_dir);
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(project_dir, ec);
    if (ec) {
        LOG_ERROR("创建目录失败: {}", ec.message());
        return;
    }

    std::filesystem::create_directories(project_dir + "/checkpoints", ec);
    std::filesystem::create_directories(project_dir + "/visualization", ec);

    LOG_INFO("项目已创建: {}", project_dir);
    LOG_INFO("  - checkpoints/     (检查点)");
    LOG_INFO("  - visualization/   (可视化输出)");
}

// ==================== 主菜单 ====================

static void main_menu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("YOLOv8 训练工具");
        menu.set_subtitle("选择操作");

        std::string status = "模型: " + app_cfg.model_name;
        if (!app_cfg.dataset_path.empty()) {
            status += " | 数据集: " + basename_of(app_cfg.dataset_path);
        }
        menu.add_item(ui::menu_item(1, "开始训练", status));
        menu.add_item(ui::menu_item(2, "配置参数", "修改训练参数"));
        menu.add_item(ui::menu_item(3, "新建项目", "创建新的模型输出目录"));
        menu.add_item(ui::menu_item(0, "退出"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: start_training(app_cfg); break;
            case 2: config_menu(app_cfg); break;
            case 3: create_new_project(app_cfg); break;
            case 0: return;
        }
    }
}

// ==================== 主函数 ====================

int main() {
    // 初始化网络库（HTTP下载需要）
    network::network_init net_init;

    // 初始化线程池（自适应硬件核心数）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();  // 使用默认参数：core_threads = hardware_concurrency()
    }

    TrainAppConfig app_cfg;
    main_menu(app_cfg);
    return 0;
}
