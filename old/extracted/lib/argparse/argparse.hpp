#pragma once

#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <any>
#include <optional>
#include <type_traits>
#include <stdexcept>
#include <algorithm>
#include <string_view>

namespace argparse {

class ArgumentParser;

class Argument {
public:
    // 默认构造函数
    Argument() : parser_(nullptr), required_(false), is_boolean_(false) {}
    
    Argument(ArgumentParser* parser, const std::string& name, const std::string& short_name = "")
        : parser_(parser), name_(name), short_name_(short_name), required_(false), is_boolean_(false) {
        // 计算键名称
        if (name.substr(0, 2) == "--") {
            key_name_ = name.substr(2);
        } else {
            key_name_ = name;
        }
    }

    Argument& set_required(bool required) {
        required_ = required;
        return *this;
    }

    Argument& set_help(const std::string& help) {
        help_ = help;
        return *this;
    }

    template <typename T>
    Argument& set_type() {
        type_name_ = typeid(T).name();
        return *this;
    }

    template <typename T>
    Argument& set_default(const T& default_value) {
        default_value_ = default_value;
        return *this;
    }

    Argument& set_boolean() {
        is_boolean_ = true;
        return *this;
    }

    const std::string& name() const { return name_; }
    const std::string& key_name() const { return key_name_; }
    const std::string& short_name() const { return short_name_; }
    const std::string& help() const { return help_; }
    bool required() const { return required_; }
    bool is_boolean() const { return is_boolean_; }
    const std::optional<std::any>& default_value() const { return default_value_; }
    const std::string& type_name() const { return type_name_; }

private:
    ArgumentParser* parser_;
    std::string name_;
    std::string key_name_;
    std::string short_name_;
    std::string help_;
    bool required_;
    bool is_boolean_;
    std::optional<std::any> default_value_;
    std::string type_name_;
};

class ArgumentParser {
public:
    ArgumentParser(const std::string& prog_name)
        : prog_name_(prog_name), description_(""), usage_(""), positional_index_(0) {}

    Argument& add_argument(const std::string& name, const std::string& short_name = "") {
        std::string key_name = (name.substr(0, 2) == "--") ? name.substr(2) : name;
        
        if (!short_name.empty()) {
            // 去掉短选项的 "-" 前缀，保持存储格式一致
            std::string clean_short_name = (short_name.substr(0, 1) == "-") ? short_name.substr(1) : short_name;
            short_option_map_[clean_short_name] = key_name;
        }
        
        options_[key_name] = Argument(this, name, short_name);
        
        if (name.substr(0, 2) != "--") {
            positionals_[positional_index_++] = name;
        }
        
        return options_[key_name];
    }

    void set_description(const std::string& description) {
        description_ = description;
    }

    class Args {
    public:
        Args(std::map<std::string, std::any> values)
            : values_(std::move(values)) {}

        template <typename T>
        T get(const std::string& name) const {
            auto it = values_.find(name);
            if (it == values_.end()) {
                throw std::runtime_error("<Arg> 未发现参数:" + name);
            }
            try {
                return std::any_cast<T>(it->second);
            } catch (const std::bad_any_cast&) {
                throw std::runtime_error("<Arg> 参数类型不匹配:" + name);
            }
        }

        bool has(const std::string& name) const {
            return values_.find(name) != values_.end();
        }

    private:
        const std::map<std::string, std::any> values_;
    };

    Args parse_args(int argc, char* argv[]) {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
            args.push_back(argv[i]);
        }
        return parse_args(args);
    }

    Args parse_args(const std::vector<std::string>& args) {
        std::map<std::string, std::any> parsed;
        size_t positional_idx = 0;
        size_t i = 0;

        while (i < args.size()) {
            const std::string& arg = args[i];

            if (arg == "-h" || arg == "--help") {
                print_help();
                std::exit(0);
            }

            if (arg.substr(0, 2) == "--") {
                std::string opt_name = arg.substr(2);
                std::string matched_opt_name = opt_name;
                
                // 尝试匹配长选项的缩写形式
                if (options_.find(opt_name) == options_.end()) {
                    int match_count = 0;
                    for (const auto& [key, value] : options_) {
                        if (key.substr(0, opt_name.length()) == opt_name) {
                            matched_opt_name = key;
                            match_count++;
                        }
                    }
                    if (match_count != 1) {
                        throw std::runtime_error("Unknown option: " + arg);
                    }
                }

                const Argument& option = options_.at(matched_opt_name);
                if (option.is_boolean()) {
                    parsed[option.key_name()] = true;
                    ++i;
                } else {
                    if (i + 1 >= args.size()) {
                        throw std::runtime_error("Option requires an argument: " + arg);
                    }
                    parse_and_store_value(option, args[i + 1], parsed);
                    i += 2;
                }
            } else if (arg.substr(0, 1) == "-") {
                std::string short_opt = arg.substr(1);
                if (short_option_map_.find(short_opt) == short_option_map_.end()) {
                    throw std::runtime_error("Unknown option: " + arg);
                }

                std::string opt_name = short_option_map_.at(short_opt);
                const Argument& option = options_.at(opt_name);
                if (option.is_boolean()) {
                    parsed[option.key_name()] = true;
                    ++i;
                } else {
                    if (i + 1 >= args.size()) {
                        throw std::runtime_error("Option requires an argument: " + arg);
                    }
                    parse_and_store_value(option, args[i + 1], parsed);
                    i += 2;
                }
            } else {
                // 视为位置参数（选项必须带 - 或 -- 前缀）
                if (positional_idx >= positionals_.size()) {
                    throw std::runtime_error("Too many positional arguments");
                }

                std::string pos_name = positionals_.at(positional_idx);
                const Argument& option = options_.at(pos_name);
                parse_and_store_value(option, arg, parsed);
                ++positional_idx;
                ++i;
            }
        }

        check_required_arguments(parsed);
        apply_default_values(parsed);

        return Args(parsed);
    }

    void print_help() {
        std::cout << "Usage: " << prog_name_;
        if (!positionals_.empty()) {
            for (const auto& [idx, name] : positionals_) {
                std::cout << " <" << name << ">";
            }
        }
        std::cout << " [options]" << std::endl << std::endl;

        if (!description_.empty()) {
            std::cout << description_ << std::endl << std::endl;
        }

        std::cout << "Options:" << std::endl;
        std::cout << "  -h, --help    Show this help message and exit" << std::endl;

        for (const auto& [name, arg] : options_) {
            if (!arg.short_name().empty()) {
                std::cout << "  -" << arg.short_name() << ", --" << name;
            } else {
                std::cout << "      --" << name;
            }

            if (!arg.help().empty()) {
                std::cout << "    " << arg.help();
            }

            if (arg.default_value()) {
                std::cout << " (default: ";
                print_any(*arg.default_value());
                std::cout << ")";
            }

            std::cout << std::endl;
        }
    }

private:
    void parse_and_store_value(const Argument& arg, const std::string& value, std::map<std::string, std::any>& parsed) {
        std::string key_name = arg.key_name();
        
        if (arg.type_name() == typeid(int).name()) {
            try {
                int int_value = std::stoi(value);
                parsed[key_name] = int_value;
            } catch (const std::invalid_argument&) {
                throw std::runtime_error("Invalid argument type for " + arg.name() + ": expected int");
            }
        } else if (arg.type_name() == typeid(bool).name()) {
            try {
                bool bool_value = (value == "true" || value == "1" || value == "yes");
                parsed[key_name] = bool_value;
            } catch (const std::exception&) {
                throw std::runtime_error("Invalid argument type for " + arg.name() + ": expected bool");
            }
        } else if (arg.type_name() == typeid(double).name()) {
            try {
                double double_value = std::stod(value);
                parsed[key_name] = double_value;
            } catch (const std::invalid_argument&) {
                throw std::runtime_error("Invalid argument type for " + arg.name() + ": expected double");
            }
        } else {
            parsed[key_name] = value;
        }
    }

    void check_required_arguments(const std::map<std::string, std::any>& parsed) {
        for (const auto& [name, arg] : options_) {
            if (arg.required() && parsed.find(name) == parsed.end()) {
                throw std::runtime_error("Required argument missing: " + name);
            }
        }
    }

    void apply_default_values(std::map<std::string, std::any>& parsed) {
        for (const auto& [name, arg] : options_) {
            if (parsed.find(name) == parsed.end() && arg.default_value()) {
                parsed[name] = *arg.default_value();
            }
        }
    }

    void print_any(const std::any& value) {
        if (value.type() == typeid(int)) {
            std::cout << std::any_cast<int>(value);
        } else if (value.type() == typeid(std::string)) {
            std::cout << std::any_cast<std::string>(value);
        } else if (value.type() == typeid(bool)) {
            std::cout << (std::any_cast<bool>(value) ? "true" : "false");
        }
    }

    std::string prog_name_;
    std::string description_;
    std::string usage_;
    std::map<std::string, Argument> options_;
    std::map<std::string, std::string> short_option_map_;
    std::map<size_t, std::string> positionals_;
    size_t positional_index_;
};

} // namespace argparse

/*
API 示例：

#include "argparse.hpp"

int main(int argc, char* argv[]) {
    argparse::ArgumentParser parser("MyProgram");
    parser.set_description("A sample program.");
    parser.add_argument("filename", "Input file path").set_required(true);
    parser.add_argument("--count", "-c").set_type<int>().set_default(1);
    parser.add_argument("--verbose", "-v").set_help("Enable verbose output");
    
    try {
        auto args = parser.parse_args(argc, argv);
        std::string file = args.get<std::string>("filename");
        int count = args.get<int>("count");
        bool verbose = args.has("verbose");
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
*/