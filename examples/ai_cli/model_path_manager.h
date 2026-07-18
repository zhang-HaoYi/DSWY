// model_path_manager.h - 模型路径管理器
// 提供模型路径规范化、验证和管理功能
//
// 功能：
// - 验证模型名称合法性
// - 规范化模型保存路径
// - 自动创建模型目录
// - 管理模型元数据

#pragma once

#include "cli_utils.h"
#include "file/path.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <regex>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <sstream>

namespace ai_cli {

// 模型路径管理器
class model_path_manager {
public:
    // 路径验证结果
    enum class validation_result {
        VALID,                  // 有效
        EMPTY_NAME,             // 名称为空
        TOO_LONG,               // 名称过长
        INVALID_CHARACTERS,     // 包含非法字符
        PATH_SEPARATOR,         // 包含路径分隔符
        PATH_TRAVERSAL,         // 包含路径遍历符（..）
        RESERVED_NAME           // 保留名称
    };

    // 模型信息
    struct model_info {
        std::string name;               // 模型名称
        std::string version;            // 版本号
        std::string created_time;       // 创建时间
        std::string description;        // 描述
        std::string model_type;         // 模型类型
        uint64_t total_params = 0;      // 总参数数
        int num_classes = 0;            // 类别数
        int epochs = 0;                 // 训练轮数
        float learning_rate = 0.0f;     // 学习率
        int num_samples = 0;            // 样本数
        bool use_real_data = false;     // 是否使用真实数据
        std::vector<std::string> files; // 模型文件列表
        
        // 自定义字段
        std::map<std::string, std::string> custom_fields;
    };

private:
    std::filesystem::path base_dir_;    // 基础目录（res/models/）
    
public:
    // 构造函数
    explicit model_path_manager(const std::string& base_dir = "") {
        if (base_dir.empty()) {
            // 自动推导基础目录
            base_dir_ = get_models_base_dir();
        } else {
            base_dir_ = std::filesystem::path(base_dir);
        }
        
        // 确保基础目录存在
        ensure_base_dir_exists();
    }
    
    // 获取模型基础目录
    // 使用 file 模块的 get_executable_path() 获取可执行文件路径
    // 避免重复实现平台相关代码
    static std::filesystem::path get_models_base_dir() {
        // 使用 file 模块获取可执行文件所在目录
        auto exe_path = file::get_executable_path();
        auto exe_dir = exe_path.parent_path();
        
        // 尝试多个候选位置（基于程序所在目录）
        std::vector<std::filesystem::path> candidates = {
            exe_dir / "res" / "models",          // 程序所在目录/res/models
            exe_dir / ".." / "res" / "models",   // 程序所在目录/../res/models（适用于build目录）
            exe_dir / "models"                    // 程序所在目录/models
        };
        
        for (const auto& dir : candidates) {
            if (std::filesystem::exists(dir)) {
                return std::filesystem::canonical(dir);
            }
        }
        
        // 默认使用程序所在目录下的 res/models/
        return exe_dir / "res" / "models";
    }
    
    // 确保基础目录存在
    void ensure_base_dir_exists() {
        std::error_code ec;
        std::filesystem::create_directories(base_dir_, ec);
    }
    
    // 验证模型名称
    validation_result validate_model_name(const std::string& name) const {
        // 检查空名称
        if (name.empty()) {
            return validation_result::EMPTY_NAME;
        }
        
        // 检查长度（1-100 字符）
        if (name.length() > 100) {
            return validation_result::TOO_LONG;
        }
        
        // 检查路径分隔符
        if (name.find('/') != std::string::npos || 
            name.find('\\') != std::string::npos) {
            return validation_result::PATH_SEPARATOR;
        }
        
        // 检查路径遍历符
        if (name.find("..") != std::string::npos) {
            return validation_result::PATH_TRAVERSAL;
        }
        
        // 检查保留名称
        std::vector<std::string> reserved = {
            "con", "prn", "aux", "nul",
            "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
            "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
        };
        std::string lower_name = name;
        std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(), ::tolower);
        for (const auto& r : reserved) {
            if (lower_name == r) {
                return validation_result::RESERVED_NAME;
            }
        }
        
        // 检查非法字符（只允许字母、数字、下划线、连字符）
        std::regex valid_pattern("^[a-zA-Z0-9_-]+$");
        if (!std::regex_match(name, valid_pattern)) {
            return validation_result::INVALID_CHARACTERS;
        }
        
        return validation_result::VALID;
    }
    
    // 验证结果转字符串
    static std::string validation_to_string(validation_result result) {
        switch (result) {
            case validation_result::VALID:
                return "有效";
            case validation_result::EMPTY_NAME:
                return "模型名称为空";
            case validation_result::TOO_LONG:
                return "模型名称过长（最大 100 字符）";
            case validation_result::INVALID_CHARACTERS:
                return "模型名称包含非法字符（只允许字母、数字、下划线、连字符）";
            case validation_result::PATH_SEPARATOR:
                return "模型名称包含路径分隔符（/ 或 \\）";
            case validation_result::PATH_TRAVERSAL:
                return "模型名称包含路径遍历符（..）";
            case validation_result::RESERVED_NAME:
                return "模型名称是系统保留名称";
            default:
                return "未知错误";
        }
    }
    
    // 获取模型目录路径
    std::filesystem::path get_model_dir(const std::string& model_name) const {
        return base_dir_ / model_name;
    }
    
    // 获取模型文件路径
    std::filesystem::path get_model_file_path(
        const std::string& model_name,
        const std::string& extension = ".bin") const {
        return base_dir_ / model_name / (model_name + extension);
    }
    
    // 创建模型目录
    bool create_model_dir(const std::string& model_name) const {
        validation_result validation = validate_model_name(model_name);
        if (validation != validation_result::VALID) {
            print_error("模型名称验证失败: " + validation_to_string(validation));
            return false;
        }
        
        std::filesystem::path model_dir = get_model_dir(model_name);
        std::error_code ec;
        
        if (std::filesystem::create_directories(model_dir, ec)) {
            return true;
        }
        
        if (ec) {
            print_error("创建模型目录失败: " + ec.message());
            return false;
        }
        
        // 目录已存在
        return true;
    }
    
    // 保存模型元数据
    bool save_model_info(const std::string& model_name, const model_info& info) const {
        std::filesystem::path info_path = get_model_dir(model_name) / "model_info.json";
        
        std::ofstream file(info_path);
        if (!file.is_open()) {
            print_error("无法创建模型信息文件: " + info_path.string());
            return false;
        }
        
        // 获取当前时间
        auto now = std::chrono::system_clock::now();
        auto now_time_t = std::chrono::system_clock::to_time_t(now);
        std::stringstream time_ss;
        time_ss << std::put_time(std::localtime(&now_time_t), "%Y-%m-%d %H:%M:%S");
        
        file << "{\n";
        file << "  \"name\": \"" << info.name << "\",\n";
        file << "  \"version\": \"" << info.version << "\",\n";
        file << "  \"created_time\": \"" << time_ss.str() << "\",\n";
        file << "  \"description\": \"" << info.description << "\",\n";
        file << "  \"model_type\": \"" << info.model_type << "\",\n";
        file << "  \"total_params\": " << info.total_params << ",\n";
        file << "  \"num_classes\": " << info.num_classes << ",\n";
        file << "  \"training_config\": {\n";
        file << "    \"epochs\": " << info.epochs << ",\n";
        file << "    \"learning_rate\": " << info.learning_rate << ",\n";
        file << "    \"num_samples\": " << info.num_samples << ",\n";
        file << "    \"use_real_data\": " << (info.use_real_data ? "true" : "false") << "\n";
        file << "  },\n";
        file << "  \"files\": [\n";
        for (size_t i = 0; i < info.files.size(); ++i) {
            file << "    \"" << info.files[i] << "\"";
            if (i + 1 < info.files.size()) file << ",";
            file << "\n";
        }
        file << "  ]";
        
        // 自定义字段
        if (!info.custom_fields.empty()) {
            file << ",\n  \"custom_fields\": {\n";
            size_t idx = 0;
            for (const auto& [key, value] : info.custom_fields) {
                file << "    \"" << key << "\": \"" << value << "\"";
                if (idx + 1 < info.custom_fields.size()) file << ",";
                file << "\n";
                ++idx;
            }
            file << "  }\n";
        } else {
            file << "\n";
        }
        
        file << "}\n";
        
        file.close();
        return true;
    }
    
    // 加载模型元数据
    bool load_model_info(const std::string& model_name, model_info& info) const {
        std::filesystem::path info_path = get_model_dir(model_name) / "model_info.json";
        
        if (!std::filesystem::exists(info_path)) {
            return false;
        }
        
        std::ifstream file(info_path);
        if (!file.is_open()) {
            return false;
        }
        
        // 简单解析 JSON（不使用 nlohmann::json 以避免依赖）
        std::string line;
        while (std::getline(file, line)) {
            // 提取 name
            if (line.find("\"name\":") != std::string::npos) {
                size_t start = line.find("\"", line.find(":") + 1) + 1;
                size_t end = line.find("\"", start);
                if (start != std::string::npos && end != std::string::npos) {
                    info.name = line.substr(start, end - start);
                }
            }
            // 提取 model_type
            else if (line.find("\"model_type\":") != std::string::npos) {
                size_t start = line.find("\"", line.find(":") + 1) + 1;
                size_t end = line.find("\"", start);
                if (start != std::string::npos && end != std::string::npos) {
                    info.model_type = line.substr(start, end - start);
                }
            }
        }
        
        file.close();
        return true;
    }
    
    // 列出所有模型
    std::vector<std::string> list_models() const {
        std::vector<std::string> models;
        
        if (!std::filesystem::exists(base_dir_)) {
            return models;
        }
        
        for (const auto& entry : std::filesystem::directory_iterator(base_dir_)) {
            if (entry.is_directory()) {
                // 检查是否是有效的模型目录（包含模型文件）
                std::string model_name = entry.path().filename().string();
                bool has_model_file = false;
                
                for (const auto& file : std::filesystem::directory_iterator(entry.path())) {
                    if (file.is_regular_file()) {
                        std::string ext = file.path().extension().string();
                        if (ext == ".bin" || ext == ".json" || ext == ".pt" || ext == ".onnx") {
                            has_model_file = true;
                            break;
                        }
                    }
                }
                
                if (has_model_file) {
                    models.push_back(model_name);
                }
            }
        }
        
        // 按名称排序
        std::sort(models.begin(), models.end());
        
        return models;
    }
    
    // 获取基础目录路径
    std::filesystem::path get_base_dir() const {
        return base_dir_;
    }
    
    // 检查模型是否存在
    bool model_exists(const std::string& model_name) const {
        std::filesystem::path model_dir = get_model_dir(model_name);
        return std::filesystem::exists(model_dir);
    }
    
    // 获取模型的所有文件
    std::vector<std::filesystem::path> get_model_files(const std::string& model_name) const {
        std::vector<std::filesystem::path> files;
        std::filesystem::path model_dir = get_model_dir(model_name);
        
        if (!std::filesystem::exists(model_dir)) {
            return files;
        }
        
        for (const auto& entry : std::filesystem::directory_iterator(model_dir)) {
            if (entry.is_regular_file()) {
                files.push_back(entry.path());
            }
        }
        
        return files;
    }
};

} // namespace ai_cli
