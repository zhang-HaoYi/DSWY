// model_config_loader.h - 模型配置加载器（核心层）
// 从 YAML 加载网络结构配置，供各网络类型复用
//
// 功能：
// - 解析 YAML 文件中的模型配置（nc, depth/width_multiple, scales 等）
// - 支持 scales 命名变体映射与独立单一缩放
// - 解析 backbone/head 层结构
// - 供 YOLOv8 及其他网络类型复用配置加载逻辑

#pragma once

#include "../Compatible/yolov8/parser/yaml_parser.h"
#include "message/print.hpp"
#include <string>
#include <sstream>

namespace AI {
namespace network {
namespace api {

// 从 yaml_parser 命名空间引入所需类型
using AI::network::compatible::yolov8::parser::yaml_parser;
using AI::network::compatible::yolov8::parser::yaml_node;
using AI::network::compatible::yolov8::parser::model_config;
using AI::network::compatible::yolov8::parser::variant_scaling;
using AI::network::compatible::yolov8::parser::layer_config;

// 模型配置加载器
class model_config_loader {
public:
    // 解析 scale 节点 [depth, width, max] → variant_scaling
    static variant_scaling parse_scale_node_impl(const yaml_node& node) {
        variant_scaling sc;
        if (node.is_sequence() && node.size() >= 3) {
            try { sc.depth = node[0].as_float(); } catch (...) {}
            try { sc.width = node[1].as_float(); } catch (...) {}
            try { sc.max_channels = static_cast<int>(node[2].as_float()); } catch (...) {}
        }
        return sc;
    }

    // 从 yaml 加载模型配置（含 scales 变体解析）
    // variant_name: 期望选择的变体名（如 "n"）。为空时自动选择 yaml 中第一个变体；
    //              若 yaml 无 scales 字段（独立 depth/width 形式），则忽略变体名。
    static model_config load_from_yaml(
        const std::string& yaml_path,
        const std::string& variant_name = "")
    {
        model_config config;
        yaml_parser parser;
        
        yaml_node root;
        if (!parser.parse(yaml_path, root)) {
            print(MES::_err, "YAML解析错误: " + parser.get_error());
            return config;
        }
        
        // 读取基本参数
        if (root.has("nc")) {
            config.nc = root["nc"].as_int();
        }
        if (root.has("depth_multiple")) {
            config.depth_multiple = root["depth_multiple"].as_float();
        }
        if (root.has("width_multiple")) {
            config.width_multiple = root["width_multiple"].as_float();
        }

        // 解析 scales 字段（支持两种形态）：
        //   1) 命名变体映射 scales: { n: [d,w,m], s: [d,w,m], ... }
        //   2) 独立单一缩放 scales: [d,w,m] 或 顶层 depth_multiple/width_multiple 组合
        std::string selected_variant = variant_name;
        if (root.has("scales")) {
            const auto& scales_node = root["scales"];
            if (scales_node.is_map()) {
                // 保序遍历命名变体
                for (const auto& name : scales_node.ordered_keys()) {
                    config.scales.emplace_back(name, parse_scale_node_impl(scales_node[name]));
                }
                // 选择变体：优先按传入名，否则取第一个
                if (config.scales.empty()) {
                    config.variant_name.clear();
                } else if (selected_variant.empty()) {
                    selected_variant = config.scales.front().first;  // 默认第一个
                }
            } else if (scales_node.is_sequence()) {
                // 独立单一缩放：[depth, width, max]
                variant_scaling sc = parse_scale_node_impl(scales_node);
                config.scales.emplace_back("default", sc);
                if (selected_variant.empty()) selected_variant = "default";
            }
        }

        // 应用选中的变体缩放参数
        if (config.get_variant(selected_variant)) {
            const variant_scaling& sc = *config.get_variant(selected_variant);
            config.depth_multiple = sc.depth;
            config.width_multiple = sc.width;
            config.max_channels = sc.max_channels;
            config.variant_name = selected_variant;
        }
        // 指明变体但未找到：回退为顶层/默认参数，保留请求名便于报警
        else if (!selected_variant.empty()) {
            config.variant_name = selected_variant;
        }
        
        // 读取backbone结构
        if (root.has("backbone")) {
            const auto& backbone = root["backbone"];
            for (size_t i = 0; i < backbone.size(); ++i) {
                const auto& item = backbone[i];
                layer_config lc;
                
                // 格式: [-1, 1, Conv, [64, 3, 2]]
                lc.index = static_cast<int>(i);
                
                if (item.is_sequence() && item.size() >= 3) {
                    try {
                        // from
                        if (item[0].is_scalar()) {
                            lc.from.push_back(std::to_string(item[0].as_int()));
                        } else if (item[0].is_sequence()) {
                            for (size_t j = 0; j < item[0].size(); ++j) {
                                lc.from.push_back(std::to_string(item[0][j].as_int()));
                            }
                        }
                        
                        // 层数
                        if (item[1].is_scalar()) {
                            lc.repeats = item[1].as_int();
                        }
                        
                        // 模块类型
                        if (item[2].is_scalar()) {
                            lc.type = item[2].as_string();
                        }
                    } catch (const std::exception& e) {
                        print(MES::_err, "backbone[{}] 解析异常: {}", i, e.what());
                        continue;
                    }
                    
                    // 参数列表
                    if (item.size() >= 4) {
                        if (item[3].is_sequence()) {
                            for (size_t j = 0; j < item[3].size(); ++j) {
                                try {
                                    lc.args.push_back(item[3][j].as_int());
                                } catch (...) {
                                    lc.args.push_back(0);
                                }
                            }
                        } else if (item[3].is_scalar()) {
                            // 嵌套列表被解析为字符串 "[64, 3, 2]"
                            std::string s = item[3].as_string();
                            // 去掉首尾的 [ 和 ]
                            if (!s.empty() && s.front() == '[') s = s.substr(1);
                            if (!s.empty() && s.back() == ']') s.pop_back();
                            // 按逗号分割
                            std::stringstream ss(s);
                            std::string token;
                            while (std::getline(ss, token, ',')) {
                                // 跳过空格
                                size_t start = token.find_first_not_of(" \t");
                                size_t end = token.find_last_not_of(" \t");
                                if (start != std::string::npos) {
                                    token = token.substr(start, end - start + 1);
                                    // 尝试解析为 int
                                    try {
                                        lc.args.push_back(std::stoi(token));
                                    } catch (...) {
                                        // 非数字值（如 True/False/"nearest"），存为 0
                                        lc.args.push_back(0);
                                    }
                                }
                            }
                        }
                    }
                }
                
                config.backbone.push_back(lc);
            }
        }
        
        // 读取head结构
        if (root.has("head")) {
            const auto& head = root["head"];
            for (size_t i = 0; i < head.size(); ++i) {
                const auto& item = head[i];
                layer_config lc;
                lc.index = static_cast<int>(config.backbone.size() + i);
                
                if (item.is_sequence() && item.size() >= 3) {
                    try {
                        if (item[0].is_scalar()) {
                            lc.from.push_back(std::to_string(item[0].as_int()));
                        } else if (item[0].is_sequence()) {
                            for (size_t j = 0; j < item[0].size(); ++j) {
                                lc.from.push_back(std::to_string(item[0][j].as_int()));
                            }
                        }
                        
                        if (item[1].is_scalar()) {
                            lc.repeats = item[1].as_int();
                        }
                        
                        if (item[2].is_scalar()) {
                            lc.type = item[2].as_string();
                        }
                        
                        if (item.size() >= 4) {
                            if (item[3].is_sequence()) {
                                for (size_t j = 0; j < item[3].size(); ++j) {
                                    try {
                                        lc.args.push_back(item[3][j].as_int());
                                    } catch (...) {
                                        lc.args.push_back(0);
                                    }
                                }
                            } else if (item[3].is_scalar()) {
                                std::string s = item[3].as_string();
                                if (!s.empty() && s.front() == '[') s = s.substr(1);
                                if (!s.empty() && s.back() == ']') s.pop_back();
                                std::stringstream ss(s);
                                std::string token;
                                while (std::getline(ss, token, ',')) {
                                    size_t start = token.find_first_not_of(" \t");
                                    size_t end = token.find_last_not_of(" \t");
                                    if (start != std::string::npos) {
                                        token = token.substr(start, end - start + 1);
                                        try {
                                            lc.args.push_back(std::stoi(token));
                                        } catch (...) {
                                            lc.args.push_back(0);
                                        }
                                    }
                                }
                            }
                        }
                    } catch (const std::exception& e) {
                        print(MES::_err, "head[{}] 解析异常: {}", i, e.what());
                        continue;
                    }
                }
                
                config.head.push_back(lc);
            }
        }
        
        print(MES::_inf, "模型配置加载完成: " + std::to_string(config.nc) + 
              " 类别, backbone: " + std::to_string(config.backbone.size()) + 
              " 层, head: " + std::to_string(config.head.size()) + " 层");
        
        return config;
    }
};

} // namespace api
} // namespace network
} // namespace AI
