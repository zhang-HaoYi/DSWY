# mylib

C++23 多功能头文件库，涵盖 AI、计算机视觉、渲染硬件接口、窗口 UI、网络通信、线程池、文件系统等 15+ 模块。采用 Header-only 构建，无独立编译单元。

## 模块总览

| 模块 | 功能 | 状态 |
|------|------|------|
| `message` | 日志、控制台、ANSI 颜色、进度条 | 稳定 |
| `config` | JSON 配置管理、多语言 i18n | 稳定 |
| `file` | 跨平台文件读取（GBK/UTF-8/UTF-16）、目录工具 | 稳定 |
| `thread` | 线程池（动态扩展、任务令牌） | 稳定 |
| `id` | 唯一 ID 管理（引用计数、空闲回收） | 稳定 |
| `argparse` | 命令行参数解析（类 Python argparse） | 稳定 |
| `communication` | 进程间管道通信（跨平台）、Shell 执行 | 稳定 |
| `network` | TCP 客户端/服务器、UDP 套接字 | 稳定 |
| `python` | Python 虚拟环境管理、双向管道通信、脚本执行 | 稳定 |
| `AI` | Ollama LLM 集成、AI Agent、MCP 工具、神经网络（卷积/全连接层、优化器、损失函数） | 活跃 |
| `CV_frame` | YOLO 目标检测（ONNX Runtime）、相机管理、屏幕捕获、图像处理 | 稳定 |
| `rhi` | 渲染硬件接口：OpenGL 后端、场景图、PBR 材质、后处理管线、glTF 加载、计算着色器 | 活跃 |
| `UI/Window` | 窗口 UI 框架：SDL2/RHI 双后端、控件系统、布局管理器 | 活跃 |
| `UI/Terminal` | 终端 UI：交互式菜单、文本输入 | 稳定 |
| `module_loader` | 模块生命周期管理、依赖解析（拓扑排序）、循环检测 | 稳定 |
| `office` | Office 文档读写（Word/Excel/PowerPoint，基于 XML/ZIP） | 稳定 |
| `aria2` | aria2 RPC 下载管理客户端 | 稳定 |
| `adb` | Android 设备管理、实时屏幕捕获 | 稳定 |

独立子项目 `yolo/` 包含完整的图像标注工具、数据集管理和训练流水线。

## 架构

```
mylib_h/                  # Header-only 头文件库
├── message/              # 基础模块（所有模块依赖）
├── config/               # 配置与国际化
├── file/                 # 文件系统
├── thread/               # 线程池
├── network/              # TCP/UDP 网络
├── communication/        # 进程通信
├── AI/                   # AI 框架
│   ├── network/          # 神经网络（层、优化器、模型）
│   └── only_api/         # LLM API 客户端
├── CV_frame/             # 计算机视觉
│   ├── yolo/             # YOLO 检测
│   └── camera/           # 相机管理
├── rhi/                  # 渲染硬件接口
│   ├── opengl/           # OpenGL 后端
│   ├── scene/            # 场景图
│   ├── material/         # PBR 材质系统
│   ├── asset/            # 资源管理与 glTF 加载
│   └── postprocess/      # 后处理管线
├── UI/
│   ├── Window/           # 窗口 UI（SDL2/RHI 后端）
│   └── Terminal/         # 终端 UI
├── python/               # Python 集成
├── module_loader/        # 模块加载器
├── office/               # Office 文档
├── aria2/                # 下载管理
├── adb/                  # Android 调试
├── id/                   # 唯一 ID
└── argparse/             # 参数解析
```

## 构建

### 环境要求

- C++ 编译器：MSVC（Visual Studio 18 2026）或 GCC 13+（Linux）
- CMake 3.20+
- C++ 标准：C++23
- vcpkg 依赖管理

### 依赖库

| 库名 | 用途 | 安装 |
|------|------|------|
| OpenCV | 计算机视觉 | `vcpkg install opencv4:x64-windows` |
| nlohmann_json | JSON 解析 | `vcpkg install nlohmann-json:x64-windows` |
| pugixml | XML 解析 | `vcpkg install pugixml:x64-windows` |
| httplib | HTTP 通信 | `vcpkg install httplib:x64-windows` |
| glfw3 | OpenGL 窗口 | `vcpkg install glfw3:x64-windows` |
| GLEW | OpenGL 扩展 | `vcpkg install glew:x64-windows` |
| SDL2 | 窗口系统（可选） | `vcpkg install sdl2:x64-windows` |
| ONNX Runtime | 神经网络推理（可选） | vcpkg 安装 |

### 编译步骤

```bash
# CMake 构建（推荐）
cd mylib
cmake -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release

# 输出目录
# build/bin/Release/mylib.exe
# build/bin/Release/yolo.exe
```

## 使用方式

### 引入方式

在 `include_directories` 中添加 `mylib_h/` 路径，直接 `#include` 即可。所有模块均为 Header-only，无需链接。

```cpp
// 日志输出
#include "message/print.h"
MES::print(MES::_inf, "Hello from mylib");

// 配置管理
#include "config/config.h"
config::load_config("config.json");
std::string db_host = config::config_get_string("database.host");

// 线程池
#include "thread/pool.h"
auto& pool = thread::thread_pool::get_instance();
auto token = pool.submit([](int a, int b) { return a + b; }, 3, 4);
int result = token.get();

// YOLO 目标检测
#include "CV_frame/yolo/yolo.h"
CV::yolo::yolo_task_token detector;
detector.set_param("model_path", "res/model/yolov8n.onnx");
detector.detect(image, results);
```

### 模块初始化

使用 `module_loader` 统一管理模块生命周期：

```cpp
#include "mylib_modules.h"

int main() {
    register_all_modules();  // 注册所有模块（自动解析依赖）
    init_all_modules();      // 按依赖顺序初始化

    // ... 业务逻辑 ...

    shutdown_all_modules();  // 逆序关闭
    return 0;
}
```

## 关键设计原则

- **Header-only**：所有模块在 `.h` 文件中实现，无需单独编译单元
- **RAII**：资源管理使用智能指针和 RAII 模式
- **线程安全**：多线程组件使用 `std::mutex` / `std::shared_mutex` 保护
- **蛇形命名**：函数、变量、类名统一使用 `snake_case`
- **中文注释**：关键逻辑和复杂算法使用中文注释
- **跨平台**：Windows/Linux 条件编译（`#ifdef _WIN32`）

## 项目结构

```
mylib/
├── mylib_h/              # Header-only 头文件库（核心代码）
├── mylib/                # 主程序与测试
│   ├── 源.cpp            # 入口点
│   ├── navigation/       # 测试导航系统
│   └── tests/            # 测试用例
├── yolo/                 # YOLO 独立子项目
│   ├── annotation/       # 图像标注工具
│   └── res/              # 资源文件
├── build/                # CMake 构建输出
├── res/                  # 运行时资源（着色器、配置等）
└── CMakeLists.txt        # CMake 构建配置
```
