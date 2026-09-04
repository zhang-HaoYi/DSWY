// dataset_paths.h - 数据集路径工具类
//
// 功能：
// - 统一管理数据集资源的默认存放位置（遵循项目 res/ 目录约定）
// - 提供 NDJSON / COCO 数据集目录与文件路径的构建与查询
// - 所有路径基于 file::get_executable_path() 构建，跨平台可用
//
// 路径约定（与 project_memory 一致）：
//   <exe_dir>/res/datasets/<dataset_name>/
//       ├── annotations/
//       │   └── instances.json
//       └── images/
//           ├── xxx.jpg
//           └── ...

#pragma once

#include <filesystem>
#include <string>

#include "file/path.hpp"

namespace AI {
namespace network {
namespace api {

// 数据集路径工具类
// 所有方法均为静态，无需实例化
class dataset_paths {
public:
    // 获取默认数据集根目录：<exe_dir>/res/datasets
    static std::filesystem::path get_datasets_dir() {
        // 使用 file::get_executable_path() 保证资源路径跟随可执行文件
        auto exe_path = file::get_executable_path();
        return exe_path.parent_path() / "res" / "datasets";
    }

    // 获取指定数据集目录：<exe_dir>/res/datasets/<dataset_name>
    static std::filesystem::path get_dataset_dir(const std::string& dataset_name) {
        return get_datasets_dir() / dataset_name;
    }

    // 获取数据集的 annotations 目录
    static std::filesystem::path get_annotations_dir(const std::string& dataset_name) {
        return get_dataset_dir(dataset_name) / "annotations";
    }

    // 获取数据集的 images 目录
    static std::filesystem::path get_images_dir(const std::string& dataset_name) {
        return get_dataset_dir(dataset_name) / "images";
    }

    // 获取 COCO 标注文件路径：<dataset_dir>/annotations/instances.json
    static std::filesystem::path get_coco_annotations_path(const std::string& dataset_name) {
        return get_annotations_dir(dataset_name) / "instances.json";
    }

    // 检查指定数据集是否已完成 COCO 转换（以 instances.json 存在为准）
    static bool has_coco_dataset(const std::string& dataset_name) {
        return std::filesystem::exists(get_coco_annotations_path(dataset_name));
    }

    // 确保数据集目录结构存在（annotations + images），失败返回 false
    static bool ensure_dataset_dirs(const std::string& dataset_name) {
        try {
            std::filesystem::create_directories(get_annotations_dir(dataset_name));
            std::filesystem::create_directories(get_images_dir(dataset_name));
            return true;
        } catch (const std::filesystem::filesystem_error&) {
            return false;
        }
    }

    // 从 NDJSON 文件名提取数据集名称（去扩展名）
    // 例如 "puss-anime.ndjson" -> "puss-anime"
    static std::string extract_dataset_name(const std::filesystem::path& ndjson_path) {
        return ndjson_path.stem().string();
    }
};

} // namespace api
} // namespace network
} // namespace AI
