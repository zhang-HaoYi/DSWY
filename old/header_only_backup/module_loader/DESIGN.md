# module_loader 模块开发方案

> **模块定位**：为 mylib_h 提供统一的模块注册、加载和生命周期管理能力，扩展现有 `backend_registry` 模式，实现按需加载、依赖编排、线程安全控制。
>
> **文档元信息** | 创建：2026-05-02 | 最后更新：2026-05-02

---

## 一、目标与动机

### 1.1 现状

mylib_h 采用 **100% Header-only** 架构，所有模块通过 `#include` 静态链接。现有的 `backend_registry`（RHI）和 `ui_backend_registry`（UI）仅支持**单个子系统内部**的后端切换，缺乏**跨模块级别**的统一管理和按需加载。

现有注册器设计参考：
- [backend_registry.h](file:///E:/文档/work_space/C++/mylib/mylib_h/rhi/backend_registry.h) - RHI 后端注册器
- [backend_registry.h](file:///E:/文档/work_space/C++/mylib/mylib_h/UI/Window/backend/backend_registry.h) - UI 后端注册器

### 1.2 目标

在不破坏现有架构的前提下，新增 `module_loader` 模块，提供：

- **模块元数据注册**：每个模块声明自身名称、版本、依赖、优先级
- **依赖自动解析**：根据依赖关系图自动计算加载顺序
- **生命周期管理**：统一的初始化/关闭顺序控制，支持模块级状态查询
- **模块查询**：运行时查询已注册/已加载的模块列表及其状态
- **与现有注册器整合**：统一管理 RHI、UI 等子系统的注册器，无需修改现有代码

---

## 二、模块结构

```
mylib_h/module_loader/
├── module_loader.h          # 模块加载器核心类（单例）
├── module_meta.h            # 模块元数据定义
├── module_macros.h          # 模块注册声明宏
├── module_exception.h       # 异常类型定义
├── DESIGN.md                # 本文档
└── README.md                # 使用指南（可选）
```

---

## 三、核心接口设计

### 3.1 模块元数据（`module_meta.h`）

```cpp
enum class module_state {
    unregistered,    // 未注册
    registered,      // 已注册但未初始化
    initializing,    // 初始化中（用于循环依赖检测）
    initialized,     // 已初始化
    failed,          // 初始化失败
    shutting_down    // 关闭中
};

struct module_meta {
    std::string name;                          // 模块名（如 "message"、"rhi"）
    std::string version;                       // 语义化版本（如 "1.0.0"）
    std::vector<std::string> deps;             // 依赖的其他模块名
    int priority = 0;                          // 同级依赖时的加载优先级（越大越先加载）

    std::function<void()> init;                // 初始化回调（可选）
    std::function<void()> shutdown;            // 关闭回调（可选）

    module_state state = module_state::unregistered;  // 运行时状态
    std::string error_message;                 // 初始化失败时的错误信息
};
```

**字段说明**：
- `priority`：当两个模块无直接依赖关系时，通过优先级决定加载顺序
- `state`：用于运行时状态追踪和循环依赖检测
- `error_message`：记录初始化失败原因，便于调试

### 3.2 异常定义（`module_exception.h`）

```cpp
class module_exception : public std::runtime_error {
public:
    enum class type {
        not_registered,        // 模块未注册
        already_loaded,        // 模块已加载
        circular_dependency,   // 循环依赖
        init_failed,           // 初始化失败
        dependency_failed,     // 依赖模块初始化失败
        shutdown_failed        // 关闭失败
    };

    module_exception(type error_type, std::string message);

    type get_error_type() const;

private:
    type error_type_;
};
```

**使用示例**：
```cpp
// 抛出异常
throw module_exception(
    module_exception::type::circular_dependency,
    "检测到循环依赖: rhi -> message -> rhi"
);

// 捕获处理
try {
    module_loader::instance().load("rhi");
} catch (const module_exception& e) {
    switch (e.get_error_type()) {
        case module_exception::type::circular_dependency:
            // 处理循环依赖
            break;
        case module_exception::type::init_failed:
            // 处理初始化失败
            break;
        // ...
    }
}
```

### 3.3 加载器接口（`module_loader.h`）

```cpp
class module_loader {
public:
    // === 单例 ===
    static module_loader& instance();

    // === 注册 ===
    void register_module(const module_meta& meta);
    bool is_registered(const std::string& name) const;

    // === 加载控制 ===
    void load(const std::string& name);                  // 加载单个模块（含依赖解析）
    void load_all();                                     // 加载所有已注册模块
    void unload(const std::string& name);                // 卸载单个模块（含依赖模块）
    void unload_all();                                   // 卸载所有已加载模块

    // === 状态查询 ===
    bool is_loaded(const std::string& name) const;
    module_state get_state(const std::string& name) const;
    std::vector<std::string> get_loaded_modules() const;
    std::vector<std::string> get_registered_modules() const;
    const module_meta& get_meta(const std::string& name) const;

    // === 依赖图分析 ===
    std::vector<std::string> get_dependency_order(const std::string& name) const;  // 获取模块加载顺序
    std::vector<std::string> get_dependents(const std::string& name) const;        // 获取依赖该模块的其他模块

private:
    module_loader() = default;
    ~module_loader() = default;

    module_loader(const module_loader&) = delete;
    module_loader& operator=(const module_loader&) = delete;

    // === 内部实现 ===
    void resolve_dependencies(const std::string& name,
                              std::vector<std::string>& order,
                              std::unordered_set<std::string>& visiting);

    void init_module(module_meta& meta);
    void shutdown_module(module_meta& meta);

    // === 线程安全 ===
    mutable std::mutex mutex_;
    std::unordered_map<std::string, module_meta> registry_;  // 已注册的模块
};
```

### 3.4 注册宏（`module_macros.h`）

```cpp
// === 基础注册宏 ===
// 仅注册模块元数据，不含 init/shutdown 回调
#define MYLIB_MODULE_REGISTER(name, version, ...) \
    namespace mylib { \
        static bool _module_reg_##name = []() { \
            module_loader::instance().register_module({#name, version, {__VA_ARGS__}}); \
            return true; \
        }(); \
    }

// === 带回调的注册宏 ===
// 注册模块并绑定 init/shutdown 函数
#define MYLIB_MODULE_REGISTER_WITH_CALLBACKS(name, version, init_fn, shutdown_fn, ...) \
    namespace mylib { \
        static bool _module_reg_##name = []() { \
            module_meta meta; \
            meta.name = #name; \
            meta.version = version; \
            meta.deps = {__VA_ARGS__}; \
            meta.init = init_fn; \
            meta.shutdown = shutdown_fn; \
            module_loader::instance().register_module(meta); \
            return true; \
        }(); \
    }

// === 带优先级的注册宏 ===
#define MYLIB_MODULE_REGISTER_WITH_PRIORITY(name, version, priority, ...) \
    namespace mylib { \
        static bool _module_reg_##name = []() { \
            module_meta meta; \
            meta.name = #name; \
            meta.version = version; \
            meta.deps = {__VA_ARGS__}; \
            meta.priority = priority; \
            module_loader::instance().register_module(meta); \
            return true; \
        }(); \
    }
```

**使用示例**：
```cpp
// message/print.h - 最基础模块，无依赖
MYLIB_MODULE_REGISTER(message, "1.0.0")

// thread/pool.h - 依赖 message
MYLIB_MODULE_REGISTER_WITH_CALLBACKS(
    thread, "1.0.0",
    []() { /* 初始化线程池 */ },
    []() { /* 关闭线程池 */ },
    "message"
)

// rhi/core.h - 依赖 message，设置高优先级
MYLIB_MODULE_REGISTER_WITH_PRIORITY(rhi, "1.0.0", 10, "message")
```

---

## 四、加载与卸载流程

### 4.1 加载流程（含依赖解析）

```
load("ui")
  │
  ├─ 检查注册状态 → 未注册抛出 module_exception(not_registered)
  ├─ 检查加载状态 → 已加载则直接返回
  │
  ├─ 依赖解析（深度优先拓扑排序）
  │    ├─ ui 依赖 ["message", "config", "rhi"]
  │    ├─ 递归解析 rhi → 依赖 ["message"]
  │    │    └─ message 无依赖 → 加入加载队列
  │    ├─ config 依赖 ["message"] → message 已在队列
  │    └─ ui 自身 → 加入加载队列末尾
  │
  ├─ 按队列顺序初始化
  │    ├─ message.init()  → state = initialized
  │    ├─ config.init()   → state = initialized
  │    ├─ rhi.init()      → state = initialized
  │    └─ ui.init()       → state = initialized
  │
  └─ 返回成功
```

### 4.2 卸载流程（反序关闭）

```
unload("rhi")
  │
  ├─ 检查是否有其他已加载模块依赖 rhi
  │    └─ 如有，先递归卸载依赖模块
  │
  ├─ 按加载顺序反序关闭
  │    └─ rhi.shutdown()  → state = unregistered
  │
  └─ 返回成功
```

### 4.3 循环依赖检测

在依赖解析过程中，使用 `visiting` 集合追踪当前正在解析的模块链：

```cpp
void resolve_dependencies(const std::string& name,
                          std::vector<std::string>& order,
                          std::unordered_set<std::string>& visiting) {
    if (visiting.count(name)) {
        throw module_exception(
            module_exception::type::circular_dependency,
            "检测到循环依赖: " + name
        );
    }

    auto& meta = registry_.at(name);
    if (meta.state == module_state::initialized) {
        return;  // 已加载的模块无需重复解析
    }

    visiting.insert(name);

    for (const auto& dep : meta.deps) {
        resolve_dependencies(dep, order, visiting);
    }

    visiting.erase(name);
    order.push_back(name);
}
```

---

## 五、与现有注册器的整合

现有注册器**无需修改**，通过 `module_loader` 统一编排：

```
module_loader（顶层编排）
    │
    ├─ message 模块（无依赖，最先初始化）
    ├─ thread 模块（依赖 message）
    ├─ config 模块（依赖 message）
    ├─ rhi 模块（依赖 message）
    │    └─ init() 内部调用 register_opengl_backend()  // 现有 backend_registry
    ├─ UI 模块（依赖 message、config、rhi）
    │    └─ init() 内部调用 register_all_backends()     // 现有 ui_backend_registry
    └─ ...
```

**集成要点**：
1. 各模块的 `init()` 回调中可以调用现有注册器的注册函数
2. `module_loader` 不干涉模块内部实现，仅负责加载顺序编排
3. 模块可以不注册到 `module_loader`，继续使用传统的 `#include` 静态链接方式

---

## 六、跨平台适配设计

### 6.1 平台兼容性目标

| 平台 | 编译器 | 状态 |
|------|--------|------|
| Windows | MSVC (Visual Studio 18 2026) | ✅ 已验证 |
| Linux | GCC 13+ / Clang 16+ | ✅ 兼容设计 |
| macOS | Apple Clang 15+ | 🔲 预留支持 |

### 6.2 平台相关代码隔离

```cpp
#ifdef _WIN32
    // Windows 平台实现
    #include <windows.h>
    #define MYLIB_PLATFORM_WINDOWS
#elif defined(__linux__)
    // Linux 平台实现
    #define MYLIB_PLATFORM_LINUX
#elif defined(__APPLE__)
    // macOS 平台实现
    #define MYLIB_PLATFORM_MACOS
#endif
```

### 6.3 动态库加载适配（未来扩展）

当前 `module_loader` 采用 Header-only 静态链接方式，无需平台差异处理。
为未来动态库插件加载预留跨平台接口：

```cpp
class dynamic_library {
public:
    bool load(const std::string& path);
    void* get_symbol(const std::string& name);
    void unload();

private:
#ifdef _WIN32
    HMODULE handle_ = nullptr;
#elif defined(__linux__) || defined(__APPLE__)
    void* handle_ = nullptr;
#endif
};
```

**平台 API 映射**：

| 操作 | Windows | Linux/macOS |
|------|---------|-------------|
| 加载库 | `LoadLibrary()` | `dlopen()` |
| 获取符号 | `GetProcAddress()` | `dlsym()` |
| 卸载库 | `FreeLibrary()` | `dlclose()` |
| 错误获取 | `GetLastError()` | `dlerror()` |

### 6.4 路径处理适配

动态库路径在不同平台使用不同分隔符：

```cpp
inline std::string normalize_path(const std::string& path) {
#ifdef _WIN32
    // Windows 使用反斜杠
    std::string result = path;
    std::replace(result.begin(), result.end(), '/', '\\');
    return result;
#else
    // Linux/macOS 使用正斜杠
    std::string result = path;
    std::replace(result.begin(), result.end(), '\\', '/');
    return result;
#endif
}
```

**库文件命名约定**：

| 平台 | 前缀 | 扩展名 | 示例 |
|------|------|--------|------|
| Windows | 无 | `.dll` | `mylib_rhi.dll` |
| Linux | `lib` | `.so` | `libmylib_rhi.so` |
| macOS | `lib` | `.dylib` | `libmylib_rhi.dylib` |

### 6.5 线程安全适配

C++ 标准库的 `std::mutex` 在所有目标平台上行为一致，无需平台条件编译：

```cpp
// 跨平台线程安全，无需额外处理
mutable std::mutex mutex_;
```

### 6.6 宏定义跨平台兼容

注册宏使用 C++ 标准特性，不依赖平台特定行为：

```cpp
// 使用 static 局部变量保证跨平台初始化顺序
#define MYLIB_MODULE_REGISTER(name, version, ...) \
    namespace mylib { \
        static bool _module_reg_##name = []() { \
            /* 所有平台行为一致 */ \
            return true; \
        }(); \
    }
```

---

## 七、设计约束

| 约束 | 说明 |
|------|------|
| Header-only | 所有实现使用 `inline`，保持现有架构不变 |
| 零新依赖 | 仅依赖 C++ 标准库 + 现有 message 模块（用于日志输出） |
| 向后兼容 | 现有模块无需修改即可使用，注册为可选行为 |
| 线程安全 | `load()`、`unload()` 和状态查询使用 `std::mutex` 保护 |
| 循环依赖检测 | 使用 DFS 遍历 + visiting 集合检测，发现即抛出异常 |
| 异常安全 | 初始化失败时自动回滚已初始化的依赖模块 |
| 跨平台兼容 | 所有代码在 Windows/Linux/macOS 上编译通过，动态库加载预留平台适配层 |

---

## 八、典型使用场景

### 场景 1：最小化启动（按需加载）

```cpp
// 只启动需要的模块
module_loader::instance().load("message");
module_loader::instance().load("rhi");     // 自动加载依赖的 message
// 此时 thread、config、AI 等模块均未初始化，节省资源
```

### 场景 2：全量启动

```cpp
// 启动所有已注册模块
module_loader::instance().load_all();

// ... 应用程序运行 ...

// 退出时关闭所有模块
module_loader::instance().unload_all();
```

### 场景 3：模块状态查询

```cpp
// 检查模块是否已加载
if (module_loader::instance().is_loaded("rhi")) {
    // rhi 已初始化
}

// 获取所有已加载模块
auto loaded = module_loader::instance().get_loaded_modules();
for (const auto& name : loaded) {
    auto state = module_loader::instance().get_state(name);
    std::cout << name << ": " << static_cast<int>(state) << "\n";
}

// 查看 rhi 的依赖加载顺序
auto order = module_loader::instance().get_dependency_order("rhi");
// 输出: ["message", "rhi"]
```

### 场景 4：异常处理

```cpp
try {
    module_loader::instance().load("ui");
} catch (const module_exception& e) {
    switch (e.get_error_type()) {
        case module_exception::type::circular_dependency:
            // 记录循环依赖错误
            break;
        case module_exception::type::init_failed:
            // 模块初始化失败，查看错误信息
            std::cerr << "初始化失败: " << e.what() << "\n";
            break;
        case module_exception::type::dependency_failed:
            // 依赖模块初始化失败
            break;
    }
}
```

### 场景 5：模块自注册（在各自头文件中）

```cpp
// message/print.h 中
MYLIB_MODULE_REGISTER(message, "1.0.0")

// thread/pool.h 中
MYLIB_MODULE_REGISTER_WITH_CALLBACKS(
    thread, "1.0.0",
    []() { thread_pool::init(); },
    []() { thread_pool::shutdown(); },
    "message"
)
```

---

## 九、后续演进方向

当前方案聚焦于**编译时注册 + 运行时编排**，未来可考虑：

1. **动态库插件加载**：将部分模块编译为 DLL/SO，通过 `LoadLibrary`/`dlopen` 运行时加载
2. **模块热重载**：在开发阶段支持模块重新编译后热替换
3. **模块配置文件**：通过 JSON 配置文件声明启用/禁用的模块列表
4. **模块间通信总线**：基于 message 模块构建模块间的消息通信机制

---

> 本方案仅涉及模块元数据与加载编排，不改变各模块内部实现，不影响现有编译流程。
