// yaml_parser.h - 自有轻量级YAML解析器
// 专为YOLOv8配置文件解析设计，无第三方依赖
//
// 功能：
// - YAML文件解析
// - YAML字符串解析
// - 支持标量、序列、映射类型
// - 错误定位与报告

#pragma once

#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <functional>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace parser {

// 层配置结构
struct layer_config {
    int index = -1;
    std::string type;
    std::vector<std::string> from;
    int repeats = 1;                    // 重复次数
    std::vector<int> args;
    std::map<std::string, int> params;
};

// 模型缩放配置（单个变体）
struct variant_scaling {
    float depth = 1.0f;      // 深度缩放因子
    float width = 1.0f;      // 宽度缩放因子
    int max_channels = 1024; // 最大通道数
};

// 模型配置结构
struct model_config {
    int nc = 80;                        // 类别数
    float depth_multiple = 1.0f;        // 深度缩放因子（当前选中的变体）
    float width_multiple = 1.0f;        // 宽度缩放因子（当前选中的变体）
    int max_channels = 1024;            // 最大通道数（当前选中的变体）
    std::string variant_name;           // 当前选中的变体名（如 "n"）
    // 由 yaml 的 scales 字段解析所得的所有变体（保序）
    std::vector<std::pair<std::string, variant_scaling>> scales;
    std::vector<layer_config> backbone; // 骨干网络配置
    std::vector<layer_config> head;     // 检测头配置

    // 选择并获得某变体的缩放参数（找不到时使用全量 1.0）
    const variant_scaling* get_variant(const std::string& name) const {
        for (const auto& kv : scales) {
            if (kv.first == name) return &kv.second;
        }
        return nullptr;
    }
};

// YAML节点类型枚举
enum class yaml_node_type {
    NONE,       // 空节点
    SCALAR,     // 标量值
    SEQUENCE,   // 序列（数组）
    MAP         // 映射（字典）
};

// YAML节点类型转字符串
inline std::string node_type_to_string(yaml_node_type type) {
    switch (type) {
        case yaml_node_type::NONE:     return "none";
        case yaml_node_type::SCALAR:   return "scalar";
        case yaml_node_type::SEQUENCE: return "sequence";
        case yaml_node_type::MAP:      return "map";
        default: return "unknown";
    }
}

// YAML节点类（轻量级实现）
class yaml_node {
public:
    yaml_node() : type_(yaml_node_type::NONE) {}
    
    explicit yaml_node(const std::string& value) 
        : type_(yaml_node_type::SCALAR), scalar_value_(value) {}
    
    // 类型查询
    yaml_node_type type() const { return type_; }
    bool is_none() const { return type_ == yaml_node_type::NONE; }
    bool is_scalar() const { return type_ == yaml_node_type::SCALAR; }
    bool is_sequence() const { return type_ == yaml_node_type::SEQUENCE; }
    bool is_map() const { return type_ == yaml_node_type::MAP; }
    
    // 标量操作
    std::string as_string() const {
        if (type_ != yaml_node_type::SCALAR) {
            return "";
        }
        return scalar_value_;
    }
    
    int as_int() const {
        if (type_ != yaml_node_type::SCALAR) {
            return 0;
        }
        return std::stoi(scalar_value_);
    }
    
    float as_float() const {
        if (type_ != yaml_node_type::SCALAR) {
            return 0.0f;
        }
        return std::stof(scalar_value_);
    }
    
    bool as_bool() const {
        if (type_ != yaml_node_type::SCALAR) {
            return false;
        }
        return scalar_value_ == "true" || scalar_value_ == "True" || 
               scalar_value_ == "yes" || scalar_value_ == "1";
    }
    
    // 序列操作
    size_t size() const {
        if (type_ == yaml_node_type::SEQUENCE) {
            return sequence_value_.size();
        } else if (type_ == yaml_node_type::MAP) {
            return map_value_.size();
        }
        return 0;
    }
    
    yaml_node operator[](size_t index) const {
        if (type_ == yaml_node_type::SEQUENCE && index < sequence_value_.size()) {
            return sequence_value_[index];
        }
        return yaml_node();
    }
    
    void push_back(const yaml_node& node) {
        if (type_ == yaml_node_type::NONE) {
            type_ = yaml_node_type::SEQUENCE;
        }
        if (type_ == yaml_node_type::SEQUENCE) {
            sequence_value_.push_back(node);
        }
    }
    
    // 映射操作
    bool has(const std::string& key) const {
        if (type_ != yaml_node_type::MAP) {
            return false;
        }
        return map_value_.find(key) != map_value_.end();
    }
    
    yaml_node operator[](const std::string& key) const {
        if (type_ == yaml_node_type::MAP) {
            auto it = map_value_.find(key);
            if (it != map_value_.end()) {
                return it->second;
            }
        }
        return yaml_node();
    }
    
    void insert(const std::string& key, const yaml_node& value) {
        if (type_ == yaml_node_type::NONE) {
            type_ = yaml_node_type::MAP;
        }
        if (type_ == yaml_node_type::MAP) {
            if (map_value_.find(key) == map_value_.end()) {
                map_order_.push_back(key);   // 记录插入顺序（保序遍历用）
            }
            map_value_[key] = value;
        }
    }
    
    // 获取所有键
    std::vector<std::string> keys() const {
        std::vector<std::string> result;
        if (type_ == yaml_node_type::MAP) {
            for (const auto& pair : map_value_) {
                result.push_back(pair.first);
            }
        }
        return result;
    }

    // 按插入顺序获取所有键（保留 yaml 文件中的原始顺序）
    std::vector<std::string> ordered_keys() const {
        return map_order_;
    }
    
    // 遍历
    void for_each(std::function<void(const std::string&, const yaml_node&)> func) const {
        if (type_ == yaml_node_type::MAP) {
            for (const auto& pair : map_value_) {
                func(pair.first, pair.second);
            }
        }
    }
    
    void for_each(std::function<void(size_t, const yaml_node&)> func) const {
        if (type_ == yaml_node_type::SEQUENCE) {
            for (size_t i = 0; i < sequence_value_.size(); ++i) {
                func(i, sequence_value_[i]);
            }
        }
    }
    
private:
    yaml_node_type type_;
    std::string scalar_value_;
    std::vector<yaml_node> sequence_value_;
    std::map<std::string, yaml_node> map_value_;
    std::vector<std::string> map_order_;   // 保序键列表（MAP 类型）
    
    // 允许yaml_parser访问私有成员
    friend class yaml_parser;
};

// YAML解析错误
class yaml_parse_error : public std::runtime_error {
public:
    yaml_parse_error(const std::string& msg, size_t line, size_t col)
        : std::runtime_error(msg + " at line " + std::to_string(line) + 
                            ", column " + std::to_string(col)),
          line_(line), column_(col) {}
    
    size_t line() const { return line_; }
    size_t column() const { return column_; }
    
private:
    size_t line_;
    size_t column_;
};

// YAML解析器类（自有实现）
class yaml_parser {
public:
    yaml_parser() = default;
    
    // 解析文件
    bool parse(const std::string& path, yaml_node& root) {
        std::ifstream file(path);
        if (!file.is_open()) {
            error_ = "无法打开文件: " + path;
            return false;
        }
        
        std::stringstream buffer;
        buffer << file.rdbuf();
        return parse_string(buffer.str(), root);
    }
    
    // 解析字符串
    bool parse_string(const std::string& content, yaml_node& root) {
        content_ = content;
        pos_ = 0;
        line_ = 1;
        column_ = 1;
        error_.clear();
        
        try {
            root = parse_document();
            return true;
        } catch (const yaml_parse_error& e) {
            error_ = e.what();
            return false;
        }
    }
    
    // 获取错误信息
    std::string get_error() const { return error_; }
    
    // 获取错误位置
    std::pair<size_t, size_t> get_error_position() const {
        return {error_line_, error_column_};
    }
    
private:
    std::string content_;
    size_t pos_ = 0;
    size_t line_ = 1;
    size_t column_ = 1;
    std::string error_;
    size_t error_line_ = 0;
    size_t error_column_ = 0;
    
    // 解析文档
    yaml_node parse_document() {
        skip_whitespace_and_comments();
        
        yaml_node root;
        
        while (pos_ < content_.size()) {
            skip_whitespace_and_comments();
            if (pos_ >= content_.size()) break;
            
            // 检测节点类型
            if (content_[pos_] == '-') {
                // 序列项
                root.type_ = yaml_node_type::SEQUENCE;
                root.push_back(parse_sequence_item());
            } else {
                // 映射项
                root.type_ = yaml_node_type::MAP;
                parse_map_item(root);
            }
            
            skip_whitespace_and_comments();
        }
        
        return root;
    }
    
    // 解析序列项
    yaml_node parse_sequence_item() {
        expect('-');
        skip_spaces();
        
        yaml_node item;
        
        if (pos_ < content_.size() && content_[pos_] == '[') {
            // 内联序列
            item = parse_inline_sequence();
        } else if (pos_ < content_.size() && content_[pos_] == '{') {
            // 内联映射
            item = parse_inline_map();
        } else {
            // 标量或嵌套块
            std::string value = read_scalar();
            item = yaml_node(value);
        }
        
        return item;
    }
    
    // 解析映射项
    void parse_map_item(yaml_node& node) {
        std::string key = read_key();
        
        skip_spaces();
        expect(':');
        skip_spaces();
        
        yaml_node value;
        
        if (pos_ < content_.size()) {
            if (content_[pos_] == '[') {
                value = parse_inline_sequence();
            } else if (content_[pos_] == '{') {
                value = parse_inline_map();
            } else if (content_[pos_] == '\n' || content_[pos_] == '\r') {
                // 嵌套块
                advance();
                skip_whitespace_and_comments();
                value = parse_nested_block();
            } else {
                std::string scalar = read_scalar();
                value = yaml_node(scalar);
            }
        }
        
        node.insert(key, value);
    }
    
    // 解析内联序列
    yaml_node parse_inline_sequence() {
        yaml_node seq;
        seq.type_ = yaml_node_type::SEQUENCE;
        
        expect('[');
        skip_spaces();
        
        while (pos_ < content_.size() && content_[pos_] != ']') {
            if (content_[pos_] == '[') {
                // 递归解析嵌套序列
                seq.push_back(parse_inline_sequence());
            } else if (content_[pos_] == '{') {
                seq.push_back(parse_inline_map());
            } else {
                std::string value = read_inline_value();
                seq.push_back(yaml_node(value));
            }
            
            skip_spaces();
            if (pos_ < content_.size() && content_[pos_] == ',') {
                advance();
                skip_spaces();
            }
        }
        
        expect(']');
        return seq;
    }
    
    // 解析内联映射
    yaml_node parse_inline_map() {
        yaml_node map;
        map.type_ = yaml_node_type::MAP;
        
        expect('{');
        skip_spaces();
        
        while (pos_ < content_.size() && content_[pos_] != '}') {
            std::string key = read_key();
            skip_spaces();
            expect(':');
            skip_spaces();
            std::string value = read_inline_value();
            map.insert(key, yaml_node(value));
            
            skip_spaces();
            if (pos_ < content_.size() && content_[pos_] == ',') {
                advance();
                skip_spaces();
            }
        }
        
        expect('}');
        return map;
    }
    
    // 解析嵌套块
    yaml_node parse_nested_block() {
        yaml_node node;
        int base_indent = static_cast<int>(column_ - 1);
        
        while (pos_ < content_.size()) {
            skip_whitespace_and_comments();
            if (pos_ >= content_.size()) break;
            
            int current_indent = static_cast<int>(column_ - 1);
            if (current_indent < base_indent) break;
            
            if (content_[pos_] == '-') {
                node.type_ = yaml_node_type::SEQUENCE;
                node.push_back(parse_sequence_item());
            } else {
                node.type_ = yaml_node_type::MAP;
                parse_map_item(node);
            }
        }
        
        return node;
    }
    
    // 读取键
    std::string read_key() {
        std::string key;
        
        while (pos_ < content_.size()) {
            char c = content_[pos_];
            if (c == ':' || c == '\n' || c == '\r' || c == ' ' || c == '\t') {
                break;
            }
            key += c;
            advance();
        }
        
        return key;
    }
    
    // 读取标量值
    std::string read_scalar() {
        std::string value;
        
        // 跳过前导空格
        skip_spaces();
        
        // 检查引号
        if (pos_ < content_.size() && (content_[pos_] == '"' || content_[pos_] == '\'')) {
            char quote = content_[pos_];
            advance();
            while (pos_ < content_.size() && content_[pos_] != quote) {
                value += content_[pos_];
                advance();
            }
            if (pos_ < content_.size()) advance(); // 跳过结束引号
        } else {
            while (pos_ < content_.size()) {
                char c = content_[pos_];
                if (c == '\n' || c == '\r' || c == '#' || 
                    (c == ':' && pos_ + 1 < content_.size() && 
                     (content_[pos_ + 1] == ' ' || content_[pos_ + 1] == '\n'))) {
                    break;
                }
                value += c;
                advance();
            }
        }
        
        // 去除尾部空格
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
            value.pop_back();
        }
        
        return value;
    }
    
    // 读取内联值
    std::string read_inline_value() {
        std::string value;
        
        if (pos_ < content_.size() && (content_[pos_] == '"' || content_[pos_] == '\'')) {
            char quote = content_[pos_];
            advance();
            while (pos_ < content_.size() && content_[pos_] != quote) {
                value += content_[pos_];
                advance();
            }
            if (pos_ < content_.size()) advance();
        } else {
            int bracket_depth = 0;
            while (pos_ < content_.size()) {
                char c = content_[pos_];
                if (c == '[') {
                    bracket_depth++;
                    value += c;
                    advance();
                } else if (c == ']') {
                    if (bracket_depth > 0) {
                        bracket_depth--;
                        value += c;
                        advance();
                    } else {
                        break;
                    }
                } else if (c == ',' && bracket_depth == 0) {
                    break;
                } else if ((c == '\n' || c == '\r') && bracket_depth == 0) {
                    break;
                } else {
                    value += c;
                    advance();
                }
            }
        }
        
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
            value.pop_back();
        }
        
        return value;
    }
    
    // 跳过空格
    void skip_spaces() {
        while (pos_ < content_.size() && 
               (content_[pos_] == ' ' || content_[pos_] == '\t')) {
            advance();
        }
    }
    
    // 跳过空白和注释
    void skip_whitespace_and_comments() {
        while (pos_ < content_.size()) {
            char c = content_[pos_];
            if (c == ' ' || c == '\t') {
                advance();
            } else if (c == '\n' || c == '\r') {
                advance();
            } else if (c == '#') {
                while (pos_ < content_.size() && 
                       content_[pos_] != '\n' && content_[pos_] != '\r') {
                    advance();
                }
            } else {
                break;
            }
        }
    }
    
    // 期望字符
    void expect(char c) {
        if (pos_ >= content_.size() || content_[pos_] != c) {
            throw yaml_parse_error("期望 '" + std::string(1, c) + "'", line_, column_);
        }
        advance();
    }
    
    // 前进一个字符
    void advance() {
        if (pos_ < content_.size()) {
            if (content_[pos_] == '\n') {
                ++line_;
                column_ = 1;
            } else {
                ++column_;
            }
            ++pos_;
        }
    }
};

} // namespace parser
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
