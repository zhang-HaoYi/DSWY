#pragma once

/// @file argument_parser.hpp
/// @brief 命令行参数解析器
///
/// 提供完整的命令行参数解析功能，支持位置参数、命名选项、类型转换、
/// 默认值、必选检查、布尔标志和帮助信息自动生成。
///
/// 用法示例:
/// @code
/// argparse::ArgumentParser parser("myprogram");
/// parser.set_description("程序描述");
/// parser.add_argument("filename").set_required(true).set_help("输入文件");
/// parser.add_argument("--count", "-c").set_type<int>().set_default(1).set_help("计数");
/// parser.add_argument("--verbose", "-v").set_boolean();
///
/// auto args = parser.parse_args(argc, argv);
/// std::string file = args.get<std::string>("filename");
/// int count = args.get<int>("count");
/// bool verbose = args.has("verbose");
/// @endcode

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <algorithm>
#include <iostream>
#include <iomanip>
#include <optional>
#include "../parser_error.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser {
namespace argparse {

// ============================================================================
// 异常类型
// ============================================================================

/// @brief 参数解析异常
class DSWY_API argument_error : public std::runtime_error {
public:
    explicit argument_error(const std::string& msg)
        : std::runtime_error(msg) {}
};

/// @brief 参数值转换异常
class DSWY_API conversion_error : public argument_error {
public:
    conversion_error(const std::string& name, const std::string& value, const std::string& type)
        : argument_error("参数 '" + name + "' 的值 '" + value + "' 无法转换为 " + type) {}
};

// ============================================================================
// 类型转换辅助
// ============================================================================

namespace detail {

/// @brief 类型转换模板
template<typename T>
struct type_converter {
    static T convert(const std::string& value) {
        T result;
        std::istringstream iss(value);
        if (!(iss >> result) || !iss.eof()) {
            throw std::invalid_argument("转换失败");
        }
        return result;
    }
};

/// @brief bool 类型特化
template<>
struct type_converter<bool> {
    static bool convert(const std::string& value) {
        if (value == "true" || value == "1" || value == "yes" || value == "on") return true;
        if (value == "false" || value == "0" || value == "no" || value == "off") return false;
        throw std::invalid_argument("无效的布尔值");
    }
};

/// @brief std::string 类型特化
template<>
struct type_converter<std::string> {
    static std::string convert(const std::string& value) {
        return value;
    }
};

} // namespace detail

// ============================================================================
// 前向声明
// ============================================================================

class DSWY_API Argument;
class DSWY_API Args;

// ============================================================================
// 参数类型枚举
// ============================================================================

/// @brief 参数类型
enum class argument_type {
    POSITIONAL,  ///< 位置参数
    OPTION       ///< 命名选项（--option / -o）
};

// ============================================================================
// Argument 类：参数定义
// ============================================================================

/// @brief 参数定义类，支持链式调用
class DSWY_API Argument {
public:
    /// @brief 构造函数（位置参数）
    explicit Argument(const std::string& name)
        : name_(name)
        , short_name_("")
        , type_(argument_type::POSITIONAL)
        , required_(false)
        , is_boolean_(false)
        , help_("")
        , position_(-1) {}

    /// @brief 构造函数（命名选项）
    Argument(const std::string& name, const std::string& short_name)
        : name_(name)
        , short_name_(short_name)
        , type_(argument_type::OPTION)
        , required_(false)
        , is_boolean_(false)
        , help_("")
        , position_(-1) {}

    /// @brief 设置参数类型
    template<typename T>
    Argument& set_type() {
        type_name_ = get_type_name<T>();
        converter_ = [](const std::string& v) -> std::string {
            return v; // 原始值存储，获取时再转换
        };
        return *this;
    }

    /// @brief 设置默认值
    template<typename T>
    Argument& set_default(const T& value) {
        has_default_ = true;
        default_value_ = std::to_string(value);
        // 特化处理字符串
        if constexpr (std::is_same_v<T, std::string>) {
            default_value_ = value;
        }
        return *this;
    }

    /// @brief 设置为必选参数
    Argument& set_required(bool required = true) {
        required_ = required;
        return *this;
    }

    /// @brief 设置为布尔标志（无需值）
    Argument& set_boolean() {
        is_boolean_ = true;
        has_default_ = true;
        default_value_ = "false";
        type_name_ = "bool";
        return *this;
    }

    /// @brief 设置帮助文本
    Argument& set_help(const std::string& help) {
        help_ = help;
        return *this;
    }

    // --- 访问器 ---

    const std::string& name() const noexcept { return name_; }
    const std::string& short_name() const noexcept { return short_name_; }
    argument_type arg_type() const noexcept { return type_; }
    bool is_required() const noexcept { return required_; }
    bool is_boolean() const noexcept { return is_boolean_; }
    bool has_default() const noexcept { return has_default_; }
    const std::string& default_value() const noexcept { return default_value_; }
    const std::string& help() const noexcept { return help_; }
    const std::string& type_name() const noexcept { return type_name_; }
    int position() const noexcept { return position_; }

    void set_position(int pos) noexcept { position_ = pos; }

private:
    std::string name_;           ///< 参数名（长选项去掉 --）
    std::string short_name_;     ///< 短选项名（去掉 -）
    argument_type type_;         ///< 参数类型
    bool required_;              ///< 是否必选
    bool is_boolean_;            ///< 是否布尔标志
    bool has_default_ = false;   ///< 是否有默认值
    std::string default_value_;  ///< 默认值
    std::string help_;           ///< 帮助文本
    std::string type_name_;      ///< 类型名称
    int position_;               ///< 位置参数的顺序

    /// @brief 获取类型名称
    template<typename T>
    static std::string get_type_name() {
        if constexpr (std::is_same_v<T, int>) return "int";
        else if constexpr (std::is_same_v<T, double>) return "double";
        else if constexpr (std::is_same_v<T, float>) return "float";
        else if constexpr (std::is_same_v<T, bool>) return "bool";
        else if constexpr (std::is_same_v<T, std::string>) return "string";
        else return "unknown";
    }
};

// ============================================================================
// Args 类：解析结果
// ============================================================================

/// @brief 解析结果类，提供参数值获取
class DSWY_API Args {
public:
    /// @brief 检查参数是否存在
    bool has(const std::string& name) const {
        return values_.find(name) != values_.end();
    }

    /// @brief 获取参数值（模板）
    template<typename T>
    T get(const std::string& name) const {
        auto it = values_.find(name);
        if (it == values_.end()) {
            throw argument_error("未找到参数: " + name);
        }
        try {
            return detail::type_converter<T>::convert(it->second);
        } catch (const std::exception&) {
            throw conversion_error(name, it->second, typeid(T).name());
        }
    }

    /// @brief 获取参数值（带默认值）
    template<typename T>
    T get(const std::string& name, const T& default_val) const {
        auto it = values_.find(name);
        if (it == values_.end()) {
            return default_val;
        }
        try {
            return detail::type_converter<T>::convert(it->second);
        } catch (const std::exception&) {
            return default_val;
        }
    }

    /// @brief 获取位置参数
    std::vector<std::string> positional() const {
        return positional_;
    }

    /// @brief 获取原始值
    std::optional<std::string> get_raw(const std::string& name) const {
        auto it = values_.find(name);
        if (it == values_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    // --- 内部接口（供 ArgumentParser 使用）---

    void set_value(const std::string& name, const std::string& value) {
        values_[name] = value;
    }

    void add_positional(const std::string& value) {
        positional_.push_back(value);
    }

    void mark_present(const std::string& name) {
        present_.insert(name);
    }

    bool is_present(const std::string& name) const {
        return present_.find(name) != present_.end();
    }

private:
    std::unordered_map<std::string, std::string> values_;  ///< 参数值映射
    std::unordered_set<std::string> present_;              ///< 存在的参数集合
    std::vector<std::string> positional_;                  ///< 位置参数列表
};

// ============================================================================
// ArgumentParser 类：参数解析器
// ============================================================================

/// @brief 参数解析器类
class DSWY_API ArgumentParser {
public:
    /// @brief 构造函数
    explicit ArgumentParser(const std::string& program_name)
        : program_name_(program_name)
        , description_("")
        , position_count_(0) {}

    /// @brief 设置程序描述
    ArgumentParser& set_description(const std::string& desc) {
        description_ = desc;
        return *this;
    }

    /// @brief 添加位置参数
    Argument& add_argument(const std::string& name) {
        arguments_.push_back(std::make_shared<Argument>(name));
        arguments_.back()->set_position(position_count_++);
        argument_map_[name] = arguments_.back();
        return *arguments_.back();
    }

    /// @brief 添加命名选项
    Argument& add_argument(const std::string& name, const std::string& short_name) {
        arguments_.push_back(std::make_shared<Argument>(name, short_name));
        argument_map_[name] = arguments_.back();
        if (!short_name.empty()) {
            short_map_[short_name] = name;
        }
        return *arguments_.back();
    }

    /// @brief 解析命令行参数（argc, argv）
    Args parse_args(int argc, char* argv[]) {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
            args.emplace_back(argv[i]);
        }
        return parse_args(args);
    }

    /// @brief 解析命令行参数（vector<string>）
    Args parse_args(const std::vector<std::string>& args) {
        Args result;
        size_t positional_idx = 0;

        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& arg = args[i];

            // 检查帮助标志
            if (arg == "--help" || arg == "-h") {
                print_help();
                throw argument_error("显示帮助信息");
            }

            // 处理长选项
            if (arg.substr(0, 2) == "--") {
                std::string name = arg.substr(2);
                handle_option(name, args, i, result);
            }
            // 处理短选项
            else if (arg[0] == '-' && arg.size() > 1) {
                std::string name = arg.substr(1);
                // 查找短选项映射
                auto it = short_map_.find(name);
                if (it != short_map_.end()) {
                    handle_option(it->second, args, i, result);
                } else {
                    // 可能是组合短选项，如 -abc
                    handle_short_options(name, args, i, result);
                }
            }
            // 位置参数
            else {
                handle_positional(arg, positional_idx, result);
            }
        }

        // 检查必选参数
        validate_required(result);

        return result;
    }

    /// @brief 打印帮助信息
    void print_help() const {
        std::cout << "\n用法: " << program_name_;
        
        // 收集位置参数和选项
        std::vector<const Argument*> positional_args;
        std::vector<const Argument*> option_args;
        
        for (const auto& arg : arguments_) {
            if (arg->arg_type() == argument_type::POSITIONAL) {
                positional_args.push_back(arg.get());
            } else {
                option_args.push_back(arg.get());
            }
        }
        
        // 输出位置参数
        for (const auto* arg : positional_args) {
            std::cout << " <" << arg->name() << ">";
        }
        
        std::cout << " [选项]\n\n";
        
        // 输出描述
        if (!description_.empty()) {
            std::cout << description_ << "\n\n";
        }
        
        // 输出位置参数说明
        if (!positional_args.empty()) {
            std::cout << "位置参数:\n";
            for (const auto* arg : positional_args) {
                std::cout << "  " << std::setw(16) << std::left << arg->name();
                std::cout << "  " << arg->help();
                if (arg->is_required()) std::cout << " (必选)";
                std::cout << "\n";
            }
            std::cout << "\n";
        }
        
        // 输出选项说明
        if (!option_args.empty()) {
            std::cout << "选项:\n";
            for (const auto* arg : option_args) {
                std::string opt_str = arg->name();
                if (!arg->short_name().empty()) {
                    opt_str = arg->short_name() + ", " + opt_str;
                }
                
                std::cout << "  " << std::setw(16) << std::left << opt_str;
                std::cout << "  " << arg->help();
                
                if (!arg->is_boolean() && arg->has_default()) {
                    std::cout << " (默认: " << arg->default_value() << ")";
                }
                if (arg->is_required()) std::cout << " (必选)";
                std::cout << "\n";
            }
            std::cout << "\n";
        }
        
        std::cout << "  " << std::setw(16) << std::left << "-h, --help"
                  << "  显示帮助信息\n\n";
    }

private:
    std::string program_name_;              ///< 程序名
    std::string description_;               ///< 程序描述
    std::vector<std::shared_ptr<Argument>> arguments_;  ///< 参数列表
    std::unordered_map<std::string, std::shared_ptr<Argument>> argument_map_;  ///< 参数映射
    std::unordered_map<std::string, std::string> short_map_;  ///< 短选项到长选项的映射
    int position_count_;                    ///< 位置参数计数

    /// @brief 处理命名选项
    void handle_option(const std::string& name, const std::vector<std::string>& args,
                       size_t& i, Args& result) {
        // 支持长选项缩写匹配（如 --ver 匹配 --verbose）
        std::string matched_name = match_option_name(name);
        
        auto it = argument_map_.find(matched_name);
        if (it == argument_map_.end()) {
            throw argument_error("未知选项: --" + name);
        }
        
        auto& arg = it->second;
        result.mark_present(matched_name);
        
        if (arg->is_boolean()) {
            result.set_value(matched_name, "true");
        } else {
            // 获取值
            if (i + 1 >= args.size()) {
                throw argument_error("选项 --" + matched_name + " 需要参数值");
            }
            result.set_value(matched_name, args[++i]);
        }
    }

    /// @brief 处理短选项（可能组合）
    void handle_short_options(const std::string& name, const std::vector<std::string>& args,
                              size_t& i, Args& result) {
        // 逐个处理字符
        for (size_t c = 0; c < name.size(); ++c) {
            std::string opt(1, name[c]);
            auto it = short_map_.find(opt);
            
            if (it == short_map_.end()) {
                throw argument_error("未知短选项: -" + opt);
            }
            
            auto& arg = argument_map_[it->second];
            result.mark_present(it->second);
            
            if (arg->is_boolean()) {
                result.set_value(it->second, "true");
            } else {
                // 如果是最后一个字符，从下一个参数获取值
                // 否则从剩余字符获取值
                std::string value;
                if (c == name.size() - 1) {
                    if (i + 1 >= args.size()) {
                        throw argument_error("选项 -" + opt + " 需要参数值");
                    }
                    value = args[++i];
                } else {
                    value = name.substr(c + 1);
                    c = name.size();  // 结束循环
                }
                result.set_value(it->second, value);
            }
        }
    }

    /// @brief 处理位置参数
    void handle_positional(const std::string& value, size_t& idx, Args& result) {
        // 查找对应的位置参数定义
        for (const auto& arg : arguments_) {
            if (arg->arg_type() == argument_type::POSITIONAL &&
                static_cast<size_t>(arg->position()) == idx) {
                result.set_value(arg->name(), value);
                result.mark_present(arg->name());
                ++idx;
                return;
            }
        }
        // 如果没有匹配的位置参数定义，也存储
        result.add_positional(value);
        ++idx;
    }

    /// @brief 匹配选项名称（支持缩写）
    std::string match_option_name(const std::string& name) const {
        // 精确匹配
        if (argument_map_.find(name) != argument_map_.end()) {
            return name;
        }
        
        // 缩写匹配（前缀匹配）
        std::vector<std::string> matches;
        for (const auto& [key, arg] : argument_map_) {
            if (key.find(name) == 0) {
                matches.push_back(key);
            }
        }
        
        if (matches.size() == 1) {
            return matches[0];
        } else if (matches.size() > 1) {
            throw argument_error("选项缩写 '--" + name + "' 匹配到多个选项");
        }
        
        return name;
    }

    /// @brief 验证必选参数
    void validate_required(const Args& result) const {
        for (const auto& arg : arguments_) {
            if (arg->is_required() && !result.is_present(arg->name())) {
                // 检查是否有默认值
                if (!arg->has_default()) {
                    throw argument_error("必选参数缺失: " + arg->name());
                }
            }
        }
    }
};

} // namespace argparse
} // namespace parser