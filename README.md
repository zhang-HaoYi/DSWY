# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.3.0
**更新日期**: 2026-06-16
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

#如cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=E:\Environment\c++\vcpkg\scripts\buildsystems\vcpkg.cmake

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
| [debug](include/debug/README.md) | 调试工具集：断言钩子、栈回溯、符号解析、崩溃安全输出 | 基础模块 |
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

**最新版本**: 1.3.0 (2026-06-16)

| 日期 | 更新内容 |
|------|----------|
| 2026-06-16 | **Window UI 审查报告 P3 长期优化** — 字符度量抽象层、事件转换器解耦、Mock 渲染器、TAB 焦点导航、子控件遍历、text_editor 6 项功能（查找替换/自动缩进/括号匹配/多光标/代码片段/小地图） |
| 2026-06-15 | **Window UI 审查报告 P0+P1+P2 修复** — clipboard 注入修复、TEXTINPUT 路由、Unicode、borderless 悬垂修复、text_editor 渲染顺序、font_manager 析构安全 |
| 2026-06-15 | **RHI 对外抽象去后端特有词汇 (Step 9)** — CV_frame GPU 后端公有头去除 GL/DX12 依赖，实现完全隔离到编译单元 |
| 2026-06-15 | **多窗口系统 + 窗口主题** — window_manager/window_context/window_theme/window_titlebar |
| 2026-06-13 | **Window UI 控件 API 审查重构** — 6 种新控件，40 项测试全通过 |
| 2026-06-12 | 终端 UI 重构 — 代码量减少 53%，API 简化，OpenCode 主题 |

**详细变更记录：** [CHANGELOG.md](./CHANGELOG.md)

## 开发文档

### 项目管理

- [项目上下文](./CONTEXT.md) - 项目状态和开发上下文
- [变更日志](./CHANGELOG.md) - 详细变更记录
- [阻断性问题记录](./docs/ai_cli_blocking_阻断性问题.md) - 已知问题追踪

### AI — Client 模块 (`docs/ai/client/`)

LLM 客户端框架（OpenAI / Anthropic / Ollama / MiMo / LM Studio）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/client/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/client/01_architecture_and_design.md) | 四层架构、设计模式、SSE 解析器、依赖图 |
| [02 — 生命周期与状态](docs/ai/client/02_lifecycle_and_state.md) | 客户端创建、连接管理、重连策略 |
| [03 — 核心类型](docs/ai/client/03_api_core_types.md) | `llm_config`、`llm_response`、`llm_error`、`capabilities` |
| [04 — Client 与 Factory](docs/ai/client/04_api_client_factory.md) | 注册式工厂、后端创建、池化 |
| [05 — 后端实现](docs/ai/client/05_api_backends.md) | OpenAI / Anthropic / Ollama / MiMo / LM Studio |
| [06 — 基础设施](docs/ai/client/06_api_infrastructure.md) | `llm_http_client`、`llm_sse_parser`、`llm_cache`、`client_pool` |
| [07 — 高级指南](docs/ai/client/07_advanced_guides.md) | 扩展新后端、缓存策略、多后端并发 |
| [08 — 反模式](docs/ai/client/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### AI — Network 模块 (`docs/ai/network/`)

神经网络计算模块（训练、推理、GPU 加速、兼容层、强化学习）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/network/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/network/01_architecture_and_design.md) | 五层架构、CPU/GPU 双后端、`result<T>`、数据流向 |
| [02 — 核心类型](docs/ai/network/02_core_types.md) | `tensor_data`、`result<T>`、量化类型、二进制解析器 |
| [03 — 激活与损失](docs/ai/network/03_activate_and_loss.md) | 激活函数、MSE / CrossEntropy / MAE / Huber |
| [04 — 优化器与调度](docs/ai/network/04_optimizer_and_scheduler.md) | SGD / Adam / AdamW、LR Scheduler、梯度裁剪 |
| [05 — 网络层](docs/ai/network/05_layers.md) | 全连接、卷积、池化、批归一化、Dropout |
| [06 — GPU 加速](docs/ai/network/06_gpu_acceleration.md) | GPU 后端、缓冲区、计算着色器、着色器缓存 |
| [07 — 统一 API](docs/ai/network/07_api_layer.md) | `network` / `trainer` / `inference` / `data_loader` / `metrics` |
| [08 — 兼容层](docs/ai/network/08_compatible_layer.md) | `compatible_base`、YOLOv8 / GGUF、GPU dispatch |
| [09 — 强化学习](docs/ai/network/09_reinforcement_learning.md) | `q_learning_agent` 模板类、Q 表、JSON 持久化 |

### UI — Window 模块 (`docs/ui/window_ui/`)

窗口 UI 框架（SDL2 / RHI 后端、控件体系、主题系统）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ui/window_ui/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ui/window_ui/01_architecture_and_design.md) | 窗口适配器架构、核心抽象层、数据流向 |
| [02 — 生命周期与状态](docs/ui/window_ui/02_lifecycle_and_state.md) | 窗口创建、事件循环、资源管理 |
| [03 — 核心抽象](docs/ui/window_ui/03_api_core_abstractions.md) | `ui_renderer`、`ui_context`、`ui_event`、`text_metrics`、`mock_renderer` |
| [04 — 多窗口与控件](docs/ui/window_ui/04_api_multi_window_scene_controls.md) | `window_manager`、`scene`、`control_base`（焦点/遍历）、`control::model` |
| [05 — 内置控件](docs/ui/window_ui/05_api_builtin_controls.md) | `button`、`label`、`text_editor`（查找替换/括号匹配/小地图）、`dropdown`、`checkbox` 等 20+ 控件 |
| [06 — 主题与后端](docs/ui/window_ui/06_api_theme_adapter_backend.md) | `theme_manager`、`theme_palette`、渲染后端适配 |
| [07 — 高级指南](docs/ui/window_ui/07_advanced_guides.md) | 自定义控件、Mock 渲染器测试、性能优化、i18n |
| [08 — 反模式](docs/ui/window_ui/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### 专题报告

- [训练流程优化报告](docs/训练流程优化报告.md) — 训练流程优化方案与效果分析
- [训练收敛问题修复报告](docs/训练收敛问题修复报告.md) — 训练收敛问题排查与修复记录
- [RHI 层审查报告](docs/rhi_layer_review.md) — RHI 层代码审查与改进建议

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
