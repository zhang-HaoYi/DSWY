// model_cmd.h - ai_cli 模型管理子命令
// 支持模型列表、信息查看、导出、格式转换、删除等操作
//
// 用法:
//   ai_cli model list
//   ai_cli model list --type native
//   ai_cli model info <模型名称>
//   ai_cli model export <模型名称> --format onnx
//   ai_cli model convert <输入> <输出>
//   ai_cli model rm <模型名称>
//
// 路径规范化（阻断点 10 修复）:
//   model list 扫描 res/models/ 目录下的所有模型
//   model info/info/rm 使用模型名称而非路径

#pragma once

#include "../cli_utils.h"
#include "../model_path_manager.h"
#include "AI/network/api/model_io.h"
#include "AI/network/api/network.h"

#include <iostream>
#include <vector>
#include <string>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <map>

namespace ai_cli {

// 模型管理子命令
enum class model_subcmd {
    LIST,       // 列出模型
    INFO,       // 模型信息
    EXPORT,     // 导出模型
    CONVERT,    // 格式转换
    RM,         // 删除模型
    HELP        // 帮助
};

// model 子命令参数
struct model_args {
    model_subcmd subcmd = model_subcmd::LIST;

    // list 参数
    std::string list_type = "all";       // all, native, compatible
    std::string model_dir;               // 模型目录

    // info/rm 参数
    std::string model_path;              // 模型路径

    // export 参数
    std::string export_input;            // 输入模型路径
    std::string export_output;           // 输出路径
    std::string export_format_str = "native"; // 导出格式
    AI::network::api::export_format export_fmt = AI::network::api::export_format::BINARY;

    // convert 参数
    std::string convert_src;             // 源路径
    std::string convert_dst;             // 目标路径
    std::string convert_type_str = "native"; // 转换类型

    bool verbose = false;
};

// 解析 model 参数
inline model_args parse_model_args(const std::vector<std::string>& args_vec) {
    model_args ma;

    if (args_vec.empty()) {
        ma.subcmd = model_subcmd::LIST;
        return ma;
    }

    // 提取子命令
    std::string subcmd_str = args_vec[0];

    if (subcmd_str == "list") ma.subcmd = model_subcmd::LIST;
    else if (subcmd_str == "info") ma.subcmd = model_subcmd::INFO;
    else if (subcmd_str == "export") ma.subcmd = model_subcmd::EXPORT;
    else if (subcmd_str == "convert") ma.subcmd = model_subcmd::CONVERT;
    else if (subcmd_str == "rm" || subcmd_str == "del" || subcmd_str == "delete")
        ma.subcmd = model_subcmd::RM;
    else {
        ma.subcmd = model_subcmd::HELP;
        return ma;
    }

    // 收集剩余参数
    auto remaining = (args_vec.size() > 1)
        ? std::vector<std::string>(args_vec.begin() + 1, args_vec.end())
        : std::vector<std::string>();

    argparse::ArgumentParser parser("ai_cli model " + subcmd_str);

    switch (ma.subcmd) {
        case model_subcmd::LIST:
            parser.add_argument("--type", "-t").set_type<std::string>().set_default(std::string("all"))
                .set_help("模型类型: all, native, compatible");
            parser.add_argument("--dir", "-d").set_type<std::string>().set_default(std::string(""))
                .set_help("模型目录");
            try {
                auto parsed = parser.parse_args(remaining);
                ma.list_type = parsed.get<std::string>("type");
                ma.model_dir = parsed.get<std::string>("dir");
            } catch (...) {}
            break;

        case model_subcmd::INFO:
        case model_subcmd::RM:
            if (!remaining.empty()) {
                ma.model_path = remaining[0];
            }
            break;

        case model_subcmd::EXPORT:
        {
            // 先手动提取位置参数 <path>，避免与 --format/--output 混用
            std::vector<std::string> export_args;
            bool path_found = false;
            for (const auto& arg : remaining) {
                if (!path_found && arg.find("--") != 0) {
                    ma.export_input = arg;
                    path_found = true;
                } else {
                    export_args.push_back(arg);
                }
            }

            parser.add_argument("--format", "-f").set_type<std::string>().set_default(std::string("native"))
                .set_help("导出格式: native, onnx, json");
            parser.add_argument("--output", "-o").set_type<std::string>().set_default(std::string(""))
                .set_help("输出路径");
            try {
                auto parsed = parser.parse_args(export_args);
                ma.export_format_str = parsed.get<std::string>("format");
                ma.export_output = parsed.get<std::string>("output");
            } catch (const std::exception& e) {
                print_warn(std::string("export 参数解析警告: ") + e.what());
                // 不阻断流程，使用默认值
            }
            break;
        }

        case model_subcmd::CONVERT:
            if (remaining.size() >= 2) {
                ma.convert_src = remaining[0];
                ma.convert_dst = remaining[1];
            }
            // 检查 --type 参数
            for (size_t i = 2; i < remaining.size(); ++i) {
                if (remaining[i] == "--type" && i + 1 < remaining.size()) {
                    ma.convert_type_str = remaining[i + 1];
                }
            }
            break;

        default:
            break;
    }

    // 解析导出格式
    if (ma.export_format_str == "json") ma.export_fmt = AI::network::api::export_format::JSON;
    else if (ma.export_format_str == "onnx") ma.export_fmt = AI::network::api::export_format::ONNX;
    else if (ma.export_format_str == "binary" || ma.export_format_str == "bin")
        ma.export_fmt = AI::network::api::export_format::BINARY;
    else ma.export_fmt = AI::network::api::export_format::BINARY;

    return ma;
}

// 打印 model 帮助
inline void print_model_help() {
    ::print(MES::_inf, "用法: ai_cli model <sub-command> [options]");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "模型管理子命令:");
    ::print(MES::_inf, "  list                     列出所有模型（扫描 res/models/）");
    ::print(MES::_inf, "  list --type native       列出原生模型");
    ::print(MES::_inf, "  list --type compatible   列出兼容模型");
    ::print(MES::_inf, "  info <模型名称>          查看模型信息");
    ::print(MES::_inf, "  export <模型名称> --format <fmt>  导出模型");
    ::print(MES::_inf, "  convert <src> <dst>      格式转换");
    ::print(MES::_inf, "  rm <模型名称>            删除模型");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "导出格式: native, onnx, json");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "示例:");
    ::print(MES::_inf, "  ai_cli model list");
    ::print(MES::_inf, "  ai_cli model info fruits_detector");
    ::print(MES::_inf, "  ai_cli model rm old_model");
}

// 获取默认模型目录
inline std::string get_default_model_dir() {
    // 从当前可执行文件路径推导
    // 默认使用 res/models/ 目录
    std::vector<std::string> candidates = {
        "./res/models/",
        "../res/models/",
        "./models/"
    };

    for (const auto& dir : candidates) {
        if (std::filesystem::exists(dir)) {
            return dir;
        }
    }

    // 创建默认目录
    std::filesystem::create_directories("./res/models/");
    return "./res/models/";
}

// 模型列表（使用路径管理器）
inline int run_model_list(const model_args& args) {
    print_title("模型列表");
    
    // 使用路径管理器
    model_path_manager path_mgr;
    
    std::filesystem::path model_dir = path_mgr.get_base_dir();
    print_info("模型目录: " + model_dir.string());
    
    if (!std::filesystem::exists(model_dir)) {
        print_warn("模型目录不存在");
        print_info("提示: 使用 'ai_cli train --save <模型名称>' 训练并保存模型");
        return 0;
    }
    
    // 获取所有模型
    std::vector<std::string> models = path_mgr.list_models();
    
    if (models.empty()) {
        print_info("未找到模型");
        print_info("提示: 使用 'ai_cli train --save <模型名称>' 训练并保存模型");
        return 0;
    }
    
    // 按类型过滤
    std::vector<std::string> filtered_models;
    for (const auto& model_name : models) {
        // 获取模型文件
        auto files = path_mgr.get_model_files(model_name);
        
        bool is_native = false;
        bool is_compatible = false;
        
        for (const auto& file : files) {
            std::string ext = file.extension().string();
            if (ext == ".json" || ext == ".bin" || ext == ".dat") {
                is_native = true;
            }
            if (ext == ".onnx" || ext == ".pt") {
                is_compatible = true;
            }
        }
        
        if (args.list_type == "all" ||
            (args.list_type == "native" && is_native) ||
            (args.list_type == "compatible" && is_compatible)) {
            filtered_models.push_back(model_name);
        }
    }
    
    print_info(std::string("找到 ") + std::to_string(filtered_models.size()) + " 个模型:\n");
    
    for (size_t i = 0; i < filtered_models.size(); ++i) {
        const auto& model_name = filtered_models[i];
        auto files = path_mgr.get_model_files(model_name);
        
        // 尝试加载模型信息
        model_path_manager::model_info info;
        bool has_info = path_mgr.load_model_info(model_name, info);
        
        std::ostringstream ss;
        ss << "  [" << (i + 1) << "] " << model_name;
        
        if (has_info && !info.model_type.empty()) {
            ss << " (" << info.model_type << ")";
        }
        
        ss << "\n      文件数: " << files.size();
        
        // 计算总大小
        uintmax_t total_size = 0;
        for (const auto& file : files) {
            if (std::filesystem::exists(file)) {
                total_size += std::filesystem::file_size(file);
            }
        }
        ss << " | 大小: " << format_memory(total_size);
        
        // 显示文件列表
        ss << "\n      文件: ";
        for (size_t j = 0; j < files.size() && j < 5; ++j) {
            ss << files[j].filename().string();
            if (j + 1 < files.size() && j + 1 < 5) ss << ", ";
        }
        if (files.size() > 5) {
            ss << " ... (共 " << files.size() << " 个)";
        }
        
        ::print(MES::_inf, ss.str());
    }
    
    return 0;
}

// 模型信息（支持模型名称或路径）
inline int run_model_info(const model_args& args) {
    print_title("模型信息");
    
    if (args.model_path.empty()) {
        print_error("需要指定模型名称或路径");
        return 1;
    }
    
    // 使用路径管理器
    model_path_manager path_mgr;
    
    std::filesystem::path model_path;
    std::string model_name = args.model_path;
    
    // 判断是模型名称还是路径
    if (args.model_path.find('/') != std::string::npos || 
        args.model_path.find('\\') != std::string::npos) {
        // 是路径
        model_path = args.model_path;
    } else {
        // 是模型名称
        model_path = path_mgr.get_model_dir(args.model_path);
    }
    
    if (!std::filesystem::exists(model_path)) {
        print_error("模型不存在: " + model_path.string());
        return 1;
    }
    
    // 如果是目录，查找主模型文件
    if (std::filesystem::is_directory(model_path)) {
        // 尝试加载模型信息
        model_path_manager::model_info info;
        if (path_mgr.load_model_info(model_name, info)) {
            ::print(MES::_inf, std::string("  模型名称: ") + info.name);
            ::print(MES::_inf, std::string("  模型类型: ") + info.model_type);
            ::print(MES::_inf, std::string("  版本: ") + info.version);
            ::print(MES::_inf, std::string("  描述: ") + info.description);
            ::print(MES::_inf, std::string("  总参数数: ") + std::to_string(info.total_params));
            ::print(MES::_inf, std::string("  类别数: ") + std::to_string(info.num_classes));
            ::print(MES::_inf, "");
            ::print(MES::_inf, "训练配置:");
            ::print(MES::_inf, std::string("  训练轮数: ") + std::to_string(info.epochs));
            ::print(MES::_inf, std::string("  学习率: ") + std::to_string(info.learning_rate));
            ::print(MES::_inf, std::string("  样本数: ") + std::to_string(info.num_samples));
            ::print(MES::_inf, std::string("  使用真实数据: ") + (info.use_real_data ? "是" : "否"));
            ::print(MES::_inf, "");
        }
        
        // 列出所有文件
        auto files = path_mgr.get_model_files(model_name);
        ::print(MES::_inf, std::string("模型文件 (") + std::to_string(files.size()) + " 个):");
        
        for (const auto& file : files) {
            auto size = std::filesystem::file_size(file);
            ::print(MES::_inf, std::string("  - ") + file.filename().string() + 
                   " (" + format_memory(size) + ")");
        }
    } else {
        // 是文件，显示文件信息
        auto size = std::filesystem::file_size(model_path);
        auto ftime = std::filesystem::last_write_time(model_path);
        auto ftime_sys = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
        auto time_t = std::chrono::system_clock::to_time_t(ftime_sys);
        std::string ext = model_path.extension().string();
        
        ::print(MES::_inf, std::string("  文件名: ") + model_path.filename().string());
        ::print(MES::_inf, std::string("  路径: ") + std::filesystem::absolute(model_path).string());
        ::print(MES::_inf, std::string("  大小: ") + format_memory(size));
        ::print(MES::_inf, std::string("  格式: ") + ext);
        ::print(MES::_inf, std::string("  修改时间: ") + std::ctime(&time_t));
        
        // 尝试加载原生模型获取详细信息
        if (ext == ".json" || ext == ".bin") {
            try {
                AI::network::network model;
                if (auto r = model.load(model_path.string()); r.ok()) {
                    ::print(MES::_inf, std::string("  参数数量: ") + std::to_string(model.get_parameter_count()));
                }
            } catch (...) {
                // 不是原生模型格式，跳过
            }
        }
    }
    
    return 0;
}

// 模型导出
inline int run_model_export(const model_args& args) {
    print_title("模型导出");

    if (args.export_input.empty()) {
        print_error("需要指定输入模型路径");
        return 1;
    }

    if (!std::filesystem::exists(args.export_input)) {
        print_error("输入文件不存在: " + args.export_input);
        return 1;
    }

    // 确定输出路径
    std::string output_path = args.export_output;
    if (output_path.empty()) {
        // 自动生成输出路径
        auto input_path = std::filesystem::path(args.export_input);
        std::string ext = AI::network::api::model_exporter::get_extension(args.export_fmt);
        output_path = input_path.stem().string() + "_exported" + ext;
    }

    print_info("输入: " + args.export_input);
    print_info("输出: " + output_path);
    print_info("格式: " + args.export_format_str);

    // 加载模型
    try {
        AI::network::network model;
        if (auto r = model.load(args.export_input); !r.ok()) {
            print_error("模型加载失败: " + r.error_string());
            return 1;
        }

        // 导出（JSON/Binary 均由 network::save 处理，其它格式提示未完整实现）
        if (args.export_fmt != AI::network::api::export_format::JSON &&
            args.export_fmt != AI::network::api::export_format::BINARY) {
            print_warn("格式 '" + args.export_format_str + "' 导出暂未完整实现");
        }

        auto save_result = model.save(output_path);
        if (save_result.ok()) {
            print_info("模型导出成功 ✓");
        } else {
            print_error("模型导出失败: " + save_result.error_string());
            return 1;
        }

    } catch (const std::exception& e) {
        print_error(std::string("导出失败: ") + e.what());
        return 1;
    }

    return 0;
}

// 格式转换
inline int run_model_convert(const model_args& args) {
    print_title("模型格式转换");

    if (args.convert_src.empty() || args.convert_dst.empty()) {
        print_error("需要指定源路径和目标路径");
        ::print(MES::_inf, "  用法: ai_cli model convert <src> <dst> [--type native|onnx]");
        return 1;
    }

    if (!std::filesystem::exists(args.convert_src)) {
        print_error("源文件不存在: " + args.convert_src);
        return 1;
    }

    print_info("源文件: " + args.convert_src);
    print_info("目标文件: " + args.convert_dst);

    // 检测源格式和目标格式
    auto src_ext = std::filesystem::path(args.convert_src).extension().string();
    auto dst_ext = std::filesystem::path(args.convert_dst).extension().string();

    AI::network::api::export_format src_fmt = AI::network::api::export_format::JSON;
    AI::network::api::export_format dst_fmt = AI::network::api::export_format::BINARY;

    if (src_ext == ".bin" || src_ext == ".dat") src_fmt = AI::network::api::export_format::BINARY;
    if (src_ext == ".onnx") src_fmt = AI::network::api::export_format::ONNX;
    if (dst_ext == ".json") dst_fmt = AI::network::api::export_format::JSON;
    if (dst_ext == ".onnx") dst_fmt = AI::network::api::export_format::ONNX;
    if (dst_ext == ".bin") dst_fmt = AI::network::api::export_format::BINARY;

    // 尝试使用 model_exporter 转换
    auto convert_result = AI::network::api::model_exporter::convert(
        args.convert_src, args.convert_dst, dst_fmt);

    if (convert_result.ok()) {
        print_info("格式转换成功 ✓");
        auto size = std::filesystem::file_size(args.convert_dst);
        ::print(MES::_inf, std::string("  输出大小: ") + format_memory(size));
    } else {
        // 回退：通过加载-保存方式转换
        print_warn("直接转换失败，尝试加载-保存方式...");
        try {
            AI::network::network model;
            if (auto r = model.load(args.convert_src); r.ok()) {
                if (auto sr = model.save(args.convert_dst); sr.ok()) {
                    print_info("格式转换成功 ✓");
                    convert_result = AI::network::result<void>::success();
                } else {
                    print_error("模型保存失败: " + sr.error_string());
                }
            } else {
                print_error("模型加载失败: " + r.error_string());
            }
        } catch (const std::exception& e) {
            print_error(std::string("转换失败: ") + e.what());
        }
    }

    return convert_result.ok() ? 0 : 1;
}

// 删除模型（支持模型名称或路径）
inline int run_model_rm(const model_args& args) {
    print_title("删除模型");
    
    if (args.model_path.empty()) {
        print_error("需要指定模型名称或路径");
        return 1;
    }
    
    // 使用路径管理器
    model_path_manager path_mgr;
    
    std::filesystem::path target_path;
    bool is_model_name = false;
    
    // 判断是模型名称还是路径
    if (args.model_path.find('/') != std::string::npos || 
        args.model_path.find('\\') != std::string::npos) {
        // 是路径
        target_path = args.model_path;
    } else {
        // 是模型名称
        target_path = path_mgr.get_model_dir(args.model_path);
        is_model_name = true;
    }
    
    if (!std::filesystem::exists(target_path)) {
        print_error("模型不存在: " + target_path.string());
        return 1;
    }
    
    // 如果是目录（模型名称），删除整个模型目录
    if (std::filesystem::is_directory(target_path) && is_model_name) {
        auto files = path_mgr.get_model_files(args.model_path);
        uintmax_t total_size = 0;
        for (const auto& file : files) {
            total_size += std::filesystem::file_size(file);
        }
        
        print_warn("即将删除模型: " + args.model_path);
        print_warn(std::string("  文件数: ") + std::to_string(files.size()));
        print_warn(std::string("  总大小: ") + format_memory(total_size));
        
        try {
            // 删除整个目录
            std::uintmax_t removed_count = std::filesystem::remove_all(target_path);
            print_info("模型已删除 ✓");
            print_info(std::string("  删除了 ") + std::to_string(removed_count) + " 个文件/目录");
        } catch (const std::exception& e) {
            print_error(std::string("删除失败: ") + e.what());
            return 1;
        }
    } else {
        // 是文件，删除单个文件
        auto size = std::filesystem::file_size(target_path);
        std::string filename = target_path.filename().string();
        
        print_warn("即将删除模型文件: " + filename + " (" + format_memory(size) + ")");
        
        try {
            if (std::filesystem::remove(target_path)) {
                print_info("模型文件已删除 ✓");
            } else {
                print_error("删除失败");
                return 1;
            }
        } catch (const std::exception& e) {
            print_error(std::string("删除失败: ") + e.what());
            return 1;
        }
    }
    
    return 0;
}

// model 子命令入口
inline int run_model(const model_args& args) {
    switch (args.subcmd) {
        case model_subcmd::LIST:
            return run_model_list(args);
        case model_subcmd::INFO:
            return run_model_info(args);
        case model_subcmd::EXPORT:
            return run_model_export(args);
        case model_subcmd::CONVERT:
            return run_model_convert(args);
        case model_subcmd::RM:
            return run_model_rm(args);
        case model_subcmd::HELP:
        default:
            print_model_help();
            return 0;
    }
}

} // namespace ai_cli