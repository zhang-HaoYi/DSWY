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

// 特化 std::allocator_traits，绕过 MSVC rebind 机制的 SFINAE 兼容问题
namespace std {
template <typename T, size_t Alignment>
struct allocator_traits<AI::network::core::aligned_allocator<T, Alignment>> {
    using allocator_type = AI::network::core::aligned_allocator<T, Alignment>;
    using value_type = T;
    using pointer = T*;
    using const_pointer = const T*;
    using size_type = size_t;
    using difference_type = ptrdiff_t;

    template <typename U>
    using rebind_alloc = AI::network::core::aligned_allocator<U, Alignment>;

    static pointer allocate(allocator_type& a, size_t n) { return a.allocate(n); }
    static void deallocate(allocator_type& a, pointer p, size_t) { a.deallocate(p, 0); }

    static size_type max_size(const allocator_type&) noexcept {
        return size_type(-1) / sizeof(T);
    }

    template <typename U, typename... Args>
    static void construct(allocator_type&, U* p, Args&&... args) {
        ::new (static_cast<void*>(p)) U(static_cast<Args&&>(args)...);
    }

    template <typename U>
    static void destroy(allocator_type&, U* p) { p->~U(); }

    static allocator_type select_on_container_move_construction(const allocator_type& a) noexcept {
        return a;
    }

    static constexpr bool propagate_on_container_move_assignment = true;
    static constexpr bool propagate_on_container_swap = true;
    static constexpr bool is_always_equal = false;
};
} // namespace std
