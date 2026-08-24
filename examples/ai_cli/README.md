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
| 状态监控 | ✅ 已实现 | 后端运行状态、PID、运行时长、可用模块 |
| 目标检测 | 🔸 模拟数据 | 返回 person + car 两个固定目标 |
| LLM 对话 | 🔸 模拟数据 | 回显用户输入 |
| 语音合成 | 🔸 模拟数据 | 生成占位 MP3 文件 |
| 日志查询 | ✅ 已实现 | 线程安全环形缓冲区（最多 1000 条），支持级别过滤 |
| 模型训练 | ✅ 已实现 | `tools/train_models` 命令行工具 + 服务端 IPC 拉起 + 实时状态广播 |
| 主界面入口 | ✅ 已重构 | 控制中心新增「视觉检测 / LLM 对话 / TTS 合成」入口（子界面规划中） |
| 训练状态与日志页 | ✅ 四象限 UI | 全屏终端 UI：左上系统资源、右侧网络与双进度条、底部实时日志 |
| 训练参数弹窗编辑 | ✅ 已实现 | `device` 等枚举参数用 `terminal_popup_menu` 弹窗选择，其余用 `input_text` 弹窗输入 |
| 训练日志库内解析 | ✅ 已实现 | 服务端解析库内 `[PID] |INF|` 输出（网络结构 / 开始训练 / epoch / 验证）并入状态库 |
| 终端交互修复 | ✅ 已修复 | 修复 `translate_key` 未返回 ESC 致界面按 Esc 无响应；训练状态页改用库内线程池实时采集系统信息与日志，主线程渲染 |
| 训练参数持久化 | ✅ 已实现 | 配置自动保存至 `res/train_models.config`，下次进入自动加载 |

---

## 快速开始

### 1. 编译

```bash
cmake --build build --config Release --target ai_cli
```

主程序产物：`build/bin/Release/ai_cli.exe`
配套工具（随主工程一并编译）：`build/bin/Release/tools/train_models.exe`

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

配置的训练参数会自动保存至 `res/train_models.config`（JSON 格式），下次进入训练配置时自动加载上次的值，无需从头配置。`device` 参数提供选择列表（`cpu` / `rhi-gl` / `rhi-dx`），无需手动输入。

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

---

## API 接口

### 模型训练

**POST `/tools/train_models`** — 提交训练任务（互斥：同一时间仅一个任务）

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

**GET `/tools/train_models_log?since=N`** — 增量获取训练结构化状态（实时广播）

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

### 其他 API

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/status` | 后端状态 |
| POST | `/api/vision` | 目标检测（模拟） |
| POST | `/api/chat` | LLM 对话（模拟） |
| POST | `/api/tts` | 语音合成（模拟） |
| GET | `/api/logs?level=INFO,WARN` | 日志查询 |
| POST | `/shutdown` | 关闭后端 |

---

## 目录结构

```text
examples/ai_cli/
├── main.cpp              # 主程序（后端 + 前端启动器 + 训练任务管理）
├── CMakeLists.txt        # 构建脚本（挂载 tools 子工程）
├── README.md             # 本文档
├── res/
│   └── main.html         # 网页界面（当前非重点，辅助入口）
└── tools/                # 独立编译的命令行工具集
    ├── CMakeLists.txt    # tools 独立 CMake 配置
    └── train_models.cpp  # 模型训练工具
```

编译后自动部署：
```text
build/bin/Release/
├── ai_cli.exe
├── res/
│   ├── main.html
│   └── audio/
└── tools/
    └── train_models.exe   # 输出至主程序生成目录下的 tools 子目录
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
- **训练任务互斥**：`TrainingState.running` 标志 + 全局互斥锁，保证同一时间仅一个训练任务
- **训练 IPC**：服务端经 `file` 定位 `tools/train_models(.exe)` → `ProcessPipe` 拉起 → 输出回调逐行解析 → 写回线程安全状态库
- **日志派生解析**：解析 `[train][start/epoch/done/error]` 结构，自动派生 `progress_percent`、`best_accuracy` 等依赖字段
- **实时广播**：前端轮询 `GET /tools/train_models_log?since=N` 增量拉取并实时展示
- **前端退出策略**：默认退出自动关闭后端；`--persist` / 菜单切换可保留后端常驻

---

## 后续阶段

| 阶段 | 目标 |
|------|------|
| 训练增强 | tools 支持真实数据集加载、多模型结构、模型权重持久化 |
| Phase 2 | 接入 `AI/network` YOLO 检测，替换 vision 模拟数据 |
| Phase 3 | 接入 `AI/client` LLM 多后端 |
| Phase 4 | 接入 `AI/client` TTS 服务 |

---

## 许可

本示例为 My_lib 项目的一部分，遵循项目整体许可协议。