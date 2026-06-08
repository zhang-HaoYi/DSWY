# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

## 构建

- C++20，CMake 3.20+
- 依赖管理：vcpkg (见 `vcpkg.json`)

```bash
cmake -B build -S . -DMYLIB_BUILD_TESTS=ON
cmake --build build
```

## 模块

| 模块 | 说明 |
|------|------|
| [message](include/message/README.md) | 日志系统、控制台操作、ANSI 颜色、进度条 |
| [config](include/config/README.md) | JSON 配置加载、解析、缓存（单例、线程安全） |
| [thread](include/thread/README.md) | 高性能线程池，支持动态扩展和任务令牌 |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取、目录遍历、文件搜索 |
| [network](include/network/README.md) | 跨平台网络模块，TCP/UDP 客户端与服务器 |
| [communication](include/communication/README.md) | 进程间通信（IPC）、Shell 命令执行（Windows） |
| [argparse](include/argparse/README.md) | 軽量级命令行参数解析器，类 Python argparse API |
| [python](include/python/README.md) | Python 脚本执行、虚拟环境管理、uv 包管理器封装 |
| [adb](include/adb/README.md) | ADB 设备管理与屏幕截图（依赖 OpenCV） |
| [aria2](include/aria2/README.md) | aria2 JSON-RPC 客户端封装，下载任务管理 |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理 |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖解析、生命周期管理 |
| [AI](include/AI/README.md) | LLM 客户端（OpenAI/Anthropic）、神经网络框架、Ollama 本地推理、YOLOv8兼容层 |
| [CV_frame](include/CV_frame/README.md) | 计算机视觉框架：相机采集、YOLO 检测、GPU 加速、屏幕捕获 |
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层，支持 OpenGL 4.6 / DirectX 12 |
| [UI](include/UI/README.md) | 用户界面框架：终端 UI 和窗口 UI 两种方案 |

## 外部依赖

| 依赖 | 用途 |
|------|------|
| fmt | 格式化输出 |
| nlohmann-json | JSON 解析 |
| cpp-httplib | HTTP 客户端 |
| OpenCV | 图像处理（CV_frame 模块） |
| ONNX Runtime | YOLO 推理（可选） |
| GLM / GLEW / GLFW / SDL2 | 图形渲染（RHI / UI 模块） |

## 示例程序

### ai-cli - AI 统一命令行工具

**ai-cli** 是 AI 网络模块的官方示例程序，提供神经网络训练、推理、GPU加速、YOLOv8兼容层、LLM对话等功能的完整演示。该程序采用子命令架构，仿照 llama.cpp 设计，是学习和测试 AI 网络模块的最佳实践。

**功能亮点：**
- 🚀 **性能基准测试** - 测量前向/反向传播吞吐量
- 🧠 **神经网络训练** - 支持 XOR、螺旋、正弦等多种数据集
- ⚡ **GPU 加速测试** - DirectX12/OpenGL 后端测试
- 🎯 **YOLOv8 兼容层** - 算子评估、层测试、NMS 验证
- 💬 **LLM 对话** - 支持 OpenAI/Anthropic/Ollama/MiMo 多后端
- 📷 **实时推理** - 相机采集与实时目标检测

**快速开始：**
```bash
# 构建示例程序
cmake --build build --target ai_cli

# 运行训练演示
./build/examples/ai_cli train --dataset xor --epochs 1000

# 测试 GPU 加速
./build/examples/ai_cli gpu --backend opengl --test all

# LLM 对话（需配置后端）
./build/examples/ai_cli chat --backend ollama --model llama3 --stream
```

**详细文档：** [ai-cli 示例程序文档](examples/ai_cli/README.md)

**程序位置：** `examples/ai_cli/`

## 最近更新

### RHI计算着色器集成 (2026-06-08)

完成RHI计算着色器与管线的完整集成，实现真正的GPU加速：

**核心改进：**
- 新增 `gpu_dispatch.h`：封装RHI计算着色器调度器的使用
- 实现池化、拼接、DFL解码、激活函数等操作的GPU dispatch
- 所有GPU操作均支持真正的GPU加速，不再依赖CPU回退
- 增强性能统计，区分GPU操作和CPU回退
- 完善错误处理与自动回退机制

**性能提升：**
- 预期加速比：10-50倍（相比纯CPU实现）
- GPU后端支持：DirectX 12 和 OpenGL
- 自动回退：GPU不可用时自动切换到CPU

**技术架构：**
```
兼容GPU管理器 → GPU dispatch辅助类 → RHI调度器 → GPU后端
```

**影响范围：**
- YOLOv8训练和推理加速
- 所有使用兼容GPU管理器的操作

**相关文档：**
- [变更日志](./CHANGELOG.md)
- [项目上下文](./CONTEXT.md)
- [阻断性问题记录](./docs/ai_cli_blocking_阻断性问题.md)

### CMake 构建系统重构 (2026-06)

系统性重构CMake构建系统，实现以下改进：

**核心改进：**
- 变量解构管理：统一管理所有项目配置，建立清晰的变量命名规范和层级结构
- 依赖管理机制：实现子项目依赖的完全独立管理，确保各子项目之间的依赖关系相互隔离
- 依赖查找优先级：vcpkg全局安装包 → vcpkg清单模式 → 系统路径 → 用户自定义变量
- 变量传递机制：确保变量在不同CMakeLists.txt文件之间正确传递和引用
- CMake日志功能：输出格式化的配置信息，包括依赖查找结果、变量赋值情况、项目配置状态等

**新增文件：**
- `cmake/Variables.cmake` - 变量集中管理
- `cmake/Logging.cmake` - 日志系统
- `cmake/DependencyManager.cmake` - 依赖查找管理
- `cmake/Platform.cmake` - 平台特定配置
- `cmake/ModuleHelpers.cmake` - 模块辅助函数（重构自MylibUtils.cmake）

**构建输出示例：**
```
========================================
  项目初始化
========================================
  项目名称: mylib
  版本: 1.0.0
  C++标准: C++20
  构建类型: Debug
  平台名称: Windows
  系统名称: Windows
  系统版本: 10.0.26200
  处理器架构: AMD64
  原生线程: 支持
  文件系统: 不支持
  库类型: 静态库

========================================
  查找常用依赖
========================================
  ✓ nlohmann_json
      版本: 3.12.0
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/nlohmann_json
  ✓ httplib
      版本: 0.41.0
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/httplib
  ✓ OpenSSL
      版本: 3.6.0
  ✓ OpenGL
  ✓ glfw3
      版本: 3.4.0
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/glfw3
  ✓ SDL2
      版本: 2.32.10
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/sdl2
  ✓ SDL2_image
      版本: 2.8.8
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/SDL2_image
  ✓ SDL2_ttf
      版本: 2.24.0
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/SDL2_ttf
  ✓ OpenCV
      版本: 4.12.0
      路径: E:/Environment/c++/vcpkg/installed/x64-windows/share/opencv4
  ✓ OpenCL
      版本: 3.0

========================================
  构建完成报告
========================================
  操作系统: Windows
  系统版本: 10.0.26200
  处理器架构: AMD64
  C++标准: C++20
  编译器: MSVC
  编译器版本: 19.50.35730.0
  编译器路径: D:/Visual Studio/VC/Tools/MSVC/14.50.35717/bin/Hostx64/x64/cl.exe
  已配置模块数: 4
  已找到依赖数: 0

构建配置完成！
```

**使用新模块系统：**
```cmake
# 创建库模块
mylib_add_library(
    NAME my_module
    SOURCES source1.cpp source2.cpp
    DEPENDS other_module
    EXTERNAL_DEPS nlohmann_json
)

# 创建可执行目标
mylib_add_executable(
    NAME my_app
    SOURCES main.cpp
    DEPENDS my_module
)

# 强制链接整个静态库
mylib_link_whole_archive(TARGET my_app LIBS static_lib)
```

### AI 网络模块 v2.0 (2026-06)

重大重构与功能增强：

**核心改进：**
- 统一 API 接口（PyTorch/Keras 风格）
- Adam 优化器 Bug 修复
- 新增 HTTP 连接池支持
- 新增可视化图表（混淆矩阵、ROC、PR 曲线）

**新增工具：**
- ai-cli 统一命令行工具
- 模块化拆分（conv_layer、norm_layer 等）

**示例程序：**
- 性能基准测试
- 神经网络训练演示
- GPU 后端测试
- YOLOv8 兼容层测试
- LLM 客户端对话

详见：[AI 网络模块文档](include/AI/network/README.md)

### VSCode 风格文本编辑器组件 (2026-06)

新增 `text_editor` 控件，实现 VSCode Dark+ 主题风格的文本编辑器：

**核心特性：**
- VSCode Dark+ 主题配色方案
- C++ 语法高亮（关键字、字符串、注释、数字、预处理器指令）
- 行号显示与光标定位
- 滚动支持与多行文本处理

**文件位置：**
- 控件实现：`include/UI/Window/control/model/text_editor.h`
- 示例程序：`examples/test_editor_window.cpp`

**使用示例：**
```cpp
#include <UI/UI.h>

// 创建编辑器
ui::control::text_editor editor;

// 设置 VSCode Dark+ 主题
ui::control::editor_theme theme;
editor.set_theme(theme);

// 加载代码
editor.set_text("#include <iostream>\nint main() { return 0; }");

// 设置光标位置
editor.set_cursor(1, 5);
```

**渲染后端支持：**
- SDL2 后端（已测试通过）
- OpenGL 后端（通过 RHI 层）
- DirectX12 后端（通过 RHI 层）

**构建示例：**
```bash
cmake --build build --target example_editor_window
./build/examples/Debug/example_editor_window.exe sdl2
```
