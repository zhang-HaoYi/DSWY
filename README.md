# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.0.0
**更新日期**: 2026-06-08 (v2)
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

## 快速开始

```bash
# 克隆仓库
git clone <repository-url>
cd My_lib

# 方式一：使用 CMake Preset（推荐）
cmake --preset x64-debug
cmake --build --preset x64-debug

# 方式二：手动配置（有vcpkg时自动使用vcpkg）
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=<vcpkg_root>/scripts/buildsystems/vcpkg.cmake
cmake --build build

# 方式三：无vcpkg，仅使用系统路径
cmake -B build -S .
cmake --build build
```

## 构建要求

- **编译器**: MSVC 19.50+ / GCC 11+ / Clang 14+
- **CMake**: 3.20 或更高版本
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过vcpkg）

## CMake 构建配置

### vcpkg 集成

项目支持 vcpkg 包管理器的**全局模式**和**清单模式**自动回退：

| 模式 | 触发条件 | 行为 |
|------|----------|------|
| 全局模式 | 默认 | 在 vcpkg `installed/` 中查找已安装的包 |
| 清单模式 | 全局模式找不到依赖时自动触发 | 从 `vcpkg.json` 自动安装缺失包 |
| 无 vcpkg | 未传入 `CMAKE_TOOLCHAIN_FILE` 或 `MYLIB_VCPKG_ROOT` | 直接使用系统路径查找 |

### 依赖查找优先级

```
1. vcpkg 全局安装包 → 2. vcpkg 清单模式 → 3. 系统路径 → 4. 用户自定义变量
```

无 vcpkg 时跳过 1-2，直接使用 3-4。

### CMake Presets

```bash
# 标准构建（自动回退）
cmake --preset x64-debug

# 强制清单模式
cmake --preset x64-debug-manifest
```

| Preset | 说明 |
|--------|------|
| `x64-debug` | x64 Debug，vcpkg 自动回退 |
| `x64-release` | x64 Release，vcpkg 自动回退 |
| `x64-debug-manifest` | x64 Debug，强制 vcpkg 清单模式 |
| `x64-release-manifest` | x64 Release，强制 vcpkg 清单模式 |

### 关键 CMake 变量

| 变量 | 默认值 | 说明 |
|------|--------|------|
| `CMAKE_TOOLCHAIN_FILE` | （空） | vcpkg 工具链文件路径，未设置则跳过 vcpkg |
| `MYLIB_VCPKG_ROOT` | （空） | vcpkg 根目录，自动构建工具链路径 |
| `MYLIB_VCPKG_MANIFEST_MODE` | `AUTO` | vcpkg 清单模式：`AUTO`/`ON`/`OFF` |
| `MYLIB_BUILD_EXAMPLES` | `ON` | 是否构建示例程序 |
| `MYLIB_BUILD_TESTS` | `OFF` | 是否构建测试 |

## 模块列表

| 模块 | 说明 | 文档 |
|------|------|------|
| [message](include/message/README.md) | 日志系统、控制台操作、ANSI 颜色、进度条 | 基础模块 |
| [config](include/config/README.md) | JSON 配置加载、解析、缓存（单例、线程安全） | 核心模块 |
| [thread](include/thread/README.md) | 高性能线程池，支持动态扩展和任务令牌 | 核心模块 |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取、目录遍历、文件搜索 | 核心模块 |
| [network](include/network/README.md) | 跨平台网络模块，TCP/UDP 客户端与服务器 | 通信模块 |
| [communication](include/communication/README.md) | 进程间通信（IPC）、Shell 命令执行、Python 集成、aria2 下载 | 通信模块 |
| [argparse](include/argparse/README.md) | 軽量级命令行参数解析器，类 Python argparse API | 工具模块 |
| [adb](include/adb/README.md) | ADB 设备管理与屏幕截图（依赖 OpenCV） | 工具模块 |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理 | 工具模块 |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖解析、生命周期管理 | 核心模块 |
| [AI](include/AI/README.md) | LLM 客户端（OpenAI/Anthropic/Ollama/MiMo）、神经网络框架、GPU 加速 | AI 模块 |
| [CV_frame](include/CV_frame/README.md) | 计算机视觉框架：相机采集、YOLO 检测、GPU 加速、屏幕捕获 | CV 模块 |
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层，支持 OpenGL 4.6 / DirectX 12 | 图形模块 |
| [UI](include/UI/README.md) | 用户界面框架：终端 UI 和窗口 UI 两种方案 | UI 模块 |

## 外部依赖

### 核心依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| fmt | 格式化输出 | 10.0+ |
| nlohmann-json | JSON 解析 | 3.11+ |
| cpp-httplib | HTTP 客户端/服务器 | 0.14+ |

### 可选依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenCV | 图像处理 | CV_frame, adb |
| ONNX Runtime | YOLO 推理 | CV_frame/yolo |
| GLM | 数学库 | rhi, UI |
| GLEW | OpenGL 扩展 | rhi/opengl |
| GLFW | 窗口管理 | rhi |
| SDL2 | 窗口管理、渲染 | UI, rhi |
| OpenSSL | HTTPS 支持 | network, AI/client |

## 项目结构

```
My_lib/
├── include/           # 头文件（仅头文件库）
│   ├── AI/           # AI 模块（LLM 客户端、神经网络）
│   ├── CV_frame/     # 计算机视觉模块
│   ├── UI/           # 用户界面模块
│   ├── rhi/          # 渲染硬件接口
│   ├── network/      # 网络通信
│   ├── thread/       # 线程池
│   ├── file/         # 文件操作
│   ├── config/       # 配置管理
│   ├── message/      # 日志系统
│   └── ...
├── src/              # 源文件（模块实现）
├── examples/         # 示例程序
│   └── ai_cli/      # AI 统一命令行工具
├── docs/            # 项目文档
├── cmake/           # CMake 模块
├── res/             # 资源文件
├── old/             # 旧代码/备份归档
├── vcpkg.json       # vcpkg 清单（依赖声明）
├── vcpkg-configuration.json  # vcpkg 配置（registry baseline）
├── CMakeLists.txt   # 主 CMake 文件
├── CMakePresets.json # CMake Preset 配置
├── README.md        # 本文件
├── CONTEXT.md       # 项目上下文
└── CHANGELOG.md     # 变更日志
```

## 示例程序

### ai-cli - AI 统一命令行工具

**ai-cli** 是 AI 网络模块的官方示例程序，提供神经网络训练、推理、GPU加速、YOLOv8兼容层、LLM对话等功能的完整演示。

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

## 最近更新

### 2026-06-08 - RHI 计算着色器集成

完成 RHI 计算着色器与管线的完整集成，实现真正的 GPU 加速：

**核心改进：**
- 新增 `gpu_dispatch.h`：封装 RHI 计算着色器调度器的使用
- 实现池化、拼接、DFL 解码、激活函数等操作的 GPU dispatch
- 所有 GPU 操作均支持真正的 GPU 加速，不再依赖 CPU 回退
- 增强性能统计，区分 GPU 操作和 CPU 回退
- 完善错误处理与自动回退机制

**性能提升：**
- 预期加速比：10-50倍（相比纯 CPU 实现）
- GPU 后端支持：DirectX 12 和 OpenGL
- 自动回退：GPU 不可用时自动切换到 CPU

**影响范围：**
- YOLOv8 训练和推理加速
- 所有使用兼容 GPU 管理器的操作

### 2026-06 - CMake 构建系统重构

系统性重构 CMake 构建系统，实现以下改进：

**核心改进：**
- 变量解构管理：统一管理所有项目配置
- 依赖管理机制：实现子项目依赖的完全独立管理
- 依赖查找优先级：vcpkg 全局安装包 → vcpkg 清单模式 → 系统路径 → 用户自定义变量
- 变量传递机制：确保变量在不同 CMakeLists.txt 文件之间正确传递
- CMake 日志功能：输出格式化的配置信息
- vcpkg 清单模式自动回退：全局模式缺失依赖时自动切换到清单模式
- 模块依赖独立化：每个模块独立调用 `find_package()`，不依赖中央查找结果

**新增文件：**
- `vcpkg.json` - vcpkg 清单依赖声明
- `vcpkg-configuration.json` - vcpkg registry baseline 配置
- `cmake/Variables.cmake` - 变量集中管理
- `cmake/Logging.cmake` - 日志系统
- `cmake/DependencyManager.cmake` - 依赖查找管理
- `cmake/Platform.cmake` - 平台特定配置
- `cmake/ModuleHelpers.cmake` - 模块辅助函数

### 2026-06 - AI 网络模块 v2.0

重大重构与功能增强：

**核心改进：**
- 统一 API 接口（PyTorch/Keras 风格）
- Adam 优化器 Bug 修复
- 新增 HTTP 连接池支持
- 新增可视化图表（混淆矩阵、ROC、PR 曲线）
- GGUF 模型支持
- 张量操作完善

**新增工具：**
- ai-cli 统一命令行工具
- 模块化拆分（conv_layer、norm_layer 等）

详见：[AI 网络模块文档](include/AI/network/README.md)

## 相关文档

- [项目上下文](./CONTEXT.md) - 项目状态和开发上下文
- [变更日志](./CHANGELOG.md) - 详细变更记录
- [阻断性问题记录](./docs/ai_cli_blocking_阻断性问题.md) - 已知问题追踪
- [AI network 模块文档](./include/AI/network/README.md) - AI 模块详细文档
- [RHI 模块文档](./include/rhi/README.md) - 渲染模块详细文档

## 开发规范

### 代码规范
- 全中文注释和命名
- 关键逻辑必须添加注释
- 遵循项目现有代码风格

### 文档规范
- 任务完成后立即更新 README
- 记录上下文变更
- 维护 CHANGELOG

### Git 规范
- 任务完成且无错误后自动提交
- 提交信息清晰描述变更

## 许可证

本项目采用 MIT 许可证，详见 [LICENSE](LICENSE) 文件。
