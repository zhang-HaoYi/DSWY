# mylib 重构计划：从 Header-Only 到标准库架构

## 一、项目现状分析

### 1.1 当前架构

```
lib/                          ← 纯头文件目录
├── mylib_modules.h           ← 模块注册中心
├── module_loader/            ← 模块生命周期管理（单例）
├── message/                  ← 日志模块
├── config/                   ← 配置管理
├── file/                     ← 文件操作
├── thread/                   ← 线程池
├── network/                  ← 网络通信
├── communication/            ← 进程通信
├── AI/                       ← AI功能（神经网络、RL）
├── CV_frame/                 ← 计算机视觉
├── rhi/                      ← 渲染硬件接口（DX12/OpenGL）
├── UI/                       ← 用户界面（Terminal/Window）
├── python/                   ← Python集成
├── adb/                      ← 安卓调试
├── office/                   ← 办公文档
├── aria2/                    ← 下载工具
├── argparse/                 ← 命令行参数
└── id/                       ← ID生成
```

### 1.2 当前问题

- **无构建系统**：缺少 CMakeLists.txt，无法通过 find_package() 导入
- **无库导出**：所有代码 inline，编译时间长，二进制体积大
- **无跨平台机制**：Windows 专有代码缺乏 Linux 回退实现
- **无版本管理**：缺少 vcpkg 集成，依赖管理混乱
- **无测试体系**：缺少单元测试，重构风险高

### 1.3 模块依赖关系

```
优先级 1000: message (基础，无依赖)
优先级 950:  argparse, id (无依赖)
优先级 900:  config, file (依赖 message)
优先级 850:  thread (依赖 message)
优先级 800:  network, communication (依赖 message, thread)
优先级 700:  AI, CV_frame, aria2, python (依赖 message, config, file, network)
优先级 600:  rhi, adb, office (依赖 message, config, file)
优先级 500:  UI (依赖 message, config, rhi)
```

## 二、目标架构

### 2.1 目录结构

```
mylib/
├── CMakeLists.txt             ← 根构建配置
├── cmake/                     ← CMake 辅助脚本
│   ├── mylib-config.cmake.in  ← find_package 配置模板
│   ├── mylib-targets.cmake.in ← 导出目标模板
│   ├── DetectPlatform.cmake   ← 平台检测
│   └── InstallRules.cmake     ← 安装规则
├── include/                   ← 公共头文件（仅声明）
│   └── mylib/
│       ├── config.hpp         ← 全局配置宏（导出宏、编译选项）
│       ├── version.hpp        ← 版本信息
│       ├── message/
│       │   └── message.hpp
│       ├── config/
│       ├── file/
│       ├── thread/
│       ├── network/
│       ├── communication/
│       ├── AI/
│       ├── CV_frame/
│       ├── rhi/
│       ├── UI/
│       ├── python/
│       ├── adb/
│       ├── office/
│       ├── aria2/
│       ├── argparse/
│       └── id/
├── src/                       ← 源文件（实现）
│   ├── CMakeLists.txt
│   ├── message/
│   │   ├── message.cpp
│   │   └── CMakeLists.txt
│   ├── config/
│   ├── file/
│   └── ... (每个模块一个子目录)
├── tests/                     ← 测试代码
│   ├── unit/                  ← 单元测试
│   └── integration/           ← 集成测试
├── examples/                  ← 使用示例
├── ports/                     ← vcpkg 端口文件
│   └── mylib/
│       ├── portfile.cmake
│       ├── vcpkg.json
│       └── CMakeLists.txt
└── old/                       ← 归档的旧代码
    └── header_only_backup/    ← 重构前的 lib/ 完整备份
```

### 2.2 导出宏设计

```cpp
// include/mylib/config.hpp
#pragma once

// 编译模式选择
#ifdef MYLIB_STATIC
  #define MYLIB_API
#else
  #ifdef _WIN32
    #ifdef MYLIB_EXPORTS
      #define MYLIB_API __declspec(dllexport)
    #else
      #define MYLIB_API __declspec(dllimport)
    #endif
  #elif defined(__GNUC__) || defined(__clang__)
    #ifdef MYLIB_EXPORTS
      #define MYLIB_API __attribute__((visibility("default")))
    #else
      #define MYLIB_API
    #endif
  #else
    #define MYLIB_API
  #endif
#endif

// 平台检测宏
#ifdef _WIN32
  #define MYLIB_PLATFORM_WINDOWS
#elif defined(__linux__)
  #define MYLIB_PLATFORM_LINUX
#elif defined(__APPLE__)
  #define MYLIB_PLATFORM_MACOS
#endif
```

## 三、重构阶段划分

### 阶段 0：基础设施准备（2-3 天）

**目标**：建立目录结构、导出宏、备份旧代码

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 0.1 备份现有代码 | P0 | `old/header_only_backup/` |
| 0.2 创建新目录结构 | P0 | `include/`, `src/`, `tests/`, `cmake/`, `ports/` |
| 0.3 编写导出宏头文件 | P0 | `include/mylib/config.hpp` |
| 0.4 编写版本头文件 | P1 | `include/mylib/version.hpp` |
| 0.5 分析模板代码 | P1 | 模板代码清单（不可分离的部分） |

**关键决策**：
- 模板代码（如 `task_token<T>`、神经网络层模板）保留在头文件中
- `stb_image.h`/`stb_truetype.h` 等第三方 header-only 库不修改
- `inline` 全局变量需要特殊处理：使用函数返回静态局部变量替代

### 阶段 1：CMake 构建系统（3-4 天）

**目标**：实现模块化编译、静态/动态库切换、find_package 支持

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 1.1 根 CMakeLists.txt | P0 | 项目定义、选项、全局配置 |
| 1.2 模块级 CMakeLists.txt | P0 | 每个模块独立编译配置 |
| 1.3 依赖管理系统 | P0 | PUBLIC/PRIVATE/INTERFACE 链接 |
| 1.4 静态/动态库切换 | P0 | `BUILD_SHARED_LIBS` 选项 |
| 1.5 find_package 支持 | P0 | `mylib-config.cmake.in` |
| 1.6 安装规则 | P1 | 头文件、库文件、CMake 配置安装 |

**根 CMakeLists.txt 核心结构**：

```cmake
cmake_minimum_required(VERSION 3.20)
project(mylib VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 选项
option(MYLIB_BUILD_SHARED "构建动态库" OFF)
option(MYLIB_BUILD_TESTS "构建测试" OFF)
option(MYLIB_INSTALL "安装目标" ON)

# 全局导出宏
if(MYLIB_BUILD_SHARED)
  add_compile_definitions(MYLIB_EXPORTS)
endif()

# 模块子目录
add_subdirectory(src)

# 测试
if(MYLIB_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# 安装
if(MYLIB_INSTALL)
  include(cmake/InstallRules.cmake)
endif()
```

**模块 CMakeLists.txt 模板**（以 message 为例）：

```cmake
# src/message/CMakeLists.txt
add_library(mylib_message
  message.cpp
)

target_include_directories(mylib_message
  PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_message
  PRIVATE
    # 模块内部依赖
)

target_compile_definitions(mylib_message
  PRIVATE
    MYLIB_EXPORTS  # 导出宏
)

set_target_properties(mylib_message PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
```

### 阶段 2：核心模块分离（7-10 天）

**目标**：将实现从 .h 迁移到 .cpp，头文件仅保留声明

**分离顺序**（按依赖从底向上）：

#### 第 1 批：基础模块（无依赖或低依赖）

| 模块 | 文件数 | 特殊处理 |
|------|--------|----------|
| id | 1 | 简单，先完成 |
| message | 6 | inline 全局变量处理 |
| config | 2 | 简单 |
| file | 2 | 路径处理 |
| argparse | 1 | 纯 header-only（第三方） |

#### 第 2 批：系统模块

| 模块 | 文件数 | 特殊处理 |
|------|--------|----------|
| thread | 3 | 线程池模板处理 |
| network | 9 | 平台相关代码 |
| communication | 5 | **重点**：Windows/Linux 分离 |

#### 第 3 批：业务模块

| 模块 | 文件数 | 特殊处理 |
|------|--------|----------|
| AI | 15+ | 大量模板代码保留在头文件 |
| CV_frame | 20+ | OpenCV 依赖 |
| python | 12 | Python C API |
| office | 3 | COM/OLE |
| adb | 2 | 外部进程调用 |
| aria2 | 1 | JSON RPC |

#### 第 4 批：大型模块

| 模块 | 文件数 | 特殊处理 |
|------|--------|----------|
| rhi | 50+ | **核心 header-only + 后端分离** |
| UI | 30+ | Terminal + Window 两套系统 |

**RHI 模块分离架构**：

```
rhi/                           ← 核心接口层（header-only）
├── types.h                    ← 类型定义、枚举、结构体
├── context.h                  ← 上下文抽象接口
├── device.h                   ← 设备抽象接口
├── resources.h                ← 资源抽象接口
├── backend_registry.h         ← 后端注册机制
├── compute_shader.h           ← 计算着色器接口
└── ...

src/rhi_dx12/                  ← DirectX12 后端（编译库）
├── CMakeLists.txt
├── dx12_context.cpp           ← DX12 上下文实现
├── dx12_device.cpp            ← DX12 设备实现
├── dx12_resources.cpp         ← DX12 资源实现
└── ...

src/rhi_opengl/                ← OpenGL 后端（编译库）
├── CMakeLists.txt
├── gl_context.cpp             ← OpenGL 上下文实现
├── gl_device.cpp              ← OpenGL 设备实现
├── gl_resources.cpp           ← OpenGL 资源实现
└── ...
```

**分离策略**：
- **核心接口层**：保持 header-only，纯虚基类定义
- **DirectX12 后端**：分离为独立编译模块 `mylib_rhi_dx12`
- **OpenGL 后端**：分离为独立编译模块 `mylib_rhi_opengl`
- **后端自动注册**：使用静态初始化自动注册后端

**CMake 依赖关系**：
```
mylib_rhi (INTERFACE)          ← 核心接口，无编译产物
    ↓
mylib_rhi_dx12 (STATIC/SHARED) ← DX12 后端，依赖 mylib_rhi
mylib_rhi_opengl (STATIC/SHARED) ← OpenGL 后端，依赖 mylib_rhi
```

**后端选择机制**：
```cpp
// 用户代码
#include "rhi/rhi.h"

// 链接 mylib_rhi_dx12 后自动注册 DX12 后端
// 链接 mylib_rhi_opengl 后自动注册 OpenGL 后端

auto ctx = rhi::create_context(rhi::backend_type::directx12);
```

**UI 模块分离架构**：

```
UI/                            ← 核心接口层（header-only）
├── Terminal/                  ← 终端 UI（纯 header-only）
│   ├── terminal_ui.h          ← 终端 UI 入口
│   ├── canvas.h               ← 画布
│   ├── color.h                ← 颜色
│   ├── primitives.h           ← 原语绘制
│   └── control/               ← 控件
└── Window/                    ← 窗口 UI
    ├── core/                  ← 核心接口（header-only）
    │   ├── ui_types.h         ← 类型定义
    │   ├── ui_context.h       ← 上下文抽象
    │   ├── ui_device.h        ← 设备抽象
    │   └── ui_renderer.h      ← 渲染器抽象
    ├── utils/                 ← 工具类（header-only）
    ├── control/               ← 控件（header-only）
    └── backend/               ← 后端注册机制
        └── backend_registry.h ← 后端注册器

src/ui_sdl2/                   ← SDL2 后端（编译库）
├── CMakeLists.txt
└── sdl2_backend_register.cpp  ← SDL2 后端注册

src/ui_rhi/                    ← RHI 后端（编译库）
├── CMakeLists.txt
└── rhi_backend_register.cpp   ← RHI 后端注册
```

**分离策略**：
- **核心接口层**：保持 header-only，纯虚基类定义
- **Terminal UI**：完整保留为 header-only（无外部依赖）
- **SDL2 后端**：分离为独立编译模块 `mylib_ui_sdl2`
- **RHI 后端**：分离为独立编译模块 `mylib_ui_rhi`
- **后端自动注册**：使用静态初始化自动注册后端

**CMake 依赖关系**：
```
mylib_ui (INTERFACE)           ← 核心接口，无编译产物
    ↓
mylib_ui_sdl2 (STATIC/SHARED)  ← SDL2 后端，依赖 mylib_ui + SDL2
mylib_ui_rhi (STATIC/SHARED)   ← RHI 后端，依赖 mylib_ui + mylib_rhi
```

**后端选择机制**：
```cpp
// 用户代码
#include "UI/Window/core/ui_core.h"

// 链接 mylib_ui_sdl2 后自动注册 SDL2 后端
// 链接 mylib_ui_rhi 后自动注册 RHI 后端

auto ctx = ui::create_context(ui::ui_backend_type::sdl2);
```

#### 第 5 批：AI 网络模块深度分离（依赖 RHI）

| 子模块 | 文件数 | 可分离内容 | 特殊处理 |
|--------|--------|------------|----------|
| network/core | 3 | 激活函数、损失函数、优化器 | 部分模板保留头文件 |
| network/layers | 1 | 层实现（非模板部分） | 模板参数特化 |
| network/models | 1 | ANN 网络实现 | 依赖 layers |

**分离策略**：
- 激活函数（activate.h）：Sigmoid、ReLU、Tanh 等可分离到 .cpp
- 损失函数（loss.h）：MSE、CrossEntropy 等可分离
- 优化器（optimizer.h）：SGD、Adam 等可分离
- 层模板（layer.h）：保留头文件，但特化版本可分离
- 网络模型（ann_network.h）：部分实现可分离

**依赖关系**：
```
AI/network/models → AI/network/layers → AI/network/core
                                    ↓
                                  rhi (GPU 加速，可选)
```

#### 第 6 批：CV_frame GPU 后端分离（依赖 RHI）

| 子模块 | 文件数 | 可分离内容 | 特殊处理 |
|--------|--------|------------|----------|
| screen_capture | 1 | DXGI 桌面复制 | Windows 专用，依赖 RHI |
| yolo | 3+ | GPU 推理后端 | ONNX Runtime GPU |
| cv_frame_core | 1 | 图像处理核心 | OpenCV CPU 回退 |

**分离策略**：
- screen_capture.h：DXGI 桌面捕获分离到 `screen_capture_dxgi.cpp`
- yolo GPU 后端：CUDA/TensorRT 推理分离到独立文件
- 保留 CPU 回退实现：`screen_capture_cpu.cpp`

**平台分离模式**：
```
CV_frame/
├── screen_capture.hpp        ← 统一接口
├── screen_capture_cpu.cpp    ← CPU 实现（跨平台）
├── screen_capture_dxgi.cpp   ← DXGI 实现（Windows）
└── screen_capture_x11.cpp    ← X11 实现（Linux，未来）
```

**GPU 后端条件编译**：
```cpp
// screen_capture.hpp
namespace cv_frame {
    class screen_capture {
    public:
        static std::unique_ptr<screen_capture> create();
        virtual cv::Mat capture() = 0;
        virtual ~screen_capture() = default;
    };
}

// screen_capture.cpp
#if defined(_WIN32) && defined(USE_DXGI)
    #include "screen_capture_dxgi.cpp"
#else
    #include "screen_capture_cpu.cpp"
#endif
```

**分离规则**：

```
头文件 (.hpp) 保留：
├── 类/函数声明
├── 宏定义
├── 模板定义（无法分离）
├── inline 函数（短小函数）
└── 常量定义

源文件 (.cpp) 包含：
├── 非模板函数实现
├── 类成员函数实现（非 inline）
├── 全局变量初始化
├── 静态局部变量
└── 平台相关代码实现
```

**inline 全局变量处理模式**：

```cpp
// 重构前 (message.h)
inline bool log_enable = true;
inline log_manager mes;

// 重构后 (message.hpp)
MYLIB_API bool& get_log_enable();
MYLIB_API log_manager& get_log_manager();

// 重构后 (message.cpp)
static bool g_log_enable = true;
static log_manager g_mes;

bool& get_log_enable() { return g_log_enable; }
log_manager& get_log_manager() { return g_mes; }
```

### 阶段 3：跨平台回退机制（4-5 天）

**目标**：实现 Windows/Linux 条件编译，功能不可用时自动回退

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 3.1 平台抽象层 | P0 | `include/mylib/platform.hpp` |
| 3.2 系统功能检测 | P0 | CMake feature detection |
| 3.3 Windows 专有代码隔离 | P0 | `_win.cpp` 文件 |
| 3.4 Linux 回退实现 | P0 | `_linux.cpp` 文件 |
| 3.5 回退功能验证 | P1 | 测试用例 |

**重点关注模块**：

| 模块 | Windows 特性 | Linux 回退方案 |
|------|-------------|----------------|
| communication | 命名管道、CreateProcess | POSIX 管道、fork/exec |
| network | Winsock2 | POSIX sockets |
| thread | Windows API | pthread |
| file | Windows API | POSIX API |
| rhi | DirectX 12 | 不可用（仅 OpenGL） |

**平台抽象层示例**：

```cpp
// include/mylib/platform.hpp
#pragma once
#include "config.hpp"

#ifdef MYLIB_PLATFORM_WINDOWS
  #include <windows.h>
  #define MYLIB_PATH_SEPARATOR '\\'
#else
  #include <unistd.h>
  #include <sys/types.h>
  #define MYLIB_PATH_SEPARATOR '/'
#endif

// 统一类型
#ifdef _WIN64
  typedef __int64 mylib_ssize_t;
  typedef unsigned __int64 mylib_size_t;
#else
  typedef long mylib_ssize_t;
  typedef unsigned long mylib_size_t;
#endif
```

### 阶段 4：vcpkg 集成（2-3 天）

**目标**：创建符合 vcpkg 规范的端口文件，支持多平台构建

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 4.1 vcpkg.json | P0 | 包元数据、依赖 |
| 4.2 portfile.cmake | P0 | 构建指令 |
| 4.3 版本控制 | P1 | 版本文件 |
| 4.4 多平台测试 | P1 | 构建验证 |

**vcpkg.json 示例**：

```json
{
  "name": "mylib",
  "version-string": "1.0.0",
  "description": "A comprehensive C++ utility library",
  "homepage": "https://github.com/yourname/mylib",
  "license": "MIT",
  "dependencies": [
    { "name": "fmt", "version>=": "10.0.0" },
    { "name": "nlohmann-json" },
    { "name": "opencv4", "default-features": false },
    { "name": "sdl2" }
  ],
  "features": {
    "rhi-dx12": {
      "description": "DirectX 12 backend",
      "dependencies": ["directx-headers"]
    },
    "rhi-opengl": {
      "description": "OpenGL backend",
      "dependencies": ["glew", "glfw3"]
    },
    "python": {
      "description": "Python integration",
      "dependencies": ["python3"]
    }
  }
}
```

**portfile.cmake 示例**：

```cmake
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO yourname/mylib
    REF v${VERSION}
    SHA512 <hash>
    HEAD_REF main
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DMYLIB_BUILD_TESTS=OFF
        -DMYLIB_BUILD_SHARED=${MYLIB_BUILD_SHARED}
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/mylib)

vcpkg_fixup_pkgconfig()
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
```

### 阶段 5：验证与测试（4-5 天）

**目标**：确保重构后功能完整、API 兼容、跨平台可用

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 5.1 单元测试框架 | P0 | Google Test / Catch2 |
| 5.2 核心模块测试 | P0 | message, config, file, thread |
| 5.3 网络模块测试 | P1 | network, communication |
| 5.4 跨平台构建测试 | P0 | Windows MSVC + Linux GCC |
| 5.5 API 兼容性验证 | P1 | 向后兼容测试 |
| 5.6 vcpkg 安装测试 | P1 | 完整安装流程 |

**测试策略**：

```
tests/
├── CMakeLists.txt
├── unit/
│   ├── test_message.cpp      ← 日志输出、级别、格式化
│   ├── test_config.cpp       ← 配置读写、层级
│   ├── test_file.cpp         ← 文件读写、路径操作
│   ├── test_thread.cpp       ← 线程池、任务调度
│   └── test_network.cpp      ← TCP/UDP 连接
├── integration/
│   ├── test_module_loader.cpp ← 模块加载、依赖解析
│   └── test_full_chain.cpp    ← 端到端测试
└── compatibility/
    └── test_api_compat.cpp   ← API 兼容性验证
```

### 阶段 6：文档更新（2 天）

**目标**：完善使用文档、API 文档、迁移指南

| 任务 | 优先级 | 交付物 |
|------|--------|--------|
| 6.1 README 更新 | P0 | 安装、使用、构建说明 |
| 6.2 API 文档 | P1 | Doxygen 配置 |
| 6.3 迁移指南 | P0 | 重构前后对比 |
| 6.4 vcpkg 使用文档 | P1 | 安装、配置、故障排查 |

## 四、风险点与应对策略

### 4.1 高风险

| 风险 | 影响 | 概率 | 应对策略 |
|------|------|------|----------|
| inline 全局变量链接错误 | 构建失败 | 极高 | 使用函数返回静态局部变量 |
| 模板代码无法分离 | 部分模块保持 header-only | 高 | 文档标注，提供编译选项 |
| Windows/Linux 行为差异 | 功能不完整 | 中 | 功能检测 + 回退实现 |
| 模块间隐式依赖 | 链接顺序错误 | 中 | CMake 依赖图验证 |

### 4.2 中风险

| 风险 | 影响 | 概率 | 应对策略 |
|------|------|------|----------|
| 导出宏遗漏 | 用户链接失败 | 中 | 自动化脚本检查 |
| CMake 依赖传递错误 | find_package 后编译失败 | 中 | 测试验证 |
| 第三方依赖版本冲突 | 跨平台构建失败 | 中 | vcpkg 版本锁定 |
| 性能回归 | 编译时间增加 | 低 | 基准测试对比 |

### 4.3 低风险

| 风险 | 影响 | 概率 | 应对策略 |
|------|------|------|----------|
| 文档更新滞后 | 用户困惑 | 低 | CI 检查文档同步 |
| stb 等第三方库处理 | 冗余代码 | 低 | 保持原样，文档说明 |

## 五、实施建议

### 5.1 渐进式路线

**推荐采用三阶段渐进式策略，降低风险**：

```
第一阶段（1周）：最小可行构建系统
├── 建立 CMake 项目结构
├── 保留所有代码在 lib/（不修改）
├── 提供 mylib::header_only INTERFACE 目标
└── 交付物：用户可以用 find_package(mylib) + target_link_libraries 使用

第二阶段（2-3周）：核心模块分离
├── 只分离基础模块（message, config, file, thread, id）
├── 建立 MYLIB_API 导出机制
├── 保留其余模块为 header-only
└── 交付物：用户可以链接编译库（部分模块）

第三阶段（2-3周）：全面分离 + 跨平台
├── 分离所有模块
├── 实现 Linux 回退
├── vcpkg 发布
└── 交付物：完整的标准 C++ 库
```

### 5.2 关键原则

1. **向后兼容优先**：保留 `lib/` 作为 header-only 入口，新用户可以逐步迁移
2. **双模支持**：同时支持 header-only 和编译库模式（通过宏切换）
3. **自动化优先**：编写脚本批量处理导出宏、文件分离
4. **测试驱动**：每完成一个模块分离，立即运行测试验证
5. **文档同步**：代码变更后立即更新文档

### 5.3 自动化脚本建议

```bash
#!/bin/bash
# scripts/separate_implementation.sh
# 自动分离头文件中的实现到源文件

# 1. 扫描所有 .h 文件，识别非模板函数实现
# 2. 生成对应的 .cpp 文件
# 3. 在头文件中添加声明
# 4. 添加 MYLIB_API 导出宏

# 注意：此脚本需要人工审核生成的代码
```

## 六、里程碑

| 里程碑 | 时间 | 交付物 | 验证标准 |
|--------|------|--------|----------|
| M0: 基础设施完成 | 第 3 天 | 目录结构、导出宏、备份 | 目录创建完成，导出宏编译通过 |
| M1: 构建系统可用 | 第 7 天 | CMakeLists.txt、find_package | cmake + make 成功，find_package 可用 |
| M2: 核心模块分离 | 第 14 天 | message/config/file/thread 分离 | 单元测试通过 |
| M3: 跨平台支持 | 第 19 天 | Linux 回退实现 | Linux GCC 编译通过 |
| M4: 大型模块分离 | 第 24 天 | rhi/UI 分离完成 | 模块测试通过 |
| M4.5: AI 网络模块分离 | 第 27 天 | AI/network 核心组件分离 | 激活函数、优化器测试通过 |
| M4.6: CV_frame GPU 后端分离 | 第 30 天 | screen_capture DXGI 分离 | GPU 捕获测试通过 | ✅ 已完成 (2026-05-22) |
| M5: 全面分离 | 第 33 天 | 所有模块分离完成 | 全部测试通过 |
| M6: vcpkg 发布 | 第 36 天 | 端口文件、版本控制 | vcpkg install mylib 成功 |
| M7: 文档完善 | 第 38 天 | 使用文档、API 文档、迁移指南 | 文档完整，示例可运行 |

## 七、验收标准

1. **构建系统**：支持 CMake 3.20+，find_package() 可用
2. **库模式**：支持静态库(.lib/.a)和动态库(.dll/.so)
3. **跨平台**：Windows (MSVC) + Linux (GCC/Clang)
4. **vcpkg**：可通过 vcpkg 安装和使用
5. **API 兼容**：重构前后 API 保持一致（或提供迁移指南）
6. **测试覆盖**：核心模块测试覆盖率 > 80%
7. **文档完整**：包含安装、使用、API、迁移指南

## 八、附录

### A. 模块分离检查清单

每个模块分离时需完成：

- [ ] 头文件仅保留声明、宏、模板、inline 函数
- [ ] 源文件包含非模板函数实现
- [ ] 所有导出函数/类添加 MYLIB_API 宏
- [ ] CMakeLists.txt 配置编译、链接、依赖
- [ ] 单元测试编写并通过
- [ ] 平台相关代码隔离（_win.cpp / _linux.cpp）
- [ ] 文档更新（API 说明、依赖关系）

### B. CMake 最佳实践

1. 使用 `target_*` 命令而非全局命令
2. 正确区分 PUBLIC/PRIVATE/INTERFACE 依赖
3. 使用 `$<BUILD_INTERFACE:>` 和 `$<INSTALL_INTERFACE:>`
4. 启用位置无关代码（PIC）
5. 设置合理的符号可见性
6. 生成 Config.cmake 和 Targets.cmake 文件
7. 支持版本范围语法（find_package(mylib 1.0...1.9)）

### C. vcpkg 最佳实践

1. 使用 `vcpkg.json` 而非 `CONTROL` 文件
2. 锁定依赖版本，避免 ABI 不兼容
3. 提供可选功能（features）
4. 测试所有支持的平台组合
5. 遵循 vcpkg 目录规范
6. 提供 pkg-config 文件（Linux）
