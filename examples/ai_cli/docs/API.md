# ai-cli 后端 HTTP API 接口文档

> 版本：1.1.0 ｜ 更新：重构为「前端只读+只发、性能监控转移服务端」后的接口契约
>
> 职责划分：**前端（客户端）只负责读取与发送**（提交配置、轮询取回并展示）；**服务端**承担全部执行（系统性能采集、训练工具拉起、日志结构化回传、AI 模拟接口）。前端不再自执行系统命令采集，改经 `GET /api/sysinfo` 取回服务端定时缓存。

---

## 1. 通用约定

- **传输**：HTTP/1.1，默认监听 `0.0.0.0:8080`。
- **请求/响应体**：JSON（`Content-Type: application/json`），UTF-8。
- **CORS**：所有响应均带 `Access-Control-Allow-Origin: *`（浏览器直连可用）。
- **错误格式**：`{"error": true, "code": "<错误码>", "message": "<说明>"}`。
- **时间戳**：`started_at` / `updated_at` 为 ISO 8601 UTC；日志 `ts` 为毫秒时间戳。

---

## 2. 系统信息接口（本次新增）

### GET `/api/sysinfo` — 系统性能信息

| 项 | 说明 |
|----|------|
| **职责** | 返回服务端定时采集（每 ~1s）的 CPU/内存/GPU/显存缓存，前端轮询展示，不再自执行系统命令 |
| **请求输入** | 无（无查询参数） |
| **成功响应** | `200` |

```json
{
  "valid": true,
  "cpu": 37,
  "mem_used_mb": 12281,
  "mem_total_mb": 15547,
  "gpu": 11,
  "gpu_mem_used_mb": 7584,
  "gpu_mem_total_mb": 8151,
  "updated_at": "2026-08-25T15:44:45.731Z"
}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `valid` | bool | 是否已成功采集过一次 |
| `cpu` | number | CPU 使用率 % |
| `mem_used_mb` / `mem_total_mb` | number | 内存已用/总量 MB |
| `gpu` | number | 显卡利用率 %（多卡取均值） |
| `gpu_mem_used_mb` / `gpu_mem_total_mb` | number | 显存已用/总量 MB |
| `updated_at` | string | 本次缓存刷新时间 |

---

## 3. 状态与日志接口

### GET `/api/status` — 后端运行状态

| 项 | 说明 |
|----|------|
| **职责** | 探测后端存活、返回 PID/运行时长/可用模块 |
| **请求输入** | 无 |
| **成功响应** | `200` |

```json
{
  "status": "running",
  "pid": 65196,
  "uptime": 10,
  "modules": [{"name": "vision", "available": true}],
  "version": "1.1.0",
  "started_at": "2026-08-25T15:44:35.341Z"
}
```

### GET `/api/logs` — 日志查询

| 项 | 说明 |
|----|------|
| **请求输入** | 可选 `?level=INFO,WARN`（逗号分隔，多级别过滤；空则返回全部） |
| **成功响应** | `200` |

```json
{ "logs": [{"timestamp": "2026-08-25 23:44:35.341", "ts": 1724600675341, "level": "INFO", "source": "api:status", "message": "..."}], "total": 12 }
```

---

## 4. AI 模拟接口（Phase 1 占位，未接真实模型）

### POST `/api/vision` — 目标检测

| 项 | 说明 |
|----|------|
| **请求输入** | `{"image":"<base64>", "confidence": 0.5}`（`confidence` 可选，默认 0.5） |
| **成功响应** | `200` |

```json
{ "detections": [{"id":1,"class":"person","confidence":0.92,"bbox":[100,80,220,320]}], "inference_time": 45.2 }
```

### POST `/api/chat` — 云端 LLM 对话

| 项 | 说明 |
|----|------|
| **请求输入** | `{"messages":[{"role":"user","content":"你好"}]}`（`messages` 数组不能为空） |
| **成功/失败** | `200` 成功；空消息 `400 {"code":"INVALID_REQUEST"}` |

```json
{ "response": "你说了: 你好", "usage": {"prompt_tokens":2,"completion_tokens":9,"total_tokens":11} }
```

### POST `/api/tts` — 文本转语音

| 项 | 说明 |
|----|------|
| **请求输入** | `{"text":"你好", "voice":"...", "speed":1.0, "format":"mp3"}`（`text` 必填） |
| **成功/失败** | `200` 成功；空 text `400 {"code":"INVALID_REQUEST"}` |

```json
{ "audio_url": "/audio/output_xxx.mp3", "duration": 1.0 }
```

---

## 5. 训练任务接口

> 提交与实时拉取共享同一路径 `POST/GET /api/train_models`（方法区分：POST=提交，GET=取日志）。

### POST `/api/train_models` — 提交训练任务

| 项 | 说明 |
|----|------|
| **职责** | 校验互斥（同一时间仅一个任务）→ 写临时配置文件 → 经 `ProcessPipe` 拉起 `tools/train_models(.exe)` |
| **请求输入** | JSON 对象，缺省字段由工具侧默认值兜底，核心字段： |

```json
{
  "model_name": "yolov8",
  "model_category": "yolov8",
  "device": "rhi-gl",
  "epochs": 50,
  "batch_size": 16,
  "learning_rate": 0.01,
  "dataset_path": "res/datasets/puss-anime.ndjson",
  "yaml_path": "res/yaml/yolov8.yaml",
  "grad_clip_norm": 100,
  "conf_threshold": 0.25,
  "iou_threshold": 0.45,
  "max_detections": 300,
  "validation_freq": 5,
  "val_images": 0,
  "model_format": "auto",
  "cosine_annealing": true
}
```

> **说明（`train_models` 工具侧处理）**：`device` 取值支持 `cpu` / `rhi-gl` / `rhi-dx`，工具侧会把 `rhi-dx` 归一化为训练器契约要求的 `rhi-dx12`；`model_format` 取值支持 `json` / `binary` / `onnx` / `pytorch` / `all`（缺省 `auto` 按模型自动路由）。

| 响应码 | 场景 | 示例 |
|--------|------|------|
| `200` | 启动成功 | `{"task_id":1,"status":"started","model":"yolov8","model_category":"yolov8"}` |
| `409` | 已有任务 | `{"error":true,"code":"TRAIN_BUSY","message":"已有训练任务正在执行，请等待其完成"}` |
| `409` | 工具不可用 | `{"error":true,"code":"TRAIN_UNAVAILABLE","message":"训练工具不可用、损坏或已有任务在执行"}` |

### GET `/api/train_models` — 实时获取训练回传（原始行 + 结构化状态）

| 项 | 说明 |
|----|------|
| **职责** | 增量返回工具原始输出行（`logs[]`）与结构化当前状态（`current{}`）。**前端网络名称/大小/进度条、实时日志区均以本接口响应为数据源**（修复：原先前端误读本地空状态）。**子进程 stdout 与 stderr 同归统一解析入口**（`training_ipc` 为 train_models 管道同时挂 `set_output_callback` 与 `set_error_callback(handle_train_output)`），打向 stderr 的日志（argparse 报错、库告警等）同样经残尾缓冲进表驱动解析，避免实时日志/进度解析丢失 |
| **请求输入** | 可选 `?since=N`：仅返回 `N` 之后的原始行（增量游标）；缺省 0 |
| **成功响应** | `200` |

```json
{
  "running": true,
  "task_id": 1,
  "logs": ["[46708] |INF| Epoch 1/20 | batch 1/1 | Loss 24.23 | 1.0s | lr 0.0005"],
  "current": {
    "task_id": 1,
    "status": "running",
    "model": "yolov8",
    "epoch": 1, "total_epochs": 20, "progress_percent": 5,
    "batch": 1, "total_batches": 4, "batch_progress_percent": 25,
    "loss": 24.23, "loss_components": {"box": 12, "cls": 10, "dfl": 3},
    "lr": 0.0005, "epoch_duration_s": 1.0,
    "network": {"input": "[3,640,640]", "classes": 1, "layers_count": 62, "params": 2468704, "layers": []},
    "config": {"epochs": 20, "batch_size": 16, "learning_rate": 0.01},
    "dataset_status": "...", "coco_status": "...", "save_format": "...", "scheduler_status": "..."
  },
  "next_since": 21
}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `running` | bool | 是否有任务在执行 |
| `task_id` | number | 当前任务自增 ID |
| `logs` | string[] | `since` 之后新产生的工具原始输出行（逐行透传） |
| `current` | object | 结构化实时状态（见下表） |
| `next_since` | number | 下次轮询应传入的 `since` 值（前端 `since=max(since,next)` 推进） |

`current` 规范化字段：

| 分类 | 键（说明） |
|------|------------|
| 任务 | `task_id`、`status`（`running/validating/error/finished`）、`model` |
| epoch | `epoch`（1 基）、`total_epochs`、`progress_percent` |
| batch | `batch`、`total_batches`、`batch_progress_percent` |
| 损失/学习率 | `loss`、`loss_components`（`box/cls/dfl...` 分项）、`lr` |
| 耗时 | `epoch_duration_s`（单轮耗时，规范化键）、`val_time_s`（验证耗时） |
| 网络 | `network.input/classes/layers_count/params/layers[]` |
| 训练配置 | `config`（epochs/batch_size/learning_rate/lr_scheme/grad_clip_norm/postprocess/max_samples/validation_freq/output_dir/gemm_backend/parallelism） |
| 关键点 | `dataset_status`、`coco_status`、`save_format`、`scheduler_status` |

> 日志解析采用**表驱动解析 map**：每个 tool（当前 `train_models`）注册一张「正文特征子串 → 事件令牌」规则表，主解析器查表路由到 network/batch/epoch/耗时分支；新增工具只需追加一张表。

---

## 6. 运维接口

### POST `/shutdown` — 关闭后端

| 项 | 说明 |
|----|------|
| **请求输入** | 无 |
| **成功响应** | `200`，`text/plain` 正文 `shutdown`；服务端随后优雅退出 |

### 静态资源

| 方法/路径 | 说明 |
|-----------|------|
| `GET /` 或 `/index.html` | 返回 `res/main.html`（`text/html; charset=utf-8`） |
| `GET /res/*` | `res/` 下静态资源（禁止路径穿越，`..` 拒绝） |
| `GET /audio/*` | TTS 生成的占位音频 |

---

## 7. 前端 → 服务端数据流（交互模式）

```
前端进程(run_frontend)                服务端进程(run_server)
   │  POST /api/train_models (提交配置)          │  拉起 tools/train_models.exe
   │  GET  /api/train_models?since=N ◀───────────│  原始行 + current{} 回传
   │  GET  /api/sysinfo (轮询) ◀─────────────────│  定时采集缓存
   │  GET  /api/logs (后台日志轮询) ◀────────────│  服务端日志环（终端「后台日志」页）
   └─────────────────────────────────────────────┘
```

- 前端**只读+只发**：提交训练、轮询取回并渲染；不再执行任何系统命令采集。
- 服务端**全权执行**：系统采集、训练 IPC、日志表驱动解析、结构化回传。