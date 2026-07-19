# ai-cli — 统一 AI 命令行工具（前端+后端架构）

单二进制、前后端分离的 AI 集成示例。Phase 1 提供完整的 Web 界面与模拟 API，为后续接入真实 AI 模块奠定基础。

---

## 功能概览

| 功能 | Phase 1 状态 | 说明 |
|------|-------------|------|
| 状态监控 | ✅ 已实现 | 后端运行状态、PID、运行时长、可用模块 |
| 目标检测 | 🔸 模拟数据 | 返回 person + car 两个固定目标（Phase 2 接入 YOLO） |
| LLM 对话 | 🔸 模拟数据 | 回显用户输入（Phase 3 接入真实 LLM） |
| 语音合成 | 🔸 模拟数据 | 生成占位 MP3 文件（Phase 4 接入真实 TTS） |
| 日志查询 | ✅ 已实现 | 线程安全环形缓冲区（最多 1000 条），支持级别过滤 |

---

## 快速开始

### 1. 编译

```bash
cd build
cmake --build . --config Release --target ai_cli
```

产物位于：`build/bin/Release/ai_cli.exe`

### 2. 运行（推荐：前端模式）

```bash
./ai_cli
```

前端自动执行：
1. 探测后端是否存活（`GET /api/status`）
2. 未存活 → 拉起后端子进程并脱离
3. 等待后端就绪（最多 5 秒）
4. 输出访问地址

```text
==============================
  ai-cli 前端已就绪
==============================

  浏览器访问:
  http://127.0.0.1:8080/

  可用命令:
    quit / exit / q  - 关闭后端并退出
    open             - 在浏览器中打开页面
    status           - 查看后端运行状态
    help             - 显示帮助
```

### 3. 手动启动后端（调试用）

```bash
./ai_cli --server --port 8080
```

输出：
```text
[PID] |INF| ai-cli 后端模式启动，监听端口: 8080
[PID] |INF| HTTP 服务器已启动: http://127.0.0.1:8080/
[PID] |INF| Web 界面: http://127.0.0.1:8080/
```

按 `Ctrl+C` 或 `POST /shutdown` 停止。

---

## API 接口

### 静态资源

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/` | 主页 `res/main.html` |
| GET | `/index.html` | 同上 |
| GET | `/res/*` | 静态资源（CSS/JS/图片） |
| GET | `/audio/*` | TTS 生成的音频文件 |

### 状态查询

**GET `/api/status`**

响应：
```json
{
  "status": "running",
  "pid": 12345,
  "uptime": 42.5,
  "modules": [
    {"name": "vision", "available": true},
    {"name": "chat", "available": true},
    {"name": "tts", "available": true}
  ],
  "version": "1.0.0",
  "started_at": "2026-07-19T03:01:17.177Z"
}
```

### 目标检测（模拟）

**POST `/api/vision`**

请求体：
```json
{
  "image": "base64...",
  "confidence": 0.5
}
```

响应：
```json
{
  "detections": [
    {"id": 1, "class": "person", "confidence": 0.92, "bbox": [100, 80, 220, 320]},
    {"id": 2, "class": "car", "confidence": 0.88, "bbox": [280, 180, 520, 360]}
  ],
  "inference_time": 45.2
}
```

### LLM 对话（模拟）

**POST `/api/chat`**

请求体：
```json
{
  "messages": [
    {"role": "user", "content": "你好"}
  ]
}
```

响应：
```json
{
  "response": "你说了: 你好",
  "usage": {
    "prompt_tokens": 2,
    "completion_tokens": 9,
    "total_tokens": 11
  }
}
```

### 语音合成（模拟）

**POST `/api/tts`**

请求体：
```json
{
  "text": "你好世界",
  "voice": "",
  "speed": 1.0,
  "format": "mp3"
}
```

响应：
```json
{
  "audio_url": "/audio/output_1784430141823.mp3",
  "duration": 2.4
}
```

### 日志查询

**GET `/api/logs?level=INFO,WARN`**

响应：
```json
{
  "logs": [
    {
      "timestamp": "2026-07-19 11:01:17.177",
      "ts": 1784430077177,
      "level": "INFO",
      "source": "server",
      "message": "ai-cli 后端启动，日志系统就绪"
    }
  ],
  "total": 21
}
```

---

## 目录结构

```text
examples/ai_cli/
├── main.cpp              # 主程序（后端 + 前端启动器）
├── CMakeLists.txt        # 构建脚本
├── README.md             # 本文档
└── res/
    └── main.html         # Web 界面（含前端 MOCK API → 已替换为真实 fetch）
```

编译后自动部署：
```text
build/bin/Release/
├── ai_cli.exe
├── vcruntime140.dll      # MSVC 运行时（Windows）
├── vcruntime140_1.dll
├── msvcp140.dll
├── msvcp140_1.dll
├── msvcp140_2.dll
├── msvcp140_codecvt_ids.dll
└── res/
    ├── main.html         # Web 界面
    └── audio/            # TTS 生成的音频文件目录
```

---

## 命令行参数

```bash
./ai_cli                      # 前端模式（默认端口 8080）
./ai_cli --port 9090          # 前端模式，指定端口
./ai_cli --server             # 后端模式（默认端口 8080）
./ai_cli --server --port 9090 # 后端模式，指定端口
./ai_cli --help               # 显示帮助
```

---

## 技术实现

### 依赖库（全部为本库模块）

| 模块 | 用途 |
|------|------|
| `mylib_network` | `http_server` / `http_client` |
| `mylib_message` | 日志系统 + 全局回调 |
| `mylib_communication` | 后台进程拉起（`ProcessPipe`） |
| `mylib_file` | 资源文件读取 |
| `mylib_parser` | `argparse` 命令行解析 + `json_value` 序列化 |
| `mylib_thread` | 线程池（网络子系统依赖） |

**零第三方依赖**，所有能力均来自本库。

### 架构要点

- **单二进制**：前端与后端共用同一可执行文件，通过 `--server` 区分模式
- **进程脱离**：前端通过 `ProcessPipe::detach()` 让后端独立运行
- **环形日志**：线程安全、固定容量（1000 条），供 `/api/logs` 查询
- **模拟数据对齐**：Phase 1 的 JSON 响应结构与真实 AI 模块契约一致，降低后续迁移成本

---

## 后续阶段

| 阶段 | 目标 |
|------|------|
| Phase 2 | 接入 `AI/network` YOLO 检测，替换 vision 模拟数据 |
| Phase 3 | 接入 `AI/client` LLM 多后端（OpenAI / Ollama 等） |
| Phase 4 | 接入 `AI/client` TTS 服务，生成真实语音 |

---

## 许可

本示例为 My_lib 项目的一部分，遵循项目整体许可协议。