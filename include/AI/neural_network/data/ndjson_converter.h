// ndjson_converter.h - NDJSON 数据集到 COCO 格式的资源准备器
//
// 说明：
// 本文件从旧分支 AI::network::api::ndjson_converter「原样复制」搬迁至此，
// 仅将命名空间改为 AI::neural_network::data，并把对旧分支 dataset_paths.h 的
// 依赖去掉、改为内部自实现的路径工具（基于 file::get_executable_path），
// 从而保证「新分支『共享旧分支缓存』」，避免重新下载 70MB 数据。
//
// 功能：
// - 解析 Ultralytics 风格的 NDJSON 数据集（每行一个 JSON 对象）
// - 将 YOLO 归一化边界框坐标转换为 COCO 像素坐标
// - 调用 network::api::http_client 下载图像到本地
// - 生成标准 COCO 格式的 instances.json
// - 智能缓存：优先加载已转换数据集（缓存命中直接返回），不存在才执行转换 + 下载
//
// NDJSON 输入格式：
//   第一行：{"type":"dataset","task":"detect","name":"xxx",
//           "description":"...","class_names":{"0":"cls0"},"bytes":...}
//   后续行：{"type":"image","file":"img.jpg","url":"https://...",
//           "width":832,"height":1216,"split":"train",
//           "annotations":{"boxes":[[class_id, xc, yc, w, h], ...]}}
//
// COCO 输出格式（instances.json）：
//   {"info":{...}, "categories":[{id,name},...],
//    "images":[{id,file_name,width,height},...],
//    "annotations":[{id,image_id,category_id,bbox:[x,y,w,h],area,iscrowd},...]}
//
// 日志规范（遵循 message 模块）：
//   MES::_inf - 关键节点（开始转换、缓存命中、完成统计）
//   MES::_log - 详细流程（逐行解析、单张下载）
//   MES::_war - 异常情况（下载失败、跳过无效行）
//   MES::_err - 严重错误（文件无法打开、路径无效）
//
// 路径约定（与 project_memory 一致，实现「共享旧分支缓存」）：
//   <exe_dir>/res/datasets/<dataset_name>/
//       ├── annotations/instances.json
//       └── images/

#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <numeric>
#include <random>
#include <utility>

#include "file/path.hpp"
#include "message/print.hpp"
#include "mylib/result.hpp"
#include "parser/json/json_value.h"
#include "network/api/http_client.hpp"

namespace AI {
namespace neural_network {
namespace data {

// NDJSON 转换错误码（mylib::result 的 E 必须为枚举类型）
enum class ndjson_error {
    success = 0,        // 成功（必须为 0，作为 result 的成功判据）
    file_not_found,     // NDJSON 文件不存在
    parse_failed,       // JSON 解析失败
    no_images,          // 未找到图像记录
    mkdir_failed,       // 数据集目录创建失败
    coco_build_failed,  // COCO JSON 生成失败
    write_failed        // 文件写入失败
};

// ADL 重载：为 ndjson_error 提供文字描述
// mylib::result::error_string() 会通过 ADL 找到本函数
inline std::string error_message(ndjson_error e) {
    switch (e) {
        case ndjson_error::success:         return "成功";
        case ndjson_error::file_not_found:  return "NDJSON 文件不存在";
        case ndjson_error::parse_failed:    return "JSON 解析失败";
        case ndjson_error::no_images:       return "未找到图像记录";
        case ndjson_error::mkdir_failed:    return "数据集目录创建失败";
        case ndjson_error::coco_build_failed: return "COCO JSON 生成失败";
        case ndjson_error::write_failed:    return "文件写入失败";
    }
    return "未知错误";
}

// NDJSON 数据集元数据（来自第一行 type=dataset）
struct ndjson_metadata {
    std::string task;             // 任务类型：detect / segment / pose ...
    std::string name;             // 数据集名称
    std::string description;      // 描述
    // 类别表：class_id(0-based) -> 类别名
    std::vector<std::pair<int, std::string>> class_names;
    int64_t total_bytes = 0;      // 数据集总字节数（可选）
};

// 单张图像信息（来自 type=image 行）
struct coco_image_info {
    int id = 0;                   // COCO 图像 ID（从 1 开始递增）
    std::string file_name;        // 图像文件名（例如 "img (82).jpg"）
    std::string url;              // 下载 URL
    int width = 0;                // 图像宽度（像素）
    int height = 0;               // 图像高度（像素）
    std::string split;            // 数据集划分：train / val / test
};

// NDJSON 转换器（全部静态方法）
class ndjson_converter {
public:
    // ────────────────────────────────────────────────────────────────
    // 路径工具（自实现，基于 file::get_executable_path，共享旧分支缓存）
    // ────────────────────────────────────────────────────────────────
    // 获取默认数据集根目录：<exe_dir>/res/datasets
    static std::filesystem::path get_datasets_dir() {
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
    // 例如 "123.ndjson" -> "123"
    static std::string extract_dataset_name(const std::filesystem::path& ndjson_path) {
        return ndjson_path.stem().string();
    }

    // 从任意数据集路径提取目录布局标识（T5：去空白 ndjson 依赖）。
    // 支持三种入口形态：
    //   <root>/annotations/instances.json -> <root>    （取 annotations 的父目录名）
    //   <root>/（完整目录）                 -> <root>    （取目录自身名）
    //   <stem>.ndjson                      -> <stem>    （文件名去扩展名）
    // 返回空串表示无法识别。仅用于定位 exe 侧同名缓存，不改变调用方传入的路径语义。
    static std::string extract_dataset_name_from_path(const std::filesystem::path& path) {
        std::error_code ec;
        if (path.empty()) return {};
        if (std::filesystem::is_directory(path, ec) && !ec) {
            return path.filename().string();
        }
        if (path.filename() == "instances.json" && path.has_parent_path() &&
            path.parent_path().filename() == "annotations" &&
            path.parent_path().has_parent_path()) {
            return path.parent_path().parent_path().filename().string();
        }
        return path.stem().string();
    }

    // 从给定的数据集根目录直接返回 annotations/instances.json（T5 早退）。
    // 根目录可以是任意位置的新导出完整目录，不锚 exe 目录；存在才返回，否则空路径。
    static std::filesystem::path find_instances_in_dir(const std::filesystem::path& dataset_dir) {
        if (dataset_dir.empty()) return {};
        auto candidate = dataset_dir / "annotations" / "instances.json";
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) return candidate;
        return {};
    }

    // ────────────────────────────────────────────────────────────────
    // 智能加载：优先检查默认位置，不存在则转换 + 下载
    // 成功返回转换后的 COCO 标注文件路径（instances.json）
    // 失败返回 ndjson_error 枚举 + 详细描述（通过 error_string() 获取）
    // ────────────────────────────────────────────────────────────────
    static mylib::result<std::filesystem::path, ndjson_error> load_or_convert(
        const std::filesystem::path& ndjson_path,
        bool download_images = true
    ) {
        // T5：dataset_name 由调用方显式给出时，即使没有 ndjson 文件也允许走缓存命中/早退。
        // 留空时保持旧口径：从 ndjson 文件名提取，且 ndjson 文件必须存在。
        const std::string dataset_name =
            extract_dataset_name_from_path(ndjson_path);
        return load_or_convert_impl(ndjson_path, dataset_name, download_images);
    }

    // T5 重载：dataset_name 显式指定，用于 config.path 指向目录/instances.json 的场景。
    static mylib::result<std::filesystem::path, ndjson_error> load_or_convert(
        const std::filesystem::path& path,
        const std::string& dataset_name,
        bool download_images = true
    ) {
        return load_or_convert_impl(path, dataset_name, download_images);
    }

private:
    static mylib::result<std::filesystem::path, ndjson_error> load_or_convert_impl(
        const std::filesystem::path& path,
        const std::string& dataset_name,
        bool download_images
    ) {
        // T5 早退：任何入口形态若自身就是完整目录（含 annotations/instances.json），
        // 直接使用该 instances.json，去掉"必须放一个空白 ndjson 占位"的隐式依赖。
        // 候选顺序：path 指向完整目录 / path 指向 instances.json / exe 侧同名缓存。
        {
            auto direct = find_instances_in_dir(path);
            if (direct.empty() && path.filename() == "instances.json") direct = path;
            std::filesystem::path cached;
            if (direct.empty() && !dataset_name.empty()) {
                cached = get_coco_annotations_path(dataset_name);
                std::error_code ec;
                if (!std::filesystem::is_regular_file(cached, ec) || ec) cached.clear();
            }
            const auto& hit = direct.empty() ? cached : direct;
            if (!hit.empty()) {
                print(MES::_inf, "完整目录 early-return，直接加载 instances.json: " + hit.string());
                return mylib::result<std::filesystem::path, ndjson_error>::success(hit);
            }
        }

        // 1. 校验输入文件（早退未命中时，ndjson 必须存在）
        if (path.empty() || !std::filesystem::exists(path)) {
            print(MES::_err, "NDJSON 文件不存在: " + path.string());
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::file_not_found, "NDJSON 文件不存在: " + path.string());
        }

        // 2. 数据集名（显式传入优先，否则从 ndjson 文件名提取）
        std::string resolved_name = dataset_name;
        if (resolved_name.empty()) resolved_name = extract_dataset_name(path);
        if (resolved_name.empty()) {
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::file_not_found, "无法从文件名提取数据集名称");
        }

        auto coco_path = get_coco_annotations_path(resolved_name);
        if (has_coco_dataset(resolved_name)) {
            // 缓存命中：直接返回路径
            print(MES::_inf, "缓存命中，直接加载已转换数据集: " + coco_path.string());
            return mylib::result<std::filesystem::path, ndjson_error>::success(coco_path);
        }

        // 3. 缓存未命中，开始转换
        print(MES::_inf, "未找到缓存数据集，开始转换: " + path.string());

        ndjson_metadata metadata;
        std::vector<coco_image_info> images;
        // 每项为 [image_id, category_id, x_min, y_min, width, height]（像素坐标）
        std::vector<std::array<float, 6>> annotations_raw;

        auto parse_res = parse_ndjson(path, metadata, images, annotations_raw);
        if (!parse_res.ok()) {
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                parse_res.error(), parse_res.error_string());
        }

        if (images.empty()) {
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::no_images, "NDJSON 中未找到图像记录");
        }

        // 3.5 自动分流：NDJSON 无 split 字段时，按 7/1/2 自动划分 train/val/test
        // （仅当数据集足够大时才分流；小数据集保持全量，下游走现有 fallback）
        auto_split_images(images);

        // 4. 创建目录结构
        if (!ensure_dataset_dirs(resolved_name)) {
            print(MES::_err, "无法创建数据集目录: " +
                  get_dataset_dir(resolved_name).string());
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::mkdir_failed,
                "无法创建数据集目录: " + get_dataset_dir(resolved_name).string());
        }

        // 5. 下载图像（如启用）
        if (download_images) {
            auto images_dir = get_images_dir(resolved_name);
            size_t ok_count = download_images_to_dir(images, images_dir);
            if (ok_count == 0) {
                print(MES::_war, "全部 {} 张图像下载失败，训练时将使用占位图像",
                      images.size());
            } else {
                print(MES::_inf, "图像下载完成: {}/{} 张成功", ok_count, images.size());
            }
        } else {
            print(MES::_inf, "已跳过图像下载（download_images=false）");
        }

        // 6. 生成 COCO JSON
        std::string coco_json = build_coco_json(metadata, images, annotations_raw);
        if (coco_json.empty()) {
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::coco_build_failed, "COCO JSON 生成失败");
        }

        // 7. 写入 instances.json
        if (!write_file(coco_path, coco_json)) {
            return mylib::result<std::filesystem::path, ndjson_error>::failure(
                ndjson_error::write_failed, "无法写入 COCO 标注文件: " + coco_path.string());
        }

        print(MES::_inf, "转换完成: " + std::to_string(images.size()) + " 张图像, " +
              std::to_string(annotations_raw.size()) + " 个标注, 类别数: " +
              std::to_string(metadata.class_names.size()));
        print(MES::_inf, "COCO 标注文件: " + coco_path.string());

        return mylib::result<std::filesystem::path, ndjson_error>::success(coco_path);
    }

    // 自动分流：当 NDJSON 未提供任何 split 字段时，为图像划分 train/val/test
    //
    // 规则：
    // - 若存在任一非空 split 字段（train/val/test 等）→ 尊重原始划分，不做改动
    // - 否则按数据量分档：
    //     N >= 30：固定 seed 42 打乱后按 7/1/2 划分（70% train / 10% val / 20% test）
    //     N <  30：不划分（保持 split 全空），下游沿用现有 fallback
    // - 固定 seed 保证多次转换/训练划分一致、可复现
    static void auto_split_images(std::vector<coco_image_info>& images) {
        // 存在任一非空 split 字段则跳过自动分流
        bool has_any_split = false;
        for (const auto& img : images) {
            if (!img.split.empty()) { has_any_split = true; break; }
        }
        if (has_any_split) return;

        const size_t MIN_AUTO_SPLIT = 30;  // 至少 30 张才分流，保证 val/test 样本量
        if (images.size() < MIN_AUTO_SPLIT) {
            print(MES::_inf, "数据集未标注 split 且样本数 {} < {}，不自动分流（保持全量，走 fallback）",
                  images.size(), MIN_AUTO_SPLIT);
            return;
        }

        // 固定 seed 42 打乱索引，保证可复现
        std::vector<size_t> idx(images.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::mt19937 rng(42);
        std::shuffle(idx.begin(), idx.end(), rng);

        // 7/1/2：val = 10%，test = 20%，剩余为 train
        size_t n_val  = images.size() / 10;             // 10%
        size_t n_test = images.size() * 2 / 10;         // 20%
        size_t n_train = images.size() - n_val - n_test; // 70%

        for (size_t i = 0; i < idx.size(); ++i) {
            if (i < n_train) {
                images[idx[i]].split = "train";
            } else if (i < n_train + n_val) {
                images[idx[i]].split = "val";
            } else {
                images[idx[i]].split = "test";
            }
        }

        print(MES::_inf, "<AI_ndjson>未检测到分流标签，自动分流，{}张train，{}张val，{}张test。",
              n_train, n_val, n_test);
    }

    // 解析 NDJSON 文件
    // annotations_raw 每项为 [image_id, category_id, x_min, y_min, width, height]（像素坐标）
    static mylib::result<void, ndjson_error> parse_ndjson(
        const std::filesystem::path& ndjson_path,
        ndjson_metadata& metadata,
        std::vector<coco_image_info>& images,
        std::vector<std::array<float, 6>>& annotations_raw
    ) {
        std::ifstream file(ndjson_path);
        if (!file.is_open()) {
            print(MES::_err, "无法打开 NDJSON 文件: " + ndjson_path.string());
            return mylib::result<void, ndjson_error>::failure(
                ndjson_error::file_not_found, "无法打开 NDJSON 文件: " + ndjson_path.string());
        }

        std::string line;
        size_t line_num = 0;
        int next_image_id = 1;  // COCO 图像 ID 从 1 开始

        while (std::getline(file, line)) {
            ++line_num;
            if (line.empty()) continue;

            // 跳过首尾空白
            auto first_non_space = line.find_first_not_of(" \t\r\n");
            if (first_non_space == std::string::npos) continue;
            if (line[first_non_space] != '{') {
                // 非对象行，跳过
                print(MES::_war, "第 " + std::to_string(line_num) +
                      " 行非 JSON 对象，已跳过");
                continue;
            }

            // 使用项目自研 JSON 解析器
            auto jv = parser::json::json_value::parse(line);
            if (jv.is_null()) {
                print(MES::_war, "第 " + std::to_string(line_num) +
                      " 行 JSON 解析失败，已跳过");
                continue;
            }

            print(MES::_log, "解析第 " + std::to_string(line_num) + " 行");

            // 根据 type 字段分流
            std::string type;
            if (jv.is_object() && jv["type"].is_string()) {
                type = jv["type"].as_string();
            }

            if (type == "dataset") {
                // 数据集元数据行
                parse_metadata(jv, metadata);
            } else if (type == "image") {
                // 图像记录行
                coco_image_info img;
                if (parse_image(jv, img, next_image_id, metadata, annotations_raw)) {
                    images.push_back(std::move(img));
                    ++next_image_id;
                }
            } else {
                print(MES::_war, "第 " + std::to_string(line_num) +
                      " 行 type 字段未知: " + type);
            }
        }

        return mylib::result<void, ndjson_error>::success();
    }

    // 解析数据集元数据（type=dataset 行）
    static void parse_metadata(const parser::json::json_value& jv,
                               ndjson_metadata& metadata) {
        // 安全检查：必须是对象类型
        if (!jv.is_object()) return;

        if (jv["task"].is_string()) metadata.task = jv["task"].as_string();
        if (jv["name"].is_string()) metadata.name = jv["name"].as_string();
        if (jv["description"].is_string()) metadata.description = jv["description"].as_string();
        if (jv["bytes"].is_number()) metadata.total_bytes =
            static_cast<int64_t>(jv["bytes"].as_number());

        // class_names 是对象：{"0":"cat", "1":"dog", ...}
        const auto& cn = jv["class_names"];
        if (cn.is_object()) {
            const auto& obj = cn.as_object();
            metadata.class_names.clear();
            for (const auto& [key, val] : obj) {
                if (val.is_string()) {
                    try {
                        int id = std::stoi(key);
                        metadata.class_names.emplace_back(id, val.as_string());
                    } catch (...) {
                        // 忽略无法解析的 key
                    }
                }
            }
            // 按 class_id 排序，保证顺序稳定
            std::sort(metadata.class_names.begin(), metadata.class_names.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
        }
    }

    // 解析图像记录（type=image 行）
    // 成功返回 true；image_id 自动分配并写入 img.id
    // （测试可见：仅 parse_image / download_images_to_dir / build_coco_json 三件套
    //   供平铺口径用例直接调用，其余成员——含 convert_bbox、write_file——保持私有）
public:
    static bool parse_image(const parser::json::json_value& jv,
                            coco_image_info& img,
                            int image_id,
                            const ndjson_metadata& metadata,
                            std::vector<std::array<float, 6>>& annotations_raw) {
        // 安全检查：必须是对象类型
        if (!jv.is_object()) {
            print(MES::_war, "图像记录不是 JSON 对象，已跳过");
            return false;
        }

        if (jv["file"].is_string()) {
            img.file_name = jv["file"].as_string();
            // 平铺口径：file 带子目录前缀（历史 ndjson 转义遗留，如 train/xxx.jpg）时
            // 取 basename；转换产物 images[].file_name 恒为纯文件名，与 images/ 平铺落盘
            // 和下载目录对齐（用户裁定：ndjson 缓存同属 DSWY 系列，仅按 basename 读图）。
            const size_t sep = img.file_name.find_last_of("/\\");
            if (sep != std::string::npos) img.file_name = img.file_name.substr(sep + 1);
        }
        if (jv["url"].is_string()) img.url = jv["url"].as_string();
        if (jv["width"].is_number()) img.width = static_cast<int>(jv["width"].as_number());
        if (jv["height"].is_number()) img.height = static_cast<int>(jv["height"].as_number());
        if (jv["split"].is_string()) img.split = jv["split"].as_string();

        if (img.file_name.empty() || img.width <= 0 || img.height <= 0) {
            print(MES::_war, "图像记录字段不完整，已跳过: " + img.file_name);
            return false;
        }

        img.id = image_id;

        // 解析边界框：annotations.boxes 数组
        // 每个元素为 [class_id, x_center, y_center, width, height]（归一化）
        const auto& annotations = jv["annotations"];
        if (!annotations.is_object()) {
            // 没有标注信息，跳过但不报错
            return true;
        }

        const auto& boxes = annotations["boxes"];
        if (boxes.is_array()) {
            const auto& arr = boxes.as_array();
            for (const auto& box : arr) {
                if (!box.is_array() || box.size() < 5) {
                    print(MES::_war, "边界框格式错误，已跳过: " + img.file_name);
                    continue;
                }
                if (!box[0].is_number() || !box[1].is_number() ||
                    !box[2].is_number() || !box[3].is_number() ||
                    !box[4].is_number()) {
                    continue;
                }

                int class_id = static_cast<int>(box[0].as_number());
                float xc = static_cast<float>(box[1].as_number());
                float yc = static_cast<float>(box[2].as_number());
                float w  = static_cast<float>(box[3].as_number());
                float h  = static_cast<float>(box[4].as_number());

                // YOLO 归一化 -> COCO 像素坐标
                auto xywh = convert_bbox(xc, yc, w, h, img.width, img.height);

                // 存储为 [image_id, category_id, x_min, y_min, width, height]
                // COCO category_id 约定从 1 开始；YOLO class_id 从 0 开始
                int category_id = class_id + 1;
                annotations_raw.push_back({
                    static_cast<float>(image_id),
                    static_cast<float>(category_id),
                    xywh[0], xywh[1], xywh[2], xywh[3]
                });
            }
        }

        return true;
    }

    // 坐标转换：YOLO 归一化中心坐标 -> COCO 像素左上角坐标
    // 输入：[x_center, y_center, width, height]（归一化 0~1）
    // 输出：[x_min, y_min, width, height]（像素坐标）
private:
    static std::array<float, 4> convert_bbox(
        float x_center, float y_center, float width, float height,
        int img_width, int img_height
    ) {
        float x_min = (x_center - width  / 2.0f) * static_cast<float>(img_width);
        float y_min = (y_center - height / 2.0f) * static_cast<float>(img_height);
        float w = width  * static_cast<float>(img_width);
        float h = height * static_cast<float>(img_height);
        return {x_min, y_min, w, h};
    }

    // 下载所有图像到指定目录
    // 返回成功下载数量；已存在的文件视为成功
public:
    static size_t download_images_to_dir(
        const std::vector<coco_image_info>& images,
        const std::filesystem::path& images_dir
    ) {
        // 初始化 HTTP 客户端（仅一次，复用连接池）
        // 使用全限定名 ::network::api::http_client，避免被同名命名空间遮蔽
        ::network::api::http_client_config cfg;
        cfg.connect_timeout_ms = 15000;
        cfg.read_timeout_ms = 60000;
        cfg.follow_redirects = true;
        ::network::api::http_client client(cfg);

        size_t ok_count = 0;
        for (size_t i = 0; i < images.size(); ++i) {
            const auto& img = images[i];

            // 目标路径：images_dir/<basename(file_name)>——parse_image 已统一 basename，
            // 这里再取一次 filename 防御其他调用来源，保证落盘平铺不建子目录。
            auto save_path = images_dir /
                std::filesystem::path(img.file_name).filename();

            // 已存在则跳过下载
            if (std::filesystem::exists(save_path)) {
                ++ok_count;
                print(MES::_log, "已存在，跳过下载: " + img.file_name);
                continue;
            }

            if (img.url.empty()) {
                print(MES::_war, "URL 为空，跳过: " + img.file_name);
                continue;
            }

            print(MES::_inf, MES::fmt::format_with_placeholders("下载 [{}/{}]: {}", i + 1, images.size(), img.file_name));

            try {
                auto dl_result = client.download(img.url, save_path.string());
                if (dl_result.success && dl_result.file_size > 0) {
                    ++ok_count;
                } else {
                    print(MES::_war, "下载失败: " + img.file_name +
                          " (status=" + std::to_string(dl_result.response.status_code) + ")");
                    // 删除可能的空文件
                    std::error_code ec;
                    std::filesystem::remove(save_path, ec);
                }
            } catch (const std::exception& e) {
                print(MES::_war, std::string("下载异常: ") + img.file_name + " - " + e.what());
                std::error_code ec;
                std::filesystem::remove(save_path, ec);
            }
        }
        return ok_count;
    }

    // 生成 COCO JSON 字符串
    static std::string build_coco_json(
        const ndjson_metadata& metadata,
        const std::vector<coco_image_info>& images,
        const std::vector<std::array<float, 6>>& annotations_raw
    ) {
        using parser::json::json_value;

        json_value root(json_value::object_type{});
        // ============ info ============
        json_value::object_type info;
        info["description"] = json_value(metadata.name);
        info["task"] = json_value(metadata.task);
        // 时间戳
        auto now = std::chrono::system_clock::now();
        auto t = std::chrono::system_clock::to_time_t(now);
        std::tm tm_buf{};
#ifdef _WIN32
        localtime_s(&tm_buf, &t);
#else
        localtime_r(&t, &tm_buf);
#endif
        char date_buf[32];
        std::strftime(date_buf, sizeof(date_buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
        info["date_created"] = json_value(std::string(date_buf));
        root["info"] = json_value(std::move(info));

        // ============ categories ============
        json_value::array_type categories;
        for (const auto& [cid, name] : metadata.class_names) {
            json_value::object_type cat;
            cat["id"] = json_value(cid + 1);  // COCO category_id 从 1 开始
            cat["name"] = json_value(name);
            categories.push_back(json_value(std::move(cat)));
        }
        // 若元数据缺类别，至少回填一个默认类别
        if (categories.empty() && !images.empty()) {
            json_value::object_type cat;
            cat["id"] = json_value(1);
            cat["name"] = json_value(std::string("object"));
            categories.push_back(json_value(std::move(cat)));
        }
        root["categories"] = json_value(std::move(categories));

        // ============ images ============
        json_value::array_type images_arr;
        for (const auto& img : images) {
            json_value::object_type im;
            im["id"] = json_value(img.id);
            im["file_name"] = json_value(img.file_name);
            im["width"] = json_value(img.width);
            im["height"] = json_value(img.height);
            if (!img.split.empty()) {
                im["split"] = json_value(img.split);
            }
            images_arr.push_back(json_value(std::move(im)));
        }
        root["images"] = json_value(std::move(images_arr));

        // ============ annotations ============
        // annotations_raw 每项: [image_id, category_id, x_min, y_min, width, height]
        json_value::array_type ann_arr;
        int next_ann_id = 1;
        for (const auto& a : annotations_raw) {
            json_value::object_type ann;
            ann["id"] = json_value(next_ann_id++);
            ann["image_id"] = json_value(static_cast<int>(a[0]));
            ann["category_id"] = json_value(static_cast<int>(a[1]));

            json_value::array_type bbox;
            bbox.push_back(json_value(a[2]));  // x_min
            bbox.push_back(json_value(a[3]));  // y_min
            bbox.push_back(json_value(a[4]));  // width
            bbox.push_back(json_value(a[5]));  // height
            ann["bbox"] = json_value(std::move(bbox));

            // area = width * height
            ann["area"] = json_value(a[4] * a[5]);
            ann["iscrowd"] = json_value(0);
            ann_arr.push_back(json_value(std::move(ann)));
        }
        root["annotations"] = json_value(std::move(ann_arr));

        return root.serialize();
    }

    // 写字符串到文件
private:
    static bool write_file(const std::filesystem::path& path, const std::string& content) {
        try {
            // 确保父目录存在
            std::filesystem::create_directories(path.parent_path());
            std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                print(MES::_err, "无法打开写入文件: " + path.string());
                return false;
            }
            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
            ofs.close();
            return true;
        } catch (const std::exception& e) {
            print(MES::_err, std::string("写文件异常: ") + e.what());
            return false;
        }
    }
};

} // namespace data
} // namespace neural_network
} // namespace AI