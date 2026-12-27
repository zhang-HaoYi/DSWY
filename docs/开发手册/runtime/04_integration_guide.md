# 集成指南

## 模块依赖

### CMake 配置

```cmake
# 依赖 runtime 模块
dswy_add_library(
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

auto& pool = runtime::get_pool();
pool.init(4);
auto token = pool.submit([] { return 42; });
```

**迁移步骤：**

1. 头文件：`#include "thread/pool.hpp"` → `#include "runtime/thread_pool.hpp"`
2. 命名空间：`thread::thread_pool` → `runtime::thread_pool`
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
dswy_add_simple_test(test_my_module runtime debug_test)
```

## DSWY_* 统合变量与兼容别名（基础组件一期）

本模块调试与诊断相关变量统一由 debug 层统合，CMake 与 C++ 源码均按三段结构组织（声明区 -> 变量别名向后兼容区 -> 正文要求合规区）；正文只使用 `DSWY_*`，旧名通过兼容别名与环境变量回退保持逐位兼容。

| 统合入口 | 包含位置 | 说明 |
|----------|----------|------|
| `cmake/DSWYDebugConfig.cmake` | `src/runtime/CMakeLists.txt` 用 `../../cmake/DSWYDebugConfig.cmake`；`src/runtime/memory`、`device`、`registry` 用 `../../../cmake/DSWYDebugConfig.cmake`；`tests/runtime/CMakeLists.txt` 用 `../../cmake/DSWYDebugConfig.cmake` | 以 `DSWY_*` 为规范名主入口，未显式给定 `DSWY_*` 时回退 `MYLIB_*`，别名区回写 `MYLIB_*`；`include_guard(DIRECTORY)` 保证幂等 |
| `include/debug/debug_config.hpp` | `src/runtime/thread_pool.cpp`、`src/runtime/device/cpu_info.cpp`、`tests/runtime/test_thread_pool_affinity.cpp`、`test_device.cpp`、`bench_thread_pool.cpp` | 声明 `DSWY_*` 宏与环境变量键，并派生 `MYLIB_*` 兼容别名 |

| CMake 规范变量 | 兼容别名 | 构建目标（真实名 / ALIAS） |
|----------------|----------|----------------------------|
| `DSWY_RUNTIME_SOURCES` | `MYLIB_RUNTIME_SOURCES` | `dswy_runtime` / `mylib_runtime` |
| `DSWY_DEVICE_SOURCES` / `DSWY_DEVICE_DXGI_LINK` | `MYLIB_DEVICE_SOURCES` / `MYLIB_DEVICE_DXGI_LINK` | `dswy_runtime_device` / `mylib_runtime_device` |
| `DSWY_MEMORY_SOURCES` | `MYLIB_MEMORY_SOURCES` | `dswy_runtime_memory` / `mylib_runtime_memory` |
| `DSWY_REGISTRY_SOURCES` | `MYLIB_REGISTRY_SOURCES` | `dswy_runtime_registry` / `mylib_runtime_registry` |

库目标以 dswy_* 为真实构建名（`dswy_add_library` 创建），mylib_* 为 ALIAS 兼容别名；链接处直接使用 dswy_*，根 CMakeLists.txt 在 WIN32 下包装的 `target_link_libraries` 不接受 ALIAS 名。DXGI 系统库链接条件由 `DSWY_DEVICE_DXGI_LINK` 控制（声明区按 `WIN32` 赋值，别名区同步 `MYLIB_DEVICE_DXGI_LINK`）。CPU 架构宏 `DSWY_DEVICE_X86` / `DSWY_DEVICE_ARM` 统一由 `include/debug/debug_config.hpp` 声明并派生旧名别名，`src/runtime/device/cpu_info.cpp` 不再散落 `#ifndef` 缺省定义。

### 运行期诊断环境变量

读取一律经 `dswy::debug::env_on` / `env_canonical`（`include/debug/env.hpp`）：优先取 `DSWY_` 规范键，未设置或空值时自动回退同名 `MYLIB_` 旧键。

| 规范键 | 兼容旧键 | 用途 |
|--------|----------|------|
| `DSWY_THREAD_POOL_LOG` | `MYLIB_THREAD_POOL_LOG` | 每任务日志开关 |
| `DSWY_POOL_FORCE_TOPOLOGY` | `MYLIB_POOL_FORCE_TOPOLOGY` | 拓扑退化注入 |
| `DSWY_POOL_FORCE_BIND_FAIL` | `MYLIB_POOL_FORCE_BIND_FAIL` | 绑定失败注入 |
| `DSWY_BENCH_PROBE` | `MYLIB_BENCH_PROBE` | 基准探针开关 |
| `DSWY_BENCH_GIT_HEAD` | `MYLIB_BENCH_GIT_HEAD` | 基准 HEAD 覆盖 |
| `DSWY_T4_DUMP_INVENTORY` | `MYLIB_T4_DUMP_INVENTORY` | 真机静态清单打印 |

### 回归目标与测试路径

`tests/runtime/` 下测试源文件按 `test_<单元名称>.cpp` 命名，输出至 `build/tests/<Release|Debug>/runtime/`（含 thread 相关单测）；`bench_thread_pool` 为基准，不注册 CTest。按 STANDARDS §4.6 提供 `test_runtime` 聚合目标，覆盖本目录 19 个 `test_*` 目标（不含 `bench_thread_pool`）；新增测试时须同步追加到 `_DSWY_RUNTIME_ALL_TEST_TARGETS`。原统一入口单测目标 `test_runtime` 已改名 `test_runtime_entry`（源文件仍为 `tests/runtime/test_runtime.cpp`），以避免与聚合目标重名。无断言纯打印的 `test_thread.cpp` / `test_thread_pool.cpp` 已按 STANDARDS §4.2 摘除，测试注册统一走 `dswy_add_simple_test` / `dswy_add_executable`。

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
