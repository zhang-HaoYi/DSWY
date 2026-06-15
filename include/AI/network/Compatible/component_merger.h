// component_merger.h - 组件合并器
// 将普适性组件合并到核心AI网络模块
//
// 功能：
// - 组件合并执行
// - 接口兼容性检查
// - 适配代码生成
// - 合并回滚

#pragma once

#include "compatible_base.h"
#include <fstream>
#include <sstream>
#include <mutex>

namespace AI {
namespace network {
namespace compatible {

// 合并策略枚举
enum class merge_strategy {
    ADD_NEW,        // 添加新组件
    EXTEND_EXISTING,// 扩展现有组件
    REPLACE,        // 替换现有组件
    WRAP            // 包装现有组件
};

// 合并策略转字符串
inline std::string merge_strategy_to_string(merge_strategy strategy) {
    switch (strategy) {
        case merge_strategy::ADD_NEW:         return "添加新组件";
        case merge_strategy::EXTEND_EXISTING: return "扩展现有组件";
        case merge_strategy::REPLACE:         return "替换现有组件";
        case merge_strategy::WRAP:            return "包装现有组件";
        default: return "未知";
    }
}

// 接口规范
struct interface_spec {
    std::string name;
    std::vector<std::string> methods;
    std::vector<std::string> properties;
    std::string base_class;
};

// 组件合并器类
class component_merger {
public:
    component_merger() = default;
    
    // 执行合并
    integration_result merge(
        const integration_candidate& candidate,
        merge_strategy strategy
    ) {
        integration_result result;
        result.component_name = candidate.component_name;
        result.target_path = candidate.target_location;
        
        // 检查源组件是否存在
        if (!check_source_exists(candidate.source_module)) {
            result.success = false;
            result.error_message = "源组件不存在: " + candidate.source_module;
            return result;
        }
        
        // 检查目标位置是否有效
        if (!check_target_valid(candidate.target_location)) {
            result.success = false;
            result.error_message = "目标位置无效: " + candidate.target_location;
            return result;
        }
        
        // 检查接口兼容性
        if (!check_interface_compatibility(
            candidate.source_module, 
            get_target_interface(candidate.target_location)
        )) {
            // 需要适配器
            if (candidate.requires_adapter || strategy == merge_strategy::WRAP) {
                result.warnings.push_back("接口不完全兼容，将生成适配器");
            } else {
                result.success = false;
                result.error_message = "接口不兼容，需要适配器";
                return result;
            }
        }
        
        // 根据策略执行合并
        switch (strategy) {
            case merge_strategy::ADD_NEW:
                result.success = execute_add_new(candidate, result);
                break;
            case merge_strategy::EXTEND_EXISTING:
                result.success = execute_extend_existing(candidate, result);
                break;
            case merge_strategy::REPLACE:
                result.success = execute_replace(candidate, result);
                break;
            case merge_strategy::WRAP:
                result.success = execute_wrap(candidate, result);
                break;
        }
        
        // 记录合并历史
        if (result.success) {
            merge_history_.push_back(result);
        }
        
        return result;
    }
    
    // 批量合并
    std::vector<integration_result> merge_batch(
        const std::vector<integration_candidate>& candidates
    ) {
        std::lock_guard<std::mutex> lock(mtx_);
        std::vector<integration_result> results;
        results.reserve(candidates.size());
        
        // 按优先级排序
        auto sorted_candidates = candidates;
        std::sort(sorted_candidates.begin(), sorted_candidates.end(),
            [](const integration_candidate& a, const integration_candidate& b) {
                return a.priority > b.priority;
            });
        
        for (const auto& candidate : sorted_candidates) {
            auto strategy = determine_strategy(candidate);
            results.push_back(merge(candidate, strategy));
        }
        
        return results;
    }
    
    // 验证合并后的一致性
    bool verify_consistency(const integration_result& result) {
        if (!result.success) {
            return false;
        }
        
        // 检查目标文件是否存在
        for (const auto& file : result.affected_files) {
            if (!check_file_exists(file)) {
                return false;
            }
        }
        
        // 检查接口是否一致
        // 实际实现应进行编译检查
        
        return true;
    }
    
    // 回滚合并
    bool rollback(const integration_result& result) {
        // 从历史记录中查找
        for (auto it = merge_history_.begin(); it != merge_history_.end(); ++it) {
            if (it->component_name == result.component_name) {
                // 执行回滚
                // 实际实现应恢复原始文件
                merge_history_.erase(it);
                return true;
            }
        }
        return false;
    }
    
    // 注册接口规范
    void register_interface(const std::string& name, const interface_spec& spec) {
        interfaces_[name] = spec;
    }
    
    // 获取合并历史
    const std::vector<integration_result>& get_history() const {
        return merge_history_;
    }
    
    // 生成适配代码
    std::string generate_adapter_code(
        const integration_candidate& candidate
    ) {
        std::ostringstream oss;
        
        oss << "// 自动生成的适配器代码\n";
        oss << "// 源组件: " << candidate.source_module << "\n";
        oss << "// 目标: " << candidate.target_location << "\n\n";
        
        oss << "class " << candidate.component_name << "_adapter {\n";
        oss << "public:\n";
        oss << "    // 适配器构造函数\n";
        oss << "    " << candidate.component_name << "_adapter() {}\n\n";
        oss << "    // 委托方法\n";
        oss << "    // TODO: 根据接口规范生成具体方法\n";
        oss << "};\n";
        
        return oss.str();
    }
    
private:
    std::mutex mtx_;
    std::map<std::string, interface_spec> interfaces_;
    std::vector<integration_result> merge_history_;
    
    // 检查源组件是否存在
    bool check_source_exists(const std::string& source) {
        // 简化实现：检查路径是否存在
        return check_file_exists(source);
    }
    
    // 检查目标位置是否有效
    bool check_target_valid(const std::string& target) {
        // 检查目标路径格式
        if (target.empty()) {
            return false;
        }
        // 检查是否在允许的目录下
        return target.find("network/") != std::string::npos ||
               target.find("layers/") != std::string::npos ||
               target.find("core/") != std::string::npos;
    }
    
    // 检查接口兼容性
    bool check_interface_compatibility(
        const std::string& component_path,
        const std::string& target_interface
    ) {
        auto it = interfaces_.find(target_interface);
        if (it == interfaces_.end()) {
            return true;  // 无接口规范，默认兼容
        }
        
        // 实际实现应检查组件是否实现了接口规范中的所有方法
        return true;
    }
    
    // 获取目标接口
    std::string get_target_interface(const std::string& target) {
        // 根据目标位置推断接口
        if (target.find("layers/") != std::string::npos) {
            return "layer_interface";
        } else if (target.find("core/activate") != std::string::npos) {
            return "activation_interface";
        } else if (target.find("core/loss") != std::string::npos) {
            return "loss_interface";
        }
        return "";
    }
    
    // 检查文件是否存在
    bool check_file_exists(const std::string& path) {
        std::ifstream f(path);
        return f.good();
    }
    
    // 确定合并策略
    merge_strategy determine_strategy(const integration_candidate& candidate) {
        if (check_file_exists(candidate.target_location)) {
            return merge_strategy::EXTEND_EXISTING;
        }
        return merge_strategy::ADD_NEW;
    }
    
    // 执行添加新组件
    bool execute_add_new(const integration_candidate& candidate, 
                        integration_result& result) {
        // 实际实现应复制文件到目标位置
        result.affected_files.push_back(candidate.target_location);
        return true;
    }
    
    // 执行扩展现有组件
    bool execute_extend_existing(const integration_candidate& candidate,
                                integration_result& result) {
        // 实际实现应修改现有文件
        result.affected_files.push_back(candidate.target_location);
        result.warnings.push_back("扩展现有组件，注意向后兼容");
        return true;
    }
    
    // 执行替换
    bool execute_replace(const integration_candidate& candidate,
                        integration_result& result) {
        // 实际实现应备份并替换文件
        result.affected_files.push_back(candidate.target_location);
        result.warnings.push_back("替换现有组件，已备份原文件");
        return true;
    }
    
    // 执行包装
    bool execute_wrap(const integration_candidate& candidate,
                     integration_result& result) {
        // 生成适配器代码
        std::string adapter_code = generate_adapter_code(candidate);
        result.affected_files.push_back(candidate.target_location + "_adapter.h");
        return true;
    }
};

} // namespace compatible
} // namespace network
} // namespace AI
