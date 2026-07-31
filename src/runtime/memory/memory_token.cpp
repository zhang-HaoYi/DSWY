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
      mtx_(std::move(other.mtx_)),
      parent_(other.parent_),
      live_allocs_(std::move(other.live_allocs_)) {
    other.parent_ = nullptr;
    other.mtx_ = std::make_unique<std::mutex>();  // 保证被移动对象析构安全
}

// 移动赋值运算符
MemoryToken& MemoryToken::operator=(MemoryToken&& other) noexcept {
    if (this != &other) {
        name_ = std::move(other.name_);
        budget_ = other.budget_;
        allocated_ = other.allocated_;
        mtx_ = std::move(other.mtx_);
        parent_ = other.parent_;
        live_allocs_ = std::move(other.live_allocs_);
        other.parent_ = nullptr;
        other.mtx_ = std::make_unique<std::mutex>();  // 保证被移动对象析构安全
    }
    return *this;
}

// 创建子令牌，预算从父令牌扣除
MemoryToken MemoryToken::create_child(const char* name, size_t budget) {
    std::lock_guard<std::mutex> lock(*mtx_);
    size_t avail = budget_ - allocated_;
    if (budget > avail) {
        budget = avail;
    }
    MemoryToken child(name, budget);
    child.parent_ = this;
    allocated_ += child.budget();
    return child;
}

// 分配内存，检查预算限制，追踪活跃分配
void* MemoryToken::allocate(size_t size, size_t alignment) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (size > budget_ - allocated_) return nullptr;
#ifdef _WIN32
    void* ptr = _aligned_malloc(size, alignment);
#else
    void* ptr = std::aligned_alloc(alignment, size);
#endif
    if (ptr) {
        allocated_ += size;
        live_allocs_[ptr] = size;
    }
    return ptr;
}

// 释放内存，移除活跃分配追踪，归还预算
void MemoryToken::deallocate(void* ptr, size_t size) {
    if (ptr) {
        {
            std::lock_guard<std::mutex> lock(*mtx_);
            live_allocs_.erase(ptr);
            allocated_ -= size;
        }
#ifdef _WIN32
        _aligned_free(ptr);
#else
        std::free(ptr);
#endif
    }
}

// 扩容预算，空间不够时向父令牌级联请求
bool MemoryToken::expand_budget(size_t extra) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (!parent_) {
        budget_ += extra;
        return true;
    }
    if (parent_->give_budget_to(extra)) {
        budget_ += extra;
        return true;
    }
    return false;
}

// 供子令牌调用：从本令牌拨出 extra 预算给子令牌
bool MemoryToken::give_budget_to(size_t extra) {
    std::lock_guard<std::mutex> lock(*mtx_);
    size_t avail = budget_ - allocated_;
    if (avail >= extra) {
        allocated_ += extra;
        return true;
    }
    size_t deficit = extra - avail;
    if (parent_) {
        if (parent_->give_budget_to(deficit)) {
            budget_ += deficit;
            allocated_ += extra;
            return true;
        }
    }
    return false;
}

// 供子令牌析构时调用：归还预算
void MemoryToken::reclaim_budget(size_t amount) {
    std::lock_guard<std::mutex> lock(*mtx_);
    allocated_ -= amount;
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

// 析构函数：强制释放所有活跃内存，归还预算给父令牌
MemoryToken::~MemoryToken() {
    {
        std::lock_guard<std::mutex> lock(*mtx_);
        for (auto& [ptr, sz] : live_allocs_) {
#ifdef _WIN32
            _aligned_free(ptr);
#else
            std::free(ptr);
#endif
        }
        live_allocs_.clear();
    }
    if (parent_) {
        parent_->reclaim_budget(budget_);
    }
}

}  // namespace runtime::memory
