// model_json_parser.h - 模型 JSON 解析器（header-only）
//
// 功能：
// - 保存/加载 JSON 元数据 + 伴生 .bin 文件
// - 仅加载 JSON 元数据（不读取 .bin）
// - 使用 nlohmann::json 进行 JSON 解析与序列化
//
// 设计约束：
// - Header-only 实现（所有方法 inline 定义在类中）
// - 使用 std::filesystem 进行路径操作
// - 使用 ::dswy::result 进行错误处理
// - 伴生 .bin 文件名由 .json 路径自动推导（同名替换扩展名）

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cstdint>

#include <nlohmann/json.hpp>
#include "dswy/result.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::json {

/// 模型 JSON 解析器
///
/// 提供 JSON 元数据 + 伴生 .bin 文件的保存/加载能力。
/// 伴生 .bin 文件路径由 JSON 路径自动推导：将 .json 扩展名替换为 .bin。
///
/// 使用示例：
/// 示例：
/// #include <parser/json/model_json_parser.h>
///
/// nlohmann::json metadata = {{"name", "my_model"}, {"version", "1.0"}};
/// std::vector<float> weights = {1.0f, 2.0f, 3.0f};
///
/// // 保存
/// auto r = parser::json::ModelJsonParser::save(
///     "/path/to/model.json", metadata,
///     weights.data(), weights.size() * sizeof(float));
///
/// // 加载（JSON + .bin）
/// auto loaded = parser::json::ModelJsonParser::load("/path/to/model.json");
/// // loaded.value().first  -> nlohmann::json metadata
/// // loaded.value().second -> std::vector<uint8_t> binary data
///
/// // 仅加载 JSON 元数据
/// auto meta = parser::json::ModelJsonParser::load_metadata("/path/to/model.json");
/// 示例结束。
class DSWY_API ModelJsonParser {
public:
    /// 保存结果类型
    using save_result = ::dswy::result<void>;

    /// 加载结果类型：pair<JSON 元数据, 二进制数据>
    using load_result = ::dswy::result<std::pair<nlohmann::json, std::vector<uint8_t>>>;

    /// 仅加载元数据结果类型
    using metadata_result = ::dswy::result<nlohmann::json>;

    /// 保存 JSON 元数据 + 伴生 .bin 文件
    ///
    /// @param json_path  JSON 文件路径（如 "model/model_name.json"）
    /// @param metadata   要保存的 JSON 元数据
    /// @param binary_data 二进制数据指针（可选，为 nullptr 则不写 .bin）
    /// @param binary_size  二进制数据字节数
    /// @return 保存成功返回 void，失败返回错误信息
    ///
    /// 伴生 .bin 文件路径自动推导：将 json_path 的扩展名 .json 替换为 .bin。
    /// 如果 binary_data 为 nullptr 或 binary_size 为 0，则只保存 JSON 文件。
    static save_result save(
        const std::string& json_path,
        const nlohmann::json& metadata,
        const void* binary_data = nullptr,
        std::size_t binary_size = 0)
    {
        namespace fs = std::filesystem;
        fs::path path(json_path);

        // 创建目录
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
            return save_result::failure(
                ::dswy::error_code::io_error,
                "Failed to create directory: " + ec.message());
        }

        // 写入 JSON 文件
        {
            std::ofstream file(path);
            if (!file.is_open()) {
                return save_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to open JSON file for writing: " + path.string());
            }
            try {
                file << metadata.dump(4);
            } catch (const std::exception& e) {
                return save_result::failure(
                    ::dswy::error_code::serialization_error,
                    std::string("Failed to serialize JSON: ") + e.what());
            }
            if (!file.good()) {
                return save_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to write JSON data to: " + path.string());
            }
        }

        // 写入伴生 .bin 文件（如果有数据）
        if (binary_data && binary_size > 0) {
            auto bin_path = derive_bin_path(path);

            std::ofstream bin_file(bin_path, std::ios::binary);
            if (!bin_file.is_open()) {
                return save_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to open binary file for writing: " + bin_path.string());
            }
            bin_file.write(
                static_cast<const char*>(binary_data),
                static_cast<std::streamsize>(binary_size));
            if (!bin_file.good()) {
                return save_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to write binary data to: " + bin_path.string());
            }
        }

        return save_result::success();
    }

    /// 加载 JSON 元数据 + 伴生 .bin 文件
    ///
    /// @param json_path  JSON 文件路径
    /// @return pair<nlohmann::json, std::vector<uint8_t>>，JSON 元数据和二进制数据。
    ///         如果伴生 .bin 文件不存在，二进制数据为空 vector。
    ///         如果 JSON 文件不存在或解析失败，返回错误。
    static load_result load(const std::string& json_path) {
        namespace fs = std::filesystem;
        fs::path path(json_path);

        // 读取 JSON 文件
        nlohmann::json metadata;
        {
            if (!fs::exists(path)) {
                return load_result::failure(
                    ::dswy::error_code::not_found,
                    "JSON file not found: " + path.string());
            }

            std::ifstream file(path);
            if (!file.is_open()) {
                return load_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to open JSON file: " + path.string());
            }

            try {
                file >> metadata;
            } catch (const nlohmann::json::parse_error& e) {
                return load_result::failure(
                    ::dswy::error_code::parse_error,
                    std::string("JSON parse error: ") + e.what());
            } catch (const std::exception& e) {
                return load_result::failure(
                    ::dswy::error_code::parse_error,
                    std::string("Failed to read JSON: ") + e.what());
            }
        }

        // 读取伴生 .bin 文件（如果存在）
        std::vector<uint8_t> binary_data;
        auto bin_path = derive_bin_path(path);

        if (fs::exists(bin_path)) {
            std::ifstream bin_file(bin_path, std::ios::binary | std::ios::ate);
            if (!bin_file.is_open()) {
                return load_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to open binary file: " + bin_path.string());
            }

            auto size = bin_file.tellg();
            bin_file.seekg(0, std::ios::beg);

            binary_data.resize(static_cast<std::size_t>(size));
            bin_file.read(
                reinterpret_cast<char*>(binary_data.data()),
                size);
            if (!bin_file.good()) {
                return load_result::failure(
                    ::dswy::error_code::io_error,
                    "Failed to read binary data from: " + bin_path.string());
            }
        }

        return load_result::success(std::make_pair(std::move(metadata), std::move(binary_data)));
    }

    /// 仅加载 JSON 元数据（不读取伴生 .bin）
    ///
    /// @param json_path  JSON 文件路径
    /// @return 解析后的 nlohmann::json，失败返回错误
    static metadata_result load_metadata(const std::string& json_path) {
        namespace fs = std::filesystem;
        fs::path path(json_path);

        if (!fs::exists(path)) {
            return metadata_result::failure(
                ::dswy::error_code::not_found,
                "JSON file not found: " + path.string());
        }

        std::ifstream file(path);
        if (!file.is_open()) {
            return metadata_result::failure(
                ::dswy::error_code::io_error,
                "Failed to open JSON file: " + path.string());
        }

        nlohmann::json metadata;
        try {
            file >> metadata;
        } catch (const nlohmann::json::parse_error& e) {
            return metadata_result::failure(
                ::dswy::error_code::parse_error,
                std::string("JSON parse error: ") + e.what());
        } catch (const std::exception& e) {
            return metadata_result::failure(
                ::dswy::error_code::parse_error,
                std::string("Failed to read JSON: ") + e.what());
        }

        return metadata_result::success(std::move(metadata));
    }

    /// 根据 JSON 路径推导伴生 .bin 文件路径
    ///
    /// 将扩展名 .json 替换为 .bin，其余部分保持不变。
    /// @param json_path  JSON 文件路径
    /// @return 伴生 .bin 文件路径
    static std::filesystem::path derive_bin_path(const std::filesystem::path& json_path) {
        auto stem = json_path.stem().string();
        auto parent = json_path.parent_path();
        return parent / (stem + ".bin");
    }
};

} // namespace parser::json
