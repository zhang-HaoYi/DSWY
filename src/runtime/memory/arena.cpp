#include "runtime/memory/arena.hpp"
#include <algorithm>
#include <cstdint>

namespace runtime::memory {

// 构造：分配初始内存块
Arena::Arena(MemoryToken& token, size_t initial_size)
    : token_(token), block_size_(initial_size) {
    current_block_ = token_.allocate(block_size_);
    if (current_block_) {
        blocks_.push_back(current_block_);
        capacity_ = block_size_;
    }
}

// 分配内存：从当前块中分配，块不足时申请新块
void* Arena::allocate(size_t size, size_t alignment) {
    // 对齐当前偏移量
    uintptr_t ptr = reinterpret_cast<uintptr_t>(current_block_) + current_offset_;
    uintptr_t aligned = (ptr + alignment - 1) & ~(alignment - 1);
    size_t padding = aligned - ptr;

    // 当前块空间不足，申请新块
    if (current_offset_ + padding + size > block_size_) {
        block_size_ = std::max(block_size_, size + alignment);
        current_block_ = token_.allocate(block_size_);
        if (!current_block_) return nullptr;
        blocks_.push_back(current_block_);
        capacity_ += block_size_;
        current_offset_ = 0;
        ptr = reinterpret_cast<uintptr_t>(current_block_);
        aligned = (ptr + alignment - 1) & ~(alignment - 1);
        padding = aligned - ptr;
    }

    void* result = reinterpret_cast<void*>(aligned);
    current_offset_ += padding + size;
    used_ += padding + size;
    return result;
}

// 重置：重置偏移量，但不释放内存
void Arena::reset() {
    current_offset_ = 0;
    used_ = 0;
}

// 析构：释放所有内存块
Arena::~Arena() {
    for (void* block : blocks_) {
        token_.deallocate(block, block_size_);
    }
}

}  // namespace runtime::memory
