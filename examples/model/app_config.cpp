// examples/model/app_config.cpp
// 应用配置与公共辅助实现：资源路径扫描、枚举转字符串、引擎映射、输入源互斥判定。
// GpuBackendType 与 device_to_string 原本 train/run 两文件各写一份，此处合并为唯一一份。

#include "app_config.h"

#include <filesystem>
#include <string>
#include <vector>

#include "CV/capture/screenshot/screenshot_scheme.h"
#include "message/print.hpp"

namespace app {

// ==================== 资源路径工具 ====================

/// 获取可执行文件所在目录下的相对路径
std::string get_resource_path(const std::string& relative) {
    auto exe_dir = MES::detail::get_executable_path().parent_path();
    return (exe_dir / relative).string();
}

// ==================== 数据集扫描 ====================

/// 扫描 res/datasets/ 下可用的数据集
std::vector<std::string> scan_datasets() {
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
        // 完整 DSWY 目录（annotations/instances.json）优先识别为数据集。
        const auto instances = entry.path() / "annotations" / "instances.json";
        if (std::filesystem::exists(instances)) {
            datasets.push_back(entry.path().string());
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
std::vector<std::string> scan_network_configs() {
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
std::vector<std::string> scan_projects() {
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
std::string device_to_string(GpuBackendType backend) {
    switch (backend) {
        case GpuBackendType::None: return "CPU";
        case GpuBackendType::OpenGL: return "RHI-OpenGL";
        case GpuBackendType::DirectX12: return "RHI-DX12";
        default: return "Unknown";
    }
}

/// 获取文件名（不含路径）
std::string basename_of(const std::string& path) {
    auto pos = path.find_last_of("/\\");
    return (pos != std::string::npos) ? path.substr(pos + 1) : path;
}

/// 引擎名（菜单当前值 / 日志）
const char* demo_engine_name(DemoEngine e) {
    switch (e) {
        case DemoEngine::V1: return "V1";
        case DemoEngine::V2: return "V2";
        case DemoEngine::V3: return "V3";
        default: return "Unknown";
    }
}

/// 引擎 → InferRev 映射（只有 V1/V2 取值；V3 不走库的 rev 工厂）
InferRev demo_engine_to_infer_rev(DemoEngine e) {
    return e == DemoEngine::V2 ? InferRev::V2 : InferRev::V1;
}

/// 训练引擎名（训练子菜单状态行 / 配置菜单当前值 / 日志）
const char* demo_train_engine_name(DemoTrainEngine e) {
    switch (e) {
        case DemoTrainEngine::V1: return "V1";
        case DemoTrainEngine::V3: return "V3";
        default: return "Unknown";
    }
}

// ==================== 输入源互斥统一辅助 ====================

// 三源生效标记：显式截图标记 / 视频路径非空 / 相机显式选择（含 use_camera）。
// 注意：缺省状态下三者全假，input_source 回退到相机，与既有缺省行为一致。
struct SourceFlags {
    bool screenshot = false;
    bool video = false;
    bool camera = false;
};

static SourceFlags source_flags(const RunAppConfig& cfg) {
    // 相机是缺省输入源（两个反向标记皆假）。选相机置 camera_chosen=true；
    // 选视频置 video_path 非空；选截图置 screenshot_chosen=true。三标记恒最多一真。
    return SourceFlags{cfg.screenshot_chosen, !cfg.video_path.empty(), cfg.camera_chosen};
}

static SourceFlags source_flags(const V3DemoOptions& opt) {
    return SourceFlags{opt.screenshot_chosen, !opt.video_path.empty(), opt.use_camera};
}

static ModelInputSource derive_source(const SourceFlags& flags) {
    if (flags.screenshot) return ModelInputSource::screenshot;
    if (flags.video) return ModelInputSource::video;
    return ModelInputSource::camera;
}

static mylib::result<void> check_mutex(const SourceFlags& flags) {
    const int count = (flags.screenshot ? 1 : 0) + (flags.video ? 1 : 0) +
                      (flags.camera ? 1 : 0);
    if (count <= 1) return mylib::result<void>::success();
    if (flags.screenshot && flags.video && flags.camera) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "截图流、视频源与相机三者互斥，只能选其一");
    }
    if (flags.screenshot && flags.video) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "实时截图流与视频源互斥，只能选其一");
    }
    if (flags.screenshot && flags.camera) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "实时截图流与相机互斥，只能选其一");
    }
    return mylib::result<void>::failure(
        mylib::error_code::invalid_argument,
        "视频源与相机互斥，只能选其一");
}

ModelInputSource input_source(const RunAppConfig& cfg) {
    return derive_source(source_flags(cfg));
}

ModelInputSource input_source(const V3DemoOptions& opt) {
    return derive_source(source_flags(opt));
}

mylib::result<void> validate_mutex(const RunAppConfig& cfg) {
    return check_mutex(source_flags(cfg));
}

mylib::result<void> validate_mutex(const V3DemoOptions& opt) {
    return check_mutex(source_flags(opt));
}

void select_input_source(RunAppConfig& cfg, ModelInputSource source) {
    cfg.screenshot_chosen = source == ModelInputSource::screenshot;
    cfg.video_path.clear();
    cfg.camera_chosen = source == ModelInputSource::camera;
    if (source != ModelInputSource::screenshot) {
        cfg.screenshot_window_handle = nullptr;
        cfg.screenshot_window_title.clear();
    }
}

const char* model_input_source_name(ModelInputSource source) {
    switch (source) {
        case ModelInputSource::camera: return "相机";
        case ModelInputSource::video: return "视频";
        case ModelInputSource::screenshot: return "实时截图流";
        default: return "未知";
    }
}

const char* screenshot_scheme_name(capture_scheme scheme) {
    return CV::capture::screenshot::to_string(scheme);
}

bool parse_screenshot_scheme(const std::string& name, capture_scheme& out_scheme) {
    return CV::capture::screenshot::parse_scheme(name.c_str(), out_scheme);
}

} // namespace app
