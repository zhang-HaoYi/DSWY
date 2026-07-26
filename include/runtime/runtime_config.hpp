#pragma once
#include <cstddef>
#include <vector>

namespace runtime {

// Runtime 配置
struct RuntimeConfig {
    // 线程池配置
    size_t core_threads = 0;           // 核心线程数，0 = 硬件线程数
    bool allow_expand = true;          // 是否允许扩展
    size_t max_threads = 0;            // 最大线程数，0 = core_threads * 2

    // 内存池配置
    size_t memory_budget = 0;          // 内存预算，0 = 无限制
    bool thread_local_cache = false;   // 是否启用线程本地缓存

    // 预创建令牌配置
    struct TokenConfig {
        const char* name;              // 令牌名称
        size_t budget;                 // 令牌预算
    };
    std::vector<TokenConfig> tokens;   // 预创建令牌列表
};

}  // namespace runtime
