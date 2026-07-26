#include "runtime/memory/memory_token.hpp"
#include <cstdlib>
#include <algorithm>

#ifdef _WIN32
#include <malloc.h>  // _aligned_malloc / _aligned_free
#endif

namespace runtime::memory {

// 使用名称创建令牌
MemoryToken::MemoryToken(const char* name, size_t budget)
    : name_(name), budget_(budget) {}

// 创建子令牌，预算从父令牌扣除
MemoryToken MemoryToken::create_child(const char* name, size_t budget) {
    // 子令牌预算不能超过父令牌可用量
    if (budget > available()) {
        budget = available();
    }
    MemoryToken child(name, budget);
    allocated_ += child.budget();
    return child;
}

// 分配内存，检查预算限制
void* MemoryToken::allocate(size_t size, size_t alignment) {
    if (size > available()) return nullptr;
#ifdef _WIN32
    void* ptr = _aligned_malloc(size, alignment);
#else
    void* ptr = std::aligned_alloc(alignment, size);
#endif
    if (ptr) allocated_ += size;
    return ptr;
}

// 释放内存，归还预算
void MemoryToken::deallocate(void* ptr, size_t size) {
    if (ptr) {
#ifdef _WIN32
        _aligned_free(ptr);
#else
        std::free(ptr);
#endif
        allocated_ -= size;
    }
}

// 析构函数
MemoryToken::~MemoryToken() {
    // 释放所有分配的内存
}

}  // namespace runtime::memory
