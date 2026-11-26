# 集成指南

## 模块依赖

### CMake 配置

```cmake
# 依赖 runtime 模块
mylib_add_library(
    NAME your_module
    SOURCES your_source.cpp
    DEPENDS runtime  # 或 runtime_memory 单独使用内存池
)
```

### 依赖关系图

```
runtime 模块
├── runtime_memory (内存子模块)
│   ├── id
│   ├── message
│   └── debug
└── thread_pool (线程池)
    └── message
```

## 向后兼容迁移

### 从 thread 模块迁移

**旧代码：**
```cpp
#include "thread/pool.hpp"

auto& pool = thread::thread_pool::get_instance();
pool.init(4);
auto token = pool.submit([] { return 42; });
```

**新代码（推荐）：**
```cpp
#include "runtime/thread_pool.hpp"

auto& pool = runtime::thread::get_pool();
pool.init(4);
auto token = pool.submit([] { return 42; });
```

**迁移步骤：**

1. 头文件：`#include "thread/pool.hpp"` → `#include "runtime/thread_pool.hpp"`
2. 命名空间：`thread::thread_pool` → `runtime::thread::thread_pool`
3. 便捷函数：`thread::get_pool()` → `runtime::get_pool()`

### CMake 依赖迁移

**旧配置：**
```cmake
DEPENDS thread
```

**新配置：**
```cmake
DEPENDS runtime
```

## 内存池集成

### AI 模块集成示例

```cpp
// conv_layer.h
#include "runtime/memory/buffer_pool.hpp"

class Conv2dLayer {
public:
    Conv2dLayer(runtime::memory::MemoryToken& token)
        : col_buffer_pool_(token, sizeof(float) * max_col_size_, 16) {}

    void forward(...) {
        void* col_buffer = col_buffer_pool_.get_buffer();
        // ... 计算 ...
        col_buffer_pool_.release_buffer(col_buffer);
    }

private:
    runtime::memory::BufferPool col_buffer_pool_;
};
```

### Runtime 初始化

```cpp
#include "runtime/runtime.hpp"

void init_runtime() {
    runtime::Runtime::init({
        .core_threads = 8,
        .memory_budget = 1024 * 1024 * 1024,  // 1GB
        .tokens = {
            {"ai_network", 512 * 1024 * 1024},
            {"thread_pool", 16 * 1024 * 1024}
        }
    });
}

void shutdown_runtime() {
    runtime::Runtime::shutdown();
}
```

## 测试配置

### 使用 debug::test 框架

```cpp
#include "debug/test.hpp"
#include "runtime/memory/memory_token.hpp"

class my_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

DEBUG_TEST_F(my_fixture, allocate_and_deallocate) {
    void* ptr = token_->allocate(256);
    DEBUG_EXPECT_NE(ptr, nullptr);
    token_->deallocate(ptr, 256);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

### CMake 测试配置

```cmake
mylib_add_simple_test(test_my_module runtime debug_test)
```

## 常见问题

### Q: 线程池和内存池有什么关系？

A: 它们是独立的组件，通过 Runtime 统一管理。线程池可以使用内存池分配内存，但这不是必须的。

### Q: 如何选择使用哪个内存分配器？

A:
- **MemoryToken**：需要预算控制的场景（如 AI 模块）
- **BufferPool**：频繁分配相同大小缓冲区
- **Arena**：单次推理/训练中频繁分配小对象
- **TypedPool**：频繁创建/销毁特定类型对象

### Q: 向后兼容会持续多久？

A: 转发头文件会一直保留，但建议逐步迁移到新的命名空间。

## 全局 locale 陷阱

### 禁止在库/宿主代码中调用 `std::locale::global(...)`

`std::locale::global(...)` 改变的是**整个进程**的默认 locale，而非调用者所在模块——所有后续创建的
流、以及所有隐式使用全局 locale 的格式化路径都会被波及：

1. **数字千分位分组污染日志与序列化输出**：全局 locale 一旦带千分位分组（如 Windows 用户区域
   zh-CN 的默认 locale），`std::ostream << 1234567` 会输出 `1,234,567`。网关进程实测：仅一次
   `locale::global` 调用即产生 **427+ 处**千分位逗号混入日志/序列化输出，破坏下游按固定格式
   解析日志与 JSON 的逻辑。
2. **是中文路径场景异常的诱因之一**：网关实证——移除 `locale::global` 后，中文 exe 目录下
   5/5 次运行不再崩溃。根因虽未完全定位，但该调用是两次实验间的**唯一变量**，与全局 locale
   的进程级副作用吻合（宽窄字符转换、路径流格式化均走全局 locale）。

### 建议

- 库代码与宿主代码**一律避免** `std::locale::global(...)`；保持 C 默认全局 locale。
- 需要特定 locale 行为时，用局部 locale **imbue 到特定流**，影响面收敛到该流：

  ```cpp
  std::ostringstream oss;
  oss.imbue(std::locale(""));          // 仅此流带用户区域格式
  oss << std::showbase << 1234567;     // 其他流不受影响
  ```

- 确需数字与日志格式无关时，也可对特定流 imbue `std::locale::classic()`（C locale）显式锁格式。
