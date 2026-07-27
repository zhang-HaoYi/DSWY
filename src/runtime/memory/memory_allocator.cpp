#include "runtime/memory/memory_allocator.hpp"
#include <cstdlib>
#include <vector>
#include <memory>

#ifdef _WIN32
#include <malloc.h>  // _aligned_malloc / _aligned_free
#endif

namespace runtime::memory {

// 分配器内部状态
struct AllocatorState {
    AllocatorConfig config;                           // 配置
    std::vector<std::unique_ptr<MemoryToken>> tokens; // 所有令牌
    size_t total_allocated = 0;                       // 全局已分配量
    bool initialized = false;                         // 初始化标志
};

// 获取静态状态（单例模式）
static AllocatorState& state() {
    static AllocatorState s;
    return s;
}

// 初始化分配器
void MemoryAllocator::init(const AllocatorConfig& config) {
    auto& s = state();
    s.config = config;
    s.tokens.clear();
    s.total_allocated = 0;
    s.initialized = true;
}

// 关闭分配器
void MemoryAllocator::shutdown() {
    auto& s = state();
    s.tokens.clear();
    s.total_allocated = 0;
    s.initialized = false;
}

// 创建令牌
MemoryToken MemoryAllocator::create_token(const char* name, size_t budget) {
    auto& s = state();
    MemoryToken token(name, budget);
    s.tokens.push_back(std::make_unique<MemoryToken>(std::move(token)));
    // 返回一个独立的令牌副本（使用移动语义）
    return MemoryToken(name, budget);
}

// 全局分配
void* MemoryAllocator::allocate(size_t size, size_t alignment) {
    auto& s = state();
#ifdef _WIN32
    void* ptr = _aligned_malloc(size, alignment);
#else
    void* ptr = std::aligned_alloc(alignment, size);
#endif
    if (ptr) s.total_allocated += size;
    return ptr;
}

// 全局释放
void MemoryAllocator::deallocate(void* ptr, size_t size) {
    auto& s = state();
    if (ptr) {
#ifdef _WIN32
        _aligned_free(ptr);
#else
        std::free(ptr);
#endif
        s.total_allocated -= size;
    }
}

// 获取单例实例
MemoryAllocator& MemoryAllocator::instance() {
    static MemoryAllocator inst;
    return inst;
}

}  // namespace runtime::memory
