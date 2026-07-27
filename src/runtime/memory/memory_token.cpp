#include "runtime/memory/memory_token.hpp"
#include <cstdlib>
#include <algorithm>

#ifdef _WIN32
#include <malloc.h>  // _aligned_malloc / _aligned_free
#endif

namespace runtime::memory {

// 使用名称创建令牌
MemoryToken::MemoryToken(const char* name, size_t budget)
    : name_(name), budget_(budget), mtx_(std::make_unique<std::mutex>()) {}

// 移动构造函数
MemoryToken::MemoryToken(MemoryToken&& other) noexcept
    : name_(std::move(other.name_)),
      budget_(other.budget_),
      allocated_(other.allocated_),
      mtx_(std::move(other.mtx_)) {}

// 移动赋值运算符
MemoryToken& MemoryToken::operator=(MemoryToken&& other) noexcept {
    if (this != &other) {
        name_ = std::move(other.name_);
        budget_ = other.budget_;
        allocated_ = other.allocated_;
        mtx_ = std::move(other.mtx_);
    }
    return *this;
}

// 创建子令牌，预算从父令牌扣除
MemoryToken MemoryToken::create_child(const char* name, size_t budget) {
    std::lock_guard<std::mutex> lock(*mtx_);
    // 子令牌预算不能超过父令牌可用量
    size_t avail = budget_ - allocated_;
    if (budget > avail) {
        budget = avail;
    }
    MemoryToken child(name, budget);
    allocated_ += child.budget();
    return child;
}

// 分配内存，检查预算限制
void* MemoryToken::allocate(size_t size, size_t alignment) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (size > budget_ - allocated_) return nullptr;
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
        std::lock_guard<std::mutex> lock(*mtx_);
        allocated_ -= size;
    }
}

// 获取已分配量（线程安全快照）
size_t MemoryToken::allocated() const {
    std::lock_guard<std::mutex> lock(*mtx_);
    return allocated_;
}

// 获取可用量
size_t MemoryToken::available() const {
    std::lock_guard<std::mutex> lock(*mtx_);
    return budget_ - allocated_;
}

// 析构函数
MemoryToken::~MemoryToken() {
    // 释放所有分配的内存
}

}  // namespace runtime::memory
