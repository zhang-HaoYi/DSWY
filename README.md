# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.35（权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`，与 `include/version.hpp` 已统一）
**更新日期**: 2026-12-20（最新 Unreleased 条目；版本未升号）
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

最新变更见 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）；当前活跃方向、里程碑与挂账见 [CONTEXT.md](CONTEXT.md)。v3 训练器专项三（性能线 + 模型侧输出/验证线 T1–T7）已完成：默认 n=8、val_interval/val_loss、检测指标表 P/R/mAP50/mAP50-95；详见 CHANGELOG 2026-12-20 条目。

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
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过vcpkg）
- **Python 虚拟环境（YOLOv8 pt 验证工具链）**: `../../python/.venv-12`（Python 3.12.7，uv 创建，阿里云镜像源安装 torch 2.12.0+cu132 + ultralytics 8.4.127），供 `../../python/` 下的 pt 解析/验证/推理工具使用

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
| `MYLIB_ENABLE_ASAN` | `OFF` | Debug 模式下启用 AddressSanitizer（内存越界检测） |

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
| `mylib_runtime` | 运行时基础设施（线程池 + 内存池 + 设备 + 注册表） | STATIC |
| `mylib_runtime_memory` | 内存池子模块 | STATIC |
| `mylib_runtime_device` | 设备能力检测子模块（CPU/GPU/性能监视） | STATIC |
| `mylib_runtime_registry` | 通用注册表子模块（键值 + 类型注册） | STATIC |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | IPC/Python/aria2/FFmpeg/Whisper/Docker | STATIC |
| `mylib_communication_adb` | ADB 设备管理 / 屏幕流 / 单指触控 / UI 树（communication/adb 子模块） | STATIC |
| `mylib_ai_client` | LLM 客户端 | STATIC |
| `mylib_ai_neural_network` | 神经网络（布局抽象 + 配置驱动 + 注册根治） | STATIC |
| `mylib_ai_network` | 神经网络框架 | STATIC |
| `mylib_ai_network_gpu` | AI GPU 后端 | STATIC |
| `mylib_CV` | 计算机视觉 | STATIC |
| `mylib_cv_screenshot` | CV 系统截图（GDI / GDI+ / BitBlt，六 scheme 统一 API，全屏/窗口抓取） | STATIC |
| `mylib_rhi` | 渲染硬件接口 | STATIC |
| `mylib_rhi_hook` | RHI present 帧抓取钩子（DX12/GL 探针，不依赖 CV） | STATIC |
| `mylib_cv_screenshot_hook` | CV+RHI 联合聚合截图库（同一 API 六 scheme 切换） | STATIC |
| `mylib_rhi_dx12` | DX12 后端 | STATIC |
| `mylib_rhi_opengl` | OpenGL 后端 | STATIC |
| `mylib_engine` | 游戏引擎基建（r4 注册表接线 engine_registry + 主循环 engine_loop + r3 ui 画布承接 + r2 上下文宿主层；r1 坐标层仍 header-only；r3 源需 SDL2 门禁；r4 起 DEPENDS +runtime） | STATIC |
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

## 模块列表

### 基础模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [message](include/message/README.md) | 日志系统：异步归档、控制台操作、ANSI 颜色、进度条、桌面通知、TensorBoard Logger、{} 格式化输入、scanf 风格类型限定输入、Node 子系统（**仿 ROS 订阅式收发**：同进程共享路由 + 跨进程 Master 订阅注册/发布扇出、RPC 服务、组播发现带订阅表、命名空间隔离、定向组播 `publish_to`，自实现网络库替代 httplib；含 **Python 侧载接入**） | STATIC | [docs](docs/开发手册/message/) |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理，线程安全 | HEADER_ONLY | — |

### 核心模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [config](include/config/README.md) | JSON 配置管理：单例模式、嵌套键查询、线程安全读写锁 | STATIC | — |
| [parser](include/parser/README.md) | 文本解析统一模块：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、命令行参数、JSON、YAML（通用，自研）、标准 ONNX（protobuf）、通用文本流 | STATIC | [docs](docs/开发手册/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [runtime](include/runtime/) | 运行时基础设施：线程池（动态扩展、任务令牌）+ 内存池（预算控制、BufferPool、Arena、TypedPool）+ **设备能力检测**（CPU 指令集/GPU 可插拔探测/性能监视）+ **通用注册表**（线程安全键值存储 + 类型/工厂注册） | STATIC | [docs](docs/开发手册/runtime/) |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖拓扑排序、循环检测、生命周期管理 | STATIC | — |
| [version](include/version.hpp) | 版本号定义 | HEADER_ONLY | — |
| [mylib_modules](include/mylib_modules.h) | 模块列表枚举 | HEADER_ONLY | — |

> **注意**：`thread` 模块已迁移到 `runtime` 模块。原 `#include "thread/pool.hpp"` 通过转发头文件保持向后兼容。

### 通信模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [network](include/network/README.md) | 跨平台 TCP/UDP/HTTP 网络通信，RAII、异步回调、路由匹配、组播发现、HTTP API（客户端/服务器/解析器） | STATIC | [docs](docs/开发手册/network/) |
| [communication](include/communication/README.md) | 进程间通信（IPC）：Python 集成（venv/uv）、aria2 下载（RPC）、FFmpeg 视频音频处理、Whisper 语音识别 | STATIC | — |

### 工具模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [argparse](docs/开发手册/parser/argparse/) | 轻量级命令行参数解析器，类 Python argparse API | HEADER_ONLY | — |
| [communication/adb](include/communication/adb/README.md) | ADB Android 设备管理、screenrecord 屏幕流、单指触控、uiautomator UI 树（零 OpenCV） | STATIC | — |

### AI 模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [AI/client](include/AI/client/README.md) | 统一 LLM 客户端：OpenAI / Anthropic / Ollama / MiMo / LM Studio，流式输出、工具调用、深度思考、SSE 解析器（4 格式自动识别）、LRU+TTL+磁盘持久化缓存、多后端并发池 | STATIC | [docs](docs/开发手册/ai/client/) |
| [AI/neural_network](include/AI/neural_network/README.md) | 神经网络框架（模块化，配置驱动）：**布局抽象**（`LayoutKind` image/sequence，注册时声明布局，DAG 构建时校验兼容性）；13 种注册算子（Conv2d/BN/Dense/ReLU/Sigmoid/SiLU/MaxPool/AvgPool/Upsample/Concat/C2f/SPPF/DetectHead）+ **融合算子 `conv_bn_silu`**（推理态 conv→bn→silu 单 pass 融合，GPU 已生效）；**DAG 自动推导**（`fuse_conv_bn_silu` pass）+ **路由一致性**（`DAGBuildResult.connections` 保存融合后生效连接）；**注册根治**（`ensure_built_in_registered()` 幂等入口，消除 45+ 处 force_register 冗余）；**CMake 拆分**（`mylib_ai_neural_network` 独立目标）；YoloV8 联合损失（CIoU+BCE+DFL）、DAG 构建器、DAGTrainer（按 connections 拓扑执行前向/反向，检测损失走整批 [B,C,H,W] 一次前向 + 逐样本损失/梯度切片 + 整批一次反向；val/test 评估走 Dataset 基类统一 `indices_by_split` 接口）、TaskAlignedAssigner 目标分配、Optimizer（SGD/Adam/AdamW）、LRScheduler、DataLoader + DetectDataset、InferenceEngine DAG 模式+DFL decode+NMS、**AsyncInferenceEngine 异步流水线**（单 worker 串行 predict + 有界输入队列深度 2 DropOldest + 结果单槽最新覆盖 + AsyncResult frame_id，demo 最新框表模式消费；2026-10-20：**submit_frame 裸帧提交** worker 内 letterbox + **motion_compensator 运动补偿**取结果侧速度×延迟外推框，默认开）、CheckpointIO（JSON/YAML/ONNX）、YOLOv8n/s/m/l/x 预设配置、VersionRouter + V1/V2 Handler；**GPU 权重驻留**（Parameter 版本号置脏、conv2d/dense 权重 GPU 驻留零重传、BN 训练态统计驻留 GPU、SPPF 整链 GPU 驻留前向）；**全算子 GPU 常驻反向**（2026-10-18：R1–R8 补齐 Activation/Dense/ChannelSlice/Concat/ElementwiseAdd/LayoutAdaptor/DetectHead/Attention 的 backward_gpu_tensor 或 backward_gpu_multi_tensor；trainer bwd_gpu_multi 多输出接线 + X1 权威写回；fp16 packed 变体全链 + fp16/32 混合态审计）；**GPU 大图切分保护**（RHI `device_info` 设备限制 + `max_tile_elements()` 16M 兜底）；**显存监控 + GL 错误链路**（`query_vram()`、大缓冲分配落盘、dispatch 错误经 `take_last_error()` 传播） | STATIC | [docs](docs/开发手册/ai/neural_network/) |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV](include/CV/) | 计算机视觉模块：图像缩放（Lanczos/CAS锐化）、帧插值（光流法）、图像哈希（aHash/dHash/pHash/颜色直方图）、ORB 特征检测与匹配（OrbDetector 复用实例、均匀网格筛选、可选 CLAHE/LSD、BF/Good/FLANN 匹配）、Felzenszwalb 图像分割、绘图子模块（`CV::plot`：折线图/混淆矩阵/标签分布 + 多图拼版，轴范围/刻度/图例自动推导）、stb_image IO（load_image / save_image：png/jpg/bmp 落盘、自动建父目录）、相机采集（RgbCamera / StereoCamera 双目：拼接布局自动判定 + 深度图 GPU compute 四段管线（匹配→左右一致性→EMA 时域平滑，7 张常驻纹理复用）回退 SGBM；打开提速/验收/兜底两处共享同源实现 `camera/camera_backend_utils.h`（`CV::camera_backend`，header-only）——MSMF 提速 env + 启动后端候选 DSHOW→CAP_ANY + 6帧丢2实测帧率 0.8×验收 + 兜底重开，RgbCamera 仍不 set 分辨率/帧率）、系统截图（GDI / GDI+ / BitBlt 方案，scheme 统一 API 支持全屏/指定窗口抓取，联合构建可切六 scheme）、GPU 加速后端（RHI OpenGL/DX12 双后端 5 算子全支持、大图 tile 切分保护、纹理/staging LRU 缓存、插帧批处理、金字塔光流（低分辨率反向流 + FP16 rg16f 链路）、插帧质量补偿（软空洞标记/空洞填充/边缘感知混合）、CAS 锐化 GPU 入口；着色器按文件拆分于 gpu/shaders/） | STATIC | [开发手册](docs/开发手册/cv/) |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12、**后端显式注册**（唯一入口 `force_register_all()` + `backend_registry::instance()` 首用防御兜底 + `MYLIB_RHI_HAS_*` 全局存在性宏，见 [CHANGELOG.md](CHANGELOG.md) 对应条目）、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、**调试层**（单一开关 `RHI_DEBUG_ENABLE`，关闭态零成本，见 [CHANGELOG.md](CHANGELOG.md) 对应条目）、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | — |

### 游戏引擎模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [engine](include/engine/) | 游戏引擎基建（大前期，r1+r2+r3+r4 已落地）：世界坐标层 `engine::core`（`core/coordinate.h`——全引擎权威约定：右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序；手写 `clip_space{opengl,directx12}` perspective/ortho（GL 深度 -1→1 / DX12 0→1，无全局 GLM 宏）、`look_at`、`euler_yxz_to_matrix`、`unproject`/`unproject_screen`/`screen_to_ray`）；**r2 上下文宿主层 `engine::core::contextHost`**（`core/context_host.h` + `src/engine/context_host.cpp`，静态库 `mylib_engine`——物理上下文池 GL share group / DX12 单 device LUID 归并、逻辑上下文引用计数与乱序析构防御、GL 线程独占违规计数、coexist 共存告警；经 `rhi/context.h` `context_provider` 槽透明接入外部零改动，回滚开关 `MYLIB_RHI_CONTEXT_HOST=0`）；**r3 ui 画布承接 `engine::core::uiCanvasBridge`**（`core/ui_canvas_bridge.h` PIMPL 轻头 + `src/engine/ui_canvas_bridge.cpp`，SDL2 门禁条件编译——引擎绘制经 ui 自绘画布 canvas（模式 A `set_paint`）承接直出，交付=变色渐变三角形 91 帧×60ms 驻留；承接关键：模式 A 不塞 ui 批 ⇒ `end_frame` 早退不覆盖）；**r4 runtime 接线**（`core/engine_registry.h` + `src/engine/engine_registry.cpp`——`register_engine_types()` 幂等权威入口，条目 `engine.context_host`（`contextHostSubsystem` 12/12 方法全量委托）+ `engine.ui_canvas_bridge`（`MYLIB_ENGINE_HAS_UI_BRIDGE` 门禁）+ `register_engine_ecs_types()` ECS 预留占位，`engine.` 前缀防撞、already_exists 归一幂等；`core/engine_loop.h` + `src/engine/engine_loop.cpp`——`engineLoop` 主循环：start/stop 幂等（外部串行口径 + 宿主认领归属）、每帧回调线程池并行、`load_async`/`load_asset_async` 引擎内存令牌记账、不关全局线程池不擅调 `Runtime::init`；DEPENDS +runtime）；r1–r4 全部完成；测试 `tests/engine/test_coordinate.cpp` 12 + `test_context_spike.cpp` 5 + `test_context_host.cpp` 9 + `test_ui_canvas_bridge.cpp` 3 + `test_engine_runtime.cpp` 9 用例（ctest 5/5，exe 输出 `build/tests/{Release,Debug}/engine/`，截图产物 `build/tests/engine/ui_canvas_bridge_shots/` 不入库） | STATIC（`mylib_engine`；coordinate.h 仍 header-only） | [docs](docs/开发手册/engine/) |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView 控件、Markdown 渲染器、Dock 停靠系统（旧坐标快照 HTML 已移除）、**声明式+无阻塞重构**：主题令牌（theme_tokens，S0）＋声明式地基（`ui_node` IR＋代码内联 DSL＋数据绑定骨架＋声明式编译器，S1）＋声明式布局引擎（约束＋两趟求解 box_solver，S2）＋无阻塞异步（后台调度+回投+主循环去忙等，S3）＋HTML 语义声明＋JS 声明式绑定（与 DSL 同 IR，S4）＋无边框外壳（frameless_window 声明式工厂，S4.5）＋验收修补 T1–T3（声明式 view 视图、sdl2 资源析构安全、`window_ui_demo` 交互式验收程序） | STATIC | [docs](docs/开发手册/ui/Window/) |
| [UI/Terminal](include/UI/Terminal/README.md) | 终端 UI：Canvas 双缓冲差异渲染（逐格 diff + 单次写入 + 无变化零 I/O）+ 屏幕归属协调（多画布叠加处理）、UTF-8/CJK 支持、交互控件（TextInput/Spinner/ListView/TreeView/InteractiveMenu）、OpenCode 主题 | HEADER_ONLY | — |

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
| OpenCL | GPU 计算 | CV/gpu |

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
| OpenCV | 图像处理 | CV |
| whisper.cpp | 语音识别 | communication/whisper |

## 项目结构

> 以下目录树基于当前仓库实际结构生成，已排除隐藏文件、只读文件及构建输出目录（`build/`、`build-linux/`）。第三方运行时与资源目录仅展示顶层，具体内容见源码。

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
├── docs/                           # 项目文档与开发手册
│   ├── 开发手册/                   # 按模块组织（engine 样式）
│   │   ├── ai/                     # agent / client / network / neural_network / tool
│   │   ├── build/ communication/ cv/ debug/ engine/ examples/ file/
│   │   ├── message/ network/ parser/ rhi/ runtime/ thread/
│   │   └── ui/                     # Terminal / Window
│   ├── ai_module_dev_log.md
│   ├── communication_whisper_design.md
│   ├── debug_dev_log.md
│   ├── docker_ipc_design.md
│   ├── message_node_design.md
│   ├── network_module_dev_log.md
│   ├── rhi_dev_log.md
│   ├── vcpkg-linux-setup.md
│   ├── window_ui_dev_log.md
│   └── 项目开发统合文档.md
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
│   ├── 智能体陪伴/                 # AI/agent 智能体陪伴 demo
│   ├── 灵枢/                       # 单 exe 多角色本地 AI 工具（前端启动器/后端常驻/业务命令）
│   ├── 网关/                       # 单 exe 网关示例
│   ├── 脚本管理器/                 # 脚本管理示例
│   ├── CMakeLists.txt
│   └── demo_terminal_ui.cpp
├── include/                        # 头文件（混合库：header-only + 编译单元声明）
│   ├── AI/
│   │   ├── client/                 # LLM 统一客户端
│   │   ├── network/                # 神经网络框架（旧分支，已停止维护）
│   │   ├── neural_network/         # 神经网络（新分支，配置驱动）
│   │   ├── inference/              # AI 黑盒推理框架（AI::inference，from()链式API）
│   │   ├── tts/                    # 语音合成接口
│   │   └── README.md
│   ├── audio/                      # 音频系统（SDL2 后端、多轨道混音）
│   ├── communication/              # 进程间通信与外部工具集成（aria2/docker/ffmpeg/python/whisper/adb）
│   ├── config/                     # JSON 配置管理
│   ├── CV/                         # 计算机视觉模块（algo/capture/camera/concepts/gpu/hash/interpolation/io/scaling）
│   ├── debug/                      # 调试工具集与测试框架（debug::test 单元测试框架）
│   ├── engine/                     # 游戏引擎基建（core/coordinate 世界坐标层 header-only + core/context_host 上下文宿主层 + core/ui_canvas_bridge ui 画布承接桥 PIMPL + core/engine_registry 注册表接线 + core/engine_loop 主循环脚手架）
│   ├── file/                       # 跨平台文件/路径操作
│   ├── id/                         # 唯一标识符生成
│   ├── message/                    # 日志/通知/进度条/Node 子系统（api/core/fmt/node）
│   ├── module_loader/              # 动态模块加载
│   ├── mylib/                      # 项目级公共类型（result.hpp 统一错误处理）
│   ├── network/                    # TCP/UDP/HTTP 网络通信（api/ + core/）
│   ├── parser/                     # 文本解析统一模块（argparse/core/html/json/onnx/yaml）
│   ├── rhi/                        # 渲染硬件接口（asset/debug/directx12/glfw/material/opengl/postprocess/scene/sdl2/webui/window）
│   ├── thread/                     # 高性能线程池（已迁移到 runtime，转发头文件）
│   ├── runtime/                    # 运行时基础设施（device/memory/registry + thread_pool/task_token）
│   ├── UI/
│   │   ├── declarative/            # 声明式重构（S0–S4.5）：ui_node IR / DSL / 编译器 / 布局引擎 / 异步 / 语义HTML / JS 绑定 / 无边框外壳
│   │   ├── Terminal/               # 终端 UI
│   │   └── Window/                 # 窗口 UI（adapter/backend/control/core/utils）
│   ├── config.hpp
│   ├── mylib_modules.h
│   ├── stb_image.h
│   ├── stb_truetype.h
│   └── version.hpp
├── res/                            # 资源文件与第三方二进制（bin/dataset/models 等）
├── src/                            # 源文件实现（与 include 模块对应，另含 ai_network/ai_network_gpu/ui_core/ui_rhi/ui_sdl2/rhi_dx12/rhi_opengl）
├── tests/                          # 单元/集成测试（debug::test 框架，按模块分目录）
│   ├── ai/                         # AI 网络/GPU/卷积/YOLOv8/训练/DAG 测试
│   ├── engine/                     # 游戏引擎测试（coordinate 世界坐标层 + context_host/spike 上下文宿主层 + ui_canvas_bridge 画布承接 + engine_runtime 注册表与主循环 r4，exe 输出 build/tests/<配置>/engine）
│   ├── message/                    # 消息系统测试
│   ├── runtime/                    # 运行时/线程池/内存池测试
│   ├── network/                    # 网络库测试
│   ├── communication/              # 通信模块测试
│   ├── parser/                     # 解析器测试
│   ├── ui/                         # UI 模块测试
│   ├── rhi/                        # RHI 渲染后端/WebUI 测试
│   ├── cv/                         # 计算机视觉测试
│   ├── mycloud/                    # my-cloud 私有云系统测试
│   ├── core/                       # 基础模块测试（config/argparse/id/file）
│   ├── misc/                       # 独立测试
│   └── release/                    # 历史输出目录（新目标输出 build/tests/<Release|Debug>/<主分支>/，STANDARDS §4.5）
├── .gitignore
├── CHANGELOG.md
├── CMakeLists.txt
├── CMakePresets.json
├── CONTEXT.md
├── README.md
├── publish.bat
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
| 智能体陪伴 | AI/agent 智能体预设陪伴 demo | 目录内源码 |
| 灵枢 | 单 exe 多角色本地 AI 工具（前端/后端/业务命令、模型管理） | [README](examples/灵枢/README.md) |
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

**当前阶段：** 因外部开发交付压力，开发进程延期。已完成后端 API（14 个端点）与 Web 管理界面的基础架构，侧边栏导航等前端交互问题有待后续排查修复。

**未来规划：** 守护进程继续使用 Web 界面，供内网不同计算机远程访问；前端的桌面端考虑引入当前主线之一的 Window UI 框架做验证与示例，提供本地原生操作体验。Web 与 Window UI 互补共存。

**核心功能：** 前后端分离架构（server / frontend 双模式）、HTTP 服务托管 Web 管理界面、RESTful API 驱动（14 个 API 端点）、Docker IPC 客户端封装（`docker_ipc::docker_client`）、线程安全的内存日志环（1000 条上限）、跨平台：Linux 完整实现，Windows 空 API 桩。

**详细文档：** [docker-helper 示例程序文档](examples/docker-helper/README.md)

### 测试程序（按模块分目录组织在 `tests/` 下）

原 `examples/` 中的 51 个测试程序已统一迁移到 `tests/` 目录，并按功能模块分子目录存放（`tests/ai`、`tests/message`、`tests/runtime`、`tests/ui`、`tests/rhi` 等），`examples/` 仅保留真正的示例程序。每个模块子目录均有独立 `CMakeLists.txt`，顶层 `tests/CMakeLists.txt` 统一挂载并注册到 CTest。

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

测试可执行程序输出：Windows `build/tests/<Release|Debug>/<主分支>[/<子分支>]/<目标名>.exe`（STANDARDS §4.5；历史 `tests/release/<模块>/` 平铺输出仅存量容忍，新目标按新路径）。

主要测试程序：

| 文件 | 用途 |
|------|------|
| `tests/ai/test_yolov8.cpp` | YOLOv8 GPU 训练完整测试 |
| `tests/ai/test_yolov8_variant.cpp` | YOLOv8 yaml scales 变体加载与构建 |
| `tests/ai/test_model_save.cpp` | 模型保存格式（.pt/.json）测试 |
| `tests/ai/test_inference_framework.cpp` | AI 黑盒推理框架测试（6 项） |
| `tests/ai/test_gpu_backward.cpp` | GPU 反向传播正确性测试 |
| `tests/ai/test_gl_layer_consistency.cpp` | GL vs CPU 逐层一致性对拍 |
| `tests/ai/neural_network/test_yolov8_batch_train.cpp` | YOLOv8 整批 [B,C,H,W] 训练路径测试（Phase4） |
| `tests/cv/`（scaling/hash/interpolation/algo/orb/io） | CV 各子模块测试 |
| `tests/rhi/`（test_rhi_dx12 / test_rhi_vk_* / test_rhi_register_fallback / test_gl_bind_state 等 26 个） | RHI 核心与后端测试；`test_rhi` 自 2026-12-01 起为**聚合构建目标**（STANDARDS §4.6，一键构建本目录全部测试，非可执行测试） |
| `tests/ui/test_terminal_ui.cpp` | 终端 UI 单元测试（40 项） |
| `tests/ui/test_window_ui.cpp` | 窗口 UI 单元测试（91 项） |
| `tests/runtime/`（test_thread / test_device / test_registry） | 线程池 / 设备能力检测 / 注册表测试 |
| `tests/core/`（test_config / test_file / test_id） | 基础模块测试 |
| `tests/message/`（test_message / test_message_comprehensive / test_message_fmt / test_message_node） | 消息系统测试 |
| `tests/network/`（test_network / test_network_api / test_httplib_direct） | 网络通信测试 |
| `tests/communication/`（test_communication / test_python / test_aria2 / test_ffmpeg / test_ffmpeg_error / test_adb / test_whisper） | 通信模块测试 |
| `examples/demo_terminal_ui.cpp` | 终端 UI 可视化演示（示例程序） |

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：config、network/platform、AI/network、AI/client、communication（详见上方[已迁移模块表](#已迁移模块)）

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

**YOLOv8 pt 外部验证工具**（原位于仓库外 `../../python/`，依赖其 `.venv-12`；2026-12-18 核查三个脚本已不在该目录，此处仅存说明不给链接，待工具回迁后补链）：

| 工具 | 说明 |
|------|------|
| `dump_pt_meta.py` | 解析 YOLOV8PT 自定义格式 pt 文件的魔数/元数据/参数数量/文件大小 |
| `verify_yolov8_pt.py` | 按 C++ 自身结构重建参数流，逐层切分验证自洽性 + 与 ultralytics 结构差异报告 |
| `infer_yolov8n.py` | 用官方 YOLOv8n(COCO) 权重对测试图推理并保存可视化 |

### AI — Client 模块 (`docs/开发手册/ai/client/`)

LLM 客户端框架（OpenAI / Anthropic / Ollama / MiMo / LM Studio）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/ai/client/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/开发手册/ai/client/01_architecture_and_design.md) | 四层架构、设计模式、SSE 解析器、依赖图 |
| [02 — 生命周期与状态](docs/开发手册/ai/client/02_lifecycle_and_state.md) | 客户端创建、连接管理、重连策略 |
| [03 — 核心类型](docs/开发手册/ai/client/03_api_core_types.md) | `llm_config`、`llm_response`、`llm_error`、`capabilities` |
| [04 — Client 与 Factory](docs/开发手册/ai/client/04_api_client_factory.md) | 注册式工厂、后端创建、池化 |
| [05 — 后端实现](docs/开发手册/ai/client/05_api_backends.md) | OpenAI / Anthropic / Ollama / MiMo / LM Studio |
| [06 — 基础设施](docs/开发手册/ai/client/06_api_infrastructure.md) | `llm_http_client`、`llm_sse_parser`、`llm_cache`、`client_pool` |
| [07 — 高级指南](docs/开发手册/ai/client/07_advanced_guides.md) | 扩展新后端、缓存策略、多后端并发 |
| [08 — 反模式](docs/开发手册/ai/client/08_anti_patterns.md) | 常见错误用法与最佳实践 |
| [09 — 缓存优化与 Token 预估](docs/开发手册/ai/client/09_cache_optimization_and_token_estimation.md) | 缓存优化 + 上下文 Token 预估方案 |

### AI — Network 模块 (`docs/开发手册/ai/network/`)

神经网络计算模块（训练、推理、GPU 加速、兼容层、强化学习）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/ai/network/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/开发手册/ai/network/01_architecture_and_design.md) | 五层架构、CPU/GPU 双后端、`result<T>`、数据流向 |
| [02 — 生命周期与状态管理](docs/开发手册/ai/network/02_lifecycle_and_state.md) | 生命周期与状态管理 |
| [03 — 核心抽象层 API](docs/开发手册/ai/network/03_api_core_abstractions.md) | 核心类型与抽象层 API |
| [04 — 网络层系统 API](docs/开发手册/ai/network/04_api_layer_system.md) | 网络层系统 API |
| [05 — 模型/训练/推理 API](docs/开发手册/ai/network/05_api_model_train_infer.md) | 模型、训练、推理 API |
| [06 — GPU 加速 / 兼容层 / 强化学习](docs/开发手册/ai/network/06_api_gpu_compatible_rl.md) | GPU 加速、兼容层、强化学习 |
| [07 — 高级指南](docs/开发手册/ai/network/07_advanced_guides.md) | 高级指南 |
| [08 — 反模式](docs/开发手册/ai/network/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### Message 模块 (`docs/开发手册/message/`)

消息系统（日志、通知、进度条、TensorBoard、Node 节点通信）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/message/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/message/01_architecture_and_design.md) | 消息系统架构设计 |
| [02 — 生命周期与状态](docs/开发手册/message/02_lifecycle_and_state.md) | 生命周期管理 |
| [03 — 核心抽象](docs/开发手册/message/03_api_core_abstractions.md) | 核心 API 抽象 |
| [04 — 进度条与 TensorBoard](docs/开发手册/message/04_api_progress_and_tensorboard.md) | 进度条与 TensorBoard Logger |
| [05 — 节点子系统](docs/开发手册/message/05_api_node_subsystem.md) | 节点子系统（含 §7.1 仿 ROS 订阅式收发、命名空间、定向组播） |
| [06 — 集成与最佳实践](docs/开发手册/message/06_integration_and_best_practices.md) | 集成指南与最佳实践 |
| [07 — Python 侧载接入](docs/开发手册/message/07_sidecar_python.md) | Python 经组播/订阅网络收发消息（3 条路径 + 可运行脚本） |

### Runtime 模块 (`docs/开发手册/runtime/`)

运行时基础设施（线程池 + 内存池 + 设备能力检测 + 通用注册表）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/runtime/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/runtime/01_architecture_and_design.md) | 三层架构、模块划分、数据流向 |
| [02 — 内存池 API](docs/开发手册/runtime/02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool |
| [03 — 线程池 API](docs/开发手册/runtime/03_api_thread_pool.md) | thread_pool 单例完整接口 |
| [04 — 集成指南](docs/开发手册/runtime/04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 |
| [05 — 设备能力检测 API](docs/开发手册/runtime/05_api_device.md) | cpu_info / gpu_info / device_info / CpuProbe / GpuProbe / PerformanceMonitor |
| [06 — 通用注册表 API](docs/开发手册/runtime/06_api_registry.md) | RegistryValue / KeyValueRegistry / TypeRegistry / registry() / thread_registry() |

> **注意**：原 `docs/thread/` 文档仍可参考，但推荐使用 `docs/开发手册/runtime/`。

### Debug 模块 (`docs/开发手册/debug/`)

调试工具集（断言、栈回溯、符号解析、崩溃安全、测试框架）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/debug/README.md) | 文档索引、Quick Start、目录结构 |
| [assert](docs/开发手册/debug/assert.md) | 断言宏族 |
| [debug](docs/开发手册/debug/debug.md) | 调试工具总览 |
| [stacktrace](docs/开发手册/debug/stacktrace.md) | 栈回溯 |
| [symbol](docs/开发手册/debug/symbol.md) | 符号解析 |
| [test](docs/开发手册/debug/test.md) | debug::test 测试框架（含 `test/` 分册） |

### UI — Window 模块 (`docs/开发手册/ui/Window/`)

窗口 UI 框架（SDL2 / RHI 后端、控件体系、主题系统）开发者手册，按头文件分册 + 子目录分册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/ui/Window/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [control](docs/开发手册/ui/Window/control.md) | 控件体系 |
| [scene](docs/开发手册/ui/Window/scene.md) | 场景 |
| [theme](docs/开发手册/ui/Window/theme.md) | 主题 |
| [window_context](docs/开发手册/ui/Window/window_context.md) | 窗口上下文 |
| [window_id](docs/开发手册/ui/Window/window_id.md) | 窗口标识 |
| [window_manager](docs/开发手册/ui/Window/window_manager.md) | 多窗口管理 |
| [window_theme](docs/开发手册/ui/Window/window_theme.md) | 窗口主题 |
| [window_titlebar](docs/开发手册/ui/Window/window_titlebar.md) | 标题栏 |
| [adapter/](docs/开发手册/ui/Window/adapter/) | 窗口适配器（ui/opengl/dx12/sdl2） |
| [core/](docs/开发手册/ui/Window/core/) | 核心抽象（ui_renderer、ui_context、ui_event、text_metrics、mock_renderer 等 12 页） |
| control/、backend/、render/、interaction/、declarative/、utils/ | 其余分册按头文件组织于同目录子目录 |

### 专题报告与设计文档

| 文档 | 说明 |
|------|------|
| [Window UI 开发记录](docs/window_ui_dev_log.md) | 整合 7 个离散文件：审查报告（2026-06-16，P0-P3 共 20+ 项）、Phase B 崩溃分析、多窗口设计、标题栏依赖、Sidebar/Dock 设计、布局引擎、HTML UI Loader |
| [RHI 开发记录](docs/rhi_dev_log.md) | 整合4个离散文件：架构优化（6阶段完成）、渲染层审查、后端整合方案、抽象去后端词汇（9-Step完成） |
| [AI 模块开发记录](docs/ai_module_dev_log.md) | 整合10个离散文件：CLI阻断问题、CLI重构、客户端重构v2、网络重构、API简化、GGUF集成、训练优化、收敛修复 |
| [消息节点设计](docs/message_node_design.md) | 消息节点子系统设计 |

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

## 已知限制与未来扩展

> **Network 统一训练 API 当前限制与规划**

| 维度 | 当前状态 | 未来扩展方向 |
|------|----------|-------------|
| **模型支持** | MLP（ann_network）+ YOLOv8（CNN），从 YAML 加载配置 | Transformer 等更多模型；自定义网络结构注册 |
| **数据集格式** | NDJSON（自动转换为 COCO） | COCO、VOC、YOLO 等格式直接加载 |
| **验证策略** | val split 分流 + 随机抽全量 fallback | mAP 计算、混淆矩阵等评估指标 |
| **GPU 训练** | CPU/DX12/GL 三后端，batch>1 已验证；**fp16 混合精度路线 A+B 已落地**（autocast=1：显存/IO ≈−50%，原生 half 乘步耗时再 −7.6%，demo 默认开）；**全算子 GPU 常驻反向已补齐**（2026-10-18：单输入 backward_gpu_tensor + 多输入 backward_gpu_multi_tensor + trainer bwd_gpu_multi 接线，含 detect_head 三阶段反向与 attention 全链；fp16/32 混合态守卫审计通过）；run_yolov8 混合精度开关（终端 UI，缺省开启） | 多 GPU 数据并行、分布式训练 |
| **模型格式** | ONNX 导出（1.14.18）+ JSON 序列化 | PyTorch 权重转换、TensorRT 加速 |
| **可视化** | BMP 损失曲线 + 标定图 | PNG（OpenCV）、TensorBoard 日志、交互式可视化 |

## 许可证

本项目采用 MIT 许可证（`LICENSE` 文件当前未入库，待补）。
