// examples/model/train/start_training.cpp
// 训练入口与训练主体。原 train_yolov8.cpp 的 start_training 单函数拆为两段：
// 入口负责校验与确认菜单，训练主体在全屏日志窗内执行（日志承接层把 LOG / printf /
// stderr 泵进 terminal_console_output，画布不被直写文本撕裂）。

#include "train/start_training.h"

#include "app_config.h"
#include "train/train_common.h"
#include "train/train_presets.h"
#include "train/train_v3.h"
#include "ui/log_screen.h"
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
#include "pose_model_detect.h"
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
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_entries_dataset.h"
#include "AI/neural_network/compute/compute_context.h"
#include "rhi/force_register_all.h"
#include "thread/pool.hpp"
#include "mylib/result.hpp"
#include "network/network.hpp"

using namespace AI::neural_network;
using namespace AI::neural_network::training;
// stb_image 实现宏（仅在本源文件定义一次）
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
namespace app {

// T4/C2：v1 训练入口对 pose 的拒绝判定（结构事实：所选网络配置/预设是否含
// pose_head 算子）。V3 训练引擎不在此列；v1 训练体本身保持冻结不改。
static bool pose_blocked_for_v1(const TrainAppConfig& app_cfg, PoseFact& fact) {
    if (app_cfg.train_engine == DemoTrainEngine::V3) return false;
    fact = training_selection_pose(app_cfg.network_config_path,
                                   app_cfg.selected_preset_name, app_cfg.model_name);
    return fact.is_pose;
}

// ==================== 训练主体（原 start_training 内联体）====================

// [T5-B] v1 训练体（冻结）：函数名由 training_body 改为 training_body_v1，函数体
// 逐字保持改前形态（参数/顺序/日志文本零改动）；routing 收口在下方的 training_body。
static void training_body_v1(TrainAppConfig& app_cfg) {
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

    // 设置数据集配置（通过 config.dataset 驱动）：完整目录/instances.json 走 dswy 语义，
    // 其余形态保持 ndjson 原路径（T5 库代码去 ndjson 依赖不在此改）。
    configure_dataset(net_config, app_cfg);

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

    // 写出类别条目清单（T3：扩展格式时携带保护标记/关键点槽位/kpt_shape，无关键点
    // 元数据的数据集保持旧纯类名逐行格式），供推理侧 load_class_names/load_class_entries
    // 读取；数据集无类别名元数据时跳过（推理侧回退显示 cls 数值）
    {
        const ClassEntries class_entries = class_entries_from_dataset(*dataset.value());
        if (!class_entries.entries.empty()) {
            auto write_r = save_class_entries_file(
                app_cfg.checkpoint_dir + "/class_name.txt", class_entries);
            if (write_r.ok()) {
                LOG_INFO("类别名已写出: {} ({} 类)",
                         app_cfg.checkpoint_dir + "/class_name.txt",
                         class_entries.entries.size());
            } else {
                LOG_WARN("类别名写出失败: {}", write_r.message());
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

// ==================== 训练主体按引擎单一路由分发（[T5-B]）====================
// 形制照推理界面：枚举 + 状态行 + 子菜单 + 单一分发。V3 走 v3 训练后端
// （train/train_v3.cpp，产物 ONNX-only）；其余落 v1 原训练体（冻结，零逻辑改动）。
static void training_body(TrainAppConfig& app_cfg) {
    PoseFact pose_fact;
    if (pose_blocked_for_v1(app_cfg, pose_fact)) {
        LOG_ERROR("{}：所选训练网络结构为 pose（依据: {}）。请在「配置参数 -> 训练引擎」"
                  "改选 V3 后重试（本次不启动 v1 训练）",
                  kPoseV1RejectText, pose_fact.basis);
        return;
    }
    if (app_cfg.train_engine == DemoTrainEngine::V3) {
        run_training_v3(app_cfg);
        return;
    }
    training_body_v1(app_cfg);
}

// 命令行通道直达训练主体（薄转发，见 start_training.h）：
// argv/TUI 命令行的 --train 跳过确认菜单直接执行，与菜单路径共用 training_body
void run_training_body(TrainAppConfig& app_cfg) {
    training_body(app_cfg);
}

// ==================== 开始训练（入口：校验 + 确认菜单 + 进日志窗）====================

// ==================== 开始训练 ====================

void start_training(TrainAppConfig& app_cfg) {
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

    // T4/C2：v1 训练入口的 pose 拒绝（状态行提示 + 阻止进入确认菜单/训练）；
    // 判定基于网络结构事实（配置文件/预设 JSON 是否含 pose_head），不看预设名。
    {
        PoseFact pose_fact;
        if (pose_blocked_for_v1(app_cfg, pose_fact)) {
            LOG_ERROR("[训练入口] {}：所选训练网络结构为 pose（依据: {}）。请在"
                      "「配置参数 -> 训练引擎」改选 V3 后重试",
                      kPoseV1RejectText, pose_fact.basis);
            return;
        }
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

    auto confirm = run_menu(confirm_menu);
    LOG_INFO("用户选择: action={}, selected_id={}", static_cast<int>(confirm.action), confirm.selected_id);
    if (confirm.action != ui::menu_action::selected || confirm.selected_id != 1) {
        LOG_INFO("用户取消训练");
        return;
    }

    // 训练主体在全屏日志窗内执行：日志承接层把全部提示与错误文本送进 UI 日志窗
    run_with_log_screen("训练日志", [&app_cfg]() { training_body(app_cfg); });
}

} // namespace app
