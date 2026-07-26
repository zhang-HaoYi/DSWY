# Runtime Memory Pool Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a memory pool module with token-based budget control, merge with thread pool into a unified `runtime` module, and provide backward-compatible forwarding for existing `thread` module users.

**Architecture:** Three-layer design: core `MemoryAllocator` → `MemoryToken` (budget control) → upper wrappers (`BufferPool`, `Arena`, `TypedPool`). `runtime::Runtime` provides unified initialization. Old `thread::thread_pool` API forwarded via inline wrappers.

**Tech Stack:** C++20, CMake 3.20+, debug test framework (test_fixture, DEBUG_TEST_F), uid::UID for token identification.

## Global Constraints

- C++20 standard, MSVC 14.44 / GCC (MinGW64)
- Class names: CamelCase; Method names: snake_case; File names: snake_case
- All tests use `debug::test` framework with `DEBUG_TEST_F` fixtures
- Namespace: `runtime::memory`, `runtime::thread`, `runtime`
- Backward compatibility: `thread::thread_pool` forwarding must remain functional
- vcpkg package manager, CMake 3.20+

---

## File Structure

### New Files

| File | Purpose |
|------|---------|
| `include/runtime/memory/memory_allocator.hpp` | Core allocator with global pool |
| `include/runtime/memory/memory_token.hpp` | Token with budget control + uid::UID |
| `include/runtime/memory/buffer_pool.hpp` | Fixed-size block pool |
| `include/runtime/memory/arena.hpp` | Scope-based bulk allocator |
| `include/runtime/memory/typed_pool.hpp` | Type-safe object pool (header-only template) |
| `include/runtime/memory/memory.hpp` | Umbrella header for memory sub-module |
| `include/runtime/runtime.hpp` | Unified entry point |
| `include/runtime/runtime_config.hpp` | Configuration structures |
| `include/thread/pool_forward.hpp` | Backward-compatible forwarding header |
| `src/runtime/memory/memory_allocator.cpp` | Allocator implementation |
| `src/runtime/memory/memory_token.cpp` | Token implementation |
| `src/runtime/memory/buffer_pool.cpp` | BufferPool implementation |
| `src/runtime/memory/arena.cpp` | Arena implementation |
| `src/runtime/runtime.cpp` | Runtime implementation |
| `src/runtime/CMakeLists.txt` | Build configuration |
| `tests/test_memory_allocator.cpp` | Allocator unit tests |
| `tests/test_memory_token.cpp` | Token unit tests |
| `tests/test_buffer_pool.cpp` | BufferPool unit tests |
| `tests/test_arena.cpp` | Arena unit tests |
| `tests/test_runtime.cpp` | Runtime integration tests |

### Modified Files

| File | Change |
|------|--------|
| `cmake/Variables.cmake` | Add `runtime` to module list, remove standalone `thread` |
| `src/CMakeLists.txt` | Add `runtime` subdirectory |
| `include/thread/pool.hpp` | No changes (forwarding in pool_forward.hpp) |
| `include/mylib_modules.h` | Update thread module reference to runtime |

---

## Task 1: MemoryToken Core

**Covers:** [S3]

**Files:**
- Create: `include/runtime/memory/memory_token.hpp`
- Create: `src/runtime/memory/memory_token.cpp`
- Create: `tests/test_memory_token.cpp`

**Interfaces:**
- Consumes: `uid::UID` from `id/uid.hpp`
- Produces: `runtime::memory::MemoryToken` class

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_memory_token.cpp
#include "debug/test.hpp"
#include "runtime/memory/memory_token.hpp"

class memory_token_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(memory_token_fixture, create_with_name_and_budget) {
    runtime::memory::MemoryToken token("test", 1024);
    DEBUG_EXPECT_STREQ(token.name(), "test");
    DEBUG_EXPECT_EQ(token.budget(), 1024u);
    DEBUG_EXPECT_EQ(token.allocated(), 0u);
    DEBUG_EXPECT_EQ(token.available(), 1024u);
}

DEBUG_TEST_F(memory_token_fixture, allocate_reduces_available) {
    runtime::memory::MemoryToken token("test", 1024);
    void* ptr = token.allocate(256);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 256u);
    DEBUG_EXPECT_EQ(token.available(), 768u);
    token.deallocate(ptr, 256);
}

DEBUG_TEST_F(memory_token_fixture, allocate_exceeds_budget_returns_null) {
    runtime::memory::MemoryToken token("test", 100);
    void* ptr = token.allocate(200);
    DEBUG_EXPECT_EQ(ptr, nullptr);
}

DEBUG_TEST_F(memory_token_fixture, create_child_shares_budget) {
    runtime::memory::MemoryToken parent("parent", 1024);
    auto child = parent.create_child("child", 512);
    DEBUG_EXPECT_EQ(parent.available(), 512u);
    DEBUG_EXPECT_EQ(child.budget(), 512u);
}

DEBUG_TEST_F(memory_token_fixture, unique_id_via_uid) {
    runtime::memory::MemoryToken token("test", 1024);
    uid::UID id = token.id();
    DEBUG_EXPECT_TRUE(id.get_uid() != -1);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_memory_token.exe`
Expected: FAIL (compilation error - class not defined)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/memory/memory_token.hpp
#pragma once
#include <cstddef>
#include <string>
#include "id/uid.hpp"

namespace runtime::memory {

class MemoryToken {
public:
    MemoryToken(const char* name, size_t budget);
    MemoryToken(uid::UID id, size_t budget);

    MemoryToken create_child(const char* name, size_t budget);

    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void  deallocate(void* ptr, size_t size);

    uid::UID id() const { return id_; }
    const char* name() const { return name_.c_str(); }
    size_t budget() const { return budget_; }
    size_t allocated() const { return allocated_; }
    size_t available() const { return budget_ - allocated_; }

    ~MemoryToken();

private:
    uid::UID id_;
    std::string name_;
    size_t budget_;
    size_t allocated_ = 0;
    MemoryToken* parent_ = nullptr;
};

}  // namespace runtime::memory
```

```cpp
// src/runtime/memory/memory_token.cpp
#include "runtime/memory/memory_token.hpp"
#include <cstdlib>
#include <algorithm>

namespace runtime::memory {

MemoryToken::MemoryToken(const char* name, size_t budget)
    : id_(name), name_(name), budget_(budget) {}

MemoryToken::MemoryToken(uid::UID id, size_t budget)
    : id_(id), name_(id.get_uuid().c_str()), budget_(budget) {}

MemoryToken MemoryToken::create_child(const char* name, size_t budget) {
    if (budget > available()) {
        budget = available();
    }
    MemoryToken child(name, budget);
    child.parent_ = this;
    allocated_ += child.budget();
    return child;
}

void* MemoryToken::allocate(size_t size, size_t alignment) {
    if (size > available()) return nullptr;
    void* ptr = std::aligned_alloc(alignment, size);
    if (ptr) allocated_ += size;
    return ptr;
}

void MemoryToken::deallocate(void* ptr, size_t size) {
    if (ptr) {
        std::free(ptr);
        allocated_ -= size;
    }
}

MemoryToken::~MemoryToken() {
    // Parent reclaimed by child destruction - budget returns to parent
    if (parent_) {
        parent_->allocated_ -= budget_;
    }
}

}  // namespace runtime::memory
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_memory_token.exe`
Expected: PASS (5/5 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/memory_token.hpp src/runtime/memory/memory_token.cpp tests/test_memory_token.cpp
git commit -m "feat(runtime): add MemoryToken with budget control and uid::UID"
```

---

## Task 2: MemoryAllocator Core

**Covers:** [S3]

**Files:**
- Create: `include/runtime/memory/memory_allocator.hpp`
- Create: `src/runtime/memory/memory_allocator.cpp`
- Create: `tests/test_memory_allocator.cpp`

**Interfaces:**
- Consumes: `MemoryToken` from Task 1
- Produces: `runtime::memory::MemoryAllocator` class

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_memory_allocator.cpp
#include "debug/test.hpp"
#include "runtime/memory/memory_allocator.hpp"

class memory_allocator_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        runtime::memory::MemoryAllocator::init({ .total_budget = 1024 * 1024 });
    }
    void tear_down() override {
        runtime::memory::MemoryAllocator::shutdown();
    }
};

DEBUG_TEST_F(memory_allocator_fixture, create_token) {
    auto token = runtime::memory::MemoryAllocator::create_token("test", 1024);
    DEBUG_EXPECT_STREQ(token.name(), "test");
    DEBUG_EXPECT_EQ(token.budget(), 1024u);
}

DEBUG_TEST_F(memory_allocator_fixture, global_allocate) {
    void* ptr = runtime::memory::MemoryAllocator::allocate(256);
    DEBUG_EXPECT_NE(ptr, nullptr);
    runtime::memory::MemoryAllocator::deallocate(ptr, 256);
}

DEBUG_TEST_F(memory_allocator_fixture, token_allocation) {
    auto token = runtime::memory::MemoryAllocator::create_token("test", 1024);
    void* ptr = token.allocate(512);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 512u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_memory_allocator.exe`
Expected: FAIL (compilation error)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/memory/memory_allocator.hpp
#pragma once
#include <cstddef>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

struct AllocatorConfig {
    size_t total_budget = 0;
    bool thread_local_cache = false;
};

class MemoryAllocator {
public:
    static void init(const AllocatorConfig& config = {});
    static void shutdown();

    static MemoryToken create_token(const char* name, size_t budget);

    static void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    static void deallocate(void* ptr, size_t size);
};

}  // namespace runtime::memory
```

```cpp
// src/runtime/memory/memory_allocator.cpp
#include "runtime/memory/memory_allocator.hpp"
#include <cstdlib>
#include <vector>

namespace runtime::memory {

struct AllocatorState {
    AllocatorConfig config;
    std::vector<MemoryToken> tokens;
    size_t total_allocated = 0;
    bool initialized = false;
};

static AllocatorState& state() {
    static AllocatorState s;
    return s;
}

void MemoryAllocator::init(const AllocatorConfig& config) {
    auto& s = state();
    s.config = config;
    s.tokens.clear();
    s.total_allocated = 0;
    s.initialized = true;
}

void MemoryAllocator::shutdown() {
    auto& s = state();
    s.tokens.clear();
    s.total_allocated = 0;
    s.initialized = false;
}

MemoryToken MemoryAllocator::create_token(const char* name, size_t budget) {
    auto& s = state();
    MemoryToken token(name, budget);
    s.tokens.push_back(token);
    return token;
}

void* MemoryAllocator::allocate(size_t size, size_t alignment) {
    auto& s = state();
    void* ptr = std::aligned_alloc(alignment, size);
    if (ptr) s.total_allocated += size;
    return ptr;
}

void MemoryAllocator::deallocate(void* ptr, size_t size) {
    auto& s = state();
    if (ptr) {
        std::free(ptr);
        s.total_allocated -= size;
    }
}

}  // namespace runtime::memory
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_memory_allocator.exe`
Expected: PASS (3/3 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/memory_allocator.hpp src/runtime/memory/memory_allocator.cpp tests/test_memory_allocator.cpp
git commit -m "feat(runtime): add MemoryAllocator with token-based allocation"
```

---

## Task 3: BufferPool

**Covers:** [S2]

**Files:**
- Create: `include/runtime/memory/buffer_pool.hpp`
- Create: `src/runtime/memory/buffer_pool.cpp`
- Create: `tests/test_buffer_pool.cpp`

**Interfaces:**
- Consumes: `MemoryToken` from Task 1
- Produces: `runtime::memory::BufferPool` class

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_buffer_pool.cpp
#include "debug/test.hpp"
#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/memory_token.hpp"

class buffer_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

DEBUG_TEST_F(buffer_pool_fixture, get_and_release_buffer) {
    runtime::memory::BufferPool pool(*token_, 256, 4);
    void* buf = pool.get_buffer();
    DEBUG_EXPECT_NE(buf, nullptr);
    pool.release_buffer(buf);
    DEBUG_EXPECT_EQ(pool.available_blocks(), 4u);
}

DEBUG_TEST_F(buffer_pool_fixture, preallocated_buffers) {
    runtime::memory::BufferPool pool(*token_, 256, 8);
    DEBUG_EXPECT_EQ(pool.total_blocks(), 8u);
    DEBUG_EXPECT_EQ(pool.available_blocks(), 8u);
}

DEBUG_TEST_F(buffer_pool_fixture, expand_pool) {
    runtime::memory::BufferPool pool(*token_, 256, 4);
    pool.expand(4);
    DEBUG_EXPECT_EQ(pool.total_blocks(), 8u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_buffer_pool.exe`
Expected: FAIL (compilation error)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/memory/buffer_pool.hpp
#pragma once
#include <cstddef>
#include <vector>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

class BufferPool {
public:
    BufferPool(MemoryToken& token, size_t block_size, size_t initial_count = 0);

    void* get_buffer();
    void  release_buffer(void* ptr);

    void expand(size_t additional_count);

    size_t block_size() const { return block_size_; }
    size_t total_blocks() const { return total_blocks_; }
    size_t available_blocks() const { return free_list_.size(); }

    ~BufferPool();

private:
    MemoryToken& token_;
    size_t block_size_;
    size_t total_blocks_ = 0;
    std::vector<void*> free_list_;
};

}  // namespace runtime::memory
```

```cpp
// src/runtime/memory/buffer_pool.cpp
#include "runtime/memory/buffer_pool.hpp"
#include <algorithm>

namespace runtime::memory {

BufferPool::BufferPool(MemoryToken& token, size_t block_size, size_t initial_count)
    : token_(token), block_size_(block_size) {
    expand(initial_count);
}

void* BufferPool::get_buffer() {
    if (free_list_.empty()) return nullptr;
    void* buf = free_list_.back();
    free_list_.pop_back();
    return buf;
}

void BufferPool::release_buffer(void* ptr) {
    if (ptr) free_list_.push_back(ptr);
}

void BufferPool::expand(size_t additional_count) {
    for (size_t i = 0; i < additional_count; ++i) {
        void* buf = token_.allocate(block_size_);
        if (!buf) break;
        free_list_.push_back(buf);
        total_blocks_++;
    }
}

BufferPool::~BufferPool() {
    for (void* buf : free_list_) {
        token_.deallocate(buf, block_size_);
    }
}

}  // namespace runtime::memory
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_buffer_pool.exe`
Expected: PASS (3/3 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/buffer_pool.hpp src/runtime/memory/buffer_pool.cpp tests/test_buffer_pool.cpp
git commit -m "feat(runtime): add BufferPool for fixed-size block allocation"
```

---

## Task 4: Arena Allocator

**Covers:** [S2]

**Files:**
- Create: `include/runtime/memory/arena.hpp`
- Create: `src/runtime/memory/arena.cpp`
- Create: `tests/test_arena.cpp`

**Interfaces:**
- Consumes: `MemoryToken` from Task 1
- Produces: `runtime::memory::Arena` class

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_arena.cpp
#include "debug/test.hpp"
#include "runtime/memory/arena.hpp"
#include "runtime/memory/memory_token.hpp"

class arena_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

DEBUG_TEST_F(arena_fixture, allocate_and_reset) {
    runtime::memory::Arena arena(*token_, 1024);
    void* a = arena.allocate(256);
    void* b = arena.allocate(256);
    DEBUG_EXPECT_NE(a, nullptr);
    DEBUG_EXPECT_NE(b, nullptr);
    DEBUG_EXPECT_GT(arena.used(), 0u);
    arena.reset();
    DEBUG_EXPECT_EQ(arena.used(), 0u);
}

DEBUG_TEST_F(arena_fixture, multiple_allocations) {
    runtime::memory::Arena arena(*token_, 1024);
    for (int i = 0; i < 10; ++i) {
        void* ptr = arena.allocate(64);
        DEBUG_EXPECT_NE(ptr, nullptr);
    }
    DEBUG_EXPECT_GT(arena.used(), 0u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_arena.exe`
Expected: FAIL (compilation error)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/memory/arena.hpp
#pragma once
#include <cstddef>
#include <vector>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

class Arena {
public:
    Arena(MemoryToken& token, size_t initial_size = 64 * 1024);

    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void reset();

    size_t used() const { return used_; }
    size_t capacity() const { return capacity_; }

    ~Arena();

private:
    MemoryToken& token_;
    std::vector<void*> blocks_;
    size_t block_size_;
    size_t used_ = 0;
    size_t capacity_ = 0;
    void* current_block_ = nullptr;
    size_t current_offset_ = 0;
};

}  // namespace runtime::memory
```

```cpp
// src/runtime/memory/arena.cpp
#include "runtime/memory/arena.hpp"
#include <algorithm>
#include <cstdint>

namespace runtime::memory {

Arena::Arena(MemoryToken& token, size_t initial_size)
    : token_(token), block_size_(initial_size) {
    current_block_ = token_.allocate(block_size_);
    if (current_block_) {
        blocks_.push_back(current_block_);
        capacity_ = block_size_;
    }
}

void* Arena::allocate(size_t size, size_t alignment) {
    // Align current offset
    uintptr_t ptr = reinterpret_cast<uintptr_t>(current_block_) + current_offset_;
    uintptr_t aligned = (ptr + alignment - 1) & ~(alignment - 1);
    size_t padding = aligned - ptr;

    if (current_offset_ + padding + size > block_size_) {
        // Need new block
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

void Arena::reset() {
    // Keep blocks allocated, just reset offset
    current_offset_ = 0;
    used_ = 0;
}

Arena::~Arena() {
    for (void* block : blocks_) {
        token_.deallocate(block, block_size_);
    }
}

}  // namespace runtime::memory
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_arena.exe`
Expected: PASS (2/2 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/arena.hpp src/runtime/memory/arena.cpp tests/test_arena.cpp
git commit -m "feat(runtime): add Arena scope-based bulk allocator"
```

---

## Task 5: TypedPool (Header-Only)

**Covers:** [S2]

**Files:**
- Create: `include/runtime/memory/typed_pool.hpp`
- Create: `tests/test_typed_pool.cpp`

**Interfaces:**
- Consumes: `MemoryToken` from Task 1
- Produces: `runtime::memory::TypedPool<T>` template

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_typed_pool.cpp
#include "debug/test.hpp"
#include "runtime/memory/typed_pool.hpp"
#include "runtime/memory/memory_token.hpp"

struct test_object {
    int value;
    test_object(int v) : value(v) {}
};

class typed_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

DEBUG_TEST_F(typed_pool_fixture, create_and_destroy) {
    runtime::memory::TypedPool<test_object> pool(*token_, 4);
    auto* obj = pool.create(42);
    DEBUG_EXPECT_NE(obj, nullptr);
    DEBUG_EXPECT_EQ(obj->value, 42);
    pool.destroy(obj);
}

DEBUG_TEST_F(typed_pool_fixture, multiple_objects) {
    runtime::memory::TypedPool<test_object> pool(*token_, 4);
    for (int i = 0; i < 8; ++i) {
        auto* obj = pool.create(i);
        DEBUG_EXPECT_NE(obj, nullptr);
        DEBUG_EXPECT_EQ(obj->value, i);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_typed_pool.exe`
Expected: FAIL (compilation error)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/memory/typed_pool.hpp
#pragma once
#include <vector>
#include <new>
#include "runtime/memory/memory_token.hpp"

namespace runtime::memory {

template<typename T>
class TypedPool {
public:
    TypedPool(MemoryToken& token, size_t initial_count = 64)
        : token_(token) {
        expand(initial_count);
    }

    template<typename... Args>
    T* create(Args&&... args) {
        if (free_list_.empty()) return nullptr;
        void* mem = free_list_.back();
        free_list_.pop_back();
        return new (mem) T(std::forward<Args>(args)...);
    }

    void destroy(T* ptr) {
        if (ptr) {
            ptr->~T();
            free_list_.push_back(ptr);
        }
    }

    size_t total_objects() const { return total_objects_; }
    size_t available_objects() const { return free_list_.size(); }

    ~TypedPool() {
        for (T* obj : free_list_) {
            token_.deallocate(obj, sizeof(T));
        }
    }

private:
    void expand(size_t count) {
        for (size_t i = 0; i < count; ++i) {
            void* mem = token_.allocate(sizeof(T), alignof(T));
            if (!mem) break;
            free_list_.push_back(static_cast<T*>(mem));
            total_objects_++;
        }
    }

    MemoryToken& token_;
    std::vector<T*> free_list_;
    size_t total_objects_ = 0;
};

}  // namespace runtime::memory
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_typed_pool.exe`
Expected: PASS (2/2 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/typed_pool.hpp tests/test_typed_pool.cpp
git commit -m "feat(runtime): add TypedPool type-safe object pool"
```

---

## Task 6: Memory Umbrella Header + CMake

**Covers:** [S2, S5]

**Files:**
- Create: `include/runtime/memory/memory.hpp`
- Create: `src/runtime/memory/CMakeLists.txt`
- Modify: `cmake/Variables.cmake`

**Interfaces:**
- Consumes: All memory components from Tasks 1-5
- Produces: `mylib_runtime` CMake target

- [ ] **Step 1: Create umbrella header**

```cpp
// include/runtime/memory/memory.hpp
#pragma once

#include "runtime/memory/memory_allocator.hpp"
#include "runtime/memory/memory_token.hpp"
#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/arena.hpp"
#include "runtime/memory/typed_pool.hpp"
```

- [ ] **Step 2: Create CMakeLists.txt**

```cmake
# src/runtime/memory/CMakeLists.txt
set(MYLIB_MEMORY_SOURCES
    memory_allocator.cpp
    memory_token.cpp
    buffer_pool.cpp
    arena.cpp
)

mylib_add_library(
    NAME runtime_memory
    SOURCES ${MYLIB_MEMORY_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_allocator.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_token.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/buffer_pool.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/arena.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/typed_pool.hpp
    DEPENDS id message debug
)
```

- [ ] **Step 3: Update Variables.cmake**

Add to `cmake/Variables.cmake`:
```cmake
# Runtime module (replaces standalone thread module)
list(APPEND MYLIB_MODULES runtime)
```

- [ ] **Step 4: Verify build compiles**

Run: `cmake --build . --target mylib_runtime_memory`
Expected: BUILD SUCCESS

- [ ] **Step 5: Commit**

```bash
git add include/runtime/memory/memory.hpp src/runtime/memory/CMakeLists.txt cmake/Variables.cmake
git commit -m "feat(runtime): add memory module CMake configuration"
```

---

## Task 7: Runtime Unified Entry

**Covers:** [S5]

**Files:**
- Create: `include/runtime/runtime.hpp`
- Create: `include/runtime/runtime_config.hpp`
- Create: `src/runtime/runtime.cpp`
- Create: `tests/test_runtime.cpp`

**Interfaces:**
- Consumes: `MemoryAllocator` from Task 2
- Produces: `runtime::Runtime` class

- [ ] **Step 1: Write the failing test**

```cpp
// tests/test_runtime.cpp
#include "debug/test.hpp"
#include "runtime/runtime.hpp"

class runtime_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {
        runtime::Runtime::shutdown();
    }
};

DEBUG_TEST_F(runtime_fixture, init_and_shutdown) {
    runtime::Runtime::init({
        .core_threads = 2,
        .memory_budget = 1024 * 1024
    });
    // No crash = pass
}

DEBUG_TEST_F(runtime_fixture, create_token) {
    runtime::Runtime::init({
        .memory_budget = 1024 * 1024
    });
    runtime::Runtime::create_token("test", 512);
    auto& token = runtime::Runtime::token("test");
    DEBUG_EXPECT_STREQ(token.name(), "test");
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 2: Run test to verify it fails**

Run: `test_runtime.exe`
Expected: FAIL (compilation error)

- [ ] **Step 3: Write minimal implementation**

```cpp
// include/runtime/runtime_config.hpp
#pragma once
#include <cstddef>
#include <vector>

namespace runtime {

struct RuntimeConfig {
    size_t core_threads = 0;
    bool allow_expand = true;
    size_t max_threads = 0;

    size_t memory_budget = 0;
    bool thread_local_cache = false;

    struct TokenConfig {
        const char* name;
        size_t budget;
    };
    std::vector<TokenConfig> tokens;
};

}  // namespace runtime
```

```cpp
// include/runtime/runtime.hpp
#pragma once
#include "runtime/runtime_config.hpp"
#include "runtime/memory/memory_allocator.hpp"

namespace runtime {

class Runtime {
public:
    static void init(const RuntimeConfig& config = {});
    static void shutdown();

    static memory::MemoryAllocator& memory();

    static memory::MemoryToken& token(const char* name);
    static memory::MemoryToken create_token(const char* name, size_t budget);
};

}  // namespace runtime
```

```cpp
// src/runtime/runtime.cpp
#include "runtime/runtime.hpp"
#include <vector>
#include <string>
#include <unordered_map>

namespace runtime {

struct RuntimeState {
    RuntimeConfig config;
    std::unordered_map<std::string, memory::MemoryToken> tokens;
    bool initialized = false;
};

static RuntimeState& state() {
    static RuntimeState s;
    return s;
}

void Runtime::init(const RuntimeConfig& config) {
    auto& s = state();
    s.config = config;
    s.tokens.clear();

    memory::MemoryAllocator::init({
        .total_budget = config.memory_budget,
        .thread_local_cache = config.thread_local_cache
    });

    for (const auto& tc : config.tokens) {
        s.tokens.emplace(tc.name, memory::MemoryToken(tc.name, tc.budget));
    }

    s.initialized = true;
}

void Runtime::shutdown() {
    auto& s = state();
    s.tokens.clear();
    memory::MemoryAllocator::shutdown();
    s.initialized = false;
}

memory::MemoryAllocator& Runtime::memory() {
    return memory::MemoryAllocator::instance();
}

memory::MemoryToken& Runtime::token(const char* name) {
    auto& s = state();
    auto it = s.tokens.find(name);
    if (it == s.tokens.end()) {
        static memory::MemoryToken empty("empty", 0);
        return empty;
    }
    return it->second;
}

memory::MemoryToken Runtime::create_token(const char* name, size_t budget) {
    auto& s = state();
    auto [it, _] = s.tokens.emplace(name, memory::MemoryToken(name, budget));
    return it->second;
}

}  // namespace runtime
```

- [ ] **Step 4: Run test to verify it passes**

Run: `test_runtime.exe`
Expected: PASS (2/2 tests)

- [ ] **Step 5: Commit**

```bash
git add include/runtime/runtime.hpp include/runtime/runtime_config.hpp src/runtime/runtime.cpp tests/test_runtime.cpp
git commit -m "feat(runtime): add Runtime unified entry point"
```

---

## Task 8: Thread Pool Backward Compatibility

**Covers:** [S3]

**Files:**
- Create: `include/thread/pool_forward.hpp`
- Modify: `include/mylib_modules.h`

**Interfaces:**
- Consumes: `runtime::thread::ThreadPool` (existing thread module)
- Produces: `thread::thread_pool` forwarding alias

- [ ] **Step 1: Create forwarding header**

```cpp
// include/thread/pool_forward.hpp
#pragma once

// Backward compatibility forwarding
// Old: #include "thread/pool.hpp"
// New: #include "thread/pool_forward.hpp" or #include "runtime/runtime.hpp"

#include "thread/pool.hpp"

// The existing thread::thread_pool class remains unchanged
// Users can continue using it directly or migrate to runtime::thread::ThreadPool
// No code changes required for existing users
```

- [ ] **Step 2: Update mylib_modules.h**

In `include/mylib_modules.h`, update the thread module reference:
```cpp
// Before:
// #include "thread/thread.hpp"
// After:
#include "runtime/runtime.hpp"
```

- [ ] **Step 3: Verify backward compatibility**

Create a simple test that uses the old API:
```cpp
// tests/test_thread_compat.cpp
#include "thread/pool_forward.hpp"

int main() {
    auto& pool = thread::thread_pool::get_instance();
    pool.init(2);
    auto token = pool.submit([] { return 42; });
    int result = token.get();
    pool.shut_down();
    return result == 42 ? 0 : 1;
}
```

Run: `test_thread_compat.exe`
Expected: PASS (exit code 0)

- [ ] **Step 4: Commit**

```bash
git add include/thread/pool_forward.hpp include/mylib_modules.h tests/test_thread_compat.cpp
git commit -m "feat(runtime): add backward-compatible thread pool forwarding"
```

---

## Task 9: Integration Tests

**Covers:** [S6]

**Files:**
- Create: `tests/test_runtime_integration.cpp`

**Interfaces:**
- Consumes: All components from Tasks 1-8
- Produces: Full integration test suite

- [ ] **Step 1: Write integration test**

```cpp
// tests/test_runtime_integration.cpp
#include "debug/test.hpp"
#include "runtime/runtime.hpp"
#include <atomic>
#include <vector>

class runtime_integration_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        runtime::Runtime::init({
            .core_threads = 4,
            .memory_budget = 1024 * 1024,
            .tokens = {
                {"ai_network", 512 * 1024},
                {"thread_pool", 64 * 1024}
            }
        });
    }
    void tear_down() override {
        runtime::Runtime::shutdown();
    }
};

DEBUG_TEST_F(runtime_integration_fixture, thread_pool_with_memory_tokens) {
    auto& token = runtime::Runtime::token("ai_network");
    DEBUG_EXPECT_EQ(token.budget(), 512u * 1024);

    void* buf = token.allocate(1024);
    DEBUG_EXPECT_NE(buf, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 1024u);

    token.deallocate(buf, 1024);
    DEBUG_EXPECT_EQ(token.allocated(), 0u);
}

DEBUG_TEST_F(runtime_integration_fixture, concurrent_allocation) {
    auto& token = runtime::Runtime::token("ai_network");
    std::atomic<int> success_count{0};

    auto task = [&token, &success_count]() {
        void* buf = token.allocate(256);
        if (buf) {
            success_count++;
            token.deallocate(buf, 256);
        }
    };

    // Submit multiple tasks that allocate memory
    auto& pool = thread::thread_pool::get_instance();
    std::vector<thread::task_token<void>> futures;
    for (int i = 0; i < 10; ++i) {
        futures.push_back(pool.submit(task));
    }
    for (auto& f : futures) {
        f.wait();
    }
    DEBUG_EXPECT_EQ(success_count, 10);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests();
    thread::thread_pool::get_instance().shut_down();
    return result;
}
```

- [ ] **Step 1: Write the integration test**

```cpp
// tests/test_runtime_integration.cpp
#include "debug/test.hpp"
#include "runtime/runtime.hpp"
#include "thread/pool.hpp"
#include <atomic>
#include <vector>

class runtime_integration_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        runtime::Runtime::init({
            .core_threads = 4,
            .memory_budget = 1024 * 1024,
            .tokens = {
                {"ai_network", 512 * 1024},
                {"thread_pool", 128 * 1024}
            }
        });
    }
    void tear_down() override {
        runtime::Runtime::shutdown();
    }
};

DEBUG_TEST_F(runtime_integration_fixture, token_access) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    DEBUG_EXPECT_STREQ(ai_token.name(), "ai_network");
    DEBUG_EXPECT_EQ(ai_token.budget(), 512u * 1024);

    void* ptr = ai_token.allocate(1024);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(ai_token.allocated(), 1024u);
}

DEBUG_TEST_F(runtime_integration_fixture, concurrent_allocation) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    std::atomic<int> success_count{0};

    auto& pool = thread::thread_pool::get_instance();
    std::vector<thread::task_token<void>> futures;

    for (int i = 0; i < 10; ++i) {
        futures.push_back(pool.submit([&ai_token, &success_count] {
            void* ptr = ai_token.allocate(256);
            if (ptr) {
                success_count++;
                ai_token.deallocate(ptr, 256);
            }
        }));
    }

    for (auto& f : futures) {
        f.wait();
    }

    DEBUG_EXPECT_EQ(success_count.load(), 10);
}

DEBUG_TEST_F(runtime_integration_fixture, buffer_pool_with_runtime) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    runtime::memory::BufferPool pool(ai_token, 256, 8);

    std::vector<void*> buffers;
    for (int i = 0; i < 8; ++i) {
        void* buf = pool.get_buffer();
        DEBUG_EXPECT_NE(buf, nullptr);
        buffers.push_back(buf);
    }

    for (void* buf : buffers) {
        pool.release_buffer(buf);
    }

    DEBUG_EXPECT_EQ(pool.available_blocks(), 8u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests();
    thread::thread_pool::get_instance().shut_down();
    return result;
}
```

- [ ] **Step 2: Run test to verify it passes**

Run: `test_runtime_integration.exe`
Expected: PASS (3/3 tests)

- [ ] **Step 3: Commit**

```bash
git add tests/test_runtime_integration.cpp
git commit -m "test(runtime): add integration tests for Runtime + Memory + Thread"
```

---

## Task 10: Final Build Verification

**Covers:** All

**Files:**
- No new files

**Interfaces:**
- Consumes: All previous tasks
- Produces: Full build verification

- [ ] **Step 1: Full project build**

Run: `cmake --build . --target mylib_runtime --target mylib_runtime_memory`
Expected: BUILD SUCCESS

- [ ] **Step 2: Run all runtime tests**

Run: `ctest -R "test_memory_|test_buffer_|test_arena_|test_typed_|test_runtime"`
Expected: ALL PASS

- [ ] **Step 3: Run backward compatibility test**

Run: `test_thread_compat.exe`
Expected: PASS (exit code 0)

- [ ] **Step 4: Final commit**

```bash
git add -A
git commit -m "feat(runtime): complete memory pool module with thread pool integration

- MemoryAllocator: core allocator with global pool
- MemoryToken: budget control with uid::UID identification
- BufferPool: fixed-size block pool for large allocations
- Arena: scope-based bulk allocator
- TypedPool<T>: type-safe object pool
- Runtime: unified entry point for thread + memory
- Backward compatibility: thread::thread_pool forwarding preserved
- Tests: 20+ test cases using debug::test framework"
```

---

## Summary

| Task | Component | Tests | Est. Time |
|------|-----------|-------|-----------|
| 1 | MemoryToken | 5 | 30 min |
| 2 | MemoryAllocator | 3 | 30 min |
| 3 | BufferPool | 3 | 20 min |
| 4 | Arena | 2 | 20 min |
| 5 | TypedPool | 2 | 15 min |
| 6 | CMake + Umbrella | - | 15 min |
| 7 | Runtime | 2 | 30 min |
| 8 | Backward Compat | 1 | 15 min |
| 9 | Integration | 3 | 30 min |
| 10 | Final Verify | - | 15 min |
| **Total** | | **21** | **~3.5 hrs** |
