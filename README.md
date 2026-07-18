# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.7.7
**更新日期**: 2026-07-18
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
#如cmake -B build -S . E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build

# 方式三：无vcpkg，仅使用系统路径
cmake -B build -S .
cmake --build build
```

## 构建要求

- **编译器**: MSVC 14.44+ / GCC 11+ / Clang 14+
- **CMake**: 3.20 或更高版本
- **C++ 标准**: C++20
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过vcpkg）

### Linux 系统依赖

在 Ubuntu/Debian 上构建前，需安装以下系统开发库：

```bash
# 基础构建工具
sudo apt-get install -y build-essential cmake pkg-config

# OpenGL / GLEW / GLFW 依赖
sudo apt-get install -y libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev

# X11 开发库（SDL2、GLFW、OpenCV GTK 后端需要）
sudo apt-get install -y libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev

# Wayland 开发库（SDL2/GLFW Wayland 后端需要）
sudo apt-get install -y libwayland-dev libxkbcommon-dev

# GTK3 开发库（OpenCV highgui 后端需要）
sudo apt-get install -y libgtk-3-dev

# 构建工具（vcpkg 依赖的 autotools）
sudo apt-get install -y autoconf autoconf-archive automake libtool

# Python venv（vcpkg 构建 libsystemd 需要）
sudo apt-get install -y python3-venv python3-dev
```

或使用一键安装命令：

```bash
sudo apt-get install -y build-essential cmake pkg-config \
    libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev \
    libwayland-dev libxkbcommon-dev \
    libgtk-3-dev \
    autoconf autoconf-archive automake libtool \
    python3-venv python3-dev
```

### Linux 构建命令

```bash
# 设置代理（如需要）
export HTTP_PROXY="http://127.0.0.1:26561"
export HTTPS_PROXY="http://127.0.0.1:26561"

# 配置（清单模式 + 测试 + 示例）
cmake -B build-linux -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=~/git/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DVCPKG_INSTALLED_DIR=/tmp/mylib-vcpkg-installed \
    -DMYLIB_VCPKG_MANIFEST_MODE=ON \
    -DMYLIB_BUILD_TESTS=ON \
    -DMYLIB_BUILD_EXAMPLES=ON \
    -DCMAKE_BUILD_TYPE=Debug

# 编译
cmake --build build-linux -j$(nproc)
```

> **注意**：项目路径包含中文字符时，需设置 `-DVCPKG_INSTALLED_DIR` 指向纯 ASCII 路径，避免 meson (Python) 编码错误。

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

### 构建目标

通过 umbrella target `mylib` 可一次性构建所有模块：

| 目标 | 说明 | 库类型 |
|------|------|--------|
| `mylib` | 总入口，链接所有子模块 | INTERFACE |
| `mylib_debug` | 调试工具集 | STATIC |
| `mylib_message` | 日志系统 | STATIC |
| `mylib_id` | UID 生成 | HEADER_ONLY |
| `mylib_config` | 配置管理 | STATIC |
| `mylib_file` | 文件操作 | STATIC |
| `mylib_argparse` | 命令行解析 | HEADER_ONLY |
| `mylib_parser` | 文本解析统一模块 | STATIC |
| `mylib_thread` | 线程池 | HEADER_ONLY |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | IPC/Python/aria2/FFmpeg/Whisper/Docker | STATIC |
| `mylib_adb` | ADB 设备管理 | STATIC |
| `mylib_AI` | LLM 客户端 | STATIC |
| `mylib_ai_network` | 神经网络框架 | STATIC |
| `mylib_ai_network_gpu` | AI GPU 后端 | STATIC |
| `mylib_CV_frame` | 计算机视觉 | STATIC |
| `mylib_cv_frame_gpu` | CV GPU 加速 | STATIC |
| `mylib_rhi` | 渲染硬件接口 | STATIC |
| `mylib_rhi_dx12` | DX12 后端 | STATIC |
| `mylib_rhi_opengl` | OpenGL 后端 | STATIC |
| `mylib_UI` | 窗口 UI 核心 | STATIC |
| `mylib_ui_sdl2` | SDL2 UI 适配 | STATIC |
| `mylib_ui_rhi` | RHI UI 适配 | STATIC |
| `mylib_ui_core` | UI 控件体系 | STATIC |
| `mylib_module_loader` | 动态模块加载 | STATIC |
| `mylib_python` | Python 集成 | STATIC |
| `mylib_aria2` | aria2 下载 | STATIC |
| `mylib_ffmpeg` | FFmpeg 处理 | STATIC |
| `mylib_whisper` | Whisper 语音识别 | STATIC |
| `mylib_docker` | Docker IPC：命令透传与容器/镜像/网络封装 | STATIC |

## 示例程序

| 示例 | 说明 | 路径 |
|------|------|------|
| [docker-helper](examples/docker-helper/README.md) | Docker 容器管理平台：前端+后端分离架构，HTTP 服务托管 Web 管理界面 | `examples/docker-helper/` |
| [ai_cli](examples/ai_cli/README.md) | AI 统一命令行工具：聊天、训练、推理、模型管理 | `examples/ai_cli/` |
| [my-cloud](examples/my-cloud/README.md) | 私有云系统客户端/服务器示例 | `examples/my-cloud/` |

## 模块列表

### 基础模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [message](include/message/README.md) | 日志系统：异步归档、控制台操作、ANSI 颜色、进度条、桌面通知、TensorBoard Logger、{} 格式化输入、scanf 风格类型限定输入、Node 子系统（发布/订阅、RPC 服务、组播发现，自实现网络库替代 httplib） | STATIC | [docs](docs/message/) |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理，线程安全 | HEADER_ONLY | — |

### 核心模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [config](include/config/README.md) | JSON 配置管理：单例模式、嵌套键查询、线程安全读写锁 | STATIC | — |
| [parser](include/parser/README.md) | 文本解析统一模块：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、命令行参数、JSON（预留）、通用文本流 | STATIC | [docs](docs/development/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [thread](include/thread/README.md) | 高性能线程池，支持动态扩展和任务令牌 | HEADER_ONLY | [docs](docs/thread/) |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖拓扑排序、循环检测、生命周期管理 | STATIC | — |
| [version](include/version.hpp) | 版本号定义 | HEADER_ONLY | — |
| [mylib_modules](include/mylib_modules.h) | 模块列表枚举 | HEADER_ONLY | — |

### 通信模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [network](include/network/README.md) | 跨平台 TCP/UDP/HTTP 网络通信，RAII、异步回调、路由匹配、组播发现、HTTP API（客户端/服务器/解析器） | STATIC | [docs](docs/开发手册/network/) |
| [communication](include/communication/README.md) | 进程间通信（IPC）：Python 集成（venv/uv）、aria2 下载（RPC）、FFmpeg 视频音频处理、Whisper 语音识别 | STATIC | — |

### 工具模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [argparse](include/argparse/README.md) | 轻量级命令行参数解析器，类 Python argparse API | HEADER_ONLY | — |
| [adb](include/adb/README.md) | ADB Android 设备管理与屏幕截图（依赖 OpenCV） | STATIC | — |

### AI 模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [AI/client](include/AI/client/README.md) | 统一 LLM 客户端：OpenAI / Anthropic / Ollama / MiMo / LM Studio，流式输出、工具调用、深度思考、SSE 解析器（4 格式自动识别）、LRU+TTL+磁盘持久化缓存、多后端并发池 | STATIC | [docs](docs/ai/client/) |
| [AI/network](include/AI/network/README.md) | 神经网络框架：训练/推理、GPU 加速（7 种 backward 着色器）、YOLOv8 兼容层、GGUF 解析、强化学习 | STATIC | [docs](docs/ai/network/) |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV_frame](include/CV_frame/README.md) | 计算机视觉框架：相机采集、YOLO 检测、GPU 加速、图像哈希（aHash/dHash/pHash/颜色直方图）、屏幕截图、帧插值、图像缩放 | STATIC | — |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、调试工具、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | — |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView 控件、Markdown 渲染器、Dock 停靠系统、HTML 文本化布局保存/加载器 | STATIC | [docs](docs/ui/window_ui/) |
| [UI/Terminal](include/UI/Terminal/README.md) | 终端 UI：Canvas 单缓冲差异渲染、UTF-8/CJK 支持、交互控件（Spinner/ListView/TreeView）、OpenCode 主题 | HEADER_ONLY | — |

## 统一错误处理

项目使用 `mylib::result<T, E>` 作为统一错误处理类型，逐步替换 `bool` 返回、异常抛出与自定义 result 结构。

### 已迁移模块

| 模块 | 领域错误类型 | 模块级 result 别名 |
|------|--------------|-------------------|
| [config](include/config/config_error.hpp) | `config::error` | `config_result<T>` |
| [network/platform](include/network/platform_error.hpp) | `network::platform_error` | `platform_result<T>` |
| [AI/network](include/AI/network/core/error.h) | `AI::network::network_error` | `AI::network::result<T>` |
| [AI/client](include/AI/client/client_error.h) | `AI::llm::client_error` | `client_result<T>` |
| [communication](include/communication/communication_error.hpp) | `comm::communication_error` | `comm_result<T>` |

### 使用约定

- 模块在自己的命名空间内定义错误枚举 `E`
- 在同命名空间内重载 `std::string error_message(E)`，供 ADL 自动解析
- 提供 `to_mylib_error(E)` 映射到项目级 `mylib::error_code`
- 状态查询、缓存命中等语义合理的场景保留 `bool` 返回，保持向后兼容

### 示例

```cpp
#include "config/config_error.hpp"
#include "config/config.hpp"

auto result = config::ConfigManager::get_instance().load("res/config.json");
if (result.ok()) {
    // 成功
} else {
    // result.error_string() 通过 ADL 返回中文错误描述
    std::cerr << result.error_string() << "\n";
}
```

## 外部依赖

### 核心依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| fmt | 格式化输出 | 10.0+ |
| nlohmann-json | JSON 解析 | 3.11+ |
| cpp-httplib | HTTP 客户端/服务器 | 0.14+ |
| OpenSSL | HTTPS 支持 | 3.0+ |

### 图形与渲染依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenGL | 图形渲染后端 | rhi/opengl |
| GLEW | OpenGL 扩展加载 | rhi/opengl |
| GLFW | 窗口管理（GLFW 后端） | rhi/glfw |
| GLM | 数学库 | rhi, UI |
| DirectX Headers | DX12 渲染后端 | rhi/directx12 (Windows) |
| OpenCL | GPU 计算 | CV_frame/gpu |

### UI 与媒体依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| SDL2 | 窗口管理、渲染 | UI/Window, rhi/sdl2 |
| SDL2_image | 图像加载 | UI/Window |
| SDL2_ttf | 字体渲染 | UI/Window |
| SDL2_mixer | 音频播放（OGG/MP3/FLAC） | audio |

### AI 与视觉依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenCV | 图像处理 | CV_frame, adb |
| whisper.cpp | 语音识别 | communication/whisper |

## 项目结构

```
My_lib/
├── include/                    # 头文件（混合库：大部分 header-only，部分编译单元）
│   ├── AI/                    # AI 模块
│   │   ├── client/            # LLM 客户端框架
│   │   │   ├── llm_client.h           # 基类（能力声明系统）
│   │   │   ├── llm_types.h            # 核心类型（llm_config/llm_response/llm_error）
│   │   │   ├── llm_http_client.h      # 统一 HTTPS 客户端（SSLClient）
│   │   │   ├── llm_sse_parser.h       # 统一 SSE 解析器（OpenAI/Anthropic/Ollama/MiMo）
│   │   │   ├── llm_cache.h            # 线程安全 LRU+TTL+磁盘持久化缓存
│   │   │   ├── client_pool.h          # 多后端并发池（按名路由/竞速/全查）
│   │   │   ├── factory.h              # 注册式工厂
│   │   │   ├── openai_client.h        # OpenAI 后端
│   │   │   ├── anthropic_client.h     # Anthropic 后端
│   │   │   ├── ollama_client.h        # Ollama 后端
│   │   │   ├── mimo_client.h          # MiMo 后端
│   │   │   └── lmstudio_backend.h     # LM Studio 后端
│   │   ├── network/           # 神经网络框架
│   │   │   ├── core/          # 核心类型（tensor, activate, loss, optimizer, error, quantization, binary_parser）
│   │   │   ├── layers/        # 网络层（dense_layer, conv_layer, norm_layer）
│   │   │   ├── api/           # 统一 API（network, trainer, inference, data_loader, metrics, model_io, training_visualizer, yolo_dataset）
│   │   │   ├── models/        # 预定义模型（ann_network）
│   │   │   ├── gpu/           # GPU 后端（gpu_backend, compute_shaders）
│   │   │   ├── rl/            # 强化学习（q_learning）
│   │   │   ├── client/        # HTTP 连接池（http_connection_pool）
│   │   │   └── Compatible/    # 兼容层
│   │   │       ├── compatible_base.h         # 兼容基类
│   │   │       ├── compatible_gpu_backend.h  # 兼容 GPU 管理器
│   │   │       ├── gpu_dispatch.h            # GPU dispatch 辅助类
│   │   │       ├── component_merger.h        # 组件合并器
│   │   │       ├── operator_evaluator.h      # 算子评估器
│   │   │       ├── gguf/         # GGUF 模型解析（parser, inference, quantization, gpu_backend）
│   │   │       ├── gpu/          # GPU 计算着色器（7 个 .h 着色器头文件）
│   │   │       └── yolov8/       # YOLOv8 兼容（core, layers, parser, utils）
│   │   └── tts/               # 语音合成接口（tts_interface）
│   ├── CV_frame/              # 计算机视觉
│   │   ├── cv_frame.h         # CV 主入口
│   │   ├── Felzenszwalb.h     # Felzenszwalb 分割算法
│   │   ├── frame_interpolation.h  # 帧插值
│   │   ├── image_scaling.h    # 图像缩放
│   │   ├── screen_capture.h   # 屏幕截图
│   │   ├── screen_capture_decl.h
│   │   ├── window_manager.h   # 窗口管理
│   │   ├── camera/            # 相机采集（camera_base, rgb_camera, realsense_camera）
│   │   ├── gpu/               # GPU 加速后端（gpu_backend, compute_shaders）
│   │   ├── yolo/              # YOLO 检测（yolo, yolo_types, COCO_80, analysis/, utils/）
│   │   ├── image_hash/        # 图像哈希识别（aHash/dHash/pHash/颜色直方图, hash_database, hash_library）
│   │   └── stb_image_frame/   # STB 图像帧
│   ├── UI/                    # 用户界面
│   │   ├── Window/            # 窗口 UI 框架
│   │   │   ├── adapter/       # 窗口适配器（ui_window_adapter, sdl2_window_adapter, opengl_window_adapter, dx12_window_adapter）
│   │   │   ├── core/          # 核心抽象（ui_renderer, ui_context, ui_event, ui_types, ui_device, font_manager, text_metrics, event_converter, mock_renderer, style, ui_core）
│   │   │   ├── backend/       # 渲染后端（backend_registry, sdl2/, rhi/）
│   │   │   ├── utils/         # 工具（color, geometry, event_converter）
│   │   │   └── control/       # 控件体系
│   │   │       ├── base.h             # 控件基类（control_base, control::model）
│   │   │       ├── clipboard.h        # 剪贴板
│   │   │       ├── file_dialog.h      # 文件对话框
│   │   │       ├── text_input.h       # 文本输入
│   │   │       └── model/             # 内置控件（20 个）
│   │   │           ├── button.h       # 按钮
│   │   │           ├── checkbox.h     # 复选框
│   │   │           ├── container.h    # 容器
│   │   │           ├── context_menu.h # 右键菜单
│   │   │           ├── dropdown.h     # 下拉框
│   │   │           ├── i18n_label.h   # 国际化标签
│   │   │           ├── image.h        # 图像控件
│   │   │           ├── label.h        # 标签
│   │   │           ├── layout.h       # 布局
│   │   │           ├── panel.h        # 面板（可折叠）
│   │   │           ├── popup.h        # 弹出窗口
│   │   │           ├── progress_bar.h # 进度条（含不确定动画）
│   │   │           ├── scroll_list.h  # 滚动列表
│   │   │           ├── sidebar.h      # 侧边栏（多级嵌套导航）
│   │   │           ├── slider.h       # 滑块
│   │   │           ├── text_display.h # 文本显示（自动换行）
│   │   │           ├── text_editor.h  # 文本编辑器（查找替换/括号匹配/小地图）
│   │   │           ├── toolbar.h      # 工具栏
│   │   │           ├── markdown_renderer.h  # Markdown 渲染
│   │   │           └── code_renderer.h      # 代码渲染
│   │   └── Terminal/          # 终端 UI
│   │       ├── terminal_ui.h  # 终端 UI 管理器
│   │       ├── canvas.h       # 画布引擎（单缓冲差异渲染）
│   │       ├── primitives.h   # 绘制原语
│   │       ├── color.h        # 颜色系统与多主题
│   │       ├── text_utils.h   # UTF-8 工具
│   │       └── control/       # 终端控件
│   │           ├── text_input.h        # 文本输入
│   │           └── interactive_menu.h  # 交互菜单
│   ├── rhi/                   # 渲染硬件接口
│   │   ├── rhi.h              # RHI 主入口
│   │   ├── compute_shader.h   # 计算着色器调度器
│   │   ├── active_device.h    # 活跃设备管理
│   │   ├── opengl/            # OpenGL 4.6 后端（14 个文件：gl_device, gl_pipeline, gl_shader, gl_resources, gl_multi_gpu, glew_init 等）
│   │   ├── directx12/         # DirectX 12 后端（14 个文件：dx12_device, dx12_pipeline, dx12_shader, dx12_resources, dx12_multi_gpu 等）
│   │   ├── glfw/              # GLFW 窗口后端（glfw_context_manager, window, event, init）
│   │   ├── sdl2/              # SDL2 窗口后端（window, event, init）
│   │   ├── window/            # 窗口抽象（window, context_manager, event_handler, event_manager, event, input, rhi_utils）
│   │   ├── scene/             # 场景图（scene, scene_node, camera_node, light_node, mesh_node, transform_node）
│   │   ├── material/          # PBR 材质系统（material, pbr_material, material_base, material_instance, material_library, material_variant）
│   │   ├── postprocess/       # 后处理（tone_mapping, bloom, color_correction, effect_chain, fullscreen_quad, post_effect, render_target）
│   │   ├── asset/             # 资产加载（asset_manager, gltf_loader, material_data, mesh_data）
│   │   ├── debug/             # 调试工具（profiler, gpu_timer, debug_layer, debug_device, buffer_inspector, resource_viewer, texture_preview, frame_history, statistics）
│   │   ├── webui/             # WebUI 重写（基于项目网络模块）
│   │   │   ├── core/          # 核心层（webui_types, resource_manager, webui_device, webui_context）
│   │   │   ├── protocol/      # 协议层（message, http_server, websocket_server）
│   │   │   ├── bridge/        # 桥接层（command_bridge, command_queue）
│   │   │   └── resources/     # 资源层（webui_buffer, webui_texture）
│   │   └── utils/             # 工具（utf8）
│   ├── audio/                 # 音频系统
│   │   ├── audio_interface.h  # 音频抽象接口
│   │   ├── audio_types.h      # 音频类型定义
│   │   ├── audio_factory.h    # 音频工厂与注册中心
│   │   └── sdl2/              # SDL2 音频后端
│   ├── network/               # TCP/UDP 网络通信
│   │   ├── core/              # 核心模块（http_parser/url_parser/multipart/auth_handler/redirect_handler）
│   │   ├── api/               # HTTP API（http_client/http_server）
│   │   └── ...                # socket/platform/network_error
│   ├── communication/         # IPC 集成
│   │   ├── python/            # Python 集成（venv/uv 管理）
│   │   ├── aria2/             # aria2 下载（RPC 接口）
│   │   ├── ffmpeg/            # FFmpeg 视频音频处理
│   │   └── whisper/           # Whisper 语音识别（wrapper/config/worker）
│   ├── thread/                # 高性能线程池
│   ├── file/                  # 跨平台文件操作
│   ├── config/                # JSON 配置管理
│   ├── message/               # 日志/通知/进度条
│   │   ├── message.h          # 消息系统主入口
│   │   ├── node/              # 节点子系统
│   │   └── tensorboard_logger.h  # TensorBoard Logger
│   ├── module_loader/         # 动态模块加载
│   ├── debug/                 # 调试工具集
│   ├── id/                    # 唯一标识符
│   ├── argparse/              # 命令行参数解析
│   ├── adb/                   # ADB 设备管理
│   ├── version.hpp            # 版本号
│   ├── mylib_modules.h        # 模块枚举
│   ├── stb_image.h            # STB 图像加载（第三方）
│   └── stb_truetype.h         # STB TrueType（第三方）
├── src/                       # 源文件实现
│   ├── AI/                    # AI 客户端实现
│   ├── ai_network/            # AI 网络实现
│   ├── ai_network_gpu/        # AI GPU 后端实现
│   ├── CV_frame/              # CV 主模块实现
│   ├── cv_frame_gpu/          # CV GPU 实现
│   ├── rhi/                   # RHI 核心实现
│   ├── rhi_opengl/            # OpenGL 后端实现
│   ├── rhi_dx12/              # DX12 后端实现
│   ├── ui_core/               # UI 核心实现
│   ├── ui_sdl2/               # SDL2 UI 适配实现
│   ├── ui_rhi/                # RHI UI 适配实现
│   ├── UI/                    # 其他 UI 实现
│   ├── message/               # 消息系统实现
│   ├── thread/                # 线程池实现
│   ├── file/                  # 文件操作实现
│   ├── config/                # 配置管理实现
│   ├── debug/                 # 调试工具实现
│   ├── id/                    # UID 实现
│   ├── network/               # 网络通信实现
│   │   ├── core/              # 核心模块实现
│   │   └── api/               # HTTP API 实现
│   ├── communication/         # IPC 实现
│   │   ├── python/            # Python 集成实现
│   │   ├── aria2/             # aria2 实现
│   │   ├── ffmpeg/            # FFmpeg 实现
│   │   └── whisper/           # Whisper 实现
│   ├── module_loader/         # 模块加载器实现
│   ├── adb/                   # ADB 实现
│   ├── argparse/              # 参数解析实现
│   └── office/                # Office 文档处理实现
├── examples/                  # 示例程序（ai_cli、my-cloud、终端 UI 演示）
│   ├── ai_cli/               # AI 统一命令行工具
│   │   ├── main.cpp           # 入口
│   │   ├── train_mode.h       # 训练模式
│   │   ├── chat_mode.h        # LLM 对话模式
│   │   ├── gpu_mode.h         # GPU 测试模式
│   │   ├── yolov8_mode.h      # YOLOv8 模式
│   │   ├── bench_mode.h       # 性能基准模式
│   │   ├── ui_mode.h          # 交互式终端 UI 模式
│   │   ├── cli_utils.h        # CLI 工具函数
│   │   ├── model_path_manager.h  # 模型路径管理
│   │   └── commands/          # 命令实现
│   │       ├── train_cmd.h    # 训练命令
│   │       ├── infer_cmd.h    # 推理命令
│   │       ├── model_cmd.h    # 模型管理命令
│   │       ├── image_cmd.h    # 图像处理命令
│   │       ├── camera_cmd.h   # 相机采集命令
│   │       └── test_cmd.h     # 测试命令
│   ├── test_ai_network.cpp   # AI 网络测试
│   ├── test_gpu_backward.cpp # GPU 反向传播测试
│   ├── test_yolov8.cpp       # YOLOv8 测试
│   ├── test_CV_frame.cpp     # CV 主模块测试
│   ├── test_cv_frame_gpu.cpp # CV GPU 后端测试
│   ├── test_image_hash.cpp   # 图像哈希测试
│   ├── test_rhi.cpp          # RHI 核心测试
│   ├── test_rhi_opengl.cpp   # OpenGL 后端测试
│   ├── test_rhi_dx12.cpp     # DX12 后端测试
│   ├── test_terminal_ui.cpp  # 终端 UI 单元测试（40 项）
│   ├── test_window_ui.cpp    # 窗口 UI 单元测试（91 项）
│   ├── test_thread.cpp       # 线程池测试
│   ├── test_config.cpp       # 配置管理测试
│   ├── test_file.cpp         # 文件操作测试
│   ├── test_id.cpp           # UID 测试
│   ├── test_message.cpp      # 消息系统测试
│   ├── test_message_comprehensive.cpp  # 消息系统综合测试
│   ├── test_message_fmt.cpp  # 消息格式化测试
│   ├── test_message_node.cpp # 消息节点测试（14 项）
│   ├── test_network.cpp      # 网络通信测试
│   ├── test_network_api.cpp  # 网络 HTTP API 测试
│   ├── test_network_minimal.cpp  # 网络最小化测试
│   ├── test_httplib_direct.cpp  # HTTP 客户端直连测试
│   ├── test_communication.cpp    # IPC 测试
│   ├── test_python.cpp       # Python 集成测试
│   ├── test_aria2.cpp        # aria2 下载测试
│   ├── test_ffmpeg.cpp       # FFmpeg 测试
│   ├── test_ffmpeg_error.cpp # FFmpeg 错误处理测试
│   ├── test_adb.cpp          # ADB 测试
│   ├── test_whisper.cpp      # Whisper 语音识别测试
│   ├── test_simple.cpp       # 简单功能测试
│   ├── test_train_debug.cpp  # 训练调试测试
│   └── demo_terminal_ui.cpp  # 终端 UI 可视化演示
├── tests/                     # 测试目录（51 个测试程序 + debug::test 框架）
│   ├── test_*.cpp             # 各模块独立测试程序（原 examples/test_*.cpp 迁移而来）
│   ├── test_debug_test_sample.cpp  # debug::test 框架自身示例测试
│   └── CMakeLists.txt         # 统一测试配置，注册到 CTest
├── docs/                      # 项目文档（12 个文件/目录）
│   ├── 开发手册/              # 开发手册目录
│   ├── ai/                    # AI 模块文档
│   │   ├── client/            # LLM 客户端文档（9 篇）
│   │   └── network/           # 神经网络文档（9 篇）
│   ├── ui/                    # UI 模块文档
│   │   └── window_ui/         # 窗口 UI 文档（9 篇）
│   ├── debug/                 # 调试工具文档（4 篇）
│   ├── message/               # 消息系统文档（7 篇）
│   ├── thread/                # 线程池文档（6 篇）
│   ├── 项目开发统合文档.md     # 全局开发规划
│   ├── window_ui_dev_log.md   # Window UI 开发记录（整合7个离散文件）
│   ├── rhi_dev_log.md         # RHI 开发记录（整合4个离散文件）
│   ├── ai_module_dev_log.md   # AI 模块开发记录（整合10个离散文件）
│   ├── message_node_design.md # 消息节点设计
│   └── window_ui_code_review_2026-06-16.md  # Window UI 审查报告
├── cmake/                     # CMake 模块
│   ├── Variables.cmake        # 变量定义
│   ├── Logging.cmake          # 日志
│   ├── DependencyManager.cmake # 依赖管理
│   ├── Platform.cmake         # 平台适配
│   ├── InstallRules.cmake     # 安装规则
│   ├── ModuleHelpers.cmake    # 模块辅助函数
│   └── MylibUtils.cmake       # 工具函数
├── res/                       # 资源文件
├── old/                       # 旧代码/备份归档（已通过 Git tag `archive/old-backups-2026-07-02` 归档，本地目录已移除）
├── vcpkg.json                 # vcpkg 清单（依赖声明）
├── vcpkg-configuration.json   # vcpkg 配置（registry baseline）
├── CMakeLists.txt             # 主 CMake 文件
├── CMakePresets.json          # CMake Preset 配置
├── publish.ps1                # 发布脚本
├── README.md                  # 本文件
├── CONTEXT.md                 # 项目上下文
├── CHANGELOG.md               # 变更日志
└── LICENSE                    # MIT 许可证
```

## 示例程序

### ai-cli — AI 统一命令行工具

**ai-cli** 是 AI 网络模块的官方示例程序，提供神经网络训练、推理、GPU加速、YOLOv8兼容层、LLM对话等功能的完整演示。

**模式一览：**

| 模式 | 说明 | 入口文件 |
|------|------|----------|
| `train` | 神经网络训练（XOR/螺旋/正弦/自定义） | `train_mode.h` |
| `chat` | LLM 对话（OpenAI/Anthropic/Ollama/MiMo/LMStudio） | `chat_mode.h` |
| `gpu` | GPU 加速测试（DX12/OpenGL） | `gpu_mode.h` |
| `yolov8` | YOLOv8 检测（算子评估/层测试/NMS） | `yolov8_mode.h` |
| `bench` | 性能基准（前向/反向传播吞吐量） | `bench_mode.h` |
| `ui` | 交互式终端 UI（菜单 + 参数表单） | `ui_mode.h` |

**命令子模块** (`commands/`)：

| 文件 | 说明 |
|------|------|
| `train_cmd.h` | 训练命令实现 |
| `infer_cmd.h` | 推理命令实现 |
| `model_cmd.h` | 模型管理命令 |
| `image_cmd.h` | 图像处理命令 |
| `camera_cmd.h` | 相机采集命令 |
| `test_cmd.h` | 测试命令 |

**快速开始：**
```bash
cmake --build build --target ai_cli

# 训练演示
./build/examples/ai_cli.exe train --dataset xor --epochs 1000

# GPU 加速测试
./build/examples/ai_cli.exe gpu --backend opengl --test all

# LLM 对话
./build/examples/ai_cli.exe chat --backend ollama --model llama3 --stream

# 交互式终端 UI（无参数启动）
./build/examples/ai_cli.exe
```

**详细文档：** [ai-cli 示例程序文档](examples/ai_cli/README.md)

### my-cloud — 私有云存储系统

**my-cloud** 是私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含桌面客户端（Window UI）和服务器（WebUI + REST API）。

**功能：**
- 文件上传、下载、删除、移动
- 文件夹创建和导航
- 仿百度网盘 Web 界面
- 自定义 JSON 持久化数据库
- 文件类型筛选

**快速开始：**
```bash
# 构建
cmake --build --preset x64-debug --target my-cloud my-cloud-server

# 启动服务器
./build/examples/my-cloud/Debug/my-cloud-server.exe --port 8080

# 浏览器访问 WebUI
# http://localhost:8080
```

**详细文档：** [my-cloud 示例程序文档](examples/my-cloud/README.md)

### 测试程序（已迁移到 `tests/`）

原 `examples/` 中的 51 个测试程序已统一迁移到 `tests/` 目录，`examples/` 仅保留真正的示例程序。测试目标由 `tests/CMakeLists.txt` 统一配置并注册到 CTest。

启用测试构建：

```bash
cmake -B build -S . -DMYLIB_BUILD_TESTS=ON
cmake --build build --target ALL_BUILD
ctest -C Debug --test-dir build --output-on-failure
```

主要测试程序：

| 文件 | 用途 |
|------|------|
| `tests/test_ai_network.cpp` | AI 网络兼容层测试 |
| `tests/test_gpu_backward.cpp` | GPU 反向传播正确性测试 |
| `tests/test_yolov8.cpp` | YOLOv8 检测测试 |
| `tests/test_CV_frame.cpp` | CV 主模块测试 |
| `tests/test_cv_frame_gpu.cpp` | CV GPU 后端测试 |
| `tests/test_image_hash.cpp` | 图像哈希算法测试（8 组） |
| `tests/test_rhi.cpp` | RHI 核心测试 |
| `tests/test_rhi_opengl.cpp` | OpenGL 后端测试 |
| `tests/test_rhi_dx12.cpp` | DX12 后端测试 |
| `tests/test_terminal_ui.cpp` | 终端 UI 单元测试（40 项） |
| `tests/test_window_ui.cpp` | 窗口 UI 单元测试（91 项） |
| `tests/test_thread.cpp` | 线程池测试 |
| `tests/test_config.cpp` | 配置管理测试 |
| `tests/test_file.cpp` | 文件操作测试 |
| `tests/test_id.cpp` | UID 测试 |
| `tests/test_message.cpp` | 消息系统测试 |
| `tests/test_message_comprehensive.cpp` | 消息系统综合测试 |
| `tests/test_message_fmt.cpp` | 消息格式化测试 |
| `tests/test_message_node.cpp` | 消息节点测试（14 项） |
| `tests/test_network.cpp` | 网络通信测试 |
| `tests/test_network_api.cpp` | 网络 HTTP API 测试 |
| `tests/test_network_minimal.cpp` | 网络最小化测试 |
| `tests/test_httplib_direct.cpp` | HTTP 客户端直连测试 |
| `tests/test_communication.cpp` | IPC 通信测试 |
| `tests/test_python.cpp` | Python 集成测试 |
| `tests/test_aria2.cpp` | aria2 下载测试 |
| `tests/test_ffmpeg.cpp` | FFmpeg 处理测试 |
| `tests/test_ffmpeg_error.cpp` | FFmpeg 错误处理测试 |
| `tests/test_adb.cpp` | ADB 设备测试 |
| `tests/test_whisper.cpp` | Whisper 语音识别测试 |
| `tests/test_simple.cpp` | 简单功能测试 |
| `tests/test_train_debug.cpp` | 训练调试测试 |
| `examples/demo_terminal_ui.cpp` | 终端 UI 可视化演示（示例程序） |

## 最近更新

**最新版本**: 1.7.2 (2026-07-13)

| 日期 | 更新内容 |
|------|----------|
| 2026-07-13 | **Window UI HTML 文本化布局保存/加载器** — 新增 `ui::html` 桥接层，实现控件树与 HTML 双向转换；panel/container 子控件正确嵌套序列化；修复 `panel` 错误强转 `container*` 导致的加载崩溃；`test_ui_html_layout` 13/13 通过，`test_ui_html_visual` 自绘制标题栏可视化测试可正常显示控件 |
| 2026-07-07 | **debug::test 单元测试框架** — 新增自动注册测试框架（`DEBUG_TEST` / `EXPECT_*` / `ASSERT_*`）、断言失败自动附带调用栈、全局崩溃拦截与死亡测试；51 个测试程序从 `examples/` 迁移到 `tests/`，`examples/` 仅保留真正示例程序 |
| 2026-07-02 | **技术债务清理 v1.6.1** — 统一错误处理机制（`mylib::result<T, E>`），解除 AI/network 与 UI/Window 头文件循环依赖，RHI `shader_loader` Pimpl 化，`old/` 备份目录归档移除，CMake 变量 `MYLIB_*` 复核统一 |
| 2026-07-01 | **my-cloud 私有云系统** — 分离架构（客户端+服务器）、自定义轻量级数据库、文件系统存储、仿百度网盘UI |
| 2026-07-01 | **RHI WebUI 后端重写** — 分层架构（core/protocol/bridge/resources）、网络模块集成、WebGL 2.0命令翻译、可视化测试 |
| 2026-07-01 | **Message Node 第三方库剥离** — httplib 替换为自实现网络库、组播发现、跨进程通信、14 项测试通过 |
| 2026-06-30 | **GPU 反向传播完整实现** — 7 种 backward 着色器（conv2d/maxpool/avgpool/batchnorm/layer_norm/concat/dfl）、SiLU/Swish/Mish/ELU/Softplus 反向传播、CPU/GPU 基准测试 |
| 2026-06-30 | **RHI 描述符集修复** — `gpu_dispatch.h` 补齐 `create_and_bind_descriptor_set()` 调用，修复兼容层 GPU dispatch 回退 CPU 的根本原因（所有 conv2d/maxpool/avgpool/activation/concat/dfl 操作恢复 GPU 加速） |
| 2026-06-30 | **RHI 文本渲染增强** — text_metrics 新增 wrap_text/align_x 文本布局工具（CJK 感知换行、左/中/右对齐）；rhi_ui_font_impl 新增 fallback 字体链（缺失字形自动查找备用字体）；SDF 圆角矩形着色器（单 drawcall 替代 9 drawcall）；SDF 文本渲染（有符号距离场纹理 + smoothstep 抗锯齿，支持无损缩放） |
| 2026-06-27 | **Window UI TreeView 控件 + 测试流程优化** — tree_view 多级嵌套节点、展开/折叠、单选/多选、图标显示、树形连接线、键盘导航、搜索过滤、虚拟滚动、主题样式集成；Sidebar 折叠/展开点击修复；测试导航界面（数字键跳转）、跳过标记、30项验收测试 |
| 2026-06-27 | **Window UI 阶段 E+F：Markdown 优化 + 控件动画增强** — 阶段E：代码块渲染优化、块展开动画（淡入+上滑）、标题装饰线、代码块阴影、引用块竖线；阶段F：button/checkbox/slider/progress_bar/popup/text_editor 动画集成（hover/缩放/旋转/弹性/淡入/自动隐藏） |
| 2026-06-27 | **Window UI 控制台输出控件（阶段D）** — console_output 环形缓冲区（10000行）、ANSI SGR 16色解析、新行淡入+滑入动画、平滑自动滚动、精确搜索高亮（亮橙色 0xFF8C00）、滚动条自动淡出、日志级别过滤、暗色终端主题 |
| 2026-06-27 | **Window UI 动画引擎（阶段C）** — 动画引擎 6种缓动函数、4种补间类型、链式配置、循环支持、animation_manager、control_base 动画集成；渲染管线修复（元素绘制顺序）、Space键检测修复；6项引导式测试 |
| 2026-06-25 | **日志并发写入修复** — 消除高并发场景日志行粘连（单次 write 写入）、持久文件句柄（per-type ofstream）、二进制模式、归档操作加锁、控制台单次写入 |
| 2026-06-25 | **Network 字节序修复与全量测试** — ipv4_address::to_uint32() 字节序修复（octet 位移方向）、MYLIB_STATIC 定义添加；新增 test_network_full.cpp（全量功能测试）、test_http_functional.cpp（HTTP 客户端/服务器测试） |
| 2026-06-24 | **Message {} 格式化引擎 + Network HTTP API 子模块** — message 分层重构（core→fmt→api）、{} 模板替换、print/input 增强（printf 风格/{} 占位符/input_scanf 类型限定）；HTTP 核心层 + API 层、统一入口 http_api.hpp |
| 2026-06-23 | **Window UI 窗口自适应拉伸布局引擎** — stretch_mode 5 种模式（manual/fill/fill_h/fill_v/anchor）、control_base::on_parent_resize、container::layout_children 递归传播、scene::on_resize 触发布局、window_context resize 事件拦截、split_panel 比例模式、11 项 A10 测试 91/91 通过 |
| 2026-06-23 | **RHI Step 10：字形图集 + 公有头 GL 泄漏修复** — glyph_atlas.h shelf packing 算法、ui_glyph 图集支持、rhi_ui_font_impl 集成图集、公有头移除 GL/GLEW 依赖、GL 实现提取到编译单元 |
| 2026-06-17 | **Window UI Sidebar 侧边栏控件 + Panel 扩展** — sidebar 多级嵌套导航、双边缘拖拽、搜索过滤、键盘导航、折叠图标模式；Panel 新增子控件管理 + 折叠功能；sidebar_style 主题集成 |
| 2026-06-16 | **Window UI 审查报告 P3 长期优化（6/7 项完成）** — text_metrics 字符度量抽象层（消除 12 处硬编码）、event_converter SDL 解耦、mock_renderer、TAB 焦点导航、子控件遍历接口、text_editor 6 项功能（查找替换/自动缩进/括号匹配/多光标/代码片段/小地图） |
| 2026-06-15 | **Window UI 审查报告 P0+P1+P2 修复** — Phase B 崩溃修复、clipboard Shell 注入修复、TEXTINPUT 路由修复、Unicode 支持、text_editor 渲染顺序修正、font_manager 析构安全、borderless 悬垂修复 |
| 2026-06-15 | **RHI 对外抽象去后端特有词汇 (Step 9)** — CV_frame GPU 后端公有头去除 GL/DX12 依赖，完全隔离到编译单元；hash_library.cpp 2 处 API 误用修复 |
| 2026-06-15 | **多窗口系统 + 窗口主题** — window_manager / window_context / window_theme / window_titlebar |
| 2026-06-15 | **AI 客户端框架重构 v2** — llm_http_client（强制 SSLClient）/ llm_sse_parser（4 格式自动识别）/ llm_cache（LRU+TTL+磁盘）/ client_pool（按名路由/竞速/全查）/ lmstudio_backend；注册式工厂；能力声明系统 |
| 2026-06-13 | **Window UI 控件 API 审查重构** — text_input 重写、6 控件工厂注册、control_base 新增 set_font/get_font、消除 6 处硬编码颜色、40 项测试全通过 |
| 2026-06-12 | **终端 UI 重构** — 代码量减少 53%，移除 25 个免费函数包装器，单缓冲差异渲染，OpenCode 主题 |
| 2026-06-12 | **ai_cli 终端 UI 模式** — ui_mode.h：10 命令交互式主菜单 + 参数表单 |
| 2026-06-12 | **CV_frame 图像哈希识别子模块** — 4 种哈希算法（aHash/dHash/pHash/颜色直方图），二进制持久化，并行搜索，素材库管理，8 组单元测试 |
| 2026-06 | **CMake 构建系统重构** — vcpkg 清单模式自动回退、模块依赖独立化、Umbrella target `mylib` |

**详细变更记录：** [CHANGELOG.md](./CHANGELOG.md)

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：`file/path.hpp` 的 `mkdir` / `where`
- 待迁移模块：`network/platform`、`config`、`ai_network`、`AI/client`、`communication` 子模块等（详见 [CHANGELOG.md](./CHANGELOG.md)）

### 头文件依赖规范

- 优先使用前置声明替代 `#include`
- 大型类/管理器使用 Pimpl 模式隔离实现细节
- 禁止头文件循环依赖
- 已完成：AI/network `network.h` ↔ `api/api.h`、UI/Window `control.h` ↔ `control/model.h`、RHI `shader_loader` Pimpl 化

### CMake 变量命名

- 统一使用 `MYLIB_*` 前缀
- 当前主构建已无 `MY_*` 混用

### 旧代码归档

- 废弃代码通过 Git tag 归档，不再保留于主分支工作树
- 归档标签：`archive/old-backups-2026-07-02`

## 开发文档

### 项目管理

| 文档 | 说明 |
|------|------|
| [项目上下文](./CONTEXT.md) | 项目状态、开发上下文、当前进度 |
| [变更日志](./CHANGELOG.md) | 详细变更记录（按日期倒序） |
| [项目开发统合文档](./docs/项目开发统合文档.md) | 全局开发规划与技术决策 |
| [AI 模块开发记录](./docs/ai_module_dev_log.md) | AI模块开发进度、阻断性问题、重构计划（整合10个离散文件） |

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
| [09 — 强化学习](docs/ai/network/09_reinforcement_learning.md) | `q_learning_agent` 模块类、Q 表、JSON 持久化 |

### Message 模块 (`docs/message/`)

消息系统（日志、通知、进度条、TensorBoard）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/message/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/message/01_architecture_and_design.md) | 消息系统架构设计 |
| [02 — 生命周期与状态](docs/message/02_lifecycle_and_state.md) | 生命周期管理 |
| [03 — 核心抽象](docs/message/03_api_core_abstractions.md) | 核心 API 抽象 |
| [04 — 进度条与 TensorBoard](docs/message/04_api_progress_and_tensorboard.md) | 进度条与 TensorBoard Logger |
| [05 — 节点子系统](docs/message/05_api_node_subsystem.md) | 节点子系统 |
| [06 — 集成与最佳实践](docs/message/06_integration_and_best_practices.md) | 集成指南与最佳实践 |

### Thread 模块 (`docs/thread/`)

线程池（高性能、动态扩展、任务令牌）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/thread/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/thread/01_architecture_and_design.md) | 线程池架构 |
| [02 — 核心类型](docs/thread/02_api_core_types.md) | 核心 API 类型 |
| [03 — 线程池 API](docs/thread/03_api_thread_pool.md) | 线程池 API 详解 |
| [04 — 高级指南](docs/thread/04_advanced_guides.md) | 高级用法与扩展 |
| [05 — 反模式](docs/thread/05_anti_patterns.md) | 常见错误用法 |

### Debug 模块 (`docs/debug/`)

调试工具集（断言、栈回溯、崩溃安全）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/debug/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/debug/01_architecture_and_design.md) | 调试工具架构 |
| [02 — API 参考](docs/debug/02_api_reference.md) | 完整 API 参考 |
| [03 — 崩溃安全与 NDEBUG](docs/debug/03_crash_safety_and_ndebug.md) | 崩溃安全机制与 Release 行为 |

### UI — Window 模块 (`docs/ui/window_ui/`)

窗口 UI 框架（SDL2 / RHI 后端、控件体系、主题系统）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ui/window_ui/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ui/window_ui/01_architecture_and_design.md) | 窗口适配器架构、核心抽象层、数据流向 |
| [02 — 生命周期与状态](docs/ui/window_ui/02_lifecycle_and_state.md) | 窗口创建、事件循环、资源管理 |
| [03 — 核心抽象](docs/ui/window_ui/03_api_core_abstractions.md) | `ui_renderer`、`ui_context`、`ui_event`、`text_metrics`、`mock_renderer` |
| [04 — 多窗口与控件](docs/ui/window_ui/04_api_multi_window_scene_controls.md) | `window_manager`、`scene`、`control_base`（焦点/遍历）、`control::model` |
| [05 — 内置控件](docs/ui/window_ui/05_api_builtin_controls.md) | 23+ 控件：button、label、text_editor、dropdown、checkbox、sidebar、panel 等 |
| [06 — 主题与后端](docs/ui/window_ui/06_api_theme_adapter_backend.md) | `theme_manager`、`theme_palette`、渲染后端适配 |
| [07 — 高级指南](docs/ui/window_ui/07_advanced_guides.md) | 自定义控件、Mock 渲染器测试、性能优化、i18n |
| [08 — 反模式](docs/ui/window_ui/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### 专题报告与设计文档

| 文档 | 说明 |
|------|------|
| [Window UI 审查报告](docs/window_ui_code_review_2026-06-16.md) | Window UI 代码审查：P0-P3 共 20+ 项问题及修复方案 |
| [Window UI 开发记录](docs/window_ui_dev_log.md) | 整合7个离散文件：审查报告、Phase B崩溃分析、多窗口设计、标题栏依赖、Sidebar/Dock设计、布局引擎、HTML UI Loader |
| [RHI 开发记录](docs/rhi_dev_log.md) | 整合4个离散文件：架构优化（6阶段完成）、渲染层审查、后端整合方案、抽象去后端词汇（9-Step完成） |
| [AI 模块开发记录](docs/ai_module_dev_log.md) | 整合10个离散文件：CLI阻断问题、CLI重构、客户端重构v2、网络重构、API简化、GGUF集成、训练优化、收敛修复 |
| [消息节点设计](docs/message_node_design.md) | 消息节点子系统设计 |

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

## 项目里程碑

| 阶段 | 状态 | 说明 |
|------|------|------|
| AI 客户端框架 v2 | ✅ 完成 | 5 后端统一 HTTPS、SSE 解析器、LRU 缓存、并发池、注册式工厂 |
| RHI 抽象去后端词汇 | ✅ 完成 | Step 9-10：GPU 后端隔离、字形图集、公有头 GL 泄漏修复 |
| Window UI 审查修复 | ✅ 完成 | P0-P3 共 20+ 项：布局引擎、Sidebar、控件 API 重构、Mock 渲染器 |
| Window UI 动画引擎 | ✅ 完成 | 阶段 C：easing 函数、tween 补间、animation_manager，6 项引导式测试 |
| Window UI 控制台输出 | ✅ 完成 | 阶段 D：console_output 控件、环形缓冲、ANSI 色、精确搜索高亮 |
| Window UI Markdown 优化 | ✅ 完成 | 阶段 E：代码块渲染优化、块展开动画、标题装饰线/阴影/引用块 |
| Window UI 控件动画增强 | ✅ 完成 | 阶段 F：button/checkbox/slider/progress_bar/popup/text_editor 动画 |
| Window UI TreeView 控件 | ✅ 完成 | Sidebar 阶段 3：tree_view 控件、多级节点、键盘导航、搜索过滤 |
| Window UI 测试优化 | ✅ 完成 | 30 项验收测试、导航跳转界面、Sidebar/TreeView 测试 |
| 终端 UI 重构 | ✅ 完成 | 代码量 -53%，Canvas 差异渲染，8 组单元测试 |
| CV 图像哈希子模块 | ✅ 完成 | 4 种哈希算法、二进制持久化、并行搜索、素材库管理 |
| AI CLI 终端 UI 模式 | ✅ 完成 | 交互式主菜单 + 参数表单，方向键导航 |
| YOLOv8 功能完善 | ✅ 完成 | 真实数据集训练、推理接口、GPU 后端 |
| RHI 文本渲染增强 | ✅ 完成 | text_metrics wrap_text/align_x、字体 fallback 链、SDF 圆角矩形 + 文本渲染 |
| GPU 反向传播完整实现 | ✅ 完成 | 7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试、编译修复 |
| GPU 后端链接修复 | ✅ 完成 | AI_GPU_ENABLED 宏、RHI OpenGL 链接、BOM 修复 |
| RHI 描述符集修复 | ✅ 完成 | gpu_dispatch.h create_and_bind_descriptor_set，GPU dispatch 不再回退 CPU |
| RHI WebUI 后端重写 | ✅ 完成 | 分层架构(core/protocol/bridge/resources)、网络模块集成、WebGL 2.0命令翻译、可视化测试 |
| Message Node 第三方库剥离 | ✅ 完成 | httplib 替换为自实现网络库、组播发现、跨进程通信、14 项测试通过 |
| my-cloud 私有云系统 | ✅ 完成 | 分离架构(客户端+服务器)、自定义轻量级数据库、文件系统存储、仿百度网盘UI |
| debug::test 单元测试框架 | ✅ 完成 | 自动注册、EXPECT_*/ASSERT_* 宏族、断言失败附带调用栈、全局崩溃拦截、死亡测试；51 个测试程序迁移到 tests/ |
| Windows 编译修复 | ✅ 完成 | platform.hpp 添加 Windows socklen_t typedef，result.hpp/parser_error.hpp 添加 MSVC 警告抑制；docker-helper Windows 构建零 error 零 warning |

## 许可证

本项目采用 MIT 许可证，详见 [LICENSE](LICENSE) 文件。
