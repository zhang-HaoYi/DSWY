// examples/model/ui/train_config_menu.cpp
// 训练参数配置菜单（19 项 + 返回），菜单项、默认值与键位与原 yolov8_demo 逐项一致；
// 第 19 项「训练引擎」（[T5-B]）为新增，不改 1..18 的既有编号与语义。

#include "app_config.h"
#include "pose_model_detect.h"
#include "train/train_presets.h"
#include "ui/ui_session.h"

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

// ==================== 参数配置菜单 ====================

void train_config_menu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("训练参数配置");
        menu.set_subtitle("选择要修改的参数，ESC 返回主菜单");

        menu.add_item(ui::menu_item(1,
            "模型名称",
            "当前: " + app_cfg.model_name));
        // T4/C2：当前所选网络结构含 pose_head 且训练引擎为 v1 时，状态行显示不支持
        PoseFact pose_fact;
        const bool pose_blocked =
            app_cfg.train_engine != DemoTrainEngine::V3 &&
            (pose_fact = training_selection_pose(app_cfg.network_config_path,
                                                 app_cfg.selected_preset_name,
                                                 app_cfg.model_name)).is_pose;
        std::string net_desc = app_cfg.network_config_path.empty()
            ? std::string("当前: (预设)")
            : "当前: " + basename_of(app_cfg.network_config_path);
        if (pose_blocked) {
            net_desc += std::string(" | ") + kPoseV1RejectText;
        }
        menu.add_item(ui::menu_item(2, "网络配置 (Network Config)", net_desc));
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
        // [T5-B] 第 19 项：训练引擎（v1 冻结 / v3 新后端），照推理界面第 9 项的形制
        std::string engine_desc =
            "当前: " + std::string(demo_train_engine_name(app_cfg.train_engine)) +
            (app_cfg.train_engine == DemoTrainEngine::V1 ? " (v1 冻结基线)" : " (ONNX-only)");
        if (pose_blocked) {
            engine_desc += std::string(" | ") + kPoseV1RejectText;
        }
        menu.add_item(ui::menu_item(19, "训练引擎 (Train Engine)", engine_desc));
        menu.add_item(ui::menu_item(0, "[返回主菜单]"));

        auto result = run_menu(menu);
        if (result.action != ui::menu_action::selected) break;

        int choice = result.selected_id;
        if (choice == 0) break;

        if (choice == 1) {
            std::string new_name = ::app::input_text("输入模型名称:", app_cfg.model_name);
            if (!new_name.empty()) app_cfg.model_name = new_name;
        }
        else if (choice == 2) {
            ui::interactive_menu net_menu;
            net_menu.set_title("选择网络配置");
            net_menu.set_subtitle("选择预设模型或自定义配置文件");

            int id = 1;
            for (const auto& preset : MODEL_PRESETS) {
                std::string desc = preset.description;
                // T4/C2：v1 引擎下把 pose 预设的结构提示直接显示在选单上
                if (app_cfg.train_engine != DemoTrainEngine::V3 &&
                    config_json_has_pose_head(preset.json_config)) {
                    desc += std::string(" [") + kPoseV1RejectText + "]";
                }
                net_menu.add_item(ui::menu_item(id++, preset.name, desc));
            }
            net_menu.add_item(ui::menu_item(id++, "--- 从文件选择 ---", "", false));

            auto configs = scan_network_configs();
            for (size_t i = 0; i < configs.size(); ++i) {
                net_menu.add_item(ui::menu_item(id++, basename_of(configs[i]), configs[i]));
            }
            net_menu.add_item(ui::menu_item(0, "[返回]"));

            auto net_result = run_menu(net_menu);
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
                if (app_cfg.train_engine != DemoTrainEngine::V3) {
                    const PoseFact chosen = training_selection_pose(
                        app_cfg.network_config_path, app_cfg.selected_preset_name,
                        app_cfg.model_name);
                    if (chosen.is_pose) {
                        LOG_WARN("{}：所选网络结构为 pose（依据: {}）；请把训练引擎切换为 V3",
                                 kPoseV1RejectText, chosen.basis);
                    }
                }
            }
        }
        else if (choice == 3) {
            auto datasets = scan_datasets();
            if (datasets.empty()) {
                std::string path = ::app::input_text("未找到数据集，请手动输入 NDJSON 路径:", "");
                if (!path.empty()) app_cfg.dataset_path = path;
            } else {
                ui::interactive_menu ds_menu;
                ds_menu.set_title("选择数据集");
                for (size_t i = 0; i < datasets.size(); ++i) {
                    ds_menu.add_item(ui::menu_item(static_cast<int>(i + 1), basename_of(datasets[i])));
                }
                ds_menu.add_item(ui::menu_item(0, "[返回]"));

                auto ds_result = run_menu(ds_menu);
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
            std::string val = ::app::input_text("输入训练轮数:", std::to_string(app_cfg.epochs));
            if (!val.empty()) app_cfg.epochs = std::stoi(val);
        }
        else if (choice == 5) {
            std::string val = ::app::input_text("输入批大小:", std::to_string(app_cfg.batch_size));
            if (!val.empty()) app_cfg.batch_size = std::stoi(val);
        }
        else if (choice == 6) {
            ui::interactive_menu dev_menu;
            dev_menu.set_title("选择计算设备 (Device)");
            dev_menu.add_item(ui::menu_item(1, "CPU", "纯 CPU 训练 (SIMD GEMM)"));
            dev_menu.add_item(ui::menu_item(2, "RHI-OpenGL", "OpenGL GPU 加速训练"));
            dev_menu.add_item(ui::menu_item(3, "RHI-DX12", "DirectX 12 GPU 加速训练"));
            dev_menu.add_item(ui::menu_item(0, "[返回]"));

            auto dev_result = run_menu(dev_menu);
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
            std::string val = ::app::input_text("输入初始学习率:", std::to_string(app_cfg.learning_rate));
            if (!val.empty()) app_cfg.learning_rate = std::stof(val);
        }
        else if (choice == 8) {
            std::string val = ::app::input_text("输入权重衰减:", std::to_string(app_cfg.weight_decay));
            if (!val.empty()) app_cfg.weight_decay = std::stof(val);
        }
        else if (choice == 9) {
            ui::interactive_menu opt_menu;
            opt_menu.set_title("选择优化器");
            opt_menu.add_item(ui::menu_item(1, "SGD", "随机梯度下降"));
            opt_menu.add_item(ui::menu_item(2, "Adam", "自适应矩估计"));
            opt_menu.add_item(ui::menu_item(3, "AdamW", "Adam with Weight Decay"));
            opt_menu.add_item(ui::menu_item(0, "[返回]"));

            auto opt_result = run_menu(opt_menu);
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

            auto lr_result = run_menu(lr_menu);
            if (lr_result.action == ui::menu_action::selected) {
                if (lr_result.selected_id == 1) app_cfg.lr_scheduler_type = "cosine";
                else if (lr_result.selected_id == 2) app_cfg.lr_scheduler_type = "step";
                else if (lr_result.selected_id == 3) app_cfg.lr_scheduler_type = "exponential";
                else if (lr_result.selected_id == 4) app_cfg.lr_scheduler_type = "none";
            }
        }
        else if (choice == 11) {
            std::string val = ::app::input_text("输入 Warmup 轮数:", std::to_string(app_cfg.warmup_epochs));
            if (!val.empty()) app_cfg.warmup_epochs = std::stoi(val);
        }
        else if (choice == 12) {
            std::string val = ::app::input_text("输入保存间隔 (0=不保存):", std::to_string(app_cfg.save_every));
            if (!val.empty()) app_cfg.save_every = std::stoi(val);
        }
        else if (choice == 13) {
            std::string val = ::app::input_text("输入日志间隔:", std::to_string(app_cfg.log_every));
            if (!val.empty()) app_cfg.log_every = std::stoi(val);
        }
        else if (choice == 14) {
            std::string val = ::app::input_text("输入验证间隔 (0=关闭):", std::to_string(app_cfg.val_interval));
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

            auto exp_result = run_menu(exp_menu);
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

            auto ac_result = run_menu(ac_menu);
            if (ac_result.action == ui::menu_action::selected) {
                if (ac_result.selected_id == 1) app_cfg.autocast = true;
                else if (ac_result.selected_id == 2) app_cfg.autocast = false;
                LOG_INFO("混合精度 (autocast): {}", app_cfg.autocast ? "开启" : "关闭");
                if (app_cfg.autocast && app_cfg.gpu_backend == GpuBackendType::None) {
                    LOG_WARN("当前计算设备为 CPU，autocast 将 no-op（库层仅 GPU 路径生效）");
                }
            }
        }
        else if (choice == 19) {
            // [T5-B] 训练引擎子菜单：V1 冻结基线（三件套产物）/ V3 新后端（ONNX-only）
            ui::interactive_menu eng_menu;
            eng_menu.set_title("选择训练引擎 (Train Engine)");
            eng_menu.set_subtitle("V1=DAGTrainer 冻结基线（_config.json + .onnx + class_name.txt）；"
                                  "V3=新训练后端（ONNX-only：.onnx + class_name.txt）");
            eng_menu.add_item(ui::menu_item(1, "V1 DAGTrainer（冻结基线）",
                app_cfg.train_engine == DemoTrainEngine::V1 ? "[已选]" : "缺省"));
            eng_menu.add_item(ui::menu_item(2, "V3 训练后端（ONNX-only）",
                app_cfg.train_engine == DemoTrainEngine::V3 ? "[已选]" : ""));
            eng_menu.add_item(ui::menu_item(0, "[返回]"));

            auto eng_result = run_menu(eng_menu);
            if (eng_result.action == ui::menu_action::selected) {
                if (eng_result.selected_id == 1) app_cfg.train_engine = DemoTrainEngine::V1;
                else if (eng_result.selected_id == 2) app_cfg.train_engine = DemoTrainEngine::V3;
                if (eng_result.selected_id == 1 || eng_result.selected_id == 2) {
                    LOG_INFO("训练引擎 (Train Engine): {}", demo_train_engine_name(app_cfg.train_engine));
                    if (app_cfg.train_engine == DemoTrainEngine::V1) {
                        LOG_INFO("V1 训练为冻结基线（仅作数据导出/功能基线；产物三件套逐字不变）");
                        const PoseFact chosen = training_selection_pose(
                            app_cfg.network_config_path, app_cfg.selected_preset_name,
                            app_cfg.model_name);
                        if (chosen.is_pose) {
                            LOG_WARN("{}：当前所选网络结构为 pose（依据: {}）；请改选 V3 训练引擎",
                                     kPoseV1RejectText, chosen.basis);
                        }
                    } else {
                        LOG_INFO("V3 训练产物: ONNX-only（不写 _config.json；设备支持 CPU 与 RHI-DX12，DX12 强制逐样本档）");
                    }
                }
            }
        }
    }
}

} // namespace app
