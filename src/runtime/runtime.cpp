#include "runtime/runtime.hpp"
#include <vector>
#include <string>
#include <unordered_map>
#include <memory>

namespace runtime {

// Runtime 内部状态
struct RuntimeState {
    RuntimeConfig config;                                              // 配置
    std::unordered_map<std::string, std::unique_ptr<memory::MemoryToken>> tokens;  // 令牌映射
    bool initialized = false;                                          // 初始化标志
};

// 获取静态状态（单例模式）
static RuntimeState& state() {
    static RuntimeState s;
    return s;
}

// 一站式初始化
void Runtime::init(const RuntimeConfig& config) {
    auto& s = state();
    s.config = config;
    s.tokens.clear();

    // 初始化内存分配器
    memory::MemoryAllocator::init({
        .total_budget = config.memory_budget,
        .thread_local_cache = config.thread_local_cache
    });

    // 预创建令牌
    for (const auto& tc : config.tokens) {
        s.tokens[tc.name] = std::make_unique<memory::MemoryToken>(tc.name, tc.budget);
    }

    s.initialized = true;
}

// 一站式关闭
void Runtime::shutdown() {
    auto& s = state();
    s.tokens.clear();
    memory::MemoryAllocator::shutdown();
    s.initialized = false;
}

// 获取内存分配器引用
memory::MemoryAllocator& Runtime::memory() {
    return memory::MemoryAllocator::instance();
}

// 获取指定名称的令牌
memory::MemoryToken& Runtime::token(const char* name) {
    auto& s = state();
    auto it = s.tokens.find(name);
    if (it == s.tokens.end()) {
        // 返回空令牌（预算为0）
        static memory::MemoryToken empty("empty", 0);
        return empty;
    }
    return *(it->second);
}

// 创建新令牌
memory::MemoryToken Runtime::create_token(const char* name, size_t budget) {
    auto& s = state();
    s.tokens[name] = std::make_unique<memory::MemoryToken>(name, budget);
    return memory::MemoryToken(name, budget);
}

}  // namespace runtime
