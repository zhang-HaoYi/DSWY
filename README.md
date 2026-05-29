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
| [argparse](include/argparse/README.md) | 轻量级命令行参数解析器，类 Python argparse API |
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
