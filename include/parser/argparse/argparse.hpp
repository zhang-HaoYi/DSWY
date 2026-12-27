#pragma once

/**
 * @file argparse.hpp
 * @brief 命令行参数解析器（完整实现）
 *
 * 提供类似 Python argparse 的 API 风格，支持：
 * - 位置参数和命名选项
 * - 长选项（--option）和短选项（-o）
 * - 类型转换（int、double、bool、string）
 * - 默认值和必选检查
 * - 布尔标志
 * - 自动生成帮助信息
 * - 长选项缩写匹配
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <any>
#include <optional>
#include <stdexcept>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <type_traits>
#include <functional>
#include <iostream>  // for std::cout in print_help

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::argparse {

// ============================================================================
// 参数值类型
// ============================================================================

/// 参数值包装类
class DSWY_API argument_value {
public:
    argument_value() : has_value_(false) {}
    
    template<typename T>
    argument_value(const T& val) : value_(val), has_value_(true) {}
    
    bool has_value() const { return has_value_; }
    
    template<typename T>
    T as() const {
        if (!has_value_) {
            throw std::runtime_error("参数值不存在");
        }
        try {
            return std::any_cast<T>(value_);
        } catch (const std::bad_any_cast& e) {
            throw std::runtime_error("参数类型转换失败");
        }
    }
    
    template<typename T>
    T as_or(const T& default_val) const {
        if (!has_value_) return default_val;
        try {
            return std::any_cast<T>(value_);
        } catch (...) {
            return default_val;
        }
    }
    
private:
    std::any value_;
    bool has_value_;
};

// ============================================================================
// 参数定义
// ============================================================================

/// 参数类型枚举
enum class arg_type {
    string,     // 字符串
    integer,    // 整数
    real,       // 浮点数
    boolean,    // 布尔标志
    flag        // 布尔标志（别名）
};

/// 参数定义类（支持链式调用）
class DSWY_API Argument {
public:
    friend class ArgumentParser;
    
    // 构造函数
    Argument(const std::string& name) 
        : name_(name), type_(arg_type::string), required_(false), is_positional_(true) {}
    
    Argument(const std::string& name, const std::string& short_name)
        : name_(name), short_name_(short_name), type_(arg_type::string), required_(false), is_positional_(false) {}
    
    // 链式配置方法
    
    /// 设置参数类型
    template<typename T>
    Argument& set_type() {
        if constexpr (std::is_same_v<T, int>) {
            type_ = arg_type::integer;
        } else if constexpr (std::is_same_v<T, double>) {
            type_ = arg_type::real;
        } else if constexpr (std::is_same_v<T, bool>) {
            type_ = arg_type::boolean;
        } else {
            type_ = arg_type::string;
        }
        return *this;
    }
    
    /// 设置默认值
    template<typename T>
    Argument& set_default(const T& val) {
        default_value_ = argument_value(val);
        return *this;
    }
    
    /// 设置是否必选
    Argument& set_required(bool req = true) {
        required_ = req;
        return *this;
    }
    
    /// 设置帮助信息
    Argument& set_help(const std::string& help) {
        help_text_ = help;
        return *this;
    }
    
    /// 设置为布尔标志
    Argument& set_boolean() {
        type_ = arg_type::boolean;
        return *this;
    }
    
    // 属性访问
    
    const std::string& name() const { return name_; }
    const std::string& short_name() const { return short_name_; }
    const std::string& help() const { return help_text_; }
    arg_type type() const { return type_; }
    bool required() const { return required_; }
    bool is_positional() const { return is_positional_; }
    const argument_value& default_value() const { return default_value_; }
    
private:
    std::string name_;              // 参数名（长选项名或位置参数名）
    std::string short_name_;        // 短选项名（如 "-o"）
    std::string help_text_;         // 帮助信息
    arg_type type_ = arg_type::string;  // 参数类型
    bool required_ = false;         // 是否必选
    bool is_positional_ = false;    // 是否为位置参数
    argument_value default_value_;  // 默认值
};

// ============================================================================
// 解析结果
// ============================================================================

/// 解析结果类
class DSWY_API Args {
public:
    /// 检查参数是否存在
    bool has(const std::string& name) const {
        return values_.find(name) != values_.end();
    }
    
    /// 获取参数值（模板版本）
    template<typename T>
    T get(const std::string& name) const {
        auto it = values_.find(name);
        if (it == values_.end()) {
            throw std::runtime_error("参数不存在: " + name);
        }
        return it->second.as<T>();
    }
    
    /// 获取参数值（带默认值）
    template<typename T>
    T get_or(const std::string& name, const T& default_val) const {
        auto it = values_.find(name);
        if (it == values_.end()) {
            return default_val;
        }
        return it->second.as_or(default_val);
    }
    
    /// 获取所有位置参数
    const std::vector<std::string>& positional() const {
        return positional_args_;
    }
    
    /// 获取剩余未解析的参数
    const std::vector<std::string>& remaining() const {
        return remaining_args_;
    }
    
    // 内部方法（由 ArgumentParser 调用）
    
    void set_value(const std::string& name, const argument_value& val) {
        values_[name] = val;
    }
    
    void add_positional(const std::string& arg) {
        positional_args_.push_back(arg);
    }
    
    void add_remaining(const std::string& arg) {
        remaining_args_.push_back(arg);
    }
    
    void set_remaining(const std::vector<std::string>& args) {
        remaining_args_ = args;
    }
    
private:
    std::map<std::string, argument_value> values_;
    std::vector<std::string> positional_args_;
    std::vector<std::string> remaining_args_;
};

// ============================================================================
// 参数解析器
// ============================================================================

/// 参数解析器类
class DSWY_API ArgumentParser {
public:
    /// 构造函数
    ArgumentParser(const std::string& program_name) 
        : program_name_(program_name), description_("") {}
    
    /// 设置程序描述
    ArgumentParser& set_description(const std::string& desc) {
        description_ = desc;
        return *this;
    }
    
    /// 添加位置参数
    Argument& add_argument(const std::string& name) {
        arguments_.emplace_back(std::make_unique<Argument>(name));
        positional_order_.push_back(name);
        return *arguments_.back();
    }
    
    /// 添加命名选项
    Argument& add_argument(const std::string& name, const std::string& short_name) {
        arguments_.emplace_back(std::make_unique<Argument>(name, short_name));
        
        // 注册长选项和短选项映射
        if (!short_name.empty()) {
            short_to_long_[short_name] = name;
        }
        
        return *arguments_.back();
    }
    
    /// 解析命令行参数（argc/argv 版本）
    Args parse_args(int argc, char* argv[]) {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
            args.push_back(argv[i]);
        }
        return parse_args(args);
    }
    
    /// 解析命令行参数（vector 版本）
    Args parse_args(const std::vector<std::string>& args) {
        Args result;
        
        // 建立参数名到参数定义的映射
        std::map<std::string, Argument*> arg_map;
        for (auto& arg : arguments_) {
            arg_map[arg->name()] = arg.get();
            if (!arg->short_name().empty()) {
                arg_map[arg->short_name()] = arg.get();
            }
        }
        
        // 解析参数
        size_t pos_index = 0;
        bool found_separator = false;  // 处理 "--" 分隔符
        
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& current = args[i];
            
            // 处理 "--" 分隔符（之后的参数直接作为位置参数）
            if (current == "--") {
                found_separator = true;
                continue;
            }
            
            if (found_separator) {
                // "--" 之后的参数作为额外位置参数
                result.add_positional(current);
                continue;
            }
            
            // 检查是否为选项
            if (current.size() > 1 && current[0] == '-') {
                // 尝试长选项缩写匹配
                std::string matched_name;
                if (try_match_option(current, matched_name, arg_map)) {
                    Argument* arg_def = arg_map[matched_name];
                    
                    if (arg_def->type() == arg_type::boolean) {
                        // 布尔标志，不需要值
                        result.set_value(arg_def->name(), argument_value(true));
                    } else {
                        // 需要值的选项
                        if (i + 1 >= args.size()) {
                            throw std::runtime_error("选项 '" + current + "' 缺少参数值");
                        }
                        
                        std::string value_str = args[++i];
                        argument_value value = parse_value(value_str, arg_def->type());
                        result.set_value(arg_def->name(), value);
                    }
                } else {
                    // 未知选项，加入剩余参数
                    result.add_remaining(current);
                }
            } else {
                // 位置参数：按顺序关联到已定义的位置参数
                if (pos_index < positional_order_.size()) {
                    std::string param_name = positional_order_[pos_index];
                    result.set_value(param_name, argument_value(current));
                    pos_index++;
                } else {
                    // 额外的位置参数（未定义的）
                    result.add_positional(current);
                }
            }
        }
        
        // 应用默认值
        apply_defaults(result);
        
        // 检查必选参数
        check_required(result);
        
        return result;
    }
    
    /// 打印帮助信息
    void print_help(std::ostream& os = std::cout) const {
        os << "用法: " << program_name_;
        
        // 显示选项和位置参数摘要
        if (!arguments_.empty()) {
            os << " [选项]";
            for (const auto& name : positional_order_) {
                os << " <" << name << ">";
            }
        }
        
        os << "\n";
        
        // 显示描述
        if (!description_.empty()) {
            os << "\n" << description_ << "\n";
        }
        
        // 显示参数详情
        if (!arguments_.empty()) {
            os << "\n参数:\n";
            
            for (const auto& arg : arguments_) {
                os << "  ";
                
                // 显示选项名
                if (!arg->is_positional()) {
                    if (!arg->short_name().empty()) {
                        os << arg->short_name() << ", ";
                    }
                    os << arg->name();
                } else {
                    os << arg->name();
                }
                
                // 显示类型
                os << " [";
                switch (arg->type()) {
                    case arg_type::integer: os << "整数"; break;
                    case arg_type::real: os << "浮点数"; break;
                    case arg_type::boolean: os << "布尔"; break;
                    default: os << "字符串"; break;
                }
                os << "]";
                
                // 显示默认值
                if (arg->default_value().has_value()) {
                    os << " (默认: " << format_default(arg->default_value()) << ")";
                }
                
                // 显示必选标记
                if (arg->required()) {
                    os << " [必选]";
                }
                
                os << "\n";
                
                // 显示帮助信息
                if (!arg->help().empty()) {
                    os << "    " << arg->help() << "\n";
                }
            }
        }
        
        os << "\n选项:\n";
        os << "  -h, --help    显示此帮助信息\n";
    }
    
private:
    std::string program_name_;
    std::string description_;
    std::vector<std::unique_ptr<Argument>> arguments_;
    std::vector<std::string> positional_order_;
    std::map<std::string, std::string> short_to_long_;
    
    /// 尝试匹配选项（支持缩写）
    bool try_match_option(const std::string& option, std::string& matched_name, 
                          const std::map<std::string, Argument*>& arg_map) const {
        // 先尝试完全匹配
        auto it = arg_map.find(option);
        if (it != arg_map.end()) {
            matched_name = option;
            return true;
        }
        
        // 尝试长选项缩写匹配（只对以 "--" 开头的选项）
        if (option.size() > 2 && option[0] == '-' && option[1] == '-') {
            for (const auto& [name, arg] : arg_map) {
                if (name.size() > 2 && name[0] == '-' && name[1] == '-') {
                    // 检查是否为前缀匹配
                    if (name.find(option) == 0) {
                        matched_name = name;
                        return true;
                    }
                }
            }
        }
        
        return false;
    }
    
    /// 解析字符串为指定类型的值
    argument_value parse_value(const std::string& str, arg_type type) const {
        try {
            switch (type) {
                case arg_type::integer: {
                    return argument_value(std::stoi(str));
                }
                case arg_type::real: {
                    return argument_value(std::stod(str));
                }
                case arg_type::boolean: {
                    std::string lower = str;
                    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                    return argument_value(lower == "true" || lower == "1" || lower == "yes");
                }
                default: {
                    return argument_value(str);
                }
            }
        } catch (const std::exception& e) {
            throw std::runtime_error("参数值解析失败: " + str);
        }
    }
    
    /// 应用默认值
    void apply_defaults(Args& result) const {
        for (const auto& arg : arguments_) {
            if (!result.has(arg->name()) && arg->default_value().has_value()) {
                result.set_value(arg->name(), arg->default_value());
            }
        }
    }
    
    /// 检查必选参数
    void check_required(const Args& result) const {
        for (const auto& arg : arguments_) {
            if (arg->required() && !result.has(arg->name())) {
                throw std::runtime_error("缺少必选参数: " + arg->name());
            }
        }
    }
    
    /// 格式化默认值显示
    std::string format_default(const argument_value& val) const {
        if (val.has_value()) {
            try {
                return val.as<std::string>();
            } catch (...) {
                try {
                    return std::to_string(val.as<int>());
                } catch (...) {
                    try {
                        std::ostringstream oss;
                        oss << val.as<double>();
                        return oss.str();
                    } catch (...) {
                        return "?";
                    }
                }
            }
        }
        return "";
    }
};

} // namespace parser::argparse

// ============================================================================
// 向后兼容：导出到 argparse 命名空间
// ============================================================================

namespace argparse {
    using ArgumentParser = parser::argparse::ArgumentParser;
    using Argument = parser::argparse::Argument;
    using Args = parser::argparse::Args;
}
