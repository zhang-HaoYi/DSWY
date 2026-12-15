// examples/model/app_config.cpp
// 应用配置与公共辅助实现：资源路径扫描、枚举转字符串、引擎映射。
// GpuBackendType 与 device_to_string 原本 train/run 两文件各写一份，此处合并为唯一一份。

#include "app_config.h"

#include <filesystem>
#include <string>
#include <vector>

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

} // namespace app
