// third_party_review.h - 第三方库评审机制
// 严格控制第三方库的引入
//
// 功能：
// - 第三方库申请与评审
// - 必要性评估
// - 安全性检查
// - 自有实现替代方案评估

#pragma once

#include "compatible_base.h"
#include <ctime>
#include <mutex>

namespace AI {
namespace network {
namespace compatible {

// 评审状态枚举
enum class review_status {
    PENDING,        // 待评审
    UNDER_REVIEW,   // 评审中
    APPROVED,       // 已批准
    REJECTED,       // 已拒绝
    DEFERRED        // 延期评审
};

// 评审状态转字符串
inline std::string review_status_to_string(review_status status) {
    switch (status) {
        case review_status::PENDING:      return "待评审";
        case review_status::UNDER_REVIEW: return "评审中";
        case review_status::APPROVED:     return "已批准";
        case review_status::REJECTED:     return "已拒绝";
        case review_status::DEFERRED:     return "延期评审";
        default: return "未知";
    }
}

// 评审维度结构
struct review_criteria {
    bool necessity = false;             // 必要性：是否确实需要
    bool security = false;              // 安全性：是否存在安全风险
    bool maintainability = false;       // 可维护性：维护成本评估
    bool license_compatible = false;    // 许可证兼容性
    bool performance_impact = false;    // 性能影响
    int overall_score = 0;              // 综合评分 (0-100)
    std::string notes;                  // 评审备注
    
    // 计算综合评分
    void calculate_score() {
        int score = 0;
        if (necessity) score += 25;
        if (security) score += 25;
        if (maintainability) score += 20;
        if (license_compatible) score += 15;
        if (performance_impact) score += 15;
        overall_score = score;
    }
};

// 第三方库申请结构
struct third_party_request {
    std::string library_name;           // 库名称
    std::string version;                // 版本
    std::string purpose;                // 用途说明
    std::string alternative;            // 自有实现替代方案
    int implementation_cost = 5;        // 自有实现成本 (1-10)
    review_criteria criteria;           // 评审标准
    review_status status = review_status::PENDING;  // 当前状态
    std::string reviewer;               // 评审人
    std::time_t submit_time = 0;        // 提交时间
    std::time_t review_time = 0;        // 评审时间
    
    // 生成申请摘要
    std::string summary() const {
        return library_name + " v" + version + 
               " [" + review_status_to_string(status) + "]" +
               " - " + purpose;
    }
};

// 已集成库清单
struct integrated_library {
    std::string name;
    std::string version;
    std::string purpose;
    std::string header_path;
    bool is_required = true;
};

// 第三方库评审类
class third_party_review {
public:
    third_party_review() {
        initialize_integrated_libraries();
    }
    
    // 提交评审申请
    void submit_request(const third_party_request& request) {
        std::lock_guard<std::mutex> lock(mtx_);
        third_party_request req = request;
        req.submit_time = std::time(nullptr);
        req.status = review_status::PENDING;
        requests_[req.library_name] = req;
    }
    
    // 执行评审
    review_status review(const std::string& library_name) {
        auto it = requests_.find(library_name);
        if (it == requests_.end()) {
            return review_status::PENDING;
        }
        
        auto& req = it->second;
        req.status = review_status::UNDER_REVIEW;
        
        // 检查是否已集成
        if (is_integrated(library_name)) {
            req.status = review_status::APPROVED;
            req.criteria.notes = "已集成到项目中";
            req.review_time = std::time(nullptr);
            return req.status;
        }
        
        // 执行各项评审
        req.criteria.necessity = assess_necessity(req);
        req.criteria.security = assess_security(req);
        req.criteria.maintainability = assess_maintainability(req);
        req.criteria.license_compatible = check_license_compatibility(req);
        req.criteria.performance_impact = assess_performance_impact(req);
        req.criteria.calculate_score();
        
        // 根据评分决定结果
        if (req.criteria.overall_score >= 70) {
            req.status = review_status::APPROVED;
        } else if (req.criteria.overall_score >= 50) {
            req.status = review_status::DEFERRED;
        } else {
            req.status = review_status::REJECTED;
        }
        
        req.review_time = std::time(nullptr);
        return req.status;
    }
    
    // 检查是否可以使用
    bool can_use(const std::string& library_name) {
        std::lock_guard<std::mutex> lock(mtx_);
        // 检查是否已集成
        if (is_integrated(library_name)) {
            return true;
        }
        
        // 检查评审状态
        auto it = requests_.find(library_name);
        if (it != requests_.end()) {
            return it->second.status == review_status::APPROVED;
        }
        
        return false;
    }
    
    // 获取替代方案
    std::string get_alternative(const std::string& library_name) {
        auto it = requests_.find(library_name);
        if (it != requests_.end() && !it->second.alternative.empty()) {
            return it->second.alternative;
        }
        
        // 默认替代方案
        static const std::map<std::string, std::string> defaults = {
            {"yaml-cpp", "自有轻量级YAML解析器"},
            {"protobuf", "自有二进制序列化模块"},
            {"abseil", "使用C++17标准库替代"}
        };
        
        auto default_it = defaults.find(library_name);
        if (default_it != defaults.end()) {
            return default_it->second;
        }
        
        return "无替代方案";
    }
    
    // 检查是否已集成
    bool is_integrated(const std::string& library_name) {
        for (const auto& lib : integrated_libraries_) {
            if (lib.name == library_name) {
                return true;
            }
        }
        return false;
    }
    
    // 获取已集成库信息
    const integrated_library* get_integrated_info(const std::string& name) {
        for (const auto& lib : integrated_libraries_) {
            if (lib.name == name) {
                return &lib;
            }
        }
        return nullptr;
    }
    
    // 生成评审报告
    std::string generate_review_report() {
        std::ostringstream oss;
        
        oss << "第三方库评审报告\n";
        oss << "================\n\n";
        
        // 已集成库
        oss << "已集成库:\n";
        for (const auto& lib : integrated_libraries_) {
            oss << "  - " << lib.name << " v" << lib.version;
            oss << " [" << (lib.is_required ? "必需" : "可选") << "]";
            oss << " - " << lib.purpose << "\n";
        }
        
        // 待评审库
        oss << "\n待评审库:\n";
        for (const auto& pair : requests_) {
            oss << "  - " << pair.second.summary() << "\n";
            oss << "    评分: " << pair.second.criteria.overall_score << "/100\n";
            if (!pair.second.criteria.notes.empty()) {
                oss << "    备注: " << pair.second.criteria.notes << "\n";
            }
        }
        
        return oss.str();
    }
    
    // 获取所有请求
    const std::map<std::string, third_party_request>& get_all_requests() const {
        return requests_;
    }
    
    // 获取已集成库列表
    const std::vector<integrated_library>& get_integrated_libraries() const {
        return integrated_libraries_;
    }
    
private:
    std::mutex mtx_;
    std::map<std::string, third_party_request> requests_;
    std::vector<integrated_library> integrated_libraries_;
    
    // 初始化已集成库清单
    void initialize_integrated_libraries() {
        integrated_libraries_ = {
            {"nlohmann/json", "3.x", "JSON序列化", 
             "nlohmann/json.hpp", true},
            {"OpenCV", "4.x", "图像处理", 
             "opencv2/opencv.hpp", true}
        };
    }
    
    // 评估必要性
    bool assess_necessity(const third_party_request& req) {
        // 如果自有实现成本很高(>=8)，则认为有必要
        if (req.implementation_cost >= 8) {
            return true;
        }
        
        // 检查是否有核心功能依赖
        static const std::vector<std::string> core_deps = {
            "nlohmann/json", "OpenCV"
        };
        
        for (const auto& dep : core_deps) {
            if (req.library_name == dep) {
                return true;
            }
        }
        
        return false;
    }
    
    // 评估安全性
    bool assess_security(const third_party_request& req) {
        // 已知安全的库
        static const std::vector<std::string> safe_libs = {
            "nlohmann/json", "yaml-cpp", "fmt", "spdlog"
        };
        
        for (const auto& lib : safe_libs) {
            if (req.library_name == lib) {
                return true;
            }
        }
        
        // 默认需要进一步评估
        return false;
    }
    
    // 评估可维护性
    bool assess_maintainability(const third_party_request& req) {
        // 流行的、维护活跃的库
        static const std::vector<std::string> maintained_libs = {
            "nlohmann/json", "OpenCV", "yaml-cpp", "fmt", 
            "spdlog", "eigen", "boost"
        };
        
        for (const auto& lib : maintained_libs) {
            if (req.library_name == lib) {
                return true;
            }
        }
        
        return false;
    }
    
    // 检查许可证兼容性
    bool check_license_compatibility(const third_party_request& req) {
        // MIT、BSD、Apache 2.0 兼容
        static const std::vector<std::string> compatible_libs = {
            "nlohmann/json", "OpenCV", "yaml-cpp", "fmt", 
            "spdlog", "eigen"
        };
        
        for (const auto& lib : compatible_libs) {
            if (req.library_name == lib) {
                return true;
            }
        }
        
        return false;
    }
    
    // 评估性能影响
    bool assess_performance_impact(const third_party_request& req) {
        // 轻量级库，性能影响小
        static const std::vector<std::string> lightweight_libs = {
            "nlohmann/json", "yaml-cpp", "fmt", "spdlog"
        };
        
        for (const auto& lib : lightweight_libs) {
            if (req.library_name == lib) {
                return true;
            }
        }
        
        // OpenCV虽然大，但性能优化好
        if (req.library_name == "OpenCV") {
            return true;
        }
        
        return false;
    }
};

} // namespace compatible
} // namespace network
} // namespace AI
