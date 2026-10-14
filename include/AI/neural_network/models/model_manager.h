// model_manager.h - 模型管理类（header-only）
//
// 功能：
// - 管理已训练模型和正在训练的模型文件
// - 支持 ONNX（纯二进制）和 JSON + 伴生 .bin 两种格式
// - 默认保存路径为 程序所在目录/res/models/模型名称/
// - 提供保存/加载/列表/存在性检查/删除/验证目录管理
//
// 设计约束：
// - Header-only 实现（所有方法 inline 定义在头文件中）
// - 使用 std::filesystem 进行路径操作
// - 使用 mylib::result 进行错误处理

#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <algorithm>
#include <cstdint>

#include "mylib/result.hpp"
#include "file/path.hpp"

namespace AI::neural_network {

class ModelManager {
public:
    // 模型信息结构
    struct ModelInfo {
        std::string name;           // 模型名称（子目录名）
        std::string path;           // 模型文件完整路径
        std::string format;         // 格式："onnx"、"json"、"binary"
        size_t file_size = 0;       // 文件大小（字节）
        std::string modified_time;  // 修改时间（YYYY-MM-DD HH:MM:SS）
        std::string file_name;      // 实际文件名（如 "xxx.onnx"、"xxx_best.onnx"）
                                    // ⚠️ list_models 同目录同扩展名按 _best > 无后缀 > _final
                                    // 取首个候选，故 path/file_size/file_name 均已体现该优先级
                                    //（同存 <name>.onnx 与 <name>_best.onnx 时 path 指向 _best）
    };

    // 构造函数，指定基础目录（默认为程序所在目录/res/models/）
    explicit ModelManager(const std::string& base_dir = "") {
        if (base_dir.empty()) {
            base_dir_ = get_default_base_dir();
        } else {
            base_dir_ = std::filesystem::path(base_dir);
        }
        std::error_code ec;
        std::filesystem::create_directories(base_dir_, ec);
    }

    // 获取默认基础目录：程序所在目录（file 模块提供）/res/models/
    static std::filesystem::path get_default_base_dir() {
        auto exe_path = file::get_executable_path();
        return exe_path.parent_path() / "res" / "models";
    }

    // 获取模型目录
    std::filesystem::path get_model_dir(const std::string& model_name) const {
        return base_dir_ / model_name;
    }

    // 获取模型文件路径
    std::filesystem::path get_model_path(const std::string& model_name,
                                         const std::string& format = "onnx") const {
        auto ext = (format == "onnx") ? ".onnx" :
                   (format == "json") ? ".json" : ".bin";
        return get_model_dir(model_name) / (model_name + ext);
    }

    // 解析模型目录内实际可用的模型文件路径（best > 无后缀 > final 优先级；
    // best 是验证集最优权重）。任一候选存在则返回路径，全部缺失返回 not_found。
    mylib::result<std::filesystem::path> resolve_model_file(
            const std::string& model_name,
            const std::string& format = "onnx") const {
        auto ext = (format == "onnx") ? ".onnx" :
                   (format == "json") ? ".json" : ".bin";
        auto dir = get_model_dir(model_name);
        for (const auto& suffix : {"_best", "", "_final"}) {
            auto p = dir / (model_name + suffix + ext);
            if (std::filesystem::exists(p)) {
                return mylib::result<std::filesystem::path>::success(p);
            }
        }
        return mylib::result<std::filesystem::path>::failure(
            mylib::error_code::not_found,
            "No model file found for '" + model_name + "' in: " + dir.string());
    }

    // 加载类别名（从模型目录下 class_name.txt，每行一个，按 class id 升序）。
    // 文件不存在时返回空表（调用方回退显示 cls<id> 数值形式）；
    // 文件存在但打不开时返回 io_error。
    mylib::result<std::vector<std::string>> load_class_names(
            const std::string& model_name) const {
        auto path = get_model_dir(model_name) / "class_name.txt";
        if (!std::filesystem::exists(path)) {
            return mylib::result<std::vector<std::string>>::success({});
        }

        std::ifstream file(path);
        if (!file.is_open()) {
            return mylib::result<std::vector<std::string>>::failure(
                mylib::error_code::io_error,
                "Failed to open class_name.txt: " + path.string());
        }

        std::vector<std::string> names;
        std::string line;
        while (std::getline(file, line)) {
            // 去除行尾 \r（Windows 换行）；保留其他空白（类别名可能含空格）
            if (!line.empty() && line.back() == '\r') line.pop_back();
            names.push_back(line);
        }
        return mylib::result<std::vector<std::string>>::success(std::move(names));
    }

    // 获取验证图片目录
    std::filesystem::path get_validation_dir(const std::string& model_name, int epoch) const {
        return get_model_dir(model_name) / "validation" / ("epoch_" + std::to_string(epoch));
    }

    // ── 保存方法 ──

    // 保存模型（ONNX格式）
    mylib::result<void> save_onnx(const std::string& model_name,
                                  const void* model_data, size_t data_size) {
        auto path = get_model_path(model_name, "onnx");
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to create directory: " + ec.message());
        }

        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to open file for writing: " + path.string());
        }
        file.write(static_cast<const char*>(model_data), static_cast<std::streamsize>(data_size));
        if (!file.good()) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to write ONNX data");
        }
        return mylib::result<void>::success();
    }

    // 保存模型（JSON格式，JSON + 伴生 .bin）
    mylib::result<void> save_json(const std::string& model_name,
                                  const std::string& json_data,
                                  const void* binary_data = nullptr,
                                  size_t binary_size = 0) {
        auto json_path = get_model_path(model_name, "json");
        auto bin_path = get_model_dir(model_name) / (model_name + ".bin");
        std::error_code ec;
        std::filesystem::create_directories(json_path.parent_path(), ec);
        if (ec) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to create directory: " + ec.message());
        }

        // 保存 JSON
        {
            std::ofstream file(json_path);
            if (!file.is_open()) {
                return mylib::result<void>::failure(
                    mylib::error_code::io_error,
                    "Failed to open JSON file for writing: " + json_path.string());
            }
            file << json_data;
            if (!file.good()) {
                return mylib::result<void>::failure(
                    mylib::error_code::io_error,
                    "Failed to write JSON data");
            }
        }

        // 保存伴生 .bin（如果有）
        if (binary_data && binary_size > 0) {
            std::ofstream bin_file(bin_path, std::ios::binary);
            if (!bin_file.is_open()) {
                return mylib::result<void>::failure(
                    mylib::error_code::io_error,
                    "Failed to open binary file for writing: " + bin_path.string());
            }
            bin_file.write(static_cast<const char*>(binary_data),
                           static_cast<std::streamsize>(binary_size));
            if (!bin_file.good()) {
                return mylib::result<void>::failure(
                    mylib::error_code::io_error,
                    "Failed to write binary data");
            }
        }

        return mylib::result<void>::success();
    }

    // ── 加载方法 ──

    // 加载模型（ONNX格式）
    mylib::result<std::vector<uint8_t>> load_onnx(const std::string& model_name) const {
        auto path = get_model_path(model_name, "onnx");
        return load_binary_file(path);
    }

    // 加载模型（JSON格式，返回 JSON 字符串）
    mylib::result<std::string> load_json(const std::string& model_name) const {
        auto path = get_model_path(model_name, "json");
        if (!std::filesystem::exists(path)) {
            return mylib::result<std::string>::failure(
                mylib::error_code::not_found,
                "JSON model file not found: " + path.string());
        }

        std::ifstream file(path);
        if (!file.is_open()) {
            return mylib::result<std::string>::failure(
                mylib::error_code::io_error,
                "Failed to open JSON file: " + path.string());
        }

        std::stringstream buffer;
        buffer << file.rdbuf();
        return mylib::result<std::string>::success(buffer.str());
    }

    // 加载伴生 .bin
    mylib::result<std::vector<uint8_t>> load_binary(const std::string& model_name) const {
        auto path = get_model_dir(model_name) / (model_name + ".bin");
        return load_binary_file(path);
    }

    // ── 查询方法 ──

    // 列出所有模型
    std::vector<ModelInfo> list_models() const {
        std::vector<ModelInfo> models;

        if (!std::filesystem::exists(base_dir_)) {
            return models;
        }

        for (const auto& entry : std::filesystem::directory_iterator(base_dir_)) {
            if (!entry.is_directory()) continue;

            std::string model_name = entry.path().filename().string();
            auto model_dir = entry.path();

            // 检查各种格式（兼容 <name>.<ext> 与训练产出 <name>_best.<ext> /
            // <name>_final.<ext>；同一扩展名多个候选时按 best > 无后缀 > final 取一）
            for (const auto& [format, ext] : std::vector<std::pair<std::string, std::string>>{
                {"onnx", ".onnx"}, {"json", ".json"}, {"binary", ".bin"}}) {
                std::filesystem::path model_file;
                for (const auto& suffix : {"_best", "", "_final"}) {
                    auto cand = model_dir / (model_name + suffix + ext);
                    if (std::filesystem::exists(cand)) {
                        model_file = std::move(cand);
                        break;
                    }
                }
                if (model_file.empty()) continue;

                {
                    ModelInfo info;
                    info.name = model_name;
                    info.path = model_file.string();
                    info.format = format;
                    info.file_name = model_file.filename().string();
                    info.file_size = std::filesystem::file_size(model_file);

                    // 获取修改时间
                    auto mod_time = std::filesystem::last_write_time(model_file);
                    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                        mod_time - std::filesystem::file_time_type::clock::now() +
                        std::chrono::system_clock::now());
                    auto t = std::chrono::system_clock::to_time_t(sctp);
                    std::stringstream ss;
                    ss << std::put_time(std::localtime(&t), "%Y-%m-%d %H:%M:%S");
                    info.modified_time = ss.str();

                    models.push_back(info);
                }
            }
        }

        // 按修改时间降序排序（最新修改的在前）
        std::sort(models.begin(), models.end(),
            [](const ModelInfo& a, const ModelInfo& b) {
                return a.modified_time > b.modified_time;
            });

        return models;
    }

    // 检查模型是否存在
    bool exists(const std::string& model_name) const {
        return std::filesystem::exists(get_model_dir(model_name));
    }

    // 删除模型（删除整个模型目录）
    mylib::result<void> remove(const std::string& model_name) {
        auto dir = get_model_dir(model_name);
        if (!std::filesystem::exists(dir)) {
            return mylib::result<void>::failure(
                mylib::error_code::not_found,
                "Model directory not found: " + dir.string());
        }

        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        if (ec) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to remove model directory: " + ec.message());
        }
        return mylib::result<void>::success();
    }

    // 创建验证图片目录
    mylib::result<void> create_validation_dir(const std::string& model_name, int epoch) {
        auto dir = get_validation_dir(model_name, epoch);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            return mylib::result<void>::failure(
                mylib::error_code::io_error,
                "Failed to create validation directory: " + ec.message());
        }
        return mylib::result<void>::success();
    }

    // 获取基础目录路径
    const std::filesystem::path& base_dir() const { return base_dir_; }

private:
    std::filesystem::path base_dir_;

    // 通用二进制文件加载
    mylib::result<std::vector<uint8_t>> load_binary_file(
            const std::filesystem::path& path) const {
        if (!std::filesystem::exists(path)) {
            return mylib::result<std::vector<uint8_t>>::failure(
                mylib::error_code::not_found,
                "File not found: " + path.string());
        }

        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            return mylib::result<std::vector<uint8_t>>::failure(
                mylib::error_code::io_error,
                "Failed to open file: " + path.string());
        }

        auto size = file.tellg();
        file.seekg(0, std::ios::beg);

        std::vector<uint8_t> buffer(static_cast<size_t>(size));
        file.read(reinterpret_cast<char*>(buffer.data()), size);
        if (!file.good()) {
            return mylib::result<std::vector<uint8_t>>::failure(
                mylib::error_code::io_error,
                "Failed to read file data");
        }
        return mylib::result<std::vector<uint8_t>>::success(std::move(buffer));
    }
};

} // namespace AI::neural_network
