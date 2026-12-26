#pragma once

#include "../../config.hpp"
#include <cstddef>
#include <vector>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

// Arena 作用域分配器：提供批量分配-批量释放的语义
// 适用于单次推理/训练中频繁分配小对象的场景，避免逐个释放的开销
class DSWY_API Arena {
public:
    // 构造：绑定令牌，指定初始块大小
    Arena(MemoryToken& token, size_t initial_size = 64 * 1024);

    // 分配内存（不单独释放，批量释放）
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    // 重置 arena（批量释放，但不归还内存给系统）
    void reset();

    // 获取已使用量
    size_t used() const { return used_; }
    // 获取总容量
    size_t capacity() const { return capacity_; }

    // 析构：释放所有内存
    ~Arena();

private:
    MemoryToken& token_;            // 绑定的令牌
    std::vector<void*> blocks_;     // 已分配的内存块列表
    size_t block_size_;             // 当前块大小
    size_t used_ = 0;               // 已使用量
    size_t capacity_ = 0;           // 总容量
    void* current_block_ = nullptr; // 当前使用的内存块
    size_t current_offset_ = 0;     // 当前块内的偏移量
};

}  // namespace runtime::memory
