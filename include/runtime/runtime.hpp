#pragma once

#include "../config.hpp"
#include "runtime/runtime_config.hpp"
#include "runtime/memory/memory_allocator.hpp"

namespace runtime {

// Runtime 统一入口：协调线程池和内存池的初始化/关闭
class DSWY_API Runtime {
public:
    // 一站式初始化
    static void init(const RuntimeConfig& config = {});
    // 一站式关闭
    static void shutdown();

    // 获取内存分配器引用
    static memory::MemoryAllocator& memory();

    // 获取指定名称的令牌
    static memory::MemoryToken& token(const char* name);
    // 创建新令牌
    static memory::MemoryToken create_token(const char* name, size_t budget);
};

}  // namespace runtime
