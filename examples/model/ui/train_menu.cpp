// examples/model/ui/train_menu.cpp
// 训练子菜单（顶层「训练」进入）与新建项目菜单。
// 菜单项与原 train_yolov8.cpp 主菜单一致，仅 0 项由「退出」改为「[返回]」（顶层新增）。

#include "ui/train_menu.h"

#include "app_config.h"
#include "pose_model_detect.h"
#include "train/start_training.h"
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

static void create_new_project(TrainAppConfig& app_cfg);

static void train_submenu(TrainAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("YOLOv8 训练工具");
        menu.set_subtitle("选择操作");

        std::string status = "模型: " + app_cfg.model_name;
        if (!app_cfg.dataset_path.empty()) {
            status += " | 数据集: " + basename_of(app_cfg.dataset_path);
        }
        // [T5-B] 状态行追加当前训练引擎（与推理子菜单的引擎状态行同款）
        status += std::string(" | 训练引擎: ") + demo_train_engine_name(app_cfg.train_engine);
        // T4/C2：v1 训练引擎 + pose 结构 ⇒ 状态行显示不支持并禁用「开始训练」
        PoseFact pose_fact;
        const bool pose_blocked =
            app_cfg.train_engine != DemoTrainEngine::V3 &&
            (pose_fact = training_selection_pose(app_cfg.network_config_path,
                                                 app_cfg.selected_preset_name,
                                                 app_cfg.model_name)).is_pose;
        if (pose_blocked) {
            status += std::string(" | ") + kPoseV1RejectText + "（依据: " +
                      pose_fact.basis + "）";
        }
        menu.add_item(ui::menu_item(1, "开始训练", status, !pose_blocked));
        menu.add_item(ui::menu_item(2, "配置参数", "修改训练参数"));
        menu.add_item(ui::menu_item(3, "新建项目", "创建新的模型输出目录"));
        menu.add_item(ui::menu_item(0, "[返回]"));

        auto result = run_menu(menu);
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: start_training(app_cfg); break;
            case 2: train_config_menu(app_cfg); break;
            case 3: create_new_project(app_cfg); break;
            case 0: return;
        }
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

    auto result = run_menu(proj_menu);
    if (result.action != ui::menu_action::selected) return;

    std::string project_name;
    if (result.selected_id == 1) {
        project_name = ::app::input_text("输入项目名称:", app_cfg.model_name);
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

void run_train_menu(TrainAppConfig& app_cfg) {
    train_submenu(app_cfg);
}

} // namespace app
