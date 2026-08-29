# ai-cli — 统一 AI 命令行工具（前端+后端架构）

单二进制、前后端分离的 AI 集成示例。后端提供 HTTP API，前端基于库内 **终端 UI（Terminal UI）** 交互，并自带模型训练能力。

---

## 开发重点（当前）

> **暂时剥离网页 UI 组件，专注于核心功能完善与优化。**

当前阶段不再强化 `res/main.html` 网页界面，转而聚焦：
- 核心功能链路（日志、状态、训练提交与实时状态广播）
- 命令行工具（`tools/`）的独立能力与前后端进程间通信（IPC）
- 训练日志的结构化解析（含字段依赖派生）与实时广播
- 基于库内终端 UI 的前端交互重构，保证功能完整、体验统一

---

## 功能概览

| 功能 | 状态 | 说明 |
|------|------|------|
| 状态监控 | ✅ 已实现 | 后端运行状态、PID、运行时长、可用模块（`modules.vision.available` 由 `vision_tool_available()` 真实判定） |
| 目标检测 | ✅ 真实推理 | `tools/vision` 常驻工具 + `AI::inference` 黑盒推理，OpenCV 解码/画框，`/api/vision/*` 全链路 |
| LLM 对话 | 🔸 模拟数据 | 回显用户输入 |
| 语音合成 | 🔸 模拟数据 | 生成占位 MP3 文件 |
| 日志查询 | ✅ 已实现 | 线程安全环形缓冲区（最多 1000 条），支持级别过滤 |
| 模型训练 | ✅ 已实现 | `tools/train_models` 命令行工具 + 服务端 IPC 拉起 + 实时状态广播 |
| 主界面入口 | ✅ 已实现 | 控制中心新增「视觉检测 / 训练状态与日志 / 后台日志」等入口，「视觉检测」子界面已接真实推理（选模型→输图片→打印结果 + OpenCV 显示标注图） |
| 训练状态与日志页 | ✅ 四象限 UI | 全屏终端 UI：左上系统资源、右侧网络与训练进度、底部实时日志；右侧面板**信息密度对齐 Web(main.html) 网络展示**：输入[..]/类别/参数量、Loss+各损失分量、lr/单轮耗时/进度、保存格式、数据集/COCO/调度状态、训练配置 轮数/批次/lr |
| 训练参数弹窗编辑 | ✅ 已实现 | `device` 等枚举参数用 `terminal_popup_menu` 弹窗选择，其余用 `input_text` 弹窗输入 |
| 训练日志库内解析 | ✅ 已实现 | 服务端表驱动解析库内 `[PID] |INF|` 输出（网络结构 / 开始训练 / epoch / 验证 / COCO 计数 / 内存池统计 / 保存格式 / 调度状态）并入状态库 |
| 终端交互修复 | ✅ 已修复 | 修复 `translate_key` 未返回 ESC 致界面按 Esc 无响应；训练状态页改用库内线程池实时采集系统信息与日志，主线程渲染 |
| 训练参数持久化 | ✅ 已实现 | 配置自动保存至 `res/train_models.config`，下次进入自动加载 |
| 前后端职责划分 | ✅ 已重构 | 前端只读+只发送；性能监控转移服务端，经 `GET /api/sysinfo` 定时缓存 |
| 系统性能监控 | ✅ 服务端化 | 采集从前端迁至服务端定时采集线程，前端轮询取回，不再自执行系统命令 |
| 训练回传数据源 | ✅ 已修复 | 前端网络/进度/实时日志统一消费 `GET /api/train_models` 响应的 `current{}` 与 `logs[]` |
| 训练实时日志 | ✅ 已修复 | `ProcessPipe` 读线程「瞬时无数据≠EOF」不再误关 stdout 管道；训练子进程 stderr 也归入统一解析入口，实时日志/进度/Epoch 解析不再断裂 |
| 训练日志表驱动解析 | ✅ 已重构 | 每个 tool 一张解析 map（正文特征→事件令牌），支持 network/batch/epoch/耗时规范化字段 |
| 后台日志页 | ✅ 已新增 | 终端前端新增「后台日志」界面，轮询 `GET /api/logs` 实时渲染服务端日志环（按级别着色） |
| API 前缀统一 | ✅ 已重构 | 训练接口由 `/tools/*` 迁移至 `/api/*`：`POST/GET /api/train_models`（提交/取日志） |
| 实时日志自动滚动 | ✅ 已修复 | `terminal_console_output::append()` 在 `scroll_to_bottom()` 前先 `set_content_height`（基于最新行数贴底），最新行始终在视口内，实时日志区不再停在历史/中间位置 |

---

## 快速开始

### 1. 编译

```bash
cmake --build build --config Release --target ai_cli
```

主程序产物：`build/bin/Release/ai_cli.exe`
配套工具（随主工程一并编译）：`build/bin/Release/tools/train_models.exe`、`build/bin/Release/tools/vision(.exe)`（后者经 `tools_vision` 目标，链接 AI 网络/RHI/OpenCV，post_build 复制 `tools/res`）

### 2. 运行（前端模式，推荐）

```bash
./ai_cli
```

前端自动执行：
1. 探测后端是否存活（`GET /api/status`）
2. 未存活 → 拉起后端子进程并脱离
3. 等待后端就绪（最多 5 秒）
4. 进入终端 UI 控制中心菜单

控制中心菜单项：
1. 查看后端状态
2. 开始模型训练（配置训练参数并提交任务）
3. 训练状态与日志（实时监听进度与结构化日志）
4. 切换退出策略（常驻后端 / 退出自动关闭后端）
5. 在浏览器打开（辅助入口，网页 UI 非重点）
6. 退出

### 2a. 训练参数持久化

配置的训练参数会自动保存至 `res/train_models.config`（JSON 格式），下次进入训练配置时自动加载上次的值，无需从头配置。`device` 参数提供选择列表（`cpu` / `rhi-gl` / `rhi-dx`），无需手动输入——工具侧会把 `rhi-dx` 归一化为训练器契约要求的 `rhi-dx12`。`warmup_epochs`（预热轮数，0=不预热）与上述参数一并配置与持久化，可在终端前端与 Web 表单（`res/main.html`）中调整。

### 3. 退出策略

- **默认**：前端退出时自动向后端发送 `/shutdown` 关闭后端
- **常驻**：启动时加 `--persist`，或在菜单中切换，前端退出保留后端运行
  ```bash
  ./ai_cli --persist
  ```

### 4. 手动启动后端（调试用）

```bash
./ai_cli --server --port 8080
```

按 `Ctrl+C` 或 `POST /shutdown` 停止。

---

## 模型训练子工具（tools/train_models）

`tools/train_models.cpp` 为独立命令行训练工具，由服务端通过 `ProcessPipe` 拉起调用，也可独立运行。

该工具是 `AI/network` 黑盒训练器（`full_trainer`）的命令行封装，训练入口统一为
`AI::network::network::train_from_config(config)`（`full_trainer::run` 的纯转发封装，与 `tests/ai/test_yolov8.cpp` 对齐）。

### 运行约束

- **图像下载强制开启**：数据集以 NDJSON 提供图像地址，`run_training` 内无条件将 `download_images` 置 `true`——避免关闭时加载数据集不下载照片，导致训练无数据可依。
- **设备名归一化**：计算设备支持 `cpu` / `rhi-gl` / `rhi-dx`。工具侧将前端下拉提供的 `rhi-dx` 统一归一化为训练器契约要求的 `rhi-dx12`（覆盖前端 / JSON / CLI 全部来源），避免因"未知设备"导致训练失败。
- **保存格式（model-format）**：`json` / `binary` / `onnx` / `pytorch` / `all`，缺省 `auto`（由训练器按模型自动路由）。

### 命令行参数（均含合理默认值）

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `--model-name / -m` | `mlp` | 训练模型名称（mlp/xor） |
| `--epochs / -e` | `20` | 训练轮数 |
| `--batch-size / -b` | `8` | 批次大小 |
| `--learning-rate / --lr` | `0.01` | 学习率 |
| `--hidden-size / -h` | `16` | 隐含层神经元数 |
| `--samples / -s` | `200` | 合成样本数量 |
| `--help` | — | 显示帮助 |

```bash
./tools/train_models.exe --model-name mlp --epochs 100 --epochs 100 --batch-size 16 --learning-rate 0.005
```

### 结构化训练日志

工具向 stdout 输出 `[train][事件] {json}` 格式的结构化日志，供服务端解析：

```text
[train][start] {"model":"mlp","epochs":20,"batch_size":8,...}
[train][epoch] {"epoch":0,"total_epochs":20,"loss":1.22,"accuracy":5,...}
[train][done]  {"status":"success","best_accuracy":15,...}
```

### 训练日志解析能力补充

服务端 `training_parser` 在表驱动解析基础上再增强两项字段派生，供监控页展示：

- **COCO 计数**：新增 `parse_coco_counts()`，解析 `COCO 加载完成: ... 192张train，0张val，0张test` 行，把 train/val/test 张数写入 `current["coco"]{train,val,test}`。该数据源自 `AI/network` 训练器的各 split 图像数日志。
- **内存池统计**：`parse_epoch_line()` 解析 epoch 行尾的 `pool[created=.. reused=.. bytes=..]`，保存到 `current["mem_pool"]`，由 `commit_epoch` 透传到 `current{}`，供前端展示/诊断（瞬时内存池日志，不影响 loss/进度）。

---

## API 接口

### 模型训练

**POST `/api/train_models`** — 提交训练任务（互斥：同一时间仅一个任务）

请求体（缺省字段使用默认值）：
```json
{
  "model_name": "mlp",
  "epochs": 20,
  "batch_size": 8,
  "learning_rate": 0.01,
  "hidden_size": 16,
  "samples": 200
}
```
成功返回 `200`：`{"task_id":1,"status":"started","model":"mlp"}`
已有任务时返回 `409`：`{"error":true,"code":"TRAIN_BUSY","message":"..."}`

**GET `/api/train_models?since=N`** — 增量获取训练结构化状态（实时广播）

响应：
```json
{
  "running": true,
  "task_id": 1,
  "logs": [{"epoch":0,"total_epochs":20,"loss":1.22,"accuracy":5,"progress_percent":5,"best_accuracy":5,"...":""}],
  "current": {"task_id":1,"status":"running","progress_percent":5,"accuracy":5,"best_accuracy":5,"..." :""},
  "next_since": 21
}
```

解析服务会派生依赖字段：
- `progress_percent` ← 依赖 `epoch` / `total_epochs`
- `best_accuracy` ← 依赖历史各轮 `accuracy` 的最大值
- `coco` ← 依赖 `COCO 加载完成` 行的 train/val/test 张数（`parse_coco_counts`）
- `mem_pool` ← 依赖 epoch 行尾的内存池统计 `pool[created=.. reused=.. bytes=..]`（`commit_epoch` 透传）

### 其他 API

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/status` | 后端状态（`modules.vision.available` 真实判定工具存在） |
| GET | `/api/sysinfo` | 系统信息（CPU/内存/GPU/显存，服务端定时采集缓存） |
| POST | `/api/vision` | 目标检测（真实推理快捷入口，旧格式兼容） |
| POST | `/api/vision/model` | 加载/切换常驻模型，指定 `device`（cpu/rhi-gl/rhi-dx）与 `confidence` |
| POST | `/api/vision/detect` | 提交图像 base64 同步检测（返回 detections/inference_time_ms/annotated_image） |
| GET | `/api/vision/result/{task_id}` | 查询检测历史结果 |
| GET | `/api/vision/stdout/{task_id}` | 查询该次检测的原始 stdout 协议行 |
| POST | `/api/chat` | LLM 对话（模拟） |
| POST | `/api/tts` | 语音合成（模拟） |
| GET | `/api/logs?level=INFO,WARN` | 日志查询 |
| POST | `/api/train_models` | 提交训练任务（同一路径，POST 语义） |
| GET | `/api/train_models?since=N` | 训练原始行 + 结构化 `current{}`（前端监控页数据源） |
| POST | `/shutdown` | 关闭后端 |

完整字段契约见 [docs/API.md](docs/API.md)。

---

## 目录结构

```text
examples/ai_cli/
├── main.cpp              # 主入口（瘦身：仅前后端区分 + 信分手)
├── CMakeLists.txt        # 构建脚本（挂载 src/ 拆分模块与 tools 子工程）
├── README.md             # 本文档
├── docs/
│   └── API.md            # 后端 HTTP API 接口文档（职责 / 输入 / 输出）
├── res/
│   └── main.html         # 网页界面（当前非重点，辅助入口）
├── src/                  # 拆分后的模块源码（按职责归档）
│   ├── common/           # 平台工具 + 日志环（前端/后端共享）
│   ├── server/           # 服务端：表驱动解析 / 训练IPC / 系统采集 / HTTP路由
│   └── frontend/         # 前端客户端（只读 + 只发送）
└── tools/                # 独立编译的命令行工具集
    ├── CMakeLists.txt    # tools 独立 CMake 配置（train_models / vision 目标）
    ├── train_models.cpp  # 模型训练工具
    └── vision.cpp        # 目标检测常驻工具（AI::inference 黑盒推理）
```

模块职责：

| 文件 | 职责 |
|------|------|
| `src/common/common.h/cpp` | JSON 别名、可执行目录/资源路径/PID/时间格式化等共享工具 |
| `src/common/log_ring.h/cpp` | 线程安全内存日志环 + 全局 `g_log_ring` |
| `src/server/training_parser.h/cpp` | 训练状态库 + 表驱动解析 map（每 tool 一张）+ 残尾缓冲回传入口 |
| `src/server/training_ipc.h/cpp` | `ProcessPipe` 拉起 `tools/train_models`、任务生命周期、退出回调 |
| `src/server/vision_ipc.h/cpp` | `ProcessPipe` 常驻管理 `tools/vision`：启动/切换模型、`submit_vision_detect` 提交帧检测、`get_vision_task` 查询历史、`stop_vision` |
| `src/server/sysinfo.h/cpp` | 系统性能采集 + 服务端定时缓存 + `sysinfo_snapshot()` |
| `src/server/server_http.h/cpp` | HTTP 路由 handler、vision/训练 IPC、模拟 AI（chat/tts）、`run_server` |
| `src/frontend/frontend.h/cpp` | 前端菜单 / 训练配置提交 / 轮询(训练+sysinfo) / 监控页 / `run_vision_page`（视觉检测）/ `run_frontend` |

编译后自动部署：
```text
build/bin/Release/
├── ai_cli.exe
├── res/
│   ├── main.html
│   └── audio/
└── tools/
    ├── train_models.exe   # 输出至主程序生成目录下的 tools 子目录
    ├── vision.exe         # 目标检测常驻工具
    └── res/
        ├── models/        # 模型目录（res/models/<模型名>/，post_build 复制）
        └── datasets/
```

---

## 命令行参数

```bash
./ai_cli                      # 前端模式（默认端口 8080，退出自动关闭后端）
./ai_cli --port 9090          # 前端模式，指定端口
./ai_cli --persist            # 常驻后端：前端退出保留后端进程
./ai_cli --server             # 后端模式（默认端口 8080）
./ai_cli --server --port 9090 # 后端模式，指定端口
./ai_cli --help               # 显示帮助
```

---

## 技术实现

### 依赖库（全部为本库模块，无第三方依赖）

| 模块 | 用途 |
|------|------|
| `mylib_network` | `http_server` / `http_client`，训练任务 API 与状态广播 |
| `mylib_message` | 日志系统 + 全局回调 |
| `mylib_communication` | 后台进程拉起 / 训练进程 IPC（`ProcessPipe`） |
| `mylib_file` | 资源文件读取、可执行文件路径、训练工具定位 |
| `mylib_parser` | `argparse` 命令行解析 + `json_value` 序列化 |
| `mylib_runtime` | 线程池（网络子系统依赖） |
| `UI/Terminal`（`mylib_message`） | 前端终端 UI（菜单、文本输入）重构 |

**tools 训练工具链路**：`mylib_ai_network`（核心训练）、`mylib_ai_network_gpu` + `mylib_rhi_opengl/dx12`（GPU 后端符号，参照 test_yolov8 链接方式）、`mylib_message`。

### 架构要点

- **单二进制**：前端与后端共用同一可执行文件，通过 `--server` 区分模式
- **职责划分**：前端只读+只发送；服务端全权执行（含系统采集、训练 IPC、日志解析）
- **系统性能监控**：采集移至服务端定时线程缓存，前端经 `GET /api/sysinfo` 轮询，不再本地跑系统命令
- **训练任务互斥**：`TrainingState.running` 标志 + 全局互斥锁，保证同一时间仅一个训练任务
- **训练 IPC**：服务端定位 `tools/train_models(.exe)` → `ProcessPipe` 拉起 → 输出回调（stdout + stderr 统一入口）残尾缓冲 → 表驱动解析 → 写回线程安全状态库
- **实时日志连续性修复**（2026-08-26）：`ProcessPipe` 读线程把瞬时 `bytes_avail==0` 误判为 EOF，CloseHandle 丢弃 stdout 读句柄致子进程后续输出堆积管道无人读取（前端实时日志空白、Epoch/网络参数解析不出、后台日志页刷「管道断开/EOF」、服务端空等退出标识）。已修复为「无数据≠EOF」保持句柄、`PeekNamedPipe` 返回 FALSE 才判断开；并为此前仅挂 stdout 的 train_models 子进程管道补上 `set_error_callback(handle_train_output)`，stderr 输出同样进入统一解析入口
- **表驱动日志解析**：每个 tool 注册一张「正文特征→事件令牌」解析 map，主解析器查表路由（network/batch/epoch/耗时规范化字段）
- **实时回传**：前端轮询 `GET /api/train_models?since=N`，消费响应中的 `logs[]` 与 `current{}`（网络/进度数据源）
- **后台日志**：终端前端「后台日志」页轮询 `GET /api/logs`，实时渲染服务端日志环（按级别着色）
- **前端退出策略**：默认退出自动关闭后端；`--persist` / 菜单切换可保留后端常驻

---

## 后续阶段

| 阶段 | 目标 |
|------|------|
| 训练增强 | tools 支持真实数据集加载、多模型结构、模型权重持久化 |
| ~~Phase 2~~ | ~~接入 `AI/network` YOLO 检测，替换 vision 模拟数据~~ ✅ 已完成（`tools/vision` 真实推理） |
| Phase 3 | 接入 `AI/client` LLM 多后端 |
| Phase 4 | 接入 `AI/client` TTS 服务 |

---

## 许可

本示例为 My_lib 项目的一部分，遵循项目整体许可协议。