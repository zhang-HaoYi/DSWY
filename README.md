# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.35（权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`，与 `include/version.hpp` 已统一）
**更新日期**: 2026-12-26（最新 Unreleased 条目；版本未升号）
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

最新变更见 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）；当前活跃方向、里程碑与挂账见 [CONTEXT.md](CONTEXT.md)。v3 训练器专项三（性能线 + 模型侧输出/验证线 T1–T7）已完成：默认 n=8、val_interval/val_loss、检测指标表 P/R/mAP50/mAP50-95；详见 CHANGELOG 2026-12-20 条目。数据集标注工具（examples/数据集标注）新增 train/val/test 划分编辑与 CSV/YOLO/DSWY 导出体现、DSWY 视频逐帧解码与导航、完整目录导出（annotations/instances.json + images/）；库侧加载 DSWY 不再依赖空白 ndjson 且图片按 dataset 路径定位；详见 CHANGELOG 2026-12-20 条目。runtime/device 显存与静态清单增强（2026-12-22，T0–T5）已完成：DXGI 进程内枚举取代 CIM 回退，显存真值不再受 32 位 AdapterRAM 截断，新增 hwinfo 可信字段静态清单（电池数据标注不准确）与 additive 环境拦截诊断，消费者零改动；详见 CHANGELOG 2026-12-22 条目。灵枢 task 接口与 llama 多后端安装增强（2026-12-22，T1–T6）已完成：install 异步 + GET /api/task 轮询修复 10s 误报、download/build 进度、四强制后端开关与 llama_backend 键、comm::git 进度回调反哺；详见 [CHANGELOG.md](CHANGELOG.md) 2026-12-22 条目。灵枢专项 TUI 构造与模型参数分目录（2026-12-24，T1–T9 + T8 最终质量轮 + T10 人工验收七项修复）已完成：五页终端 TUI 与鼠标反哺、--TUI 入口、Ctrl 键码与下载覆盖层、每模型参数分目录、搜索页量化变体；不引入 Window UI 构型；详见 [examples/灵枢/README.md](examples/灵枢/README.md) 与 [CHANGELOG.md](CHANGELOG.md) 2026-12-24 条目。
v3 训练器专项三阶段三（2026-12-24，T13–T20）已完成：E1 ≤100 必达达成（清洁窗中位 64.3408 ms/图；新 exe 非严格清洁窗中位 94.696 ms/图）；fp16 路线 B、RHI 描述符共享池、Agility 1.621 + DXC 1.10 静态准备、materialize 直写接管；T17 SM 6.10 LinAlg 驱动门 blocked；详见 [CHANGELOG.md](CHANGELOG.md) 2026-12-24 条目。
Robot Control 专项 bug 调优与 UI 反哺 RHI 化（2026-12-26，T1–T7 全部质量轮通过）已完成：RealSense/yolov8pose 崩溃取证与静态加固、双路 RGB 择一与双目 JPEG、3D 机位与地面限制、UI 侧彻底 RHI 化与抽象补齐、仿 ROS 动态绑定与格式弹窗、双侧 tooltip 对称、包子进程独立可见控制台与日志双写；真机门按挂账保留；详见 [CHANGELOG.md](CHANGELOG.md) 2026-12-26 条目。

**开发规范（命名 / 文件编排 / 注释 / 测试 / examples 交付 / 开发手册）见 [STANDARDS.md](STANDARDS.md)——新增与变更代码必须遵守，历史存量按其 §0 渐进整改。**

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
# 正确写法（必须带 -DCMAKE_TOOLCHAIN_FILE=，不能把路径当位置参数）：
# cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake
# 或直接用 preset：cmake --preset x64-release
cmake --build build

# 方式三：无vcpkg，仅使用系统路径
cmake -B build -S .
cmake --build build
```

## 构建要求

- **编译器**: MSVC 14.44+ / GCC 11+ / Clang 14+
- **CMake**: 3.20 或更高版本
- **C++ 标准**: C++20
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过 vcpkg）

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
# 设置代理（如需要；端口为本机示例，按实际环境调整）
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

（另有隐藏基础 preset `vcpkg-base` / `vcpkg-manifest` / `windows-base` / `windows-manifest` 供继承；`windows-base` 缺省把 `MYLIB_BUILD_EXAMPLES` 置 ON、`MYLIB_BUILD_TESTS` 置 OFF。）

### 关键 CMake 变量

| 变量 | 默认值 | 说明 |
|------|--------|------|
| `CMAKE_TOOLCHAIN_FILE` | （空） | vcpkg 工具链文件路径，未设置则跳过 vcpkg |
| `MYLIB_VCPKG_ROOT` | （空） | vcpkg 根目录，preset 自动注入工具链路径 |
| `MYLIB_VCPKG_MANIFEST_MODE` | `AUTO` | vcpkg 清单模式：`AUTO`（找不到依赖自动回退）/`ON`/`OFF` |
| `MYLIB_BUILD_EXAMPLES` | `OFF` | 是否构建示例程序（CMake Preset 缺省覆写为 `ON`） |
| `MYLIB_BUILD_TESTS` | `OFF` | 是否构建测试 |
| `MYLIB_BUILD_SHARED` | `OFF` | ON 时 `BUILD_SHARED_LIBS=ON`，缺省全静态构建 |
| `MYLIB_ENABLE_ASAN` | `OFF` | Debug 模式下启用 AddressSanitizer（内存越界检测） |
| `MYLIB_RHI_WITH_VULKAN` | `ON` | 构建 Vulkan RHI 后端（仍需 find_package(Vulkan) 成功） |
| `MYLIB_PARSER_ENABLE_JS` | `OFF` | parser 的 JS 桥接（`x64-debug`/`x64-release` preset 置 ON，引擎 quickjs-ng） |

### 构建目标

通过 umbrella target `mylib`（INTERFACE）可一次性链接所有模块；按需可单独构建子目标：

| 目标 | 说明 | 库类型 |
|------|------|--------|
| `mylib` | 总入口，链接所有子模块 | INTERFACE |
| `mylib_debug` / `mylib_debug_test` | 调试工具集 / debug::test 测试框架 | STATIC |
| `mylib_message` / `mylib_message_node` | 日志系统 / Node 子系统 | STATIC |
| `mylib_id` | UID 生成（uid.cpp、window_id.cpp） | STATIC |
| `mylib_config` | 配置管理 | STATIC |
| `mylib_file` | 文件操作 | STATIC |
| `mylib_argparse` | 命令行解析 | INTERFACE |
| `mylib_parser` | 文本解析统一模块 | STATIC |
| `mylib_runtime` + `mylib_runtime_memory` / `_device` / `_registry` | 运行时基础设施（线程池 + 内存池 + 设备 + 注册表）及子模块 | STATIC |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | 进程间通信核心 | STATIC |
| `mylib_communication_adb` / `_git` / `_llama` | ADB 设备管理 / Git 操作 / llama 封装 | STATIC |
| `mylib_docker` | Docker IPC（无 nlohmann_json 时退化 INTERFACE） | STATIC |
| `mylib_python` / `mylib_aria2` / `mylib_ffmpeg` / `mylib_whisper` | 外部工具集成（依赖缺失时退化 INTERFACE；whisper 需 `res/bin/whisper-runtime/whisper_worker.exe`） | STATIC |
| `mylib_ai_client` | LLM 客户端 | STATIC |
| `mylib_ai_tool` | 工具定义与执行 | STATIC |
| `mylib_ai_agent` | 配置驱动的 agent 基础（后端无关，JSON 组装与数据流转） | STATIC |
| `mylib_ai_neural_network` | 现行神经网络（配置驱动、DAG、GPU 常驻前反向） | STATIC |
| `mylib_ai_neural_network_v3` + `_frontend` / `_executor` / `_processors` / `_train` / `_data` | v3 新栈拆分目标 | STATIC |
| `mylib_ai_network` / `mylib_ai_network_gpu` | 旧分支神经网络（已停止维护，代码保留继续构建） | STATIC |
| `mylib_CV` / `mylib_cv_screenshot` / `mylib_cv_screenshot_hook` | 计算机视觉 / 系统截图 / CV+RHI 联合聚合截图 | STATIC |
| `mylib_rhi` | 渲染硬件接口 | STATIC |
| `mylib_rhi_dx12` / `mylib_rhi_opengl` / `mylib_rhi_vulkan` | DX12 / OpenGL / Vulkan 后端（Vulkan 受 `MYLIB_RHI_WITH_VULKAN` 门禁） | STATIC |
| `mylib_rhi_hook` | RHI present 帧抓取钩子（不依赖 CV） | STATIC |
| `mylib_engine` | 游戏引擎基建（坐标 / 上下文宿主 / 画布承接 / 主循环 / ECS / 模型层） | STATIC |
| `mylib_UI` | 窗口 UI 伞状入口 | INTERFACE |
| `mylib_ui_terminal` | 终端 UI | STATIC |
| `mylib_ui_core` / `mylib_ui_rhi` / `mylib_ui_sdl2` | UI 控件体系与 RHI / SDL2 适配 | STATIC |
| `mylib_module_loader` | 动态模块加载 | STATIC |

> 依赖缺失时的条件目标（`mylib_whisper` / `mylib_ffmpeg` / `mylib_aria2` / `mylib_docker` 等）会退化为 INTERFACE 壳，配置阶段有 STATUS 提示。

## 模块列表

### 基础模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [message](include/message/README.md) | 日志系统：异步归档、控制台操作、ANSI 颜色、进度条、桌面通知、TensorBoard Logger、{} 格式化输入、scanf 风格类型限定输入、Node 子系统（仿 ROS 订阅式收发：同进程共享路由 + 跨进程 Master 订阅注册/发布扇出、RPC 服务、组播发现带订阅表、命名空间隔离、定向组播 `publish_to`，跨进程传输用自实现网络库、httplib 可选兜底；含 Python 侧载接入） | STATIC | [docs](docs/开发手册/message/) |
| [id](include/id/README.md) | 唯一标识符（UID/窗口 ID）生成与管理，线程安全 | STATIC | — |
| [debug](include/debug/README.md) | 调试工具集：断言、栈回溯、符号解析、崩溃安全 + debug::test 单元测试框架 | STATIC | [docs](docs/开发手册/debug/) |

### 核心模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [config](include/config/README.md) | JSON 配置管理：单例模式、嵌套键查询、线程安全读写锁 | STATIC | — |
| [parser](include/parser/README.md) | 文本解析统一模块（argparse/core/html/json/onnx/yaml/dswy）：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS-ng 条件编译）、命令行参数、JSON、YAML（通用，自研）、标准 ONNX（protobuf）、DSWY 编解码、通用文本流 | STATIC | [docs](docs/开发手册/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [runtime](include/runtime/) | 运行时基础设施：线程池（动态扩展、任务令牌）+ 内存池（预算控制、BufferPool、Arena、TypedPool）+ 设备能力检测（CPU 指令集/GPU 可插拔探测/性能监视）+ 通用注册表（线程安全键值存储 + 类型/工厂注册）+ 周期定时器 | STATIC | [docs](docs/开发手册/runtime/) |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖拓扑排序、循环检测、生命周期管理 | STATIC | — |
| [version](include/version.hpp) | 版本号定义 | HEADER_ONLY | — |
| [mylib_modules](include/mylib_modules.h) | 模块列表枚举 | HEADER_ONLY | — |

> **注意**：`thread` 模块已迁移到 `runtime` 模块。原 `#include "thread/pool.hpp"` 通过转发头文件保持向后兼容。

### 通信模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [network](include/network/README.md) | 跨平台 TCP/UDP/HTTP 网络通信，RAII、异步回调、路由匹配、组播发现、HTTP API（客户端/服务器/解析器）、平台错误层 | STATIC | [docs](docs/开发手册/network/) |
| [communication](include/communication/README.md) | 进程间通信（IPC）核心：ProcessPipe / shell / 模块封装，子模块含 Python（venv/uv）、aria2 下载（RPC）、FFmpeg 视频音频处理、Whisper 语音识别（whisper_worker 运行时）、Git、llama、Docker IPC | STATIC | [docs](docs/开发手册/communication/) |

### 工具模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [argparse](include/parser/argparse/) | 轻量级命令行参数解析器，类 Python argparse API | INTERFACE | [include/parser](include/parser/README.md) |
| [communication/adb](include/communication/adb/README.md) | ADB Android 设备管理、screenrecord 屏幕流、单指触控、uiautomator UI 树（零 OpenCV） | STATIC | [docs](docs/开发手册/communication/) |
| [communication/docker](include/communication/docker/README.md) | Docker IPC：命令透传与容器/镜像/网络封装 | STATIC | — |
| [communication/git](include/communication/git/README.md) / [llama](include/communication/llama/README.md) | Git 操作封装 / llama 进程封装 | STATIC | [docs](docs/开发手册/communication/llama/) |

### AI 模块

> 现行神经网络中心为 [AI/neural_network](include/AI/neural_network/README.md)；`AI/network` 为旧分支（已停止维护，代码保留构建，不再展开）。

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [AI/neural_network](include/AI/neural_network/README.md) | 神经网络现行中心（模块化，配置驱动）：**布局抽象**（`LayoutKind` image/sequence，注册时声明布局，DAG 构建时校验兼容性）；13 种注册算子（Conv2d/BN/Dense/ReLU/Sigmoid/SiLU/MaxPool/AvgPool/Upsample/Concat/C2f/SPPF/DetectHead）+ **融合算子 `conv_bn_silu`**（推理态 conv→bn→silu 单 pass 融合，GPU 已生效）；**DAG 自动推导**（`fuse_conv_bn_silu` pass）+ **路由一致性**（`DAGBuildResult.connections` 保存融合后生效连接）；**注册根治**（`ensure_built_in_registered()` 幂等入口，消除 45+ 处 force_register 冗余）；**CMake 拆分**（`mylib_ai_neural_network` 独立目标，v3 新栈另拆 6 个子目标）；YoloV8 联合损失（CIoU+BCE+DFL）、DAG 构建器、DAGTrainer（按 connections 拓扑执行前向/反向，检测损失走整批 [B,C,H,W] 一次前向 + 逐样本损失/梯度切片 + 整批一次反向；val/test 评估走 Dataset 基类统一 `indices_by_split` 接口）、TaskAlignedAssigner 目标分配、Optimizer（SGD/Adam/AdamW）、LRScheduler、DataLoader + DetectDataset、InferenceEngine DAG 模式+DFL decode+NMS、**AsyncInferenceEngine 异步流水线**（单 worker 串行 predict + 有界输入队列深度 2 DropOldest + 结果单槽最新覆盖 + AsyncResult frame_id，demo 最新框表模式消费；submit_frame 裸帧提交 worker 内 letterbox + motion_compensator 运动补偿取结果侧速度×延迟外推框，默认开）、CheckpointIO（JSON/YAML/ONNX）、YOLOv8n/s/m/l/x 预设配置、VersionRouter + V1/V2 Handler；**GPU 权重驻留**（Parameter 版本号置脏、conv2d/dense 权重 GPU 驻留零重传、BN 训练态统计驻留 GPU、SPPF 整链 GPU 驻留前向）；**全算子 GPU 常驻反向**（Activation/Dense/ChannelSlice/Concat/ElementwiseAdd/LayoutAdaptor/DetectHead/Attention 均有 backward_gpu 链路，trainer bwd_gpu_multi 多输出接线；fp16 packed 变体全链 + fp16/32 混合态审计）；**GPU 大图切分保护**（RHI `device_info` 设备限制 + `max_tile_elements()` 16M 兜底）；**显存监控 + GL 错误链路**（`query_vram()`、大缓冲分配落盘、dispatch 错误经 `take_last_error()` 传播）；**v3 新栈**（IR→compile→executor→train，生产化见 CHANGELOG 2026-12-17 条目） | STATIC | [docs](docs/开发手册/ai/neural_network/) |
| [AI/network](include/AI/network/README.md) | 旧分支神经网络框架（**已停止维护**，代码保留并继续构建 `mylib_ai_network` / `mylib_ai_network_gpu`；功能由 AI/neural_network 承接，本 README 不再展开） | STATIC | [docs](docs/开发手册/ai/network/) |
| [AI/client](include/AI/client/README.md) | 统一 LLM 客户端：OpenAI / Anthropic / Ollama / MiMo / LM Studio，流式输出、工具调用、深度思考、SSE 解析器（4 格式自动识别）、LRU+TTL+磁盘持久化缓存、多后端并发池 | STATIC | [docs](docs/开发手册/ai/client/) |
| [AI/tool](include/AI/tool/) | 工具定义与执行：工具列表、Python venv、内嵌工具、ToolExecutor | STATIC | [docs](docs/开发手册/ai/tool/) |
| [AI/agent](include/AI/agent/) | 配置驱动、后端无关的 agent 基础：JSON 定义解析/校验/序列化、能力策略与受限写入预算门控、runtime 注册表过滤、上下文装配与渲染、意图解析与校验、MES::_log 时间窗节流（无常驻线程与模型调用） | STATIC | [docs](docs/开发手册/ai/agent/) |
| [AI/inference](include/AI/inference/README.md) | AI 黑盒推理框架（`AI::inference`，`from()` 链式 API，文件→适配器黑盒路由；实现并入 `mylib_ai_network`） | （含于 mylib_ai_network） | — |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV](include/CV/) | 计算机视觉模块：图像缩放（Lanczos/CAS锐化）、帧插值（光流法）、图像哈希（aHash/dHash/pHash/颜色直方图）、ORB 特征检测与匹配（OrbDetector 复用实例、均匀网格筛选、可选 CLAHE/LSD、BF/Good/FLANN 匹配）、Felzenszwalb 图像分割、绘图子模块（`CV::plot`：折线图/混淆矩阵/标签分布 + 多图拼版，轴范围/刻度/图例自动推导）、stb_image IO（load_image / save_image：png/jpg/bmp 落盘、自动建父目录）、相机采集（RgbCamera 单目 / StereoCamera 双目：拼接布局自动判定 + 深度图 GPU compute 四段管线（匹配→左右一致性→EMA 时域平滑，7 张常驻纹理复用）回退 SGBM / RealSenseCamera 深度相机（librealsense2，`find_package QUIET` 缺省降级 stub）；打开提速/验收/兜底两处共享同源实现 `camera/camera_backend_utils.h`（`CV::camera_backend`，header-only））、系统截图（GDI / GDI+ / BitBlt 方案，scheme 统一 API 支持全屏/指定窗口抓取，联合构建可切六 scheme）、GPU 加速后端（RHI OpenGL/DX12 双后端 5 算子全支持、大图 tile 切分保护、纹理/staging LRU 缓存、插帧批处理、金字塔光流（低分辨率反向流 + FP16 rg16f 链路）、插帧质量补偿（软空洞标记/空洞填充/边缘感知混合）、CAS 锐化 GPU 入口；着色器按文件拆分于 gpu/shaders/） | STATIC | [开发手册](docs/开发手册/cv/) |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12 / Vulkan（`MYLIB_RHI_WITH_VULKAN`）、**后端显式注册**（唯一入口 `force_register_all()` + `backend_registry::instance()` 首用防御兜底 + `MYLIB_RHI_HAS_*` 全局存在性宏，见 [CHANGELOG.md](CHANGELOG.md) 对应条目）、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、**调试层**（单一开关 `RHI_DEBUG_ENABLE`，关闭态零成本，见 [CHANGELOG.md](CHANGELOG.md) 对应条目）、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | [docs](docs/开发手册/rhi/) |

### 游戏引擎模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [engine](include/engine/) | 游戏引擎基建（大前期，r1–r5 + 模型层已落地）：**r1 坐标层** `engine::core`（`core/coordinate.h`——右手系、+Y 上、单位米、欧拉角 YXZ、`clip_space{opengl,directx12}` perspective/ortho、`look_at`/`unproject`/`screen_to_ray`）；**r2 上下文宿主层**（`core/context_host.h`——GL share group / DX12 device 归并、引用计数与乱序析构防御、回滚开关 `MYLIB_RHI_CONTEXT_HOST`）；**r3 ui 画布承接**（`core/ui_canvas_bridge.h`——经 ui 自绘画布 `set_paint` 直出，SDL2 门禁）；**r4 runtime 接线**（`core/engine_registry.h` 幂等注册 + `core/engine_loop.h` 主循环，DEPENDS +runtime）；**r5 ECS**（`ecs/`——entity/view/system/storage/world 组件体系）；**模型层**（`asset/model/`——model_dispatcher + gltf/obj/stl/pmx，云杼「模型预览」验证）；测试见 `tests/engine/`（coordinate / context_host / ui_canvas_bridge / engine_runtime / ecs / model_dispatcher / depth_backproject_cv，输出 `build/tests/<配置>/engine/`） | STATIC（`mylib_engine`；coordinate.h 仍 header-only） | [docs](docs/开发手册/engine/) |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView 控件、Markdown 渲染器、Dock 停靠系统、**声明式+无阻塞重构**：主题令牌（theme_tokens，S0）＋声明式地基（`ui_node` IR＋代码内联 DSL＋数据绑定骨架＋声明式编译器，S1）＋声明式布局引擎（约束＋两趟求解 box_solver，S2）＋无阻塞异步（后台调度+回投+主循环去忙等，S3）＋HTML 语义声明＋JS 声明式绑定（与 DSL 同 IR，S4）＋无边框外壳（frameless_window 声明式工厂，S4.5）＋验收修补 T1–T3（声明式 view 视图、sdl2 资源析构安全、`window_ui_demo` 交互式验收程序） | STATIC | [docs](docs/开发手册/ui/Window/) |
| [UI/Terminal](include/UI/Terminal/README.md) | 终端 UI：Canvas 双缓冲差异渲染（逐格 diff + 单次写入 + 无变化零 I/O）+ 屏幕归属协调（多画布叠加处理）、UTF-8/CJK 支持、交互控件（TextInput/Spinner/ListView/TreeView/InteractiveMenu）、OpenCode 主题 | STATIC（`mylib_ui_terminal`） | [docs](docs/开发手册/ui/Terminal/) |
| [UI/Widget](include/UI/Widget/README.md) | 控件树体系：widget_node 树、HTML 往返（to_html / parse）、终端根解析、`widget_result` 错误返回 | STATIC | — |

## 统一错误处理

项目使用 `mylib::result<T, E>` 作为统一错误处理类型，逐步替换 `bool` 返回、异常抛出与自定义 result 结构。

### 已迁移模块

| 模块 | 领域错误类型 | 模块级 result 别名 |
|------|--------------|-------------------|
| [config](include/config/config_error.hpp) | `config::error` | `config_result<T>` |
| [parser](include/parser/parser_error.hpp) | `parser::error` | `parser_result<T>`（自研值类型，另含 `to_mylib_error` 映射） |
| [network/platform](include/network/platform_error.hpp) | `network::platform_error` | `platform_result<T>` |
| [AI/client](include/AI/client/client_error.h) | `AI::llm::client_error` | `client_result<T>` |
| [AI/tool](include/AI/tool/tool_error.hpp) | `AI::tool::error` | `to_mylib_error` 映射 |
| [communication](include/communication/communication_error.hpp) | `comm::communication_error` | `comm_result<T>` |
| [communication/adb](include/communication/adb/adb_error.hpp) | `adb_error` | `adb_result<T>` |
| [communication/docker](include/communication/docker/docker_error.hpp) | `docker_error` | `docker_result<T>` |
| [communication/llama](include/communication/llama/llama_error.hpp) | `LlamaError` | `llama_result<T>` |
| [communication/git](include/communication/git/git_error.hpp) | `GitError` | `GitResult<T>` |
| [AI/network（旧分支）](include/AI/network/core/error.h) | `AI::network::network_error` | `AI::network::result<T>` |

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

> 依赖清单权威源为仓库根 [vcpkg.json](vcpkg.json)；下表为按用途归类的概览。

### 核心依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| nlohmann-json | JSON 解析 | 3.11+ |
| cpp-httplib | HTTP 客户端/服务器 | 0.14+ |
| OpenSSL | HTTPS 支持（linux\|windows） | 3.0+ |

（另有 zlib / bzip2 / liblzma / brotli / libpng / libwebp / tiff / freetype 等随 vcpkg 依赖树安装，服务于图像编解码与传输压缩。）

### 图形与渲染依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenGL | 图形渲染后端 | rhi/opengl |
| GLEW | OpenGL 扩展加载 | rhi/opengl |
| GLFW | 窗口管理（GLFW 后端） | rhi/glfw |
| GLM | 数学库 | rhi, engine, UI |
| DirectX Headers + DirectXShaderCompiler | DX12 渲染后端（Windows） | rhi/directx12 |
| Vulkan headers / loader / validationlayers + shaderc + spirv-reflect | Vulkan 渲染后端（`MYLIB_RHI_WITH_VULKAN`） | rhi/vulkan |
| OpenCL | 可选探测（DependencyManager 探测；当前无计算内核使用） | runtime/device 探测 |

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
| OpenCV 4 | 图像处理（highgui 等特性） | CV |
| librealsense2 | RealSense 深度相机（CONFIG QUIET 探测，缺失时降级 stub） | CV/camera |
| QuickJS-ng | JS 桥接（`MYLIB_PARSER_ENABLE_JS` 条件编译） | parser/html |
| whisper_worker 运行时 | Whisper 语音识别（`res/bin/whisper-runtime/`，非 vcpkg 依赖） | communication/whisper |

## 项目结构

> 以下目录树基于当前仓库实际结构生成，已排除隐藏文件与构建输出目录（`build/`、`build-linux/`、`build-t4-model/`、`Testing/`）。第三方运行时与资源目录仅展示顶层，具体内容见源码。

```
My_lib/
├── cmake/                          # CMake 模块与构建工具函数
│   ├── DependencyManager.cmake
│   ├── InstallRules.cmake
│   ├── Logging.cmake
│   ├── ModuleHelpers.cmake
│   ├── MylibUtils.cmake
│   ├── Platform.cmake
│   ├── Variables.cmake
│   └── mylib-config.cmake.in
├── docs/                           # 项目文档
│   ├── 开发手册/                   # 按模块组织的开发手册（engine 样式母本）
│   │   ├── ai/                     # agent / client / network / neural_network / tool
│   │   ├── build/ communication/ cv/ debug/ engine/ examples/ file/
│   │   ├── message/ network/ parser/ rhi/ runtime/ thread/
│   │   └── ui/                     # Terminal / Window
│   └── compose/                    # 方案与报告（plans / specs / reports）
├── old/                            # 历史文档与废弃代码归档
├── examples/                       # 示例程序（交付产物清单见「示例程序」节）
│   ├── Robot Control/              # 机器人控制系统主程序（rocore / sim_robot_node / ext_node_demo）
│   ├── Robot Control Python Node/  # Python 侧交付物集（python_sidecar / yolov8-pose）
│   ├── ai_cli/                     # AI 命令行示例（前后端职责拆分）
│   ├── docker-helper/              # Docker 容器管理平台示例
│   ├── model/                      # 模型训练/推理 demo（训练引擎 v1|v3）
│   ├── my-cloud/                   # 私有云系统示例（已搁置）
│   ├── yolov8_demo/                # YOLOv8 实时推理 demo
│   ├── 云杼/                        # 模型预览示例（engine 模型层验证）
│   ├── 大庚剑阵/                   # WindowUI(SDL2) 飞剑粒子动画复刻
│   ├── 手机管理/                   # 手机管理 phone（adb 设备列表 / 屏幕流实时显示）
│   ├── 数据集标注/                 # 数据集标注软件（COCO-Pose / DSWY）
│   ├── 灵枢/                       # 单 exe 多角色本地 AI 工具（前端启动器/后端常驻/业务命令）
│   ├── 网关/                       # 单 exe 网关示例
│   ├── 脚本管理器/                 # 脚本管理示例
│   └── CMakeLists.txt
├── include/                        # 头文件
│   ├── AI/
│   │   ├── agent/                  # 配置驱动、后端无关的 agent 基础（AI::agent）
│   │   ├── client/                 # LLM 统一客户端
│   │   ├── inference/              # AI 黑盒推理框架（AI::inference，from() 链式 API）
│   │   ├── network/                # 神经网络框架（旧分支，已停止维护）
│   │   ├── neural_network/         # 神经网络（现行中心，配置驱动 + v3 新栈）
│   │   ├── tool/                   # 工具定义与执行
│   │   ├── tts/                    # 语音合成接口
│   │   └── README.md
│   ├── audio/                      # 音频系统（SDL2 后端、多轨道混音）
│   ├── communication/              # 进程间通信与外部工具集成（adb/docker/ffmpeg/git/llama/python/whisper）
│   ├── config/                     # JSON 配置管理
│   ├── CV/                         # 计算机视觉（camera/capture/concepts/algo/gpu/hash/interpolation/io/scaling）
│   ├── debug/                      # 调试工具集与测试框架（debug::test 单元测试框架）
│   ├── engine/                     # 游戏引擎基建（core 坐标/上下文宿主/画布承接/注册表/主循环 + ecs + asset/model）
│   ├── file/                       # 跨平台文件/路径操作
│   ├── id/                         # 唯一标识符生成
│   ├── message/                    # 日志/通知/进度条/Node 子系统（api/core/fmt/node）
│   ├── module_loader/              # 动态模块加载
│   ├── mylib/                      # 项目级公共类型（result.hpp 统一错误处理等）
│   ├── network/                    # TCP/UDP/HTTP 网络通信（api/ + core/）
│   ├── parser/                     # 文本解析统一模块（argparse/core/html/json/onnx/yaml/dswy）
│   ├── rhi/                        # 渲染硬件接口（asset/debug/directx12/glfw/hook/material/opengl/postprocess/scene/sdl2/utils/vulkan/webui/window）
│   ├── runtime/                    # 运行时基础设施（device/memory/registry + thread_pool/task_token/periodic_timer）
│   ├── thread/                     # 转发头文件（已迁移到 runtime）
│   ├── UI/
│   │   ├── declarative/            # 声明式重构（S0–S4.5）：ui_node IR / DSL / 编译器 / 布局引擎 / 异步 / 语义HTML / JS 绑定 / 无边框外壳
│   │   ├── Terminal/               # 终端 UI
│   │   ├── Widget/                 # 控件树体系
│   │   └── Window/                 # 窗口 UI（adapter/backend/control/core/utils）
│   ├── config.hpp
│   ├── mylib_modules.h
│   ├── stb_image.h
│   ├── stb_image_write.h
│   ├── stb_truetype.h
│   └── version.hpp
├── res/                            # 资源文件与第三方二进制（bin/dataset/models 等）
├── src/                            # 源文件实现（与 include 模块对应；另含 ai_network/ai_network_gpu/argparse/rhi_dx12/rhi_opengl/rhi_vulkan/ui_core/ui_rhi/ui_sdl2）
├── tests/                          # 单元/集成测试（debug::test 框架，按模块分目录）
│   ├── ai/                         # AI 测试（agent/demo/neural_network/tool 子目录，v3 新栈在其内）
│   ├── communication/              # 通信模块测试（git/llama 子目录）
│   ├── core/                       # 基础模块测试（config/argparse/id/file）
│   ├── cv/                         # 计算机视觉测试（capture 子目录）
│   ├── dataset_annotator/ debug/ engine/ ling_shu/ manual/ message/ misc/
│   ├── mycloud/ network/ parser/ rhi/（hook 子目录） runtime/ ui/
│   ├── CMakeLists.txt              # 统一挂载与 CTest 注册（mylib_add_simple_test / 聚合目标）
│   └── README.md
├── .gitignore
├── CHANGELOG.md
├── CMakeLists.txt
├── CMakePresets.json
├── CONTEXT.md
├── README.md
├── STANDARDS.md
├── vcpkg-configuration.json
├── vcpkg-proxy-env.bat
├── vcpkg-proxy-env.sh
└── vcpkg.json
```

> 各模块的详细文件列表与 API 说明见对应模块目录下的 `README.md`。

## 示例程序

> examples/ 仅收明确交付产物（STANDARDS §5）。总览（详细说明见各示例 README；无 README 者见目录内源码）：

| 示例 | 一句话说明 | 文档 |
|------|------------|------|
| Robot Control | 机器人控制系统主程序：仿 ROS 三 exe + rviz 式 UI + 跨进程组播 | [README](<examples/Robot Control/README.md>) |
| Robot Control Python Node | Python 侧交付物集：python_sidecar 脚本 + yolov8-pose 推理节点 | 目录内源码 |
| ai_cli | AI 统一命令行工具（前后端职责分离） | [README](examples/ai_cli/README.md) |
| model | 模型训练/推理 demo（训练引擎 v1\|v3 并排、ONNX 原生导出、推理侧实时截图流三源互斥） | 目录内源码 |
| my-cloud | 私有云存储系统（已搁置） | [README](examples/my-cloud/README.md) |
| docker-helper | Docker 容器管理平台 | [README](examples/docker-helper/README.md) |
| yolov8_demo | YOLOv8 实时推理 demo（run_yolov8：运动补偿、混合精度开关） | 目录内源码 |
| 云杼 | 模型预览示例（engine 模型层「模型类+分发器」验证） | 目录内源码 |
| 大庚剑阵 | WindowUI(SDL2) 飞剑粒子动画复刻（含手势识别） | [README](examples/大庚剑阵/README.md) |
| 手机管理 | 手机管理 phone（adb 设备列表 / 屏幕流实时显示） | [README](examples/手机管理/README.md) |
| 数据集标注 | 数据集标注软件（COCO-Pose/DSWY、打开即修改原地保存、增量补扫） | [README](examples/数据集标注/README.md) |
| 灵枢 | 单 exe 多角色本地 AI 工具（前端/后端/业务命令、五页终端 TUI 与鼠标操作、每模型参数分目录、量化变体） | [README](examples/灵枢/README.md) |
| 网关 | 单 exe 网关（网页托管 + token 鉴权 + 插件注册） | [README](examples/网关/README.md) |
| 脚本管理器 | 脚本管理示例 | 目录内源码 |

### ai-cli — AI 统一命令行工具

采用**前后端职责划分 + 模块化拆分**架构：`main.cpp` 仅保留前后端区分（`main` / `run_server` / `run_frontend` 分派 + 信号 + 初始化），其余职责拆分为 `src/` 模块文件归档。

**职责划分原则**：前端只负责「读取并向后端发送信息」（提交训练配置、轮询取回展示），前端进程不再自执行系统命令；性能监控从前端进程迁移至服务端。

**模块结构**（`examples/ai_cli/src/`）：
- `src/common/`：平台工具 + 线程安全日志环（`log_ring`）
- `src/server/`：`training_parser`（表驱动解析 + `TrainingState` 状态库）、`training_ipc`（ProcessPipe 拉起 `tools/train_models`）、`vision_ipc`（常驻管理 `tools/vision`）、`sysinfo`（系统性能采集 + 定时缓存）、`server_http`（HTTP 路由 / 模拟 AI / `run_server`）
- `src/frontend/`：前端客户端（只读 + 只发送、`run_frontend`，含 `run_vision_page` 视觉检测子界面）

**后端 API**：`GET /api/sysinfo` 返回服务端每约 1 秒定时缓存的 CPU/内存/GPU/显存，前端轮询取回；各 API 详见 [API 文档](examples/ai_cli/docs/API.md)。

**详细文档：** [ai-cli 示例程序文档](examples/ai_cli/README.md)

### 大庚剑阵 — WindowUI(SDL2) 粒子动画复刻

`examples/大庚剑阵/sword_formation.cpp`：用本库的 WindowUI + SDL2 复刻原 three.js 原型（`index.html`）的「青竹蜂云剑」飞剑粒子群动画，500 把剑、四种阵型（莲花 / 护盾 / 游龙 / 大庚）与全部物理参数一一对齐。

- **交互**：鼠标跟随 + 按住键切阵型、滚轮缩放、滑块增减剑数（50~1200）、ESC 退出；**挂载手势识别（1.14.29）**：ORB 关键点分布规则检索引擎——握拳→剑盾护体、摇滚→大庚剑阵、枪指/剑指→游龙随行、张掌→莲花现世（中位数过滤 → 粗网格聚类 → 指簇/散布/紧凑度三特征 → 规则表模糊打分 → 滞回防抖），手势激活时优先于鼠标控制
- **炫彩剑阵 + 调色盘**：RGB 灯效模式（黄金角分址 + 时间旋转）；HSV 色盘面板自定义剑阵颜色
- **性能架构**：SoA 连续存储 + 无状态 system 管线（formation/steering/projection）+ 软件 framebuffer（CPU 写 RGBA，每帧仅一次纹理上传 + 一次 blit）；均匀空间哈希网格做 O(n) 多邻居分离（鱼群分离）
- **窗口**：走库的高级封装 `declarative::create_frameless_window`
- **构建/运行**：`cmake --build build --config Release --target example_dageng_sword_formation`；构建后自动复制 MSVC 运行时 DLL

详见 [示例 README](examples/大庚剑阵/README.md)。

### my-cloud — 私有云存储系统

> **状态：已搁置**
> 搁置原因：对应功能（私有云存储客户端/服务器、REST API、WebUI 文件管理）尚未完善，Window UI 与 RHI WebUI 后端仍在演进，示例难以保证稳定运行。
> 重新评估条件：待 RHI WebUI 协议层与 Window UI 控件体系稳定、端到端文件上传/下载/预览流程验证通过后再行恢复。

**my-cloud** 是私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含桌面客户端（Window UI）和服务器（WebUI + REST API）。

**详细文档：** [my-cloud 示例程序文档](examples/my-cloud/README.md)

### docker-helper — Docker 容器管理平台

> **定位：** Docker IPC 方向的主力验证示例
>
> **背景：** 项目中所有参与开发的开发者都需要维护 Docker 环境，现有 Docker 管理程序因网络问题难以部署。因此使用本库编译示例程序，提供开箱即用的容器管理方案。

**当前阶段：** 因外部开发交付压力，开发进程延期。已完成后端 API（14 个端点）与 Web 管理界面的基础架构，侧边栏导航等前端交互问题有待后续排查修复（见 [CONTEXT.md](CONTEXT.md) 已知问题）。

**未来规划：** 守护进程继续使用 Web 界面，供内网不同计算机远程访问；前端的桌面端考虑引入当前主线之一的 Window UI 框架做验证与示例，提供本地原生操作体验。Web 与 Window UI 互补共存。

**核心功能：** 前后端分离架构（server / frontend 双模式）、HTTP 服务托管 Web 管理界面、RESTful API 驱动（14 个 API 端点）、Docker IPC 客户端封装（`docker_ipc::docker_client`）、线程安全的内存日志环（1000 条上限）、跨平台：Linux 完整实现，Windows 空 API 桩。

**详细文档：** [docker-helper 示例程序文档](examples/docker-helper/README.md)

## 测试

测试统一组织在 `tests/` 下，按模块分子目录存放（408 个测试源文件，绝大多数为 `test_*` 单元测试，另有 `bench_*` 基准测试）；每个模块子目录有独立 `CMakeLists.txt`，顶层 `tests/CMakeLists.txt` 统一挂载并注册到 CTest（注册函数 `mylib_add_simple_test` / `debug_add_test`，见 [tests/README.md](tests/README.md)）。

启用测试构建：

```bash
# 配置并启用测试
cmake -B build -S . -DMYLIB_BUILD_TESTS=ON

# 一键编译 AI 模块全部测试（test_ai 聚合目标）
cmake --build build --config Debug --target test_ai

# 按测试名称选择性编译单个测试
cmake --build build --config Debug --target test_yolov8

# 运行全部测试
ctest -C Debug --test-dir build --output-on-failure
```

**聚合构建目标**（STANDARDS §4.6，均为自定义聚合目标、非可执行测试）：

| 目标 | 范围 |
|------|------|
| `test_ai` | `tests/ai/` 下全部产物（含 agent / demo / neural_network / tool） |
| `test_rhi` | `tests/rhi/` 下全部产物 |
| `test_debug` | `tests/debug/` 下全部产物 |
| `test_ling_shu` | `tests/ling_shu/` 下全部产物 |

测试可执行程序输出：Windows `build/tests/<Release|Debug>/<主分支>[/<子分支>]/<目标名>.exe`（STANDARDS §4.5）。

主要测试目录：

| 目录 | 覆盖 | 代表目标 |
|------|------|----------|
| `tests/ai/` | 旧分支网络框架与 GPU/CNN 测试 | `test_yolov8`、`test_gpu_backward`、`test_model_save`、`test_inference_framework` |
| `tests/ai/neural_network/`（含 `v3/`、`probe/`） | 现行神经网络：算子/GPU/训练/推理/fp16/v3 新栈 | `test_trainer`、`test_yolov8_e2e`、`test_v3_*`、`bench_train_perf` |
| `tests/ai/tool/` | 工具 | `test_ai_tool` |
| `tests/ai/agent/` | 配置驱动 agent 基础（配置/能力/注册表/上下文/意图/日志） | `test_ai_agent`（6 个子目标） |
| `tests/cv/`（含 `capture/`） | CV 各子模块与截图 | `test_cv_scaling`、`test_cv_orb`、`test_cv_screenshot` |
| `tests/rhi/`（含 `hook/`） | RHI 核心、三后端、WebUI、钩子 | `test_rhi_dx12`、`test_rhi_vk_*`、`test_rhi_register_fallback`、`test_rhi_hook` |
| `tests/ui/` | 终端 UI、窗口 UI、声明式布局、Dock | `test_terminal_ui`、`test_window_ui`、`test_declarative_*`、`test_dock_system` |
| `tests/engine/` | 坐标层、上下文宿主、画布承接、ECS、模型分发 | `test_coordinate`、`test_context_host`、`test_ecs`、`test_model_dispatcher` |
| `tests/runtime/` | 线程池、内存池、设备能力、注册表 | `test_thread`、`test_device`、`test_registry`、`bench_thread_pool` |
| `tests/message/`、`tests/network/`、`tests/communication/`、`tests/parser/`、`tests/core/` | 各基础/通信模块 | `test_message`、`test_network`、`test_communication`、`test_parser`、`test_config` |
| `tests/ling_shu/` | 灵枢专项（含 fake llama server 夹具） | `test_lingshu_*` + 聚合 `test_ling_shu` |
| `tests/mycloud/`、`tests/dataset_annotator/`、`tests/debug/`、`tests/misc/` | 示例专项与基础工具 | `test_integration`、`test_dataset_annotator_*`、`test_assert` |
| `tests/manual/` | 手动探针（不注册 CTest） | `realsense_probe` |

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：config、parser、network/platform、AI/client、AI/tool、communication（含 adb/docker/llama/git）（详见上方[已迁移模块表](#已迁移模块)）

### 头文件依赖规范

- 优先使用前置声明替代 `#include`
- 大型类/管理器使用 Pimpl 模式隔离实现细节
- 禁止头文件循环依赖
- 已完成：AI/network `network.h` ↔ `api/api.h`、UI/Window `control.h` ↔ `control/model.h`、RHI `shader_loader` Pimpl 化

### CMake 变量命名

- 统一使用 `MYLIB_*` 前缀
- 当前主构建已无 `MY_*` 混用

### 旧代码归档

- 历史文档与废弃代码集中在 `old/` 目录（不参与构建）
- 废弃代码另有 Git tag 归档：`archive/old-backups-2026-07-02`

## 开发文档

> 本节只做导航，不罗列文档清单；各模块手册的分册索引见对应手册 README。

| 入口 | 说明 |
|------|------|
| [CONTEXT.md](CONTEXT.md) | 项目状态、活跃方向、里程碑进度、已知问题（进行时） |
| [CHANGELOG.md](CHANGELOG.md) | 变更流水（按日期倒序，唯一详载源） |
| [docs/开发手册/](docs/开发手册/) | 按模块组织的开发手册（engine 样式母本：[docs/开发手册/engine/](docs/开发手册/engine/)） |
| [docs/compose/](docs/compose/) | 方案 / 规格 / 报告（plans、specs、reports） |
| [old/](old/) | 历史开发日志与旧文档归档 |
| [STANDARDS.md](STANDARDS.md) | 开发规范（约束性） |

**YOLOv8 pt 外部验证工具**（`dump_pt_meta.py` / `verify_yolov8_pt.py` / `infer_yolov8n.py`，原位于仓库外 `../../python/`，依赖其 `.venv-12`）：2026-12-18 核查三个脚本已不在原位，待工具回迁后补链（**待核实**）。

## 开发规范

**权威文件：[STANDARDS.md](STANDARDS.md)。本节只作入口指引，不重复细则，历史表述与 STANDARDS 冲突时一律以 STANDARDS 为准。**

| 主题 | STANDARDS 条款 |
|---|---|
| 命名（蛇形/大驼峰/k 前缀/全大写宏、命名空间主分支::子分支） | §1 |
| 头源分离与目录收敛 | §2 |
| 注释（禁 `**`、反引号、代码围栏、emoji） | §3 |
| 测试（`debug::test`、`test_`/`bench_`、CTest、聚合回归目标） | §4 |
| examples 仅收明确交付产物 | §5 |
| 开发手册 engine 样式与同轮同步 | §6 |
| 提交前自查清单 | §7 |
| 功能复用与反哺 | §8 |
| 根文档职责分工（README/CHANGELOG/CONTEXT/STANDARDS） | §9 |

> 旧表述「全中文注释和命名」与 §1 命名规范相左，已删；标识符按 §1 取蛇形/大驼峰，注释可用中英文混写（§3.1）。

## AI — neural_network 已知限制与未来扩展

> 现行神经网络中心：[include/AI/neural_network](include/AI/neural_network/README.md)，手册 [docs/开发手册/ai/neural_network/](docs/开发手册/ai/neural_network/)。下表按现行分支口径整理；旧 `AI/network` 分支已停止维护，不在本表范围。

| 维度 | 当前状态 | 未来扩展方向 |
|------|----------|-------------|
| **模型支持** | YOLOv8（CNN）等 DAG 算子网络，**JSON 配置驱动**（`config_parser` + yolov8n/s/m/l/x 五规模预设）；算子经注册表动态注册 | Transformer 等更多结构；更多自定义算子/损失注册 |
| **数据集格式** | NDJSON（转 COCO 缓存）、COCO JSON 直读、DSWY 直读，`[type]+fallback` 回退链（`dataset_registry`） | VOC、YOLO 标签直接加载 |
| **验证策略** | val split 分流（`indices_by_split("val")`，空回退 train 索引）+ val/test 推理评估接口 | mAP、OKS、PCK 等检测/关键点指标（v3 指标层未实现） |
| **GPU 训练** | CPU / RHI（DX12、OpenGL）后端，batch>1 已验证；fp16 混合精度（库层 `autocast` 缺省关、demo 缺省开）；全算子 GPU 常驻反向；**v3 训练仅支持 CPU/DX12（OpenGL 确定性拒绝）** | 多 GPU 数据并行、分布式训练 |
| **模型格式** | CheckpointIO 三格式 JSON / YAML / ONNX（`_config.json` 为 v1 专属）；v3 训练产物 ONNX-only | PyTorch 权重转换、TensorRT 加速 |
| **可视化** | PNG 落盘（`CV::plot`：loss/lr/pr/f1/混淆矩阵/summary + 逐 epoch 校验图） | TensorBoard 接入（logger 已在 message 模块，AI 训练侧尚未接入）；交互式可视化 |

## 许可证

本项目采用 MIT + NO CLAUDE License（MITNC-1.0，全文见根目录 [LICENSE](LICENSE)），即 MIT 式条款并附加对 Anthropic, PBC 及其关联方的排除条款；许可原文来自 https://github.com/the-shop/mitnc 。
