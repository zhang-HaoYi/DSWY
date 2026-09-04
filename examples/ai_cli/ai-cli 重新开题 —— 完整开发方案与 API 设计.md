# ai-cli 重新开题 —— 完整开发方案与 API 设计（修正版）

## 1. 项目目标

构建 `ai-cli`：一个统一的 AI 命令行工具，采用**单二进制、前后端分离**架构。  
- **前端模式**（默认）：负责检测并管理后端进程。  
- **后端模式**（`--server`）：启动 HTTP 服务，托管 Web 管理界面，并通过 RESTful API 暴露本库 **AI 模块**（`mylib_AI`）的全部能力。  

**当前阶段（Phase 1）**：聚焦后端 + Web 交互接口，所有 AI 功能返回模拟数据，但接口设计严格遵循后续真实接入时的契约。  
**AI 模块职责划分**：  
- `mylib_AI/network`：本地 AI 模型（神经网络、YOLO 检测、GPU 加速、强化学习等）。  
- `mylib_AI/client`：云端 AI 服务（LLM 多后端、TTS 语音合成等）。  
- 整体定位：**泛硬件、跨平台、通用 GPU 加速**。

---

## 2. 整体架构与设计决策

### 2.1 进程模型
- 可执行文件：`ai_cli`（由 `examples/ai_cli/main.cpp` 构建）。  
- 启动方式：
  ```bash
  ./ai_cli                # 前端模式（默认端口8080）
  ./ai_cli --server       # 后端守护进程模式
  ./ai_cli --server --port 9090  # 指定端口
  ```
- 前端职责：
  - 使用 `network::http_client` 探测 `http://127.0.0.1:port/api/status` 检查后端存活。
  - 若未存活，则通过 `communication` 模块的后台进程启动功能拉起后端（脱离终端）。
  - 等待服务就绪后，输出访问地址并退出（后续可扩展交互）。
- 后端职责：
  - 初始化日志系统（`message`）并注册全局日志回调，日志存入环形缓冲区。
  - 启动 `network::http_server`，注册静态资源路由和 API 路由。
  - 托管 Web 界面（`res/main.html` 及附属文件）。
  - 提供 API 端点，所有 AI 相关功能当前返回模拟数据，但数据结构与真实库模块对齐。

### 2.2 技术选型（全部来自本库）
| 功能 | 使用的库模块 |
|------|--------------|
| 日志系统 | `mylib_message`（异步、控制台、回调） |
| HTTP 服务器/客户端 | `mylib_network`（`http_server`、`http_client`） |
| 进程管理 | `mylib_communication`（进程拉起、脱离） |
| 命令行解析 | `mylib_argparse`（header-only） |
| 文件/路径操作 | `mylib_file`（资源复制、可执行文件路径） |
| 统一错误处理 | `mylib::result<T, E>` |
| **AI 能力（本地）** | `mylib_AI/network`（模型推理、训练、GPU 加速） |
| **AI 能力（云端）** | `mylib_AI/client`（LLM 对话、TTS 语音合成） |

---

## 3. AI 模块分工说明

### 3.1 `mylib_AI/network` —— 本地模型
- 提供神经网络框架（张量、层、优化器）、GPU 计算着色器支持、YOLO 兼容层、GGUF 解析等。
- 用于实现：**图像目标检测**（YOLO）、**图像分类**、**强化学习** 等需要本地推理的任务。
- 后续接入 `/api/vision` 接口时将调用此模块。

### 3.2 `mylib_AI/client` —— 云端服务
- 统一 LLM 客户端，支持 OpenAI、Anthropic、Ollama、MiMo、LM Studio 等多后端。
- 提供流式输出、工具调用、缓存、并发池等高级特性。
- 用于实现：**多轮对话**、**文本生成**、**语音合成**（TTS）等云端 API 调用。
- 后续接入 `/api/chat` 和 `/api/tts` 接口时将调用此模块。

---

## 4. 后端实现详细设计

### 4.1 日志系统集成
- 后端启动时调用 `message::init()`，注册全局日志回调。
- 回调函数将 `message::LogRecord` 存入线程安全的**环形缓冲区**（容量 1000 条），供 `/api/logs` 查询。
- 日志级别：`debug`、`info`、`warn`、`error`。

### 4.2 HTTP 服务器与路由
- 使用 `network::http_server` 监听指定端口。
- 路由表：

| 方法 | 路径 | 处理函数 | 说明 |
|------|------|----------|------|
| GET | `/` 或 `/index.html` | 静态文件 | 返回 `./res/main.html` |
| GET | `/res/*` | 静态文件 | 返回 `./res/` 下的其他资源 |
| GET | `/api/status` | `handle_status` | 返回运行状态、可用模块列表 |
| POST | `/api/vision` | `handle_vision` | 快捷方式：同步检测（兼容旧客户端） |
| POST | `/api/vision/model` | `handle_vision_model` | 加载指定模型 |
| POST | `/api/vision/detect` | `handle_vision_detect` | 提交图片检测（同步/异步） |
| GET | `/api/vision/result/{task_id}` | `handle_vision_result` | 获取异步检测结果 |
| GET | `/api/vision/stdout/{task_id}` | `handle_vision_stdout` | 获取推理原始 stdout |
| POST | `/api/chat` | `handle_chat` | 云端 LLM 对话（未来接入 `AI/client`） |
| POST | `/api/tts` | `handle_tts` | 云端 TTS（未来接入 `AI/client`） |
| GET | `/api/logs` | `handle_logs` | 获取日志记录 |

- 所有 API 返回 JSON，统一错误格式：
  ```json
  {
    "error": true,
    "code": "ERROR_CODE",
    "message": "可读错误描述"
  }
  ```

### 4.3 静态资源部署
- `examples/ai_cli/res/main.html` 及前端资源在构建时通过 CMake 复制到可执行文件输出目录的 `res/` 子目录。
- HTTP 服务器以 `./res/` 作为静态根目录。

### 4.4 模拟 AI 功能的数据结构（与真实模块对齐）
- **视觉检测**（`AI/network`）：请求接收 base64 图像，返回检测框列表（类别、置信度、边界框）。
- **LLM 对话**（`AI/client`）：请求消息列表，返回助手回复和 token 用量。
- **TTS 合成**（`AI/client`）：请求文本和参数，返回音频下载链接。

---

## 5. API 接口详细定义

### 5.1 GET `/api/status`
**描述**：获取后端状态和可用 AI 能力。

**响应**：
```json
{
  "status": "ok",
  "version": "1.0.0",
  "uptime_seconds": 123,
  "available_modules": ["vision", "chat", "tts"],
  "backend_pid": 12345
}
```
- `available_modules` 在模拟阶段固定返回这三个，后续根据编译配置动态检测。

---

### 5.2 Vision 模块接口

Vision 模块拆分为四个独立端点（模型管理、检测提交、结果查询、原始输出），另保留旧 `/api/vision` 作为兼容快捷方式。

#### 5.2.1 POST `/api/vision/model` — 加载模型
```json
// 请求
{ "model_path": "/models/yolov8n.pt", "device": "cuda:0" }
// 响应 200
{ "status": "loaded", "model_id": "yolov8n_20240826_153000", "device": "cuda:0", "load_time_ms": 1200 }
// 错误 400
{ "error": true, "code": "INVALID_MODEL_PATH", "message": "模型路径无效或不存在" }
```

#### 5.2.2 POST `/api/vision/detect` — 执行检测
```json
// 请求
{ "image": "<base64>", "confidence": 0.5, "return_annotated_image": true }
// 同步响应 200
{ "task_id": "det_xxx", "detections": [{"id":1,"class":"person","confidence":0.92,"bbox":[100,80,220,320]}], "inference_time_ms": 45.2, "annotated_image": "<base64 或 null>", "stdout_truncated": false }
// 异步响应 202
{ "task_id": "det_xxx", "status": "processing" }
// 错误 409（未加载模型）
{ "error": true, "code": "MODEL_NOT_LOADED", "message": "尚未加载模型，需先调用 /api/vision/model" }
```

#### 5.2.3 GET `/api/vision/result/{task_id}` — 获取检测结果
```json
// 响应 200
{ "task_id": "det_xxx", "status": "completed", "detections": [...], "inference_time_ms": 45.2, "annotated_image": "<base64 或 null>", "error": null }
// 处理中 202
{ "task_id": "det_xxx", "status": "processing" }
```

#### 5.2.4 GET `/api/vision/stdout/{task_id}` — 获取原始 stdout
- 查询参数 `?max_bytes=1024` 可选
- 返回 `Content-Type: text/plain; charset=utf-8`

#### 5.2.5 旧接口兼容（`POST /api/vision`）
保留为快捷方式：自动加载默认模型 → 同步检测 → 返回原格式结果（不含 task_id 和标注图像）。

---

### 5.3 POST `/api/chat`
**描述**：调用云端 LLM 进行对话（模拟，后续接入 `AI/client`）。

**请求体**（JSON）：
```json
{
  "messages": [
    {"role": "system", "content": "You are a helpful assistant."},
    {"role": "user", "content": "Hello!"}
  ],
  "model": "gpt-4o",
  "temperature": 0.7,
  "max_tokens": 256
}
```
- `messages`：必需的数组，每条包含 `role`（`system`/`user`/`assistant`）和 `content`。
- 其他参数可选，当前阶段仅记录。

**成功响应**：
```json
{
  "success": true,
  "response": "Hello! How can I help you today?",
  "usage": {
    "prompt_tokens": 12,
    "completion_tokens": 8,
    "total_tokens": 20
  }
}
```
**错误响应**（如消息为空）：
```json
{
  "error": true,
  "code": "INVALID_REQUEST",
  "message": "消息列表不能为空"
}
```

---

### 5.4 POST `/api/tts`
**描述**：云端文本转语音（模拟，后续接入 `AI/client` 的 TTS 接口）。

**请求体**（JSON）：
```json
{
  "text": "你好，世界！",
  "voice": "zh-CN-XiaoxiaoNeural",
  "speed": 1.0,
  "format": "mp3"
}
```
- `text`：必需的字符串。
- 其他参数可选，当前阶段忽略。

**成功响应**：
```json
{
  "success": true,
  "audio_url": "/audio/output_12345.mp3",
  "duration_seconds": 2.3
}
```
- 后端生成模拟音频文件（或复制占位文件）到 `./audio/`，通过静态路由提供下载。

**错误响应**：
```json
{
  "error": true,
  "code": "TTS_FAILED",
  "message": "语音合成失败"
}
```

---

### 5.5 GET `/api/logs`
**描述**：获取后端日志记录。

**查询参数**：
- `since`（可选）：起始时间戳（毫秒），不提供则返回最近 100 条。
- `level`（可选）：过滤级别（`debug`/`info`/`warn`/`error`），默认全部。

**成功响应**：
```json
{
  "success": true,
  "logs": [
    {
      "timestamp": 1650000000000,
      "level": "info",
      "message": "Backend started on port 8080",
      "file": "main.cpp",
      "line": 42
    }
  ],
  "total": 1
}
```

---

## 6. 前端（启动器）实现细节

### 6.1 命令行参数解析（`argparse`）
- `--server`：进入后端模式。
- `--port <num>`：指定端口（默认 8080）。
- `--help`：显示帮助。

### 6.2 后端存活检测
- 使用 `network::http_client` 请求 `/api/status`，超时 1 秒，检查状态码和内容。

### 6.3 后端进程拉起（`communication` 模块）
- 调用 `comm::spawn_detached(executable, {"--server", "--port", port}, ".")` 以后台模式启动。
- 等待服务就绪（最多重试 5 次，间隔 500ms）。
- 成功后打印 `Backend ready at http://127.0.0.1:port`。

---

## 7. 构建与部署（CMake）

- 在 `examples/ai_cli/CMakeLists.txt` 中添加目标 `ai_cli`。
- 链接必要的库：`mylib`（或显式链接 `mylib_network`、`mylib_message`、`mylib_communication`、`mylib_file`、`mylib_argparse`，以及 `mylib_AI` 总库）。
- 复制 `res/` 目录到输出目录：
  ```cmake
  file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/res/
       DESTINATION ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/res/)
  ```

---

## 8. 日志集成方式

```cpp
message::init();
message::set_global_log_callback([](const message::LogRecord& rec) {
    // 存入环形缓冲区
});
```
- 回调函数应快速返回，避免阻塞日志系统。

---

## 9. 模拟数据处理行为（Phase 1）

- `/api/vision`（快捷方式）：返回固定的检测结果（如一个人、一辆车）。
- `/api/vision/model`：模拟加载成功，返回固定 model_id 和 load_time_ms。
- `/api/vision/detect`：同步模式返回固定检测结果 + 随机 inference_time_ms；异步模式返回 task_id 后需轮询。
- `/api/vision/result/{task_id}`：返回对应任务的检测结果（含标注图像占位）。
- `/api/vision/stdout/{task_id}`：返回固定的模拟 stdout 文本。
- `/api/chat`：根据最后一条用户消息，回显 `"你说了: {content}"` 或返回固定回复。
- `/api/tts`：生成一个空 MP3 文件或复制预先准备的音频，返回下载链接。
- 所有模拟数据格式与最终真实输出一致。

---

## 10. 后续接入真实 AI 模块

| 阶段 | 任务 | 使用的模块 |
|------|------|------------|
| Phase 2 | `/api/vision/*` 接入 YOLO 推理（模型管理 + 检测 + 结果查询） | `AI/network` |
| Phase 3 | `/api/chat` 接入 LLM 客户端 | `AI/client` |
| Phase 4 | `/api/tts` 接入 TTS 接口 | `AI/client` 或 `AI/tts` |
| Phase 5 | 增加流式对话（WebSocket/SSE） | `AI/client` 流式支持 |
| Phase 6 | 前端扩展交互（命令行对话、参数配置） | 保留 |

---

## 11. 开发规范与验收标准

- **代码注释**：全中文，关键部分详细说明。
- **错误处理**：所有 API 处理函数返回 `mylib::result`，路由层转换为 HTTP 状态码。
- **日志分级**：启动信息 `info`，API 调用 `debug`（可配置）。
- **验收**：
  - 后端可独立启动，Web 界面可访问。
  - 前端能检测并自动拉起后端。
  - 所有 API 返回符合规范的 JSON（模拟数据）。
  - 日志接口提供实时记录。
  - 构建后资源文件正确部署。
  - 无外部第三方依赖，仅依赖本库和 C++ 标准库。

---

本方案完全基于本库现有模块，AI 功能分工明确，后续接入路径清晰，满足“泛硬件、跨平台、通用 GPU 加速”的 AI 模块定位。