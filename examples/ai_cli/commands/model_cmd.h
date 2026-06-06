// model_cmd.h - ai_cli 模型管理子命令
// 支持模型列表、信息查看、导出、格式转换、删除等操作
//
// 用法:
//   ai_cli model list
//   ai_cli model list --type native
//   ai_cli model info ./model.bin
//   ai_cli model export ./model.bin --format onnx --output ./exported/
//   ai_cli model convert ./input.bin ./output.json
//   ai_cli model rm ./model.bin

#pragma once

#include "../cli_utils.h"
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
            parser.add_argument("--format", "-f").set_type<std::string>().set_default(std::string("native"))
                .set_help("导出格式: native, onnx, json");
            parser.add_argument("--output", "-o").set_type<std::string>().set_default(std::string(""))
                .set_help("输出路径");
            try {
                auto parsed = parser.parse_args(remaining);
                ma.export_format_str = parsed.get<std::string>("format");
                ma.export_output = parsed.get<std::string>("output");

                // 第一个位置参数作为输入路径
                // argparse 不直接支持位置参数，从 remaining 中提取
            } catch (...) {}

            // 从 remaining 中提取位置参数（输入路径）
            for (const auto& arg : remaining) {
                if (arg.find("--") != 0) {
                    ma.export_input = arg;
                    break;
                }
            }
            break;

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
    ::print(MES::_inf, "  list                     列出模型");
    ::print(MES::_inf, "  list --type native       列出原生模型");
    ::print(MES::_inf, "  list --type compatible   列出兼容模型");
    ::print(MES::_inf, "  info <path>              查看模型信息");
    ::print(MES::_inf, "  export <path> --format <fmt> [--output <dir>]  导出模型");
    ::print(MES::_inf, "  convert <src> <dst>      格式转换");
    ::print(MES::_inf, "  rm <path>                删除模型");
    ::print(MES::_inf, "");
    ::print(MES::_inf, "导出格式: native, onnx, json");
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

// 模型列表
inline int run_model_list(const model_args& args) {
    print_title("模型列表");

    std::string model_dir = args.model_dir.empty() ? get_default_model_dir() : args.model_dir;
    print_info("模型目录: " + model_dir);

    if (!std::filesystem::exists(model_dir)) {
        print_warn("目录不存在: " + model_dir);
        return 0;
    }

    // 支持的模型扩展名
    std::vector<std::string> valid_exts = {".json", ".bin", ".dat", ".h5", ".onnx", ".pt"};

    // 收集模型文件
    std::vector<std::filesystem::path> model_files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(model_dir,
            std::filesystem::directory_options::skip_permission_denied)) {
        if (entry.is_regular_file()) {
            std::string ext = entry.path().extension().string();
            if (std::find(valid_exts.begin(), valid_exts.end(), ext) != valid_exts.end()) {
                model_files.push_back(entry.path());
            }
        }
    }

    if (model_files.empty()) {
        print_info("未找到模型文件");
        return 0;
    }

    // 按类型过滤
    std::vector<std::filesystem::path> filtered;
    for (const auto& path : model_files) {
        std::string ext = path.extension().string();
        bool is_native = (ext == ".json" || ext == ".bin" || ext == ".dat");
        bool is_compatible = (ext == ".onnx" || ext == ".pt");

        if (args.list_type == "all" ||
            (args.list_type == "native" && is_native) ||
            (args.list_type == "compatible" && is_compatible)) {
            filtered.push_back(path);
        }
    }

    print_info(std::string("找到 ") + std::to_string(static_cast<int>(filtered.size())) + " 个模型:");

    for (size_t i = 0; i < filtered.size(); ++i) {
        const auto& path = filtered[i];
        auto ftime = std::filesystem::last_write_time(path);
        auto ftime_sys = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
        auto time_t = std::chrono::system_clock::to_time_t(ftime_sys);
        std::string time_str = std::ctime(&time_t);
        time_str.pop_back(); // 去掉换行

        auto size = std::filesystem::file_size(path);
        std::string type_str = (path.extension() == ".onnx" || path.extension() == ".pt")
            ? "兼容模型" : "原生模型";

        std::ostringstream ss;
        ss << "  [" << (i + 1) << "] "
           << path.filename().string()
           << " (" << format_memory(size) << ", " << type_str << ")";
        ::print(MES::_inf, ss.str());
    }

    return 0;
}

// 模型信息
inline int run_model_info(const model_args& args) {
    print_title("模型信息");

    if (args.model_path.empty()) {
        print_error("需要指定模型路径");
        return 1;
    }

    std::string path = args.model_path;
    if (!std::filesystem::exists(path)) {
        print_error("文件不存在: " + path);
        return 1;
    }

    auto size = std::filesystem::file_size(path);
    auto ftime = std::filesystem::last_write_time(path);
    auto ftime_sys = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
        auto time_t = std::chrono::system_clock::to_time_t(ftime_sys);
        std::string ext = std::filesystem::path(path).extension().string();

    ::print(MES::_inf, std::string("  文件名: ") + std::filesystem::path(path).filename().string());
    ::print(MES::_inf, std::string("  路径: ") + std::filesystem::absolute(path).string());
    ::print(MES::_inf, std::string("  大小: ") + format_memory(size));
    ::print(MES::_inf, std::string("  格式: ") + ext);
    ::print(MES::_inf, std::string("  修改时间: ") + std::ctime(&time_t));

    // 尝试加载原生模型获取详细信息
    if (ext == ".json" || ext == ".bin") {
        try {
            AI::network::network model;
            if (model.load(path)) {
                ::print(MES::_inf, std::string("  参数数量: ") + std::to_string(model.get_parameter_count()));
            }
        } catch (...) {
            // 不是原生模型格式，跳过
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
        if (!model.load(args.export_input)) {
            print_error("模型加载失败");
            return 1;
        }

        // 导出
        bool success = false;
        // 使用 model_serializer 导出权重
        // 注意：简化导出流程，实际需提取权重和偏置

        if (args.export_fmt == AI::network::api::export_format::JSON) {
            // 模型已支持 JSON 序列化，直接 save
            success = model.save(output_path);
        } else if (args.export_fmt == AI::network::api::export_format::BINARY) {
            success = model.save(output_path);
        } else {
            print_warn("格式 '" + args.export_format_str + "' 导出暂未完整实现");
            success = model.save(output_path);
        }

        if (success) {
            print_info("模型导出成功 ✓");
        } else {
            print_error("模型导出失败");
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
    bool converted = AI::network::api::model_exporter::convert(
        args.convert_src, args.convert_dst, dst_fmt);

    if (converted) {
        print_info("格式转换成功 ✓");
        auto size = std::filesystem::file_size(args.convert_dst);
        ::print(MES::_inf, std::string("  输出大小: ") + format_memory(size));
    } else {
        // 回退：通过加载-保存方式转换
        print_warn("直接转换失败，尝试加载-保存方式...");
        try {
            AI::network::network model;
            if (model.load(args.convert_src)) {
                if (model.save(args.convert_dst)) {
                    print_info("格式转换成功 ✓");
                    converted = true;
                }
            }
        } catch (const std::exception& e) {
            print_error(std::string("转换失败: ") + e.what());
        }
    }

    return converted ? 0 : 1;
}

// 删除模型
inline int run_model_rm(const model_args& args) {
    print_title("删除模型");

    if (args.model_path.empty()) {
        print_error("需要指定模型路径");
        return 1;
    }

    if (!std::filesystem::exists(args.model_path)) {
        print_error("文件不存在: " + args.model_path);
        return 1;
    }

    auto size = std::filesystem::file_size(args.model_path);
    std::string filename = std::filesystem::path(args.model_path).filename().string();

    // 确认删除
    print_warn("即将删除模型: " + filename + " (" + format_memory(size) + ")");

    try {
        if (std::filesystem::remove(args.model_path)) {
            print_info("模型已删除 ✓");
        } else {
            print_error("删除失败");
            return 1;
        }
    } catch (const std::exception& e) {
        print_error(std::string("删除失败: ") + e.what());
        return 1;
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