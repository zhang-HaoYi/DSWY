#pragma once

#include "../../config.hpp"
#include <cstddef>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

// 分配器配置
struct AllocatorConfig {
    size_t total_budget = 0;           // 总预算，0 = 无限制
    bool thread_local_cache = false;   // 是否启用线程本地缓存
};

// 核心内存分配器：管理全局内存池，提供令牌创建和全局分配
class DSWY_API MemoryAllocator {
public:
    // 初始化分配器
    static void init(const AllocatorConfig& config = {});
    // 关闭分配器，释放所有资源
    static void shutdown();

    // 创建令牌（分层）
    static MemoryToken create_token(const char* name, size_t budget);

    // 全局分配（不绑定令牌，用于临时分配）
    static void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    // 全局释放
    static void deallocate(void* ptr, size_t size);

    // 获取单例实例
    static MemoryAllocator& instance();
};

}  // namespace runtime::memory
