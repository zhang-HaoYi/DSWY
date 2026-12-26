#pragma once

#include "../../config.hpp"
#include <cstddef>
#include <vector>
#include <mutex>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

// 缓冲区池：提供固定大小块的分配/释放
// 适用于 AI 训练等需要频繁分配相同大小缓冲区的场景
// 线程安全：所有公开方法都使用互斥锁保护
class DSWY_API BufferPool {
public:
    // 构造：绑定令牌，指定块大小和初始数量
    BufferPool(MemoryToken& token, size_t block_size, size_t initial_count = 0);

    // 获取缓冲区，失败返回 nullptr
    void* get_buffer();
    // 释放缓冲区
    void  release_buffer(void* ptr);

    // 扩展池（物理内存充足时允许）
    void expand(size_t additional_count);

    // 获取块大小
    size_t block_size() const { return block_size_; }
    // 获取总块数
    size_t total_blocks() const;
    // 获取可用块数
    size_t available_blocks() const;

    // 析构：释放所有缓冲区
    ~BufferPool();

private:
    MemoryToken& token_;            // 绑定的令牌
    size_t block_size_;             // 块大小
    size_t total_blocks_ = 0;       // 总块数
    std::vector<void*> free_list_;  // 空闲列表
    mutable std::mutex mtx_;        // 保护 free_list_ 和 total_blocks_ 的互斥锁
};

}  // namespace runtime::memory
