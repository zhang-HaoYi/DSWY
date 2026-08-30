// aligned_allocator.h - 运行时动态对齐内存分配器
//
// 解决 std::vector 仅保证 16 字节对齐，无法安全使用 AVX2/AVX-512 对齐指令的问题。
//
// 设计：
// - aligned_allocator<T> 的 allocate() 在每次调用时查询 current_alignment() 全局函数
// - CPUDispatch::init() 根据 CPU 指令集设置对齐值（AVX-512=64, AVX2=32, SSE=16）
// - _aligned_malloc/_aligned_free 不需要传入 alignment 参数用于释放，所以 deallocate 无需额外存储
// - std::vector<T, aligned_allocator<T>> 的类型在编译期固定，但对齐值在运行时确定

#pragma once

#include <cstdlib>
#include <cstddef>
#include <new>
#include <vector>

namespace AI::neural_network::core {

// ─── 全局对齐值管理 ───

// 当前对齐值（由 CPUDispatch::init() 设置）
// 默认 32（AVX2 baseline），init 后根据 CPU 能力更新
inline size_t& current_alignment_ref() {
    static size_t alignment = 32;
    return alignment;
}

inline size_t current_alignment() {
    return current_alignment_ref();
}

inline void set_current_alignment(size_t alignment) {
    current_alignment_ref() = alignment;
}

// ─── 对齐分配器 ───

template <typename T>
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
        using other = aligned_allocator<U>;
    };

    aligned_allocator() noexcept = default;

    template <typename U>
    aligned_allocator(const aligned_allocator<U>&) noexcept {}

    T* allocate(size_t n) {
        if (n == 0) return nullptr;
        void* ptr = nullptr;
        size_t align = current_alignment();
#ifdef _WIN32
        ptr = _aligned_malloc(n * sizeof(T), align);
        if (!ptr) throw std::bad_alloc();
#else
        if (posix_memalign(&ptr, align, n * sizeof(T)) != 0) {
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
    bool operator==(const aligned_allocator<U>&) const noexcept { return true; }

    template <typename U>
    bool operator!=(const aligned_allocator<U>&) const noexcept { return false; }
};

// 便捷类型别名：动态对齐的 float 向量
template <typename T>
using aligned_vector = std::vector<T, aligned_allocator<T>>;

} // namespace AI::neural_network::core
