#pragma once
#include <vector>
#include <new>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

// 类型安全的固定大小对象池
// 适用于频繁创建/销毁的小对象（如 task_token、json_node）
template<typename T>
class TypedPool {
public:
    // 构造：绑定令牌，指定初始对象数
    TypedPool(MemoryToken& token, size_t initial_count = 64)
        : token_(token) {
        expand(initial_count);
    }

    // 创建对象（使用完美转发），池满时自动扩展
    template<typename... Args>
    T* create(Args&&... args) {
        if (free_list_.empty()) {
            expand(4);  // 自动扩展 4 个对象
            if (free_list_.empty()) return nullptr;  // 预算不足
        }
        void* mem = free_list_.back();
        free_list_.pop_back();
        return new (mem) T(std::forward<Args>(args)...);
    }

    // 销毁对象
    void destroy(T* ptr) {
        if (ptr) {
            ptr->~T();
            free_list_.push_back(ptr);
        }
    }

    // 获取总对象数
    size_t total_objects() const { return total_objects_; }
    // 获取可用对象数
    size_t available_objects() const { return free_list_.size(); }

    // 析构：释放所有内存
    ~TypedPool() {
        for (T* obj : free_list_) {
            token_.deallocate(obj, sizeof(T));
        }
    }

private:
    // 扩展池：向令牌申请新对象内存
    void expand(size_t count) {
        for (size_t i = 0; i < count; ++i) {
            void* mem = token_.allocate(sizeof(T), alignof(T));
            if (!mem) break;  // 预算不足
            free_list_.push_back(static_cast<T*>(mem));
            total_objects_++;
        }
    }

    MemoryToken& token_;            // 绑定的令牌
    std::vector<T*> free_list_;     // 空闲对象列表
    size_t total_objects_ = 0;      // 总对象数
};

}  // namespace runtime::memory
