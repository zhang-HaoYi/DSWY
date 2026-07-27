#include "runtime/memory/buffer_pool.hpp"
#include <algorithm>

namespace runtime::memory {

// 构造：预分配指定数量的缓冲区
BufferPool::BufferPool(MemoryToken& token, size_t block_size, size_t initial_count)
    : token_(token), block_size_(block_size) {
    expand(initial_count);
}

// 获取缓冲区
void* BufferPool::get_buffer() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (free_list_.empty()) return nullptr;
    void* buf = free_list_.back();
    free_list_.pop_back();
    return buf;
}

// 释放缓冲区
void BufferPool::release_buffer(void* ptr) {
    if (ptr) {
        std::lock_guard<std::mutex> lock(mtx_);
        free_list_.push_back(ptr);
    }
}

// 扩展池：向令牌申请新缓冲区
void BufferPool::expand(size_t additional_count) {
    for (size_t i = 0; i < additional_count; ++i) {
        void* buf = token_.allocate(block_size_);
        if (!buf) break;  // 预算不足，停止扩展
        std::lock_guard<std::mutex> lock(mtx_);
        free_list_.push_back(buf);
        total_blocks_++;
    }
}

// 获取总块数（线程安全快照）
size_t BufferPool::total_blocks() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return total_blocks_;
}

// 获取可用块数（线程安全快照）
size_t BufferPool::available_blocks() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return free_list_.size();
}

// 析构：释放所有缓冲区
BufferPool::~BufferPool() {
    std::lock_guard<std::mutex> lock(mtx_);
    for (void* buf : free_list_) {
        token_.deallocate(buf, block_size_);
    }
}

}  // namespace runtime::memory
