# aligned_allocator

> 模块文件：声明 `include/AI/neural_network/core/aligned_allocator.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：运行时动态对齐的内存分配器与 `aligned_vector` 别名，供 `Tensor` 等容器满足 SIMD 对齐要求。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[cpu_dispatch.md](./cpu_dispatch.md)、[tensor.md](./tensor.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

`std::vector` 默认只保证 16 字节对齐，无法安全使用 AVX2/AVX-512 对齐加载指令。本模块提供分配器：类型编译期固定，对齐值运行时决定，每次 `allocate` 时读取全局对齐值。

| 与相邻模块的关系 | 说明 |
|---|---|
| [cpu_dispatch.md](./cpu_dispatch.md) | `CPUDispatch::init()` 检测 CPU 能力后调用 `set_current_alignment` 设置对齐值 |
| [tensor.md](./tensor.md) | `Tensor` 的数据与梯度存放在 `core::aligned_vector<float>` |

设计要点：

1. 对齐值是全局单值，取值随 CPU 能力为 64（AVX-512）、32（AVX2）、16（SSE）。
2. Windows 用 `_aligned_malloc`/`_aligned_free`，POSIX 用 `posix_memalign`/`free`。释放接口不需要对齐参数，`deallocate` 无需额外存储。
3. 分配器满足标准容器分配器要求（`rebind`、相等比较、move/copy/swap 传播策略），可直接作为 `std::vector` 的第二模板参数。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/aligned_allocator.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<cstdlib>` `<cstddef>` `<new>` `<vector>` | 标准库 | 分配函数、`std::bad_alloc`、容器 |
| `mylib_ai_neural_network` | 链接目标 | 静态库目标，本模块无独立编译单元 |

平台头（隐含于 `<cstdlib>`）：Windows 走 `_aligned_malloc`，其他平台走 `posix_memalign`，由 `_WIN32` 宏区分。

## 3. 类型定义

### 3.1 `class aligned_allocator<T>`

标准兼容分配器。成员类型：`value_type`、`size_type=size_t`、`difference_type=ptrdiff_t`、`pointer`、`const_pointer`、`reference`、`const_reference`。传播策略：

| 成员 | 取值 | 说明 |
|---|---|---|
| `propagate_on_container_move_assignment` | `std::true_type` | move 赋值传播分配器 |
| `propagate_on_container_copy_assignment` | `std::true_type` | copy 赋值传播分配器 |
| `propagate_on_container_swap` | `std::true_type` | swap 传播分配器 |
| `is_always_equal` | `std::true_type` | 任意实例等价 |
| `rebind<U>::other` | `aligned_allocator<U>` | 元素类型重绑定 |

### 3.2 `aligned_vector`

```cpp
template <typename T>
using aligned_vector = std::vector<T, aligned_allocator<T>>;
```

## 4. API 参考

### 4.1 全局对齐值管理

```cpp
inline size_t& current_alignment_ref();
inline size_t current_alignment();
inline void set_current_alignment(size_t alignment);
```

命名空间 `AI::neural_network::core`。

| API | 返回/参数 | 说明 |
|---|---|---|
| `current_alignment_ref` | `size_t&` | 全局对齐值的可写引用，内部静态变量初值 `32`（AVX2 baseline） |
| `current_alignment` | `size_t` | 当前对齐值 |
| `set_current_alignment` | `size_t alignment` | 写入新对齐值，不校验是否为 2 的幂 |

处理流程：`CPUDispatch::init()`（见 [cpu_dispatch.md](./cpu_dispatch.md) §4.3）按检测结果写入 64/32/16。未调用 `init()` 时保持默认 32。

### 4.2 `aligned_allocator<T>::allocate`

```cpp
T* allocate(size_t n);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `n` | `size_t` | 申请元素个数 |

处理流程（与实现一致）：

1. `n == 0` 直接返回 `nullptr`。
2. 读取 `current_alignment()` 作为对齐值。
3. Windows：`_aligned_malloc(n * sizeof(T), align)`；失败返回空则 `throw std::bad_alloc()`。
4. 其他平台：`posix_memalign(&ptr, align, n * sizeof(T))`，返回非 0（失败）时 `throw std::bad_alloc()`。
5. 返回 `static_cast<T*>(ptr)`。

### 4.3 `aligned_allocator<T>::deallocate`

```cpp
void deallocate(T* ptr, size_t) noexcept;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `ptr` | `T*` | `allocate` 返回的指针，可为 `nullptr` |
| 第二参数 | `size_t` | 忽略 |

Windows 用 `_aligned_free(ptr)`，其他平台用 `free(ptr)`，函数 `noexcept`。

### 4.4 相等比较

```cpp
template <typename U> bool operator==(const aligned_allocator<U>&) const noexcept;  // 恒 true
template <typename U> bool operator!=(const aligned_allocator<U>&) const noexcept;  // 恒 false
```

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| `allocate(0)` | 返回 `nullptr`，不抛异常 |
| 分配失败 | `throw std::bad_alloc()`，这是本分支中少数抛异常的接口 |
| 对齐值非法（非 2 的幂或小于 `sizeof(void*)`） | `posix_memalign` 失败并抛 `std::bad_alloc`；Windows 下由 `_aligned_malloc` 处理 |
| `CPUDispatch::init()` 未调用 | 对齐值保持默认 32 |
| 先分配后改对齐值 | 已分配内存不受影响，仅之后的 `allocate` 用新值 |

> ⚠️ `allocate` 在失败时抛 `std::bad_alloc`，与分支内其余接口的 `mylib::result` 约定不同。这是标准分配器契约的要求，容器内部会传播该异常，调用方需按异常方式处理内存耗尽。

## 6. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/core/cpu_dispatch.h"

int main() {
    // ① 检测 CPU 并设置对齐值（AVX-512=64 / AVX2=32 / 其他=16）
    auto& cpu = AI::neural_network::core::CPUDispatch::instance();
    cpu.init();

    // ② 用动态对齐分配器构造向量
    AI::neural_network::core::aligned_vector<float> v(1024, 1.0f);

    // ③ 打印对齐值与首地址低 6 位（应为 0）
    std::cout << AI::neural_network::core::current_alignment() << " "
              << (reinterpret_cast<uintptr_t>(v.data()) & 63u) << "\n";
    return 0;
}
```

预期输出（AVX2 机器示例）：

```text
32 0
```

> 示例未在本环境编译，属源码推导。地址余数在 AVX-512 机器上同样为 0，因为 64 对齐蕴含 32 对齐。

## 7. 常见问题

**对齐值什么时候变？**
只在 `CPUDispatch::init()` 内部设置一次（64/32/16）。`set_current_alignment` 公开可写，测试代码可手动覆盖，但会影响之后所有分配。

**`deallocate` 为什么不用记录对齐值？**
Windows 的 `_aligned_free` 与 POSIX 的 `free` 都能从指针自身取回分配头，无需调用方传对齐参数。

**能在分配中途改全局对齐值吗**
技术上可以，`allocate` 每次都读当前值。但同一容器内的元素可能来自不同对齐级别，容器移动/扩容语义不受影响，SIMD 加载的前提（最低对齐）仍由首次分配保证。生产代码只应在初始化阶段设置。
