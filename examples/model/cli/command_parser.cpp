// examples/model/cli/command_parser.cpp
// 链式命令接口的唯一实现：解析 + 校验 + 执行一份代码，供 argv 与 TUI 双通道复用。
//
// 通道口径（方案 §6 T2 / C5）：
// - console（argv 一次性）：执行后返回退出码（成功 0、参数错误 2），文本直写
//   控制台——TUI 未激活，属 C4 例外（裸输出集中在 cli/command_writer.h）；
// - ui（TUI 主菜单「命令行」项）：执行后回菜单，文本经 LOG 进日志承接层，由
//   全屏日志窗呈现并停留等待按键；--run 因 cv 窗口需主线程，与菜单路径同款直跑。
//
// 命令集（方案 C5 原文）：--help/-h、--train、--run/--infer、--list-models、
// --list-datasets、--config（可链式接 --train/--run 按超参执行）；
// 不设 --quit/--status/--entry/--threads/--out/--multitask（方案 §3）。
// C13 命令侧：--run 可选视频源 --video，与 --camera 双向互斥（含 --config 链式来源）。

#include "cli/command_parser.h"

#include "app_config.h"
#include "CV/capture/window_manager.h"
#include "run/run_common.h"
#include "run/start_inference.h"
#include "train/start_training.h"
#include "ui/log_screen.h"
#include "ui/ui_session.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace app {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// ==================== 基础辅助 ====================

std::string to_lower_copy(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool parse_int_str(const std::string& s, int& out) {
    if (s.empty()) return false;
    try {
        size_t used = 0;
        const long v = std::stol(s, &used);
        if (used != s.size()) return false;
        if (v < static_cast<long>(INT32_MIN) || v > static_cast<long>(INT32_MAX)) return false;
        out = static_cast<int>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool parse_float_str(const std::string& s, float& out) {
    if (s.empty()) return false;
    try {
        size_t used = 0;
        const float v = std::stof(s, &used);
        if (used != s.size()) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

bool has_suffix_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return to_lower_copy(s.substr(s.size() - suffix.size())) == to_lower_copy(suffix);
}

// 截图流的 scheme 解析委托给 app_config 的统一 helper（库侧 parse_scheme），
// 错误文案含六值全集，供 --screenshot-scheme 与 config.run.screenshot_scheme 共用。
std::string screenshot_scheme_choices() {
    return "gdi / gdi_plus / bitblt / dx12 / opengl / vulkan";
}

bool parse_screenshot_scheme_str(const std::string& s, capture_scheme& out) {
    return parse_screenshot_scheme(s, out);
}

// 按窗口标题查找目标窗口（CLI 无 TUI 枚举交互）：找到返回 true 并写入句柄，
// 找不到报错软失败（不静默回退到相机/视频）。
bool resolve_screenshot_window(const std::string& title,
                               window_handle& handle, std::string& err) {
    if (title.empty()) {
        err = "截图流目标窗口标题不能为空";
        return false;
    }
    // 内部标题为 UTF-8；FindWindowA 按系统 ANSI 代码页匹配窗口标题，
    // 故查找前统一经 path_utf8_to_acp 转 ACP（与视频路径边界同口径）。
    const std::string title_acp = path_utf8_to_acp(title);
    HWND hwnd = CV::capture::WindowManager::find_window_by_title(title_acp);
    if (!hwnd || !IsWindow(hwnd)) {
        err = "未找到可截图的窗口标题: " + title;
        return false;
    }
    handle = reinterpret_cast<window_handle>(hwnd);
    return true;
}

bool parse_device_str(const std::string& s, GpuBackendType& out) {
    const std::string k = to_lower_copy(s);
    if (k == "cpu") { out = GpuBackendType::None; return true; }
    if (k == "opengl" || k == "gl") { out = GpuBackendType::OpenGL; return true; }
    if (k == "dx12" || k == "directx12") { out = GpuBackendType::DirectX12; return true; }
    return false;
}

bool parse_engine_str(const std::string& s, DemoEngine& out) {
    const std::string k = to_lower_copy(s);
    if (k == "v1") { out = DemoEngine::V1; return true; }
    if (k == "v2") { out = DemoEngine::V2; return true; }
    if (k == "v3") { out = DemoEngine::V3; return true; }
    return false;
}

// T8-5：训练引擎（v1=冻结 DAGTrainer，v3=新训练后端 ONNX-only）。与推理引擎枚举分开：
// 训练没有 v2 档。
bool parse_train_engine_str(const std::string& s, DemoTrainEngine& out) {
    const std::string k = to_lower_copy(s);
    if (k == "v1") { out = DemoTrainEngine::V1; return true; }
    if (k == "v3") { out = DemoTrainEngine::V3; return true; }
    return false;
}

/// 文件系统路径 -> UTF-8 显示串（Windows 中文路径安全；仅用于日志与列表输出）
std::string path_to_utf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

std::string format_number(double v) {
    std::ostringstream oss;
    oss << v;
    return oss.str();
}

// ==================== 解析计划 ====================

enum class CommandKind {
    help,
    train,
    run,
    list_models,
    list_datasets,
    config
};

struct CommandPlan {
    CommandKind kind_ = CommandKind::help;
    TrainAppConfig train_;             // --train 生效配置（config 基线 + 命令行覆盖）
    RunAppConfig run_;                 // --run 生效配置（同上）
    std::string config_path_;          // --config <路径>（可空）
    std::vector<std::pair<std::string, std::string>> config_summary_;  // 配置中出现的键值（单独 --config 打印用）
    // --train 必填位置参数追踪：结构体字段有默认值，必须显式给出才算「已提供」
    std::string train_model_arg_;      // 未解析的模型参数（名称或配置路径）
    std::string train_dataset_arg_;    // 未解析的数据集参数（名称或路径）
    bool train_model_set_ = false;
    bool train_dataset_set_ = false;
    bool train_epochs_set_ = false;
};

const char* kMutexMessage =
    "实时截图流、视频源与相机三选一互斥：--screenshot-window / --video / --camera "
    "（config.run 对应 screenshot_window / video / camera）不能同时生效";

// CLI 互斥报错：具体冲突组合来自统一辅助 validate_mutex，后附三选一选项说明。
std::string cli_mutex_error(const mylib::result<void>& mutex) {
    return mutex.message() + std::string("；") + kMutexMessage;
}

// ==================== 位置参数解析（--train） ====================

/// 模型参数：预设名或输出名（不带路径分隔符与配置扩展名），或网络配置文件路径
bool resolve_model_arg(const std::string& arg, TrainAppConfig& cfg, std::string& err) {
    if (arg.empty()) {
        err = "模型参数为空";
        return false;
    }
    const bool looks_path = arg.find('/') != std::string::npos ||
                            arg.find('\\') != std::string::npos ||
                            has_suffix_ci(arg, ".json") ||
                            has_suffix_ci(arg, ".yaml") ||
                            has_suffix_ci(arg, ".yml");
    if (looks_path) {
        std::error_code ec;
        if (!fs::is_regular_file(arg, ec)) {
            err = "模型配置文件不存在: " + arg;
            return false;
        }
        cfg.network_config_path = arg;
        cfg.model_name = fs::path(arg).stem().string();
        if (cfg.model_name.empty()) cfg.model_name = "model";
    } else {
        // 名称形式：命中预设则用预设结构，未命中时作为输出名并由训练侧回退默认预设
        cfg.model_name = arg;
        cfg.network_config_path.clear();
    }
    return true;
}

/// 数据集完整目录的显式标注：含 annotations/instances.json 的目录，或该文件本身。
/// 命中返回 instances.json 路径（训练侧据此按 dswy 语义直读，不依赖 ndjson 占位）。
std::string full_dir_instances(const std::string& dir) {
    const fs::path instances = fs::path(dir) / "annotations" / "instances.json";
    std::error_code ec;
    if (fs::is_regular_file(instances, ec)) return instances.string();
    return {};
}

/// 数据集参数：已有文件路径，完整目录（annotations/instances.json），
/// 或 res/datasets 下的数据集名（含同名图像目录）。
bool resolve_dataset_arg(const std::string& arg, std::string& out, std::string& err) {
    if (arg.empty()) {
        err = "数据集参数为空";
        return false;
    }
    std::error_code ec;
    if (fs::is_regular_file(arg, ec)) {
        out = arg;
        return true;
    }
    // 目录形式：完整 DSWY 目录（含 annotations/instances.json）优先识别为数据集。
    if (fs::is_directory(arg, ec)) {
        const std::string instances = full_dir_instances(arg);
        if (!instances.empty()) {
            out = instances;
            return true;
        }
    }
    const std::string base = get_resource_path("res/datasets");
    const std::string direct = base + "/" + arg;
    if (fs::is_regular_file(direct, ec)) {
        out = direct;
        return true;
    }
    // res/datasets 下的目录形式：完整目录优先（instances.json），
    // 兼容既有平铺目录（扫描 .ndjson/.yaml/.json 标注文件）。
    if (fs::is_directory(direct, ec)) {
        const std::string instances = full_dir_instances(direct);
        if (!instances.empty()) {
            out = instances;
            return true;
        }
        std::vector<std::string> marks;
        fs::directory_iterator it(direct, ec);
        if (!ec) {
            for (const auto& entry : it) {
                const std::string ext = to_lower_copy(entry.path().extension().string());
                if (!entry.is_directory() &&
                    (ext == ".ndjson" || ext == ".yaml" || ext == ".json")) {
                    marks.push_back(entry.path().string());
                }
            }
        }
        if (!marks.empty()) {
            std::sort(marks.begin(), marks.end());
            out = marks.front();
            return true;
        }
        err = "数据集目录内没有标注文件（.ndjson/.yaml/.json，或 annotations/instances.json）: " + direct;
        return false;
    }
    if (!has_suffix_ci(arg, ".ndjson") && !has_suffix_ci(arg, ".yaml") &&
        !has_suffix_ci(arg, ".json")) {
        const std::string with_ext = direct + ".ndjson";
        if (fs::is_regular_file(with_ext, ec)) {
            out = with_ext;
            return true;
        }
    }
    err = "数据集不存在: " + arg + "（可用 --list-datasets 查看 res/datasets 下可用数据集）";
    return false;
}

// ==================== --config 配置文件加载 ====================

bool apply_train_section(const json& section, CommandPlan& plan, std::string& err) {
    if (!section.is_object()) {
        err = "配置文件 train 节必须是对象";
        return false;
    }
    for (auto it = section.begin(); it != section.end(); ++it) {
        const std::string& k = it.key();
        const json& v = it.value();
        auto type_fail = [&]() {
            err = "配置文件 train." + k + " 类型无效";
            return false;
        };
        if (k == "model") {
            if (!v.is_string()) return type_fail();
            plan.train_model_arg_ = v.get<std::string>();
            plan.train_model_set_ = true;
        } else if (k == "dataset") {
            if (!v.is_string()) return type_fail();
            plan.train_dataset_arg_ = v.get<std::string>();
            plan.train_dataset_set_ = true;
        } else if (k == "epochs") {
            if (!v.is_number_integer()) return type_fail();
            const int n = v.get<int>();
            if (n <= 0) { err = "配置文件 train.epochs 必须为正整数"; return false; }
            plan.train_.epochs = n;
            plan.train_epochs_set_ = true;
        } else if (k == "batch_size") {
            if (!v.is_number_integer()) return type_fail();
            const int n = v.get<int>();
            if (n <= 0) { err = "配置文件 train.batch_size 必须为正整数"; return false; }
            plan.train_.batch_size = n;
        } else if (k == "learning_rate") {
            if (!v.is_number()) return type_fail();
            const float f = v.get<float>();
            if (!(f > 0.0f)) { err = "配置文件 train.learning_rate 必须为正数"; return false; }
            plan.train_.learning_rate = f;
        } else if (k == "weight_decay") {
            if (!v.is_number()) return type_fail();
            const float f = v.get<float>();
            if (f < 0.0f) { err = "配置文件 train.weight_decay 不能为负数"; return false; }
            plan.train_.weight_decay = f;
        } else if (k == "optimizer") {
            if (!v.is_string()) return type_fail();
            if (v.get<std::string>().empty()) { err = "配置文件 train.optimizer 不能为空"; return false; }
            plan.train_.optimizer = v.get<std::string>();
        } else if (k == "device") {
            if (!v.is_string()) return type_fail();
            if (!parse_device_str(v.get<std::string>(), plan.train_.gpu_backend)) {
                err = "配置文件 train.device 取值无效: " + v.get<std::string>() +
                      "（可用: cpu / opengl / dx12）";
                return false;
            }
        } else if (k == "engine") {
            if (!v.is_string()) return type_fail();
            if (!parse_train_engine_str(v.get<std::string>(), plan.train_.train_engine)) {
                err = "配置文件 train.engine 取值无效: " + v.get<std::string>() +
                      "（可用: v1 / v3）";
                return false;
            }
        } else if (k == "checkpoint_dir") {
            if (!v.is_string()) return type_fail();
            plan.train_.checkpoint_dir = v.get<std::string>();
        } else if (k == "vis_dir") {
            if (!v.is_string()) return type_fail();
            plan.train_.vis_dir = v.get<std::string>();
        } else if (k == "val_interval") {
            if (!v.is_number_integer()) return type_fail();
            const int n = v.get<int>();
            if (n < 0) { err = "配置文件 train.val_interval 不能为负数"; return false; }
            plan.train_.val_interval = n;
        } else if (k == "log_every") {
            if (!v.is_number_integer()) return type_fail();
            const int n = v.get<int>();
            if (n < 0) { err = "配置文件 train.log_every 不能为负数"; return false; }
            plan.train_.log_every = n;
        } else {
            err = "配置文件 train 节未知键: " + k +
                  "（可用键: model, dataset, epochs, batch_size, learning_rate, "
                  "weight_decay, optimizer, device, engine, checkpoint_dir, vis_dir, "
                  "val_interval, log_every；见 --help）";
            return false;
        }
        if (v.is_string()) {
            plan.config_summary_.emplace_back("train." + k, v.get<std::string>());
        } else if (v.is_number()) {
            plan.config_summary_.emplace_back("train." + k, format_number(v.get<double>()));
        }
    }
    return true;
}

bool apply_run_section(const json& section, CommandPlan& plan, std::string& err) {
    if (!section.is_object()) {
        err = "配置文件 run 节必须是对象";
        return false;
    }
    for (auto it = section.begin(); it != section.end(); ++it) {
        const std::string& k = it.key();
        const json& v = it.value();
        auto type_fail = [&]() {
            err = "配置文件 run." + k + " 类型无效";
            return false;
        };
        if (k == "model") {
            if (!v.is_string()) return type_fail();
            plan.run_.model_name = v.get<std::string>();
        } else if (k == "engine") {
            if (!v.is_string()) return type_fail();
            if (!parse_engine_str(v.get<std::string>(), plan.run_.engine)) {
                err = "配置文件 run.engine 取值无效: " + v.get<std::string>() +
                      "（可用: v1 / v2 / v3）";
                return false;
            }
        } else if (k == "device") {
            if (!v.is_string()) return type_fail();
            if (!parse_device_str(v.get<std::string>(), plan.run_.gpu_backend)) {
                err = "配置文件 run.device 取值无效: " + v.get<std::string>() +
                      "（可用: cpu / opengl / dx12）";
                return false;
            }
        } else if (k == "conf") {
            if (!v.is_number()) return type_fail();
            const float f = v.get<float>();
            if (!(f > 0.0f) || f > 1.0f) { err = "配置文件 run.conf 必须在 (0,1] 内"; return false; }
            plan.run_.conf_threshold = f;
        } else if (k == "iou") {
            if (!v.is_number()) return type_fail();
            const float f = v.get<float>();
            if (!(f > 0.0f) || f > 1.0f) { err = "配置文件 run.iou 必须在 (0,1] 内"; return false; }
            plan.run_.iou_threshold = f;
        } else if (k == "video") {
            if (!v.is_string()) return type_fail();
            plan.run_.video_path = v.get<std::string>();
        } else if (k == "camera") {
            if (!v.is_number_integer()) return type_fail();
            const int n = v.get<int>();
            if (n < 0) { err = "配置文件 run.camera 索引不能为负数"; return false; }
            plan.run_.camera_index = n;
            plan.run_.camera_chosen = true;  // 显式配置相机 = 选择相机（互斥面）
        } else if (k == "screenshot_window") {
            if (!v.is_string()) return type_fail();
            plan.run_.screenshot_window_title = v.get<std::string>();
            plan.run_.screenshot_chosen = true;  // 显式配置截图流
        } else if (k == "screenshot_scheme") {
            if (!v.is_string()) return type_fail();
            if (!parse_screenshot_scheme_str(v.get<std::string>(),
                                             plan.run_.screenshot_scheme)) {
                err = "配置文件 run.screenshot_scheme 取值无效: " + v.get<std::string>() +
                      "（可用: " + screenshot_scheme_choices() + "）";
                return false;
            }
        } else {
            err = "配置文件 run 节未知键: " + k +
                  "（可用键: model, engine, device, conf, iou, video, camera, "
                  "screenshot_window, screenshot_scheme；见 --help）";
            return false;
        }
        if (v.is_string()) {
            plan.config_summary_.emplace_back("run." + k, v.get<std::string>());
        } else if (v.is_number()) {
            plan.config_summary_.emplace_back("run." + k, format_number(v.get<double>()));
        }
    }
    return true;
}

bool apply_config_file(const std::string& path, CommandPlan& plan, std::string& err) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        err = "配置文件不存在: " + path;
        return false;
    }
    // 配置文件路径是内部统一的 UTF-8 串；打开前经既有 v3_path_from_utf8 转宽路径
    // （与推理侧图片/标注打开同口径），不依赖窄 ifstream 对路径字节的编码解释。
    std::ifstream ifs(v3_path_from_utf8(path), std::ios::binary);
    if (!ifs) {
        err = "配置文件无法打开: " + path;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)),
                           std::istreambuf_iterator<char>());
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded()) {
        err = "配置文件 JSON 解析失败: " + path;
        return false;
    }
    if (!j.is_object()) {
        err = "配置文件顶层必须是对象（含 train / run 节）: " + path;
        return false;
    }
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (it.key() != "train" && it.key() != "run") {
            err = "配置文件未知节: " + it.key() + "（可用节: train, run）: " + path;
            return false;
        }
    }
    if (!j.contains("train") && !j.contains("run")) {
        err = "配置文件缺少 train / run 节: " + path;
        return false;
    }
    if (j.contains("train") && !apply_train_section(j["train"], plan, err)) return false;
    if (j.contains("run") && !apply_run_section(j["run"], plan, err)) return false;
    return true;
}

// ==================== 命令参数解析 ====================

bool finalize_train(CommandPlan& plan, std::string& err) {
    if (!plan.train_model_set_) {
        err = "--train 缺少 <模型名称或模型配置路径>（位置参数 1，或 --config 的 train.model）；见 --help";
        return false;
    }
    if (!plan.train_dataset_set_) {
        err = "--train 缺少 <数据集名称或数据集路径>（位置参数 2，或 --config 的 train.dataset）；见 --help";
        return false;
    }
    if (!plan.train_epochs_set_) {
        err = "--train 缺少 <次数>（位置参数 3，或 --config 的 train.epochs）；见 --help";
        return false;
    }
    if (!resolve_model_arg(plan.train_model_arg_, plan.train_, err)) return false;
    if (!resolve_dataset_arg(plan.train_dataset_arg_, plan.train_.dataset_path, err)) return false;
    // 命令行显式给了输出目录而未给可视化目录时，可视化落其下（不写进 res）
    if (!plan.train_.checkpoint_dir.empty() && plan.train_.vis_dir.empty()) {
        plan.train_.vis_dir = plan.train_.checkpoint_dir + "/visualization";
    }
    return true;
}

bool finalize_run(CommandPlan& plan, std::string& err) {
    // 三源互斥统一经辅助函数判定（UI/CLI/运行期同口径）
    const auto mutex = validate_mutex(plan.run_);
    if (!mutex.ok()) { err = cli_mutex_error(mutex); return false; }
    if (!plan.run_.video_path.empty()) {
        std::error_code ec;
        if (!fs::is_regular_file(plan.run_.video_path, ec)) {
            err = "视频文件不存在: " + plan.run_.video_path;
            return false;
        }
    }
    if (plan.run_.screenshot_chosen &&
        !resolve_screenshot_window(plan.run_.screenshot_window_title,
                                   plan.run_.screenshot_window_handle, err)) {
        return false;
    }
    if (plan.run_.model_name.empty()) {
        if (plan.run_.engine != DemoEngine::V3) {
            err = "--run 缺少 --model（V1/V2 必需；V3 缺省 yolov8n-office）；见 --help";
            return false;
        }
    } else {
        const std::string model_dir = get_resource_path("res/models/" + plan.run_.model_name);
        std::error_code ec;
        if (!fs::is_directory(model_dir, ec)) {
            err = "模型不存在: " + plan.run_.model_name +
                  "（res/models 下未找到同名目录；可用 --list-models 查看）";
            return false;
        }
    }
    return true;
}

/// 单独 --config（不链式命令）的收口校验
bool finalize_config_standalone(CommandPlan& plan, std::string& err) {
    const auto mutex = validate_mutex(plan.run_);
    if (!mutex.ok()) { err = cli_mutex_error(mutex); return false; }
    if (!plan.run_.video_path.empty()) {
        std::error_code ec;
        if (!fs::is_regular_file(plan.run_.video_path, ec)) {
            err = "配置中的视频文件不存在: " + plan.run_.video_path;
            return false;
        }
    }
    // 单独 --config 不实际截图：标题存在性可校验，但句柄解析留到 --run 执行期，
    // 避免仅为打印摘要就要求目标窗口此刻仍开着。
    return true;
}

bool parse_train_args(const std::vector<std::string>& rest,
                      CommandPlan& plan, std::string& err) {
    plan.kind_ = CommandKind::train;
    if (!plan.config_path_.empty() && !apply_config_file(plan.config_path_, plan, err)) {
        return false;
    }

    std::vector<std::string> positionals;
    for (size_t i = 0; i < rest.size(); ++i) {
        const std::string& t = rest[i];
        if (t.rfind("--", 0) != 0) {
            positionals.push_back(t);
            continue;
        }
        auto value_of = [&](const char* flag) -> const std::string* {
            if (i + 1 >= rest.size()) {
                err = std::string("选项 ") + flag + " 缺少取值";
                return nullptr;
            }
            return &rest[++i];
        };
        if (t == "--batch-size") {
            const std::string* v = value_of("--batch-size");
            if (!v) return false;
            int n = 0;
            if (!parse_int_str(*v, n) || n <= 0) {
                err = "选项 --batch-size 取值无效（需正整数）: " + *v;
                return false;
            }
            plan.train_.batch_size = n;
        } else if (t == "--lr") {
            const std::string* v = value_of("--lr");
            if (!v) return false;
            float f = 0.0f;
            if (!parse_float_str(*v, f) || !(f > 0.0f)) {
                err = "选项 --lr 取值无效（需正数）: " + *v;
                return false;
            }
            plan.train_.learning_rate = f;
        } else if (t == "--weight-decay") {
            const std::string* v = value_of("--weight-decay");
            if (!v) return false;
            float f = 0.0f;
            if (!parse_float_str(*v, f) || f < 0.0f) {
                err = "选项 --weight-decay 取值无效（需非负数）: " + *v;
                return false;
            }
            plan.train_.weight_decay = f;
        } else if (t == "--optimizer") {
            const std::string* v = value_of("--optimizer");
            if (!v) return false;
            if (v->empty()) { err = "选项 --optimizer 取值不能为空"; return false; }
            plan.train_.optimizer = *v;
        } else if (t == "--device") {
            const std::string* v = value_of("--device");
            if (!v) return false;
            if (!parse_device_str(*v, plan.train_.gpu_backend)) {
                err = "选项 --device 取值无效: " + *v + "（可用: cpu / opengl / dx12）";
                return false;
            }
        } else if (t == "--engine") {
            const std::string* v = value_of("--engine");
            if (!v) return false;
            if (!parse_train_engine_str(*v, plan.train_.train_engine)) {
                err = "选项 --engine 取值无效: " + *v + "（训练可用: v1 / v3）";
                return false;
            }
        } else if (t == "--checkpoint-dir") {
            const std::string* v = value_of("--checkpoint-dir");
            if (!v) return false;
            if (v->empty()) { err = "选项 --checkpoint-dir 取值不能为空"; return false; }
            plan.train_.checkpoint_dir = *v;
        } else if (t == "--vis-dir") {
            const std::string* v = value_of("--vis-dir");
            if (!v) return false;
            if (v->empty()) { err = "选项 --vis-dir 取值不能为空"; return false; }
            plan.train_.vis_dir = *v;
        } else if (t == "--val-interval") {
            const std::string* v = value_of("--val-interval");
            if (!v) return false;
            int n = 0;
            if (!parse_int_str(*v, n) || n < 0) {
                err = "选项 --val-interval 取值无效（需非负整数）: " + *v;
                return false;
            }
            plan.train_.val_interval = n;
        } else if (t == "--log-every") {
            const std::string* v = value_of("--log-every");
            if (!v) return false;
            int n = 0;
            if (!parse_int_str(*v, n) || n < 0) {
                err = "选项 --log-every 取值无效（需非负整数）: " + *v;
                return false;
            }
            plan.train_.log_every = n;
        } else {
            err = "未知选项: " + t + "（--train 支持的选项见 --help）";
            return false;
        }
    }

    if (positionals.size() > 3) {
        err = "--train 位置参数过多（只接受 <模型> <数据集> <次数> 三个，共 " +
              std::to_string(positionals.size()) + " 个）";
        return false;
    }
    // 覆盖顺序：--config 基线 -> 位置参数（命令行显式值优先）
    if (positionals.size() >= 1) {
        plan.train_model_arg_ = positionals[0];
        plan.train_model_set_ = true;
    }
    if (positionals.size() >= 2) {
        plan.train_dataset_arg_ = positionals[1];
        plan.train_dataset_set_ = true;
    }
    if (positionals.size() >= 3) {
        int n = 0;
        if (!parse_int_str(positionals[2], n) || n <= 0) {
            err = "--train <次数> 取值无效（需正整数）: " + positionals[2];
            return false;
        }
        plan.train_.epochs = n;
        plan.train_epochs_set_ = true;
    }
    return finalize_train(plan, err);
}

bool parse_run_args(const std::vector<std::string>& rest,
                    CommandPlan& plan, std::string& err) {
    plan.kind_ = CommandKind::run;
    if (!plan.config_path_.empty() && !apply_config_file(plan.config_path_, plan, err)) {
        return false;
    }

    for (size_t i = 0; i < rest.size(); ++i) {
        const std::string& t = rest[i];
        if (t.rfind("--", 0) != 0) {
            err = "--run 不接受位置参数: " + t + "（选项见 --help）";
            return false;
        }
        auto value_of = [&](const char* flag) -> const std::string* {
            if (i + 1 >= rest.size()) {
                err = std::string("选项 ") + flag + " 缺少取值";
                return nullptr;
            }
            return &rest[++i];
        };
        if (t == "--model") {
            const std::string* v = value_of("--model");
            if (!v) return false;
            if (v->empty()) { err = "选项 --model 取值不能为空"; return false; }
            plan.run_.model_name = *v;
        } else if (t == "--engine") {
            const std::string* v = value_of("--engine");
            if (!v) return false;
            if (!parse_engine_str(*v, plan.run_.engine)) {
                err = "选项 --engine 取值无效: " + *v + "（可用: v1 / v2 / v3）";
                return false;
            }
        } else if (t == "--device") {
            const std::string* v = value_of("--device");
            if (!v) return false;
            if (!parse_device_str(*v, plan.run_.gpu_backend)) {
                err = "选项 --device 取值无效: " + *v + "（可用: cpu / opengl / dx12）";
                return false;
            }
        } else if (t == "--conf") {
            const std::string* v = value_of("--conf");
            if (!v) return false;
            float f = 0.0f;
            if (!parse_float_str(*v, f) || !(f > 0.0f) || f > 1.0f) {
                err = "选项 --conf 取值无效（需在 (0,1] 内）: " + *v;
                return false;
            }
            plan.run_.conf_threshold = f;
        } else if (t == "--iou") {
            const std::string* v = value_of("--iou");
            if (!v) return false;
            float f = 0.0f;
            if (!parse_float_str(*v, f) || !(f > 0.0f) || f > 1.0f) {
                err = "选项 --iou 取值无效（需在 (0,1] 内）: " + *v;
                return false;
            }
            plan.run_.iou_threshold = f;
        } else if (t == "--video") {
            const std::string* v = value_of("--video");
            if (!v) return false;
            if (v->empty()) { err = "选项 --video 取值不能为空"; return false; }
            plan.run_.video_path = *v;
            // C13 互斥按严格合并口径：不静默清除来自 --config 或另一侧的选择，
            // 两侧同时生效由 finalize_run 统一按参数错误拒绝
        } else if (t == "--camera") {
            const std::string* v = value_of("--camera");
            if (!v) return false;
            int n = 0;
            if (!parse_int_str(*v, n) || n < 0) {
                err = "选项 --camera 取值无效（需非负整数索引）: " + *v;
                return false;
            }
            plan.run_.camera_index = n;
            plan.run_.camera_chosen = true;   // 显式选相机
        } else if (t == "--screenshot-window") {
            const std::string* v = value_of("--screenshot-window");
            if (!v) return false;
            if (v->empty()) { err = "选项 --screenshot-window 取值不能为空"; return false; }
            plan.run_.screenshot_window_title = *v;
            plan.run_.screenshot_chosen = true;  // 显式选截图流，互斥由 finalize_run 统一校验
        } else if (t == "--screenshot-scheme") {
            const std::string* v = value_of("--screenshot-scheme");
            if (!v) return false;
            if (!parse_screenshot_scheme_str(*v, plan.run_.screenshot_scheme)) {
                err = "选项 --screenshot-scheme 取值无效: " + *v +
                      "（可用: " + screenshot_scheme_choices() + "）";
                return false;
            }
        } else {
            err = "未知选项: " + t + "（--run 支持的选项见 --help）";
            return false;
        }
    }
    return finalize_run(plan, err);
}

// ==================== 总解析入口 ====================

// 总解析入口：args 为已统一到 UTF-8 的参数序列（argv 通道在 run_command 内经
// demo_ansi_to_utf8 转码，TUI「命令行」入口原生 UTF-8——两通道同口径进入解析，
// 与 --list-models/--list-datasets 的 UTF-8 目录名输出一致）。
bool parse_command(const std::vector<std::string>& args,
                   CommandPlan& plan, std::string& err) {
    // --help / -h 在任意位置优先：打印全量帮助
    for (const auto& t : args) {
        if (t == "--help" || t == "-h") {
            plan.kind_ = CommandKind::help;
            return true;
        }
    }
    if (args.empty()) {
        err = "缺少命令参数（命令集见 --help）";
        return false;
    }

    std::optional<std::string> cmd;
    std::vector<std::string> rest;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& t = args[i];
        if (t == "--train" || t == "--run" || t == "--infer" ||
            t == "--list-models" || t == "--list-datasets") {
            if (cmd) {
                err = "一次只能执行一个命令: " + *cmd + " 与 " + t + "（见 --help）";
                return false;
            }
            cmd = t;
        } else if (t == "--config") {
            if (i + 1 >= args.size()) {
                err = "--config 缺少 <路径>；见 --help";
                return false;
            }
            if (!plan.config_path_.empty()) {
                err = "--config 只能出现一次";
                return false;
            }
            plan.config_path_ = args[++i];
        } else {
            rest.push_back(t);
        }
    }

    if (!cmd) {
        if (!plan.config_path_.empty()) {
            // 单独 --config：加载并校验，执行时打印生效超参
            plan.kind_ = CommandKind::config;
            if (!apply_config_file(plan.config_path_, plan, err)) return false;
            return finalize_config_standalone(plan, err);
        }
        err = "未知参数: " + args.front() + "（缺少命令；命令集见 --help）";
        return false;
    }

    const std::string& c = *cmd;
    if (c == "--list-models" || c == "--list-datasets") {
        if (!plan.config_path_.empty()) {
            err = "--config 只能与 --train 或 --run 链式（或单独使用）；见 --help";
            return false;
        }
        if (!rest.empty()) {
            err = c + " 不接受参数: " + rest.front() + "（见 --help）";
            return false;
        }
        plan.kind_ = (c == "--list-models") ? CommandKind::list_models
                                           : CommandKind::list_datasets;
        return true;
    }
    if (c == "--train") {
        return parse_train_args(rest, plan, err);
    }
    return parse_run_args(rest, plan, err);  // --run / --infer
}

// ==================== 全量帮助 ====================

std::vector<std::string> help_lines() {
    return {
        "model 命令行接口（argv 与 TUI 主菜单「命令行」共用同一套解析器）",
        "",
        "用法:",
        "  model <命令> [参数...]        argv 一次性执行后退出",
        "  model（无参数）              进入交互式 TUI（1 训练 / 2 推理 / 3 命令行 / 0 退出）",
        "  TUI 内选「3 命令行」输入同样命令，执行后回菜单，输出进日志窗。",
        "",
        "退出码: 0 = 执行完成；2 = 参数/配置错误（argv 通道错误文本写控制台，",
        "        TUI 通道错误进 UI 日志窗）。",
        "",
        "命令 1: --help / -h",
        "  显示本帮助（全量：每命令的参数、位置参数含义与示例）。",
        "  示例: model --help",
        "",
        "命令 2: --train <模型名称或模型配置路径> <数据集名称或数据集路径> <次数> [超参...]",
        "  位置参数:",
        "    1 模型名称或模型配置路径",
        "       名称形式: 预设名（如 yolov8n）或输出模型名（未命中预设时按默认预设",
        "       训练并以该名作为输出目录名）",
        "       路径形式: .json/.yaml 网络配置文件（必须存在；输出名取文件名主干）",
        "    2 数据集名称或数据集路径",
        "       名称形式: res/datasets 下的数据集名（如 4 即 res/datasets/4.ndjson，",
        "       同名图像目录 res/datasets/4/images 一并被数据集加载使用）",
        "       路径形式: 标注文件（.ndjson/.yaml/.json）或含标注文件的目录",
        "    3 次数: 训练轮数（正整数）",
        "  超参选项（也可写在 --config 的 train 节；命令行显式值覆盖配置）:",
        "    --batch-size <正整数>      批大小",
        "    --lr <正数>                初始学习率",
        "    --weight-decay <非负数>    权重衰减",
        "    --optimizer <名称>         优化器（如 sgd / adam）",
        "    --device <cpu|opengl|dx12> 计算设备（v3 训练只支持 cpu / dx12；opengl 确定性拒绝）",
        "    --engine <v1|v3>           训练引擎，缺省 v1（v1=冻结 DAGTrainer；v3=ONNX-only）",
        "    --checkpoint-dir <路径>    模型输出目录（缺省 res/models/<模型名>）",
        "    --vis-dir <路径>           可视化目录（缺省 <checkpoint-dir>/visualization）",
        "    --val-interval <非负整数>  验证间隔轮数",
        "    --log-every <非负整数>     日志间隔轮数",
        "  示例:",
        "    model --train yolov8n 完整目录 100 --device dx12（完整 DSWY 目录：annotations/instances.json + images/）",
        "    model --train yolov8n 4 100 --batch-size 8 --device dx12",
        "    model --train net_cfg.json 4 50（模型参数用网络配置路径）",
        "    model --train yolov8n 123 1 --device dx12 --engine v3（v3 训练 DX12，产物 ONNX-only）",
        "    model --config train_cfg.json --train（三项位置参数与超参来自配置）",
        "",
        "命令 3: --run / --infer [选项]（两个名字等价；与菜单「推理」同一执行体）",
        "  选项:",
        "    --model <名称>             模型名（res/models 下目录名；V1/V2 必需，",
        "                               V3 缺省 yolov8n-office）",
        "    --engine <v1|v2|v3>        推理引擎，缺省 v1",
        "    --device <cpu|opengl|dx12> 计算设备，缺省 cpu",
        "    --conf <0~1>               置信度阈值，缺省 0.25",
        "    --iou <0~1>                NMS IoU 阈值，缺省 0.45",
        "    --video <路径>             视频文件输入源（三选一；与 --camera/截图流互斥）",
        "    --camera <非负整数>        相机输入源（三选一；索引缺省 0）",
        "    --screenshot-window <标题> 实时截图流目标窗口标题（三选一；按标题查找可见窗口，",
        "                               找不到按参数错误拒绝）",
        "    --screenshot-scheme <名>   截图函数，缺省 gdi；可取 " +
            std::string(screenshot_scheme_choices().c_str()),
        "  输入源: --screenshot-window / --video / --camera 三选一；都不给 = 相机索引 0。",
        "          同时给出两个及以上（含来自 --config 的取值）按参数错误拒绝，退出码 2。",
        "  示例:",
        "    model --run --model yolov8n-office --video demo.avi",
        "    model --infer --model yolov8n-office --engine v3 --device dx12 --camera 0",
        "    model --run --model yolov8n-office --screenshot-window 记事本 --screenshot-scheme gdi",
        "    model --run --model yolov8n-office --video a.avi --camera 1（互斥，退出码 2）",
        "",
        "命令 4: --list-models",
        "  列出 res/models 下的模型目录名（每行一个）。",
        "  示例: model --list-models",
        "",
        "命令 5: --list-datasets",
        "  列出 res/datasets 下的数据集：每行一个数据集（标注文件），并标注同名",
        "  图像目录是否存在；只存在图像目录而无标注的条目单列。",
        "  示例: model --list-datasets",
        "",
        "命令 6: --config <路径> [链式 --train / --run]",
        "  加载 JSON 配置（顶层节: train / run，未知节与未知键均按错误拒绝）。",
        "  三种用法:",
        "    model --config cfg.json             单独使用: 打印配置中出现的键值",
        "    model --config cfg.json --train     链式: 按配置超参执行训练",
        "                                        （命令行位置参数与超参选项覆盖配置）",
        "    model --config cfg.json --run       链式: 按配置超参执行推理",
        "  train 节键: model, dataset, epochs, batch_size, learning_rate, weight_decay,",
        "              optimizer, device, engine, checkpoint_dir, vis_dir, val_interval, log_every",
        "  run 节键:   model, engine, device, conf, iou, video, camera,",
        "              screenshot_window, screenshot_scheme",
        "  配置示例（train_cfg.json）:",
        "    {",
        "      \"train\": { \"model\": \"yolov8n\", \"dataset\": \"4\", \"epochs\": 1,",
        "                 \"batch_size\": 2, \"learning_rate\": 0.0042,",
        "                 \"device\": \"cpu\", \"checkpoint_dir\": \"C:/temp/ckpt\" }",
        "    }",
        "  示例: model --config train_cfg.json --train",
        "",
        "不设 --quit / --status / --entry / --threads / --out / --multitask（方案裁定）。",
        "无参数启动时为交互式 TUI；TUI 内执行命令不会退出进程。"
    };
}

// ==================== 列表与打印 ====================

std::vector<std::string> list_model_lines() {
    std::vector<std::string> names;
    const std::string dir = get_resource_path("res/models");
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
        fs::directory_iterator it(dir, ec);
        if (!ec) {
            for (const auto& entry : it) {
                if (entry.is_directory()) {
                    names.push_back(path_to_utf8(entry.path().filename()));
                }
            }
        }
    }
    std::sort(names.begin(), names.end());
    std::vector<std::string> lines;
    lines.push_back("模型列表（res/models，共 " + std::to_string(names.size()) + " 个）:");
    if (names.empty()) {
        lines.push_back("  （空：训练产出的模型会落在 res/models/<模型名> 下）");
    } else {
        for (const auto& n : names) lines.push_back("  " + n);
    }
    return lines;
}

std::vector<std::string> list_dataset_lines() {
    const std::string dir = get_resource_path("res/datasets");
    std::vector<std::string> datasets;      // 标注文件（.ndjson/.yaml/.json）
    std::vector<std::string> full_datasets; // 完整 DSWY 目录（annotations/instances.json）
    std::vector<std::string> image_dirs;    // 同名图像目录
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
        fs::directory_iterator it(dir, ec);
        if (!ec) {
            for (const auto& entry : it) {
                if (entry.is_directory()) {
                    const std::string instances = full_dir_instances(path_to_utf8(entry.path()));
                    if (!instances.empty()) {
                        full_datasets.push_back(path_to_utf8(entry.path().filename()));
                    } else {
                        image_dirs.push_back(path_to_utf8(entry.path().filename()));
                    }
                } else {
                    const std::string ext = to_lower_copy(entry.path().extension().string());
                    if (ext == ".ndjson" || ext == ".yaml" || ext == ".json") {
                        datasets.push_back(path_to_utf8(entry.path().stem()));
                    }
                }
            }
        }
    }
    std::sort(datasets.begin(), datasets.end());
    std::sort(full_datasets.begin(), full_datasets.end());
    std::sort(image_dirs.begin(), image_dirs.end());

    auto has_dir = [&](const std::string& stem) {
        return std::find(image_dirs.begin(), image_dirs.end(), stem) != image_dirs.end();
    };

    std::vector<std::string> lines;
    lines.push_back("数据集列表（res/datasets，共 " + std::to_string(datasets.size()) +
                    " 个标注文件，" + std::to_string(full_datasets.size()) +
                    " 个完整目录，图像目录 " + std::to_string(image_dirs.size()) + " 个）:");
    for (const auto& stem : datasets) {
        lines.push_back("  [数据集] " + stem + "（标注 " + stem +
                        ".ndjson，图像目录 " + (has_dir(stem) ? stem : std::string("缺少")) + "）");
    }
    for (const auto& d : full_datasets) {
        lines.push_back("  [完整目录] " + d + "（annotations/instances.json + images/，DSWY 语义）");
    }
    for (const auto& d : image_dirs) {
        if (std::find(datasets.begin(), datasets.end(), d) == datasets.end()) {
            lines.push_back("  [仅图像目录] " + d);
        }
    }
    if (datasets.empty() && full_datasets.empty() && image_dirs.empty()) {
        lines.push_back("  （空：未找到 res/datasets）");
    }
    return lines;
}

std::vector<std::string> config_summary_lines(const CommandPlan& plan) {
    std::vector<std::string> lines;
    lines.push_back("配置文件: " + plan.config_path_);
    if (plan.config_summary_.empty()) {
        lines.push_back("  （配置中没有任何键）");
        return lines;
    }
    std::string current_section;
    for (const auto& kv : plan.config_summary_) {
        const auto dot = kv.first.find('.');
        const std::string section = kv.first.substr(0, dot);
        const std::string key = kv.first.substr(dot + 1);
        if (section != current_section) {
            current_section = section;
            lines.push_back("[" + section + "]");
        }
        lines.push_back("  " + key + " = " + kv.second);
    }
    lines.push_back("链式执行: 在本命令后接 --train 或 --run 按以上超参执行（见 --help）");
    return lines;
}

// ==================== 执行 ====================

int execute(CommandPlan& plan, const CommandWriter& w) {
    switch (plan.kind_) {
        case CommandKind::help: {
            for (const auto& l : help_lines()) w.line(l);
            return 0;
        }
        case CommandKind::list_models: {
            for (const auto& l : list_model_lines()) w.line(l);
            return 0;
        }
        case CommandKind::list_datasets: {
            for (const auto& l : list_dataset_lines()) w.line(l);
            return 0;
        }
        case CommandKind::config: {
            for (const auto& l : config_summary_lines(plan)) w.line(l);
            return 0;
        }
        case CommandKind::train: {
            std::ostringstream oss;
            oss << "CLI 训练开始: 模型=" << plan.train_.model_name
                << " 数据集=" << path_to_utf8(fs::path(plan.train_.dataset_path))
                << " 次数=" << plan.train_.epochs
                << " 批大小=" << plan.train_.batch_size
                << " 学习率=" << plan.train_.learning_rate
                << " 优化器=" << plan.train_.optimizer
                << " 设备=" << device_to_string(plan.train_.gpu_backend)
                << " 引擎=" << demo_train_engine_name(plan.train_.train_engine);
            w.line(oss.str());
            if (!plan.train_.network_config_path.empty()) {
                w.line("网络配置文件: " + plan.train_.network_config_path);
            }
            run_training_body(plan.train_);
            w.line("训练命令执行完毕（细节见上方训练日志）");
            return 0;
        }
        case CommandKind::run: {
            std::ostringstream oss;
            oss << "CLI 推理开始: 引擎=" << demo_engine_name(plan.run_.engine)
                << " 模型=" << (plan.run_.model_name.empty() ? std::string("(缺省 yolov8n-office)")
                                                            : plan.run_.model_name)
                << " 设备=" << device_to_string(plan.run_.gpu_backend)
                << " 置信度=" << plan.run_.conf_threshold
                << " IoU=" << plan.run_.iou_threshold;
            switch (input_source(plan.run_)) {
                case ModelInputSource::screenshot:
                    oss << " 输入源=实时截图流 " << screenshot_scheme_name(plan.run_.screenshot_scheme)
                        << " 窗口=" << plan.run_.screenshot_window_title;
                    break;
                case ModelInputSource::video:
                    oss << " 输入源=视频 " << path_to_utf8(fs::path(plan.run_.video_path));
                    break;
                case ModelInputSource::camera:
                default:
                    oss << " 输入源=相机 " << plan.run_.camera_index;
                    break;
            }
            w.line(oss.str());
            start_inference(plan.run_);
            return 0;
        }
    }
    return 0;
}

// ==================== TUI 通道呈现 ====================

/// TUI 通道：短输出命令进全屏日志窗（C4 承接），末行提示后等一次按键再回菜单。
/// 管道/fallback 场景（raw 不可用）由 run_with_log_screen 直跑、ui_wait_key 直接返回。
void present_in_log_screen(const std::function<void(const CommandWriter&)>& job) {
    run_with_log_screen("命令行输出", [&job]() {
        const CommandWriter w(CommandChannel::ui);
        job(w);
        w.line("按任意键返回主菜单");
    });
    ui_wait_key();
}

}  // namespace

int run_command(int argc, char** argv, CommandChannel channel) {
    // ① argv 入口统一 UTF-8：shell 的窄 argv 按 ANSI 代码页解码 CreateProcessW
    // 宽命令行（MSVC CRT 行为，简中 = GBK 字节），TUI「命令行」入口已是 UTF-8。
    // 只对 console 通道转码——TUI 的 UTF-8 若再过 ACP→UTF8 会被二次转坏；
    // 转码后解析/校验/打开全按 UTF-8 单一口径（与列表输出的 UTF-8 一致）。
    std::vector<std::string> args;
    args.reserve(argc > 1 ? static_cast<size_t>(argc - 1) : 0);
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i] ? argv[i] : "";
        args.emplace_back(channel == CommandChannel::console ? demo_ansi_to_utf8(a)
                                                             : std::string(a));
    }
    CommandPlan plan;
    std::string err;
    if (!parse_command(args, plan, err)) {
        if (channel == CommandChannel::console) {
            const CommandWriter w(channel);
            for (const auto& l : split_lines(err)) w.error(l);
            return 2;
        }
        present_in_log_screen([&err](const CommandWriter& w) {
            for (const auto& l : split_lines(err)) w.error(l);
        });
        return 2;
    }

    if (channel == CommandChannel::ui && plan.kind_ != CommandKind::run) {
        int code = 0;
        present_in_log_screen([&](const CommandWriter& w) { code = execute(plan, w); });
        return code;
    }
    // argv 通道直跑；TUI 通道的 --run 与菜单路径同款在主线程直跑（cv 窗口约束）
    const CommandWriter w(channel);
    return execute(plan, w);
}

}  // namespace app
