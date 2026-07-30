# MemoryToken 扩容 + 子令牌归还 实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 恢复 MemoryToken 被禁用的功能：允许预算扩容（不缩容），子令牌销毁时强制释放内存并归还全部 budget_ 给父令牌，支持多级嵌套级联。

**Architecture:** MemoryToken 新增 `parent_` 指针建立父子关系，`live_allocs_` 跟踪所有活跃分配用于析构时强制释放。扩容通过 `expand_budget()` 向上级联请求，销毁时通过 `reclaim_budget()` 向上级联归还。锁序始终 child → parent → grandparent，无死锁。

**Tech Stack:** C++20, MSVC, _aligned_malloc/_aligned_free (Win32), std::mutex, debug::test 框架

## Global Constraints

- C++20 / MSVC 14.44 / CMake 3.20+
- 全中文注释
- 线程安全：所有公开方法使用互斥锁保护
- 禁止拷贝，仅移动语义
- 父令牌必须先于子令牌销毁（UB 若违反）
- 锁序：child → parent → grandparent（始终向上）

---

## 文件变更清单

| 操作 | 文件 | 职责 |
|------|------|------|
| Modify | `include/runtime/memory/memory_token.hpp` | 新增 parent_、live_allocs_、expand_budget、reclaim_budget |
| Modify | `src/runtime/memory/memory_token.cpp` | 实现扩容/归还/强制释放逻辑 |
| Modify | `tests/test_memory_token.cpp` | 新增 5 项测试 |
| Modify | `docs/开发手册/runtime/02_api_memory.md` | 更新 API 文档 |

---

### Task 1: MemoryToken 新增成员变量和基础方法声明

**Covers:** 父子关系建立、分配跟踪

**Files:**
- Modify: `include/runtime/memory/memory_token.hpp`
- Test: `tests/test_memory_token.cpp`（编译验证）

**Interfaces:**
- Consumes: 现有 MemoryToken 类定义
- Produces: `parent_` 指针、`live_allocs_` 映射、`expand_budget()`/`reclaim_budget()` 声明

- [ ] **Step 1: 修改头文件，新增成员和方法声明**

在 `memory_token.hpp` 中：

```cpp
#pragma once
#include <cstddef>
#include <string>
#include <memory>
#include <mutex>
#include <unordered_map>  // 新增

namespace runtime::memory {

class MemoryToken {
public:
    MemoryToken(const char* name, size_t budget);
    MemoryToken(MemoryToken&& other) noexcept;
    MemoryToken& operator=(MemoryToken&& other) noexcept;
    MemoryToken(const MemoryToken&) = delete;
    MemoryToken& operator=(const MemoryToken&) = delete;

    MemoryToken create_child(const char* name, size_t budget);

    // 新增：扩容预算（不缩容），空间不够时自动向父令牌请求
    bool expand_budget(size_t extra);

    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void  deallocate(void* ptr, size_t size);

    const char* name() const { return name_.c_str(); }
    size_t budget() const { return budget_; }
    size_t allocated() const;
    size_t available() const;

    ~MemoryToken();

private:
    // 新增：供子令牌调用，归还预算
    void reclaim_budget(size_t amount);
    // 新增：供子令牌调用，请求更多预算（级联向上）
    bool give_budget_to(size_t extra);

    std::string name_;
    size_t budget_;
    size_t allocated_ = 0;
    std::unique_ptr<std::mutex> mtx_;
    MemoryToken* parent_ = nullptr;                                          // 新增：父令牌指针（非拥有）
    std::unordered_map<void*, size_t> live_allocs_;                          // 新增：活跃分配跟踪
};

}  // namespace runtime::memory
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target test_memory_token`
Expected: 编译通过（新方法尚未实现，链接会失败——这是预期行为，Task 2 实现后解决）

---

### Task 2: 实现扩容和归还逻辑

**Covers:** 扩容级联、归还级联、强制释放

**Files:**
- Modify: `src/runtime/memory/memory_token.cpp`
- Test: `tests/test_memory_token.cpp`（编译+链接验证）

**Interfaces:**
- Consumes: Task 1 的头文件声明
- Produces: `expand_budget()`、`give_budget_to()`、`reclaim_budget()` 完整实现；`allocate()`/`deallocate()`/析构函数修改

- [ ] **Step 1: 修改 allocate()，追踪活跃分配**

```cpp
void* MemoryToken::allocate(size_t size, size_t alignment) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (size > budget_ - allocated_) return nullptr;
#ifdef _WIN32
    void* ptr = _aligned_malloc(size, alignment);
#else
    void* ptr = std::aligned_alloc(alignment, size);
#endif
    if (ptr) {
        allocated_ += size;
        live_allocs_[ptr] = size;
    }
    return ptr;
}
```

- [ ] **Step 2: 修改 deallocate()，移除活跃分配追踪**

```cpp
void MemoryToken::deallocate(void* ptr, size_t size) {
    if (ptr) {
        {
            std::lock_guard<std::mutex> lock(*mtx_);
            live_allocs_.erase(ptr);
            allocated_ -= size;
        }
#ifdef _WIN32
        _aligned_free(ptr);
#else
        std::free(ptr);
#endif
    }
}
```

- [ ] **Step 3: 修改 create_child()，建立父子关系**

```cpp
MemoryToken MemoryToken::create_child(const char* name, size_t budget) {
    std::lock_guard<std::mutex> lock(*mtx_);
    size_t avail = budget_ - allocated_;
    if (budget > avail) {
        budget = avail;
    }
    MemoryToken child(name, budget);
    child.parent_ = this;  // 新增：建立反向引用
    allocated_ += child.budget();
    return child;
}
```

- [ ] **Step 4: 实现 expand_budget() 和 give_budget_to()**

```cpp
// 扩容预算，空间不够时向父令牌级联请求
bool MemoryToken::expand_budget(size_t extra) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (!parent_) {
        // 根令牌：直接扩容
        budget_ += extra;
        return true;
    }
    // 向父令牌请求 extra 预算
    if (parent_->give_budget_to(extra)) {
        budget_ += extra;
        return true;
    }
    return false;
}

// 供子令牌调用：从本令牌拨出 extra 预算给子令牌
// 锁序：调用者持有自身锁 → 本方法锁 → 可能级联到 grandparent
bool MemoryToken::give_budget_to(size_t extra) {
    std::lock_guard<std::mutex> lock(*mtx_);
    if (available() >= extra) {
        allocated_ += extra;
        return true;
    }
    // 本令牌余额不足，向 grandparent 请求差额
    size_t deficit = extra - available();
    if (parent_) {
        if (parent_->give_budget_to(deficit)) {
            budget_ += deficit;
            allocated_ += extra;
            return true;
        }
    }
    return false;
}
```

- [ ] **Step 5: 实现 reclaim_budget() 和修改析构函数**

```cpp
// 供子令牌析构时调用：归还预算
void MemoryToken::reclaim_budget(size_t amount) {
    std::lock_guard<std::mutex> lock(*mtx_);
    allocated_ -= amount;
}

// 析构：强制释放所有活跃内存，归还预算给父令牌
MemoryToken::~MemoryToken() {
    // 强制释放所有活跃分配
    {
        std::lock_guard<std::mutex> lock(*mtx_);
        for (auto& [ptr, sz] : live_allocs_) {
#ifdef _WIN32
            _aligned_free(ptr);
#else
            std::free(ptr);
#endif
        }
        live_allocs_.clear();
    }
    // 归还预算给父令牌
    if (parent_) {
        parent_->reclaim_budget(budget_);
    }
}
```

- [ ] **Step 6: 修改移动构造/赋值，保留 parent_ 指针**

移动构造函数和移动赋值运算符需要复制 `parent_` 和 `live_allocs_`：

```cpp
MemoryToken::MemoryToken(MemoryToken&& other) noexcept
    : name_(std::move(other.name_)),
      budget_(other.budget_),
      allocated_(other.allocated_),
      mtx_(std::move(other.mtx_)),
      parent_(other.parent_),           // 新增
      live_allocs_(std::move(other.live_allocs_)) {  // 新增
    other.parent_ = nullptr;
}

MemoryToken& MemoryToken::operator=(MemoryToken&& other) noexcept {
    if (this != &other) {
        name_ = std::move(other.name_);
        budget_ = other.budget_;
        allocated_ = other.allocated_;
        mtx_ = std::move(other.mtx_);
        parent_ = other.parent_;         // 新增
        live_allocs_ = std::move(other.live_allocs_);  // 新增
        other.parent_ = nullptr;
    }
    return *this;
}
```

- [ ] **Step 7: 编译验证**

Run: `cmake --build build --target test_memory_token`
Expected: 编译链接成功

---

### Task 3: 新增测试用例

**Covers:** 扩容、级联扩容、子令牌归还、强制释放、多级嵌套

**Files:**
- Modify: `tests/test_memory_token.cpp`

**Interfaces:**
- Consumes: Task 1-2 的实现
- Produces: 5 个新测试用例

- [ ] **Step 1: 新增测试——扩容预算**

```cpp
// 测试：扩容预算增加可用量
DEBUG_TEST_F(memory_token_fixture, expand_budget_increases_available) {
    runtime::memory::MemoryToken token("test", 1024);
    DEBUG_EXPECT_EQ(token.available(), 1024u);
    bool ok = token.expand_budget(512);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(token.budget(), 1536u);
    DEBUG_EXPECT_EQ(token.available(), 1536u);
}
```

- [ ] **Step 2: 新增测试——子令牌向父令牌级联扩容**

```cpp
// 测试：子令牌扩容空间不够时，父令牌自动扩
DEBUG_TEST_F(memory_token_fixture, child_expand_cascades_to_parent) {
    runtime::memory::MemoryToken parent("parent", 1024);
    runtime::memory::MemoryToken child = parent.create_child("child", 256);
    // child.available() = 256，需要扩400，不够
    // parent.available() = 768，够
    bool ok = child.expand_budget(400);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(child.budget(), 656u);
    // parent 给了 child 400，parent.available() = 768-400 = 368
    DEBUG_EXPECT_EQ(parent.available(), 368u);
}
```

- [ ] **Step 3: 新增测试——子令牌销毁归还预算**

```cpp
// 测试：子令牌销毁后，父令牌预算恢复
DEBUG_TEST_F(memory_token_fixture, child_destroy_reclaims_budget) {
    runtime::memory::MemoryToken parent("parent", 1024);
    size_t parent_before = parent.available();
    {
        runtime::memory::MemoryToken child = parent.create_child("child", 512);
        DEBUG_EXPECT_EQ(parent.available(), parent_before - 512u);
    }
    // child 已销毁，预算应归还
    DEBUG_EXPECT_EQ(parent.available(), parent_before);
}
```

- [ ] **Step 4: 新增测试——子令牌强制释放内存**

```cpp
// 测试：子令牌有未释放的内存，析构时强制释放
DEBUG_TEST_F(memory_token_fixture, child_destroy_force_frees_memory) {
    runtime::memory::MemoryToken parent("parent", 1024);
    {
        runtime::memory::MemoryToken child = parent.create_child("child", 512);
        // 分配但不释放
        void* ptr = child.allocate(256);
        DEBUG_EXPECT_NE(ptr, nullptr);
        DEBUG_EXPECT_EQ(child.allocated(), 256u);
    }
    // child 析构：强制释放256字节，归还512字节budget
    DEBUG_EXPECT_EQ(parent.available(), 1024u);
}
```

- [ ] **Step 5: 新增测试——三级嵌套级联**

```cpp
// 测试：grandchild → child → parent 三级级联归还
DEBUG_TEST_F(memory_token_fixture, three_level_cascade_reclaim) {
    runtime::memory::MemoryToken grandparent("gp", 2048);
    {
        runtime::memory::MemoryToken parent = grandparent.create_child("p", 1024);
        {
            runtime::memory::MemoryToken child = parent.create_child("c", 512);
            // grandparent.available = 2048-1024 = 1024
            // parent.available = 1024-512 = 512
            DEBUG_EXPECT_EQ(grandparent.available(), 1024u);
            DEBUG_EXPECT_EQ(parent.available(), 512u);
        }
        // child 销毁，parent.available 恢复
        DEBUG_EXPECT_EQ(parent.available(), 1024u);
    }
    // parent 销毁，grandparent.available 恢复
    DEBUG_EXPECT_EQ(grandparent.available(), 2048u);
}
```

- [ ] **Step 6: 运行测试**

Run: `cmake --build build --target test_memory_token && build\tests\test_memory_token.exe`
Expected: 9/9 测试全部通过（原4个 + 新5个）

---

### Task 4: 更新 API 文档

**Covers:** 文档同步

**Files:**
- Modify: `docs/开发手册/runtime/02_api_memory.md`

**Interfaces:**
- Consumes: Task 1-2 的接口定义
- Produces: 更新后的 API 字典

- [ ] **Step 1: 更新 MemoryToken 类定义和方法说明**

在 `02_api_memory.md` 的 MemoryToken 部分，类定义新增：

```cpp
class MemoryToken {
public:
    MemoryToken(const char* name, size_t budget);
    MemoryToken create_child(const char* name, size_t budget);
    bool expand_budget(size_t extra);  // 新增
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void  deallocate(void* ptr, size_t size);
    const char* name() const;
    size_t budget() const;
    size_t allocated() const;
    size_t available() const;
    ~MemoryToken();
};
```

方法说明表格新增：

| 方法 | 说明 |
|------|------|
| `expand_budget(extra)` | 扩容预算，空间不够时自动向父令牌级联请求 |

更新 `create_child` 说明：创建子令牌，预算从父令牌扣除；子令牌销毁时强制释放内存并归还全部 budget_。

新增使用示例：

```cpp
// 扩容
token.expand_budget(256 * 1024 * 1024);  // 扩256MB

// 子令牌自动归还
{
    auto child = token.create_child("layer", 64 * 1024 * 1024);
    // 使用 child...
}
// child 析构后，token 的预算自动恢复
```

---

### Task 5: 全量回归验证

**Covers:** 确保现有测试不受影响

**Files:**
- 无修改（纯验证）

- [ ] **Step 1: 编译全量**

Run: `cmake --build build`
Expected: 零错误零警告

- [ ] **Step 2: 运行所有 runtime 测试**

Run: `build\tests\test_memory_token.exe && build\tests\test_memory_allocator.exe && build\tests\test_buffer_pool.exe && build\tests\test_arena.exe && build\tests\test_typed_pool.exe`
Expected: 全部通过

- [ ] **Step 3: 运行全量测试**

Run: `ctest --test-dir build`
Expected: 所有测试通过

---

## 设计要点备忘

### 锁序保证

```
expand_budget:   child.mtx → parent.mtx → grandparent.mtx  (向上)
reclaim_budget:  child 析构释放 child.mtx → parent.mtx      (向上)
give_budget_to:  调用者mtx → this.mtx → parent_.mtx         (向上)
```

所有路径锁序一致（始终向上），无死锁风险。

### 归还语义

子令牌析构时：
1. 强制释放 `live_allocs_` 中所有未释放的内存（`_aligned_free`）
2. 调用 `parent_->reclaim_budget(budget_)` 归还全部预算

父令牌的 `allocated_` 恢复到子令牌创建前的值。

### 扩容语义

`expand_budget(extra)` 向上级联：
- 本令牌有足够 `available()` → 直接扩
- 本令牌不够 → 调用 `parent_->give_budget_to(extra)`
- 父令牌不够 → 父令牌调用 `grandparent_->give_budget_to(deficit)`
- 根令牌直接扩容（无父令牌时 budget_ += extra）

每层 `give_budget_to` 成功后：`budget_ += deficit`（获得更多预算），`allocated_ += extra`（拨给子令牌）。
