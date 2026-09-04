# ai-cli 后端 HTTP API 接口文档

> 版本：1.3.0 ｜ 更新：训练 `current{}` 新增 COCO 计数（`coco{...,train,val,test}`）与内存池统计（`mem_pool`）透传字段（服务端表驱动解析增强）；此前 vision 目标检测已接入真实推理（tools/vision 常驻工具 + AI::inference 黑盒推理），LLM/TTS 仍为模拟
>
> 职责划分：**前端（客户端）只负责读取与发送**（提交配置、轮询取回并展示）；**服务端**承担全部执行（系统性能采集、训练工具拉起、日志结构化回传、vision 工具 IPC）。前端不再自执行系统命令采集，改经 `GET /api/sysinfo` 取回服务端定时缓存。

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
  "version": "1.2.0",
  "started_at": "2026-08-25T15:44:35.341Z"
}
```

> `modules.vision.available` 由 `vision_tool_available()` 判定（`<exe_dir>/tools/vision(.exe)` 可执行文件是否存在），反映真实工具可用性，而非固定值。

### GET `/api/logs` — 日志查询

| 项 | 说明 |
|----|------|
| **请求输入** | 可选 `?level=INFO,WARN`（逗号分隔，多级别过滤；空则返回全部） |
| **成功响应** | `200` |

```json
{ "logs": [{"timestamp": "2026-08-25 23:44:35.341", "ts": 1724600675341, "level": "INFO", "source": "api:status", "message": "..."}], "total": 12 }
```

---

## 4. AI 推理接口（目标检测已接入真实推理；LLM/TTS 仍为模拟）

> **vision 目标检测已由 Phase 1 模拟升级为真实推理**：服务端经 `ProcessPipe` 常驻拉起 `tools/vision(.exe)`，向其 stdin 写入图像 base64，工具复用统一黑盒推理框架 `AI::inference` 完成检测，stdout 回传结构化结果。推理与画框依赖 OpenCV（未启用 OpenCV 的构建下 `annotated_image` 为空串，前端据此跳过显示）。

### 4.1 模型管理与目标检测

Vision 模块拆分为四个独立端点：**模型加载、检测提交、结果查询、原始输出获取**。

| 方法 | 路径 | 功能 |
|------|------|------|
| POST | `/api/vision/model` | 加载模型（传入模型路径） |
| POST | `/api/vision/detect` | 提交图片进行检测 |
| GET | `/api/vision/result/{task_id}` | 获取检测结果（含标注图片） |
| GET | `/api/vision/stdout/{task_id}` | 获取该次推理的原始 stdout 输出 |

---

#### POST `/api/vision/model` — 加载模型

| 项 | 说明 |
|----|------|
| **职责** | 显式加载指定路径的模型，加载成功后后续检测默认使用该模型；模型名经由路径 basename（不含扩展名）解析，并校验 `<ai_cli>/tools/res/models/<模型名>/` 目录存在 |
| **请求输入** | JSON 对象 |

```json
{
  "model_path": "models/yolov8.pt",
  "device": "cpu",          // 可选，默认 cpu，可选 rhi-gl | rhi-dx
  "confidence": 0.5         // 可选，默认 0.5，作为工具启动 --conf（见下方置信度说明）
}
```

> `device` 取值：`cpu` / `rhi-gl` / `rhi-dx`（不传默认 `cpu`）。该 device 会作为 `tools/vision` 启动时的 `--device` 参数传给推理框架。
>
> **置信度说明**：置信度由 `tools/vision` 启动时的 `--conf` 固定，模型加载（`/api/vision/model`）时才生效——因此模型加载后，detect 请求里的 `confidence` 仅作为参考/待扩展，实际以加载时工具启动的 `--conf` 为准。

**成功响应** `200`：

```json
{
  "status": "loaded",
  "model_id": "yolov8",
  "device": "cpu",
  "load_time_ms": 1200
}
```

**错误响应**：

| 状态码 | 错误码 | 场景 |
|--------|--------|------|
| `400` | `INVALID_MODEL_PATH` | 模型路径为空、无法解析模型名，或 `<ai_cli>/tools/res/models/<模型名>/` 目录不存在 |
| `500` | `MODEL_LOAD_FAILED` | 模型加载失败（工具缺失、启动失败、配置无效等） |

---

#### POST `/api/vision/detect` — 执行检测

| 项 | 说明 |
|----|------|
| **职责** | 上传 base64 图像，触发检测，**同步返回**结果（服务端等待 `tools/vision` 常驻进程当前帧结果回填，超时 60s 判定失败） |
| **前置条件** | 必须先通过 `/api/vision/model` 加载模型，否则返回 `409`；工具内检测顺序按任务提交先后 FIFO 匹配 |
| **请求输入** | JSON 对象 |

```json
{
  "image": "<base64 编码图像>",
  "confidence": 0.5   // 可选，参考值；实际以模型加载时工具 --conf 固定（详见置信度说明）
}
```

> 无 `return_annotated_image` 开关：标注图像是否生成由 `tools/vision` 工具侧（HAS_OPENCV）决定，随 `annotated_image` 字段返回。

**成功响应** `200`（同步返回）：

```json
{
  "task_id": "3",
  "detections": [
    {
      "id": 1,
      "class": "person",
      "confidence": 0.92,
      "bbox": [100, 80, 220, 320]
    }
  ],
  "inference_time_ms": 45.2,
  "annotated_image": "<base64 或空串>",
  "stdout_truncated": false
}
```

**错误响应**：

| 状态码 | 错误码 | 场景 |
|--------|--------|------|
| `400` | `INVALID_IMAGE` | 图像 base64 为空 |
| `409` | `MODEL_NOT_LOADED` | 尚未加载模型，需先调用 `/api/vision/model` |
| `500` | `INFERENCE_FAILED` | 推理执行失败（工具未运行/写入失败/超时/工具返回错误等） |

---

#### GET `/api/vision/result/{task_id}` — 查询检测结果

| 项 | 说明 |
|----|------|
| **职责** | 按 task_id 查询历史检测任务的结构化结果（detect 已同步返回，本端点用于按需回查 / 前端复用） |
| **路径参数** | `task_id` — 检测任务 ID |

**成功响应** `200`：

```json
{
  "task_id": "3",
  "status": "completed",
  "detections": [
    {
      "id": 1,
      "class": "person",
      "confidence": 0.92,
      "bbox": [100, 80, 220, 320]
    }
  ],
  "inference_time_ms": 45.2,
  "annotated_image": "<base64 或空串>",
  "error": ""
}
```

**错误响应**：

| 状态码 | 错误码 | 场景 |
|--------|--------|------|
| `404` | `TASK_NOT_FOUND` | task_id 不存在或已过期 |

---

#### GET `/api/vision/stdout/{task_id}` — 获取原始 stdout 输出

| 项 | 说明 |
|----|------|
| **职责** | 返回 `tools/vision` 该次检测期间打到 stdout 的原始协议行，不做解析，用于调试/日志分析 |
| **路径参数** | `task_id` — 检测任务 ID |
| **Content-Type** | `text/plain; charset=utf-8` |

**成功响应** `200`：

```text
[result]{"time_ms":45.2,"image":"<base64>","detections":[{"bbox":[100,80,220,320],"class":"person","confidence":0.92}]}[result/]
```

**错误响应**：

| 状态码 | 错误码 | 场景 |
|--------|--------|------|
| `404` | `TASK_NOT_FOUND` | task_id 不存在或已过期 |

---

#### 旧接口兼容

原有的 `POST /api/vision` 保留为**快捷方式**，内部实现为：
1. 若模型未加载且请求带 `model_path`，则先用它加载模型（`start_vision`）；仍为空返回 `409`；
2. 执行同步检测；
3. 返回原格式结果（`detections` + `inference_time`，不含 task_id / 标注图）。

```json
{
  "detections": [{"id":1,"class":"person","confidence":0.92,"bbox":[100,80,220,320]}],
  "inference_time": 45.2
}
```

---

## 4.2 vision 子进程协议（tools/vision）

`tools/vision(.exe)` 为服务端经 `ProcessPipe` 常驻拉起的**服务型工具**：启动时加载模型，之后多次 `detect` 复用同一进程。模型目录约定为 `<vision.exe 所在=tools>/res/models/<模型名>/`（内含 `.pt`/`.json`/`.onnx` 等，工具用 `AI::inference::from` 逐个探测可加载者）。

**命令行参数**

| 参数 | 默认 | 说明 |
|------|------|------|
| `--model / -m` | 必填 | 模型名，模型目录 `<exe_dir>/res/models/<模型名>/` |
| `--conf` | `0.5` | 置信度阈值 |
| `--device` | `cpu` | 计算设备：`cpu` / `rhi-gl` / `rhi-dx` |
| `--help` | — | 显示帮助 |

**stdin 输入（每行一条）**

| 输入 | 说明 |
|------|------|
| `<图像 base64>` | 单行 base64 编码图（jpg/png），置信度由 `--conf` 固定 |
| `exit` / `quit` | 退出常驻循环 |

**stdout 协议行（每帧一条，服务端解析回填）**

```text
[result]<JSON>[result/]
```

`JSON` 结构：

```json
{
  "time_ms": 45.2,
  "image": "<标注图 base64（未启用 OpenCV 为空串）>",
  "detections": [
    {"bbox": [100, 80, 220, 320], "class": "person", "confidence": 0.92}
  ]
}
```

错误行：`[error]<错误说明>[error/]`。工具日志一律走 stderr（避免污染 stdout 协议流），服务端把 stderr 归入日志环。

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
  "warmup_epochs": 0,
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
> `warmup_epochs`（预热轮数，0=不预热，默认 0）可由 Web `res/main.html` 表单与终端前端 `frontend_send_train` 配置，经服务端透传至 `train_models` 的 `full_training_config.warmup_epochs`。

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
    "coco": {"train": 192, "val": 0, "test": 0},
    "mem_pool": "pool[created=32 reused=64 bytes=1024]",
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
| 数据集拆分 | `coco`（`train/val/test` 张数，源自 `COCO 加载完成` 行 `parse_coco_counts()`） |
| 内存池统计 | `mem_pool`（epoch 行尾 `pool[created=.. reused=.. bytes=..]`，`commit_epoch` 透传） |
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
