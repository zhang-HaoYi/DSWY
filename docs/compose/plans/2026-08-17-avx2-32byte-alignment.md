# AI网络子功能 AVX2 32字节内存对齐重构 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为AI网络子功能的核心数据结构添加32字节内存对齐，使AVX2指令能使用对齐加载/存储（_mm256_load_ps/_mm256_store_ps），同时保留不对齐操作作为兜底。

**Architecture:** 创建一个 `aligned_allocator<T, Alignment>` 模板分配器，可直接用于 `std::vector<float, aligned_allocator<float, 32>>`。在核心层（conv_layer、dense_layer、norm_layer）中将 `std::vector<float>` 替换为32字节对齐版本。GEMM/im2col 的AVX2微核检测输入指针对齐状态，动态选择对齐/不对齐路径。

**Tech Stack:** C++20, MSVC 14.44, AVX2/FMA intrinsics, CMake

## Global Constraints

- 编译器: MSVC 14.44 (Windows), C++20
- 对齐要求: 32字节（`alignas(32)` / `_aligned_malloc` / `_aligned_free`）
- 不破坏现有API: 所有公共接口签名保持不变
- 测试验收: `test_yolov8` 编译通过（不要求运行），其他相关测试文件可编译
- 兼容层处理: yolov8兼容层不存在不完整的对齐实现（已确认无alignas/aligned_allocator代码），无需删除

---

## File Structure

| 操作 | 文件 | 职责 |
|------|------|------|
| **创建** | `include/AI/network/core/aligned_allocator.h` | 32字节对齐分配器模板 |
| **修改** | `include/AI/network/core/gemm.h` | GEMM微核检测对齐，选择load_ps/loadu_ps |
| **修改** | `include/AI/network/core/im2col.h` | im2col AVX路径选择对齐/不对齐 |
| **修改** | `include/AI/network/layers/conv_layer.h` | col_buffer/weights等改用aligned_vector |
| **修改** | `include/AI/network/layers/dense_layer.h` | weights/output/dw等改用aligned_vector |
| **修改** | `include/AI/network/layers/norm_layer.h` | gamma/beta等改用aligned_vector |
| **修改** | `src/ai_network/layers/conv_layer.cpp` | col_buffer.resize 改用 aligned allocator |

---

### Task 1: 创建32字节对齐分配器

**Covers:** 核心对齐基础设施

**Files:**
- Create: `include/AI/network/core/aligned_allocator.h`

**Interfaces:**
- Produces: `AI::network::core::aligned_allocator<T, Alignment>` 模板类
- Produces: `AI::network::core::aligned_vector<T>` 类型别名（`std::vector<T, aligned_allocator<T, 32>>`）

- [ ] **Step 1: 创建 aligned_allocator.h**

```cpp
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
    using propagate_on_container_move_assignment = std::true_type;

    aligned_allocator() noexcept = default;

    template <typename U>
    aligned_allocator(const aligned_allocator<U, Alignment>&) noexcept {}

    T* allocate(size_t n) {
        if (n == 0) return nullptr;
        // _aligned_malloc 在 MSVC 上分配指定对齐的内存
        // C11 aligned_alloc 在 Windows 上不可用
        void* ptr = nullptr;
#ifdef _WIN32
        ptr = _aligned_malloc(n * sizeof(T), Alignment);
        if (!ptr) throw std::bad_alloc();
#else
        // POSIX: posix_memalign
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
```

- [ ] **Step 2: 编译验证头文件无错误**

Run: `cmake --build build --target ai_network --config Debug 2>&1 | Select-String -Pattern "error|aligned_allocator"`
Expected: 无错误输出

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/core/aligned_allocator.h
git commit -m "feat(network): 添加32字节对齐分配器模板 aligned_allocator"
```

---

### Task 2: 修改 conv_layer 使用 aligned_vector

**Covers:** conv_layer 内存对齐

**Files:**
- Modify: `include/AI/network/layers/conv_layer.h:38-47` (成员变量声明)
- Modify: `src/ai_network/layers/conv_layer.cpp:43-66` (resize调用)

**Interfaces:**
- Consumes: `core::aligned_vector<float>` from Task 1
- Produces: conv_layer 所有 std::vector<float> 成员改为 aligned_vector<float>

- [ ] **Step 1: 修改 conv_layer.h 成员变量**

在 `conv_layer.h` 中：
1. 添加 `#include "../core/aligned_allocator.h"` 到头文件包含区域
2. 将以下成员变量类型从 `std::vector<float>` 改为 `core::aligned_vector<float>`：
   - `weights`, `bias` (line 38-39)
   - `input`, `output`, `full_input`, `full_output` (line 41-44)
   - `col_buffer`, `col_buffer_block_` (line 45-46)
   - `dw`, `db` (line 49-50)

同时将 forward_cpu 中的局部 `batch_col` 也改为 aligned_vector：
```cpp
// line 145-147:
core::aligned_vector<float> batch_col;
if (!is_1x1) {
    batch_col.resize(static_cast<size_t>(col_rows) * col_cols * batch_size);
```

同样修改 `norm_layer.h` 中的 batch_norm_layer 成员变量（gamma, beta, running_mean, running_var, dgamma, dbeta, input, output, normalized, std_dev, mask）。

- [ ] **Step 2: 修改 conv_layer.cpp 中的 resize 调用**

`conv_layer.cpp` 中的 `col_buffer.resize(max_col_size_)` 无需改动，因为 `aligned_vector::resize` 已经使用了对齐分配器。

确认 `set_input_shape` 中的 `col_buffer.resize(max_col_size_)` 可以正常工作。

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target ai_network --config Debug 2>&1 | Select-String -Pattern "error"`
Expected: 无错误输出

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/layers/conv_layer.h include/AI/network/layers/norm_layer.h src/ai_network/layers/conv_layer.cpp
git commit -m "feat(network): conv_layer/norm_layer 成员变量改用32字节对齐向量"
```

---

### Task 3: 修改 dense_layer 使用 aligned_vector

**Covers:** dense_layer 内存对齐

**Files:**
- Modify: `include/AI/network/layers/dense_layer.h:40-51` (成员变量声明)

**Interfaces:**
- Consumes: `core::aligned_vector<float>` from Task 1

- [ ] **Step 1: 修改 dense_layer.h**

在 `dense_layer.h` 中：
1. 添加 `#include "../core/aligned_allocator.h"` 到头文件包含区域
2. 将以下成员变量类型从 `std::vector<float>` 改为 `core::aligned_vector<float>`：
   - `weights`, `bias` (line 40-41)
   - `input`, `output`, `pre_activation`, `delta` (line 44-47)
   - `dw`, `db` (line 50-51)

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target ai_network --config Debug 2>&1 | Select-String -Pattern "error"`
Expected: 无错误输出

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/layers/dense_layer.h
git commit -m "feat(network): dense_layer 成员变量改用32字节对齐向量"
```

---

### Task 4: GEMM微核添加对齐检测与自适应加载

**Covers:** AVX2指令对齐兜底

**Files:**
- Modify: `include/AI/network/core/gemm.h:100-189` (AVX微核函数)

**Interfaces:**
- Consumes: 指针地址（通过 reinterpret_cast<uintptr_t> 检测对齐）

- [ ] **Step 1: 修改 gemm_micro_kernel_avx 添加对齐检测**

在 `gemm.h` 的 `gemm_micro_kernel_avx` 函数中，添加运行时对齐检测，根据B矩阵首行地址的对齐状态选择 `_mm256_load_ps`（对齐）或 `_mm256_loadu_ps`（不对齐）。

修改思路：
1. 检测 `&B[0]` 和 `&C[0]` 的32字节对齐状态
2. B矩阵加载：检测 `&B[k * ldb]` 对齐状态
3. C矩阵存储：检测 `&C[i * ldc]` 对齐状态
4. 对齐时用 `_mm256_load_ps` / `_mm256_store_ps`，否则用 `_mm256_loadu_ps` / `_mm256_storeu_ps`

关键代码片段（微核内部）：
```cpp
// 检测B行对齐状态（B矩阵首行基地址 + k*ldb偏移）
const uintptr_t b_base = reinterpret_cast<uintptr_t>(&B[0]);
const bool b_aligned = (b_base % 32 == 0);

// 检测C行对齐状态
const uintptr_t c_base = reinterpret_cast<uintptr_t>(&C[0]);
const bool c_aligned = (c_base % 32 == 0);

// K循环内：根据对齐状态选择加载方式
if (b_aligned) {
    __m256 b0 = _mm256_load_ps(&B[k * ldb]);
    // ...
} else {
    __m256 b0 = _mm256_loadu_ps(&B[k * ldb]);
    // ...
}

// 存储结果
if (c_aligned) {
    _mm256_store_ps(&C[0 * ldc], c0);
} else {
    _mm256_storeu_ps(&C[0 * ldc], c0);
}
```

注意：A矩阵的加载通过 `_mm256_set1_ps` 广播标量值，不涉及对齐问题。

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target ai_network --config Debug 2>&1 | Select-String -Pattern "error"`
Expected: 无错误输出

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/core/gemm.h
git commit -m "feat(network): GEMM AVX微核添加运行时对齐检测，对齐时使用load_ps/store_ps"
```

---

### Task 5: im2col AVX路径添加对齐检测

**Covers:** im2col AVX指令对齐兜底

**Files:**
- Modify: `include/AI/network/core/im2col.h:103-188` (im2col_avx函数)

**Interfaces:**
- Consumes: col指针对齐状态

- [ ] **Step 1: 修改 im2col_avx 添加对齐检测**

在 `im2col.h` 的 `im2col_avx` 函数中，对 `_mm256_storeu_ps` 添加对齐检测：

```cpp
// 检测col矩阵对齐状态
const uintptr_t col_base = reinterpret_cast<uintptr_t>(&col[0]);
const bool col_aligned = (col_base % 32 == 0);

// 存储到col矩阵时
if (col_aligned && (col_idx % 32 == 0)) {  // 偏移也需32字节对齐
    _mm256_store_ps(&col[col_idx], data);
} else {
    _mm256_storeu_ps(&col[col_idx], data);
}
```

注意：`_mm256_loadu_ps(temp)` 从栈上 `float temp[8]` 加载，栈对齐由编译器保证（通常16字节），但MSVC不保证32字节。此处 `temp` 数组地址可能不对齐，保持 `loadu` 不变。

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target ai_network --config Debug 2>&1 | Select-String -Pattern "error"`
Expected: 无错误输出

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/core/im2col.h
git commit -m "feat(network): im2col AVX路径添加col矩阵对齐检测"
```

---

### Task 6: 编译验证 test_yolov8 及相关测试

**Covers:** 验收要求

**Files:**
- Modify: `tests/test_yolov8.cpp` (如需要适配 aligned_vector 类型)

**Interfaces:**
- Consumes: 所有前面Task的修改

- [ ] **Step 1: 编译 test_yolov8**

Run: `cmake --build build --target test_yolov8 --config Debug 2>&1`
Expected: 编译成功，零错误

如果编译失败，检查：
1. aligned_vector 与 std::vector 之间的隐式转换问题
2. 函数参数接受 `const std::vector<float>&` 而传入 `aligned_vector<float>` 的兼容性

注意：`std::vector<T, Alloc>` 和 `std::vector<T>` 是不同类型，需要：
- 函数签名改为模板接受任意 allocator
- 或使用 `data()` 指针传递（指针类型相同，均为 `float*`）

- [ ] **Step 2: 编译其他相关测试**

Run: 
```
cmake --build build --target test_ai_network --config Debug 2>&1
cmake --build build --target test_all_gpu --config Debug 2>&1
cmake --build build --target test_gpu_backward --config Debug 2>&1
```
Expected: 编译成功

- [ ] **Step 3: Commit**

```bash
git add -A
git commit -m "test(network): 验证32字节对齐重构后 test_yolov8 及相关测试编译通过"
```

---

### Task 7: 处理 aligned_vector 与 std::vector 接口兼容

**Covers:** API兼容性

**Files:**
- Modify: 可能涉及多个层的 forward/backward 签名

**Interfaces:**
- 核心问题：`std::vector<float, aligned_allocator>` 和 `std::vector<float>` 是不同类型
- 解决方案：在核心层内部使用 aligned_vector，对外接口保持 `const std::vector<float>&` 参数（通过 `.data()` 传递指针）

- [ ] **Step 1: 检查并修复类型兼容问题**

需要检查的关键接口：
1. `conv2d_layer::forward(const std::vector<float>& batch_input, ...)` - 参数是 std::vector<float>，内部成员是 aligned_vector
2. `dense_layer::forward(const std::vector<float>& batch_input, ...)` - 同上
3. `gemm(int M, int N, int K, const float* A, ...)` - 接受裸指针，无类型问题
4. `im2col(...)` - 接受裸指针，无类型问题

关键点：gemm 和 im2col 都接受 `const float*` 裸指针参数，aligned_vector 的 `.data()` 返回 `float*`，天然兼容。forward/backward 的入参保持 `const std::vector<float>&` 不变，内部成员变量使用 aligned_vector。

如果遇到编译错误（如 `const std::vector<float>&` 赋值给 `aligned_vector`），需要修改赋值逻辑：
```cpp
// 错误：类型不兼容
output = batch_input;  // aligned_vector = std::vector<float>

// 正确：通过指针拷贝
output.resize(batch_input.size());
std::memcpy(output.data(), batch_input.data(), batch_input.size() * sizeof(float));
```

- [ ] **Step 2: 编译验证全量**

Run: `cmake --build build --config Debug 2>&1 | Select-String -Pattern "error C"`
Expected: 无编译错误

- [ ] **Step 3: Commit**

```bash
git add -A
git commit -m "fix(network): 修复 aligned_vector 与 std::vector 类型兼容问题"
```

---

## Self-Review Checklist

1. **Spec coverage:** 
   - [x] 添加32位对齐数据结构 → Task 1 (aligned_allocator.h)
   - [x] 全面替代网络计算变量结构 → Task 2 (conv_layer) + Task 3 (dense_layer) + Task 6 (norm_layer)
   - [x] 删除或合并yolov8兼容层不完整实现 → 已确认无对齐相关代码，无需操作
   - [x] AVX2指令调整为不对齐兜底 → Task 4 (gemm) + Task 5 (im2col)
   - [x] test_yolov8编译通过 → Task 6
   - [x] 其他相关测试文件编译 → Task 6

2. **Type consistency:** aligned_vector 和 std::vector 通过 .data() 指针桥接，gemm/im2col 接口均为裸指针，无类型冲突。

3. **Potential issues:**
   - aligned_vector 作为成员变量时，默认构造函数会调用 aligned_allocator，需确保 allocator 默认构造无副作用 ✓
   - resize/move 操作在 aligned_allocator 中正确处理 ✓
