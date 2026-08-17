// aligned_allocator.h - 32字节对齐内存分配器
// 解决MSVC std::vector仅保证16字节对齐，无法安全使用AVX2对齐指令的问题
//
// 用法：
//   core::aligned_vector<float> buf(1024);  // 32字节对齐的float向量
//   // 可直接传给 _mm256_load_ps / _mm256_store_ps

#pragma once

#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

namespace AI {
namespace network {
namespace core {

// 32字节对齐分配器模板
// Alignment 默认为32（AVX2 __m256 要求）
template <typename T, size_t Alignment = 32>
class aligned_allocator {
public:
    using value_type = T;
    using size_type = size_t;
    using difference_type = ptrdiff_t;
    using pointer = T*;
    using const_pointer = const T*;
    using reference = T&;
    using const_reference = const T&;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    using is_always_equal = std::true_type;

    template <typename U>
    struct rebind {
        using other = aligned_allocator<U, Alignment>;
    };

    aligned_allocator() noexcept = default;

    template <typename U>
    aligned_allocator(const aligned_allocator<U, Alignment>&) noexcept {}

    T* allocate(size_t n) {
        if (n == 0) return nullptr;
        void* ptr = nullptr;
#ifdef _WIN32
        ptr = _aligned_malloc(n * sizeof(T), Alignment);
        if (!ptr) throw std::bad_alloc();
#else
        if (posix_memalign(&ptr, Alignment, n * sizeof(T)) != 0) {
            throw std::bad_alloc();
        }
#endif
        return static_cast<T*>(ptr);
    }

    void deallocate(T* ptr, size_t) noexcept {
#ifdef _WIN32
        _aligned_free(ptr);
#else
        free(ptr);
#endif
    }

    template <typename U>
    bool operator==(const aligned_allocator<U, Alignment>&) const noexcept { return true; }

    template <typename U>
    bool operator!=(const aligned_allocator<U, Alignment>&) const noexcept { return false; }
};

// 便捷类型别名：32字节对齐的 float 向量
template <typename T>
using aligned_vector = std::vector<T, aligned_allocator<T, 32>>;

} // namespace core
} // namespace network
} // namespace AI
