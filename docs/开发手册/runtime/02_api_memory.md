# 内存池 API 字典

## MemoryToken

### 头文件

```cpp
#include "runtime/memory/memory_token.hpp"
```

### 命名空间

```cpp
namespace runtime::memory
```

### 类定义

```cpp
class MemoryToken {
public:
    MemoryToken(const char* name, size_t budget);
    MemoryToken create_child(const char* name, size_t budget);
    bool expand_budget(size_t extra);
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void  deallocate(void* ptr, size_t size);
    const char* name() const;
    size_t budget() const;
    size_t allocated() const;
    size_t available() const;
    ~MemoryToken();
};
```

### 方法说明

| 方法 | 说明 |
|------|------|
| `MemoryToken(name, budget)` | 构造令牌，指定名称和预算（字节） |
| `create_child(name, budget)` | 创建子令牌，预算从父令牌扣除；子令牌销毁时强制释放内存并归还全部 budget_ |
| `expand_budget(extra)` | 扩容预算，空间不够时自动向父令牌级联请求 |
| `allocate(size, alignment)` | 分配内存，超预算返回 nullptr |
| `deallocate(ptr, size)` | 释放内存，归还预算 |
| `name()` | 获取令牌名称 |
| `budget()` | 获取总预算 |
| `allocated()` | 获取已分配量 |
| `available()` | 获取可用量 = budget - allocated |

### 使用示例

```cpp
// 创建令牌
runtime::memory::MemoryToken token("ai_network", 512 * 1024 * 1024);

// 分配内存
void* ptr = token.allocate(1024);
if (ptr) {
    // 使用内存
    token.deallocate(ptr, 1024);
}

// 创建子令牌
auto child = token.create_child("conv_layer", 64 * 1024 * 1024);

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

## MemoryAllocator

### 头文件

```cpp
#include "runtime/memory/memory_allocator.hpp"
```

### 类定义

```cpp
class MemoryAllocator {
public:
    static void init(const AllocatorConfig& config = {});
    static void shutdown();
    static MemoryToken create_token(const char* name, size_t budget);
    static void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    static void deallocate(void* ptr, size_t size);
    static MemoryAllocator& instance();
};

struct AllocatorConfig {
    size_t total_budget = 0;           // 0 = 无限制
    bool thread_local_cache = false;
};
```

### 使用示例

```cpp
// 初始化
runtime::memory::MemoryAllocator::init({
    .total_budget = 1024 * 1024 * 1024  // 1GB
});

// 创建令牌
auto token = runtime::memory::MemoryAllocator::create_token("test", 1024);

// 全局分配（不绑定令牌）
void* ptr = runtime::memory::MemoryAllocator::allocate(256);
runtime::memory::MemoryAllocator::deallocate(ptr, 256);

// 关闭
runtime::memory::MemoryAllocator::shutdown();
```

---

## BufferPool

### 头文件

```cpp
#include "runtime/memory/buffer_pool.hpp"
```

### 类定义

```cpp
class BufferPool {
public:
    BufferPool(MemoryToken& token, size_t block_size, size_t initial_count = 0);
    void* get_buffer();
    void  release_buffer(void* ptr);
    void expand(size_t additional_count);
    size_t block_size() const;
    size_t total_blocks() const;
    size_t available_blocks() const;
    ~BufferPool();
};
```

### 使用示例

```cpp
runtime::memory::MemoryToken token("ai", 1024 * 1024);
runtime::memory::BufferPool pool(token, sizeof(float) * 1024, 16);

// 获取缓冲区
void* buf = pool.get_buffer();
// 使用缓冲区...
pool.release_buffer(buf);
```

---

## Arena

### 头文件

```cpp
#include "runtime/memory/arena.hpp"
```

### 类定义

```cpp
class Arena {
public:
    Arena(MemoryToken& token, size_t initial_size = 64 * 1024);
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    void reset();
    size_t used() const;
    size_t capacity() const;
    ~Arena();
};
```

### 使用示例

```cpp
runtime::memory::MemoryToken token("ai", 1024 * 1024);
runtime::memory::Arena arena(token, 1024 * 1024);

// 批量分配
void* a = arena.allocate(256);
void* b = arena.allocate(256);

// 批量释放
arena.reset();  // a, b 全部失效
```

---

## TypedPool<T>

### 头文件

```cpp
#include "runtime/memory/typed_pool.hpp"
```

### 类定义

```cpp
template<typename T>
class TypedPool {
public:
    TypedPool(MemoryToken& token, size_t initial_count = 64);
    template<typename... Args>
    T* create(Args&&... args);
    void destroy(T* ptr);
    size_t total_objects() const;
    size_t available_objects() const;
    ~TypedPool();
};
```

### 使用示例

```cpp
struct Task {
    int id;
    Task(int i) : id(i) {}
};

runtime::memory::MemoryToken token("thread", 16 * 1024 * 1024);
runtime::memory::TypedPool<Task> pool(token, 64);

// 创建对象
auto* task = pool.create(42);

// 销毁对象
pool.destroy(task);
```
