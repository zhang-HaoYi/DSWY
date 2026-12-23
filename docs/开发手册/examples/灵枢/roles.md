# examples / 灵枢 · roles —— 角色接缝与人读排版分册

> **定位**：六个角色（launcher / server / forward / stop / run / tui）的接缝层，加上前端协议辅助与业务命令的人读排版展示层。main.cpp 只做分发，全部角色行为落在本目录。
> 模块文件：`examples/灵枢/src/roles/role_launcher.h/.cpp`、`role_server.h/.cpp`、`role_forward.h/.cpp`、`role_stop.h/.cpp`、`role_run.h/.cpp`、`role_tui.h/.cpp`、`run_chat.h/.cpp`、`interruptible_line_reader.h`、`cleanup_guard.h`、`job_object_guard.h/.cpp`、`frontend_protocol.h/.cpp`、`reply_format.h/.cpp`、`stage_placeholder.h/.cpp`
> 职责：角色入口接缝；探活/拉起/转发/停机的协议搬运；`--run` 后端 v1 客户端会话与可中断读；成功结果的人读排版。
> 交叉：协议细节 [server.md](./server.md)、[frontend.md](./frontend.md)；解析 [cli.md](./cli.md)。

## 目录

- [1 角色接缝表](#1-角色接缝表)
- [2 frontend_protocol](#2-frontend_protocol)
- [3 reply_format（T9 人读排版）](#3-reply_formatt9-人读排版)
- [4 测试与易错点](#4-测试与易错点)
- [5 run_session：--run 交互循环与 Ctrl+C](#5-run_session--run-交互循环与-ctrlc)
- [6 role_tui：--TUI 终端界面角色（T3）](#6-role_tui--tui-终端界面角色t3)

## 1 角色接缝表

| 接缝函数 | 触发 | 行为概要 |
|---------|------|---------|
| `run_launcher(opts)` | 无参 | 读 ctl/config 端口探活 → 未就绪重入自身 `--server`（ProcessPipe + detach + 就绪轮询）→ 就绪后 UI=ON 进占位接口 / OFF 打印后端地址退出 0；重复启动探活命中不重复拉起 |
| `run_server(opts)` | `--server` | 后端常驻：核心三端点 + `/api/resource/*` 旁路 + `/lingshu/v1/*` 五端点 + 外部钩子安装 + ctl + config + 业务路由 + 30s 增量扫描（详见 [server.md](./server.md)） |
| `run_business_command(opts)` | `#3-#8` | 读 ctl 取 port/token → POST /api/command → reply_format 人读排版打印 → 按退出码退出 |
| `run_task_query(opts)` | `--task` | 与 business 共用 `resolve_ctl_endpoint` 解析 port/token → 单次 GET /api/task → `format_task_snapshot` 展示运行中模型与任务列表即退；不轮询、不拉起后端 |
| `run_stop(opts)` | `--stop` | 读 ctl → 探活 → POST /admin/shutdown → 退 0；探活失败打印提示退 3，不拉起后端 |
| `run_session(opts)` | `--run` | 前端只作后端 v1 API 客户端：模型前置校验 → 探活/复用（缺失则重入 `--server` 拉起）灵枢后端 → 取 ctl 会话令牌 → `POST /lingshu/v1/chat/completions` 真流式交互 → 收尾只停本会话自启的后端（Ctrl+C 自动退出，详见 [§5](#5-run_session--run-交互循环与-ctrlc)） |
| `run_tui(opts)` | `--TUI` / `--tui` | 端口三档（与启动器同口径）→ 探活 → 未就绪重入自身 `--server`（拉起/就绪失败打印原因退 3）→ 就绪后进入全屏终端 TUI 主循环（`ui/lingshu_tui.h`，Esc/Ctrl+C 退出并恢复终端）；后端已运行则直接进入 |
| `stage_placeholder` | UI 占位 | LINGSHU_BUILD_UI=ON 的占位接口（下阶段声明式 UI 接入点） |

## 2 frontend_protocol

前端协议辅助层（方案 0.2 + 0.1 退出码映射的纯函数与 I/O 接缝，只做协议搬运，约束 C1）：

| API | 类型 | 说明 |
|-----|------|------|
| `launcher_resolve_port(ctl_valid, ctl_port, config_port)` | inline 纯函数 | 端口三档：ctl 端口 > config 端口 > 默认 8765 |
| `probe_health(port, timeout_ms=800)` | I/O | GET /health 并按 `service=lingshu` 契约校验，返回 healthy/wrong/unreachable |
| `spawn_self_server(port, error)` | I/O | 以 `--server --port N` 重入自身并 detach（网关 process.cpp 先例） |
| `wait_until_ready(port, attempts=50, interval_ms=100)` | I/O | 轮询 /health 等就绪 |
| `build_command_payload(cmd, args)` | inline 纯函数 | 组装 `{"cmd":"list","args":[…]}` |
| `parse_command_reply(body)` | inline 纯函数 | 解析 `{"code":0,"data":…}` / `{"code":N,"error":"msg"}`；非法一律 valid=false |
| `command_reply_exit_code(http_status, reply)` | inline 纯函数 | 非 200 或非法 → 3；code==0 → 0；code>0 透传；code<0 → 3 |
| `forward_command(port, token, cmd, args, …)` | I/O | POST /api/command（Bearer 原始令牌，不做 URL 编码） |
| `build_task_url(port)` | inline 纯函数 | GET /api/task 的 URL，I/O 侧与单测共用同一口径 |
| `parse_task_reply(body)` | inline 纯函数 | 解析 {"code":0,"data":{generated_at,running_models,tasks}}；非法/缺 code 一律 valid=false；`live_model_view` 与 `parse_live_model_view` 容错解析运行中模型（model/state/port/pid/run_token/last_access_at/idle_seconds） |
| `parse_download_progress(node)` / `parse_build_progress(node)` | inline 纯函数 | download 与 build 子对象容错读取，未知总量 -1，非对象 present=false |
| `download_percent(progress)` | inline 纯函数 | 优先协议 percent，否则按字节/文件折算并钳制 0-100，未知返回 -1 |
| `task_poll_decision(state, budget_exhausted)` | inline 纯函数 | queued/running 继续、succeeded 收口、failed/canceled 失败、预算耗尽或未知状态停止 |
| `task_reply_exit_code(http, reply)` / `install_task_id(data)` | inline 纯函数 | 退出码 3/业务码透传；install 响应 data 中取 task_id |
| `find_task(reply, task_id)` | inline 纯函数 | 快照中按 task_id 定位任务，未命中返回空指针 |
| `forward_task(port, token, reply, …)` | I/O | GET /api/task（Bearer 原始令牌，短读超时默认 5000ms，落在 2-10s） |
| `request_shutdown(port, token, …)` | I/O | POST /admin/shutdown（--stop 本地停机与 `--run` 收尾停自启后端共用，不经业务路由） |

## 3 reply_format（T9 人读排版）

`format_command_data(cmd, data_text)`（reply_format.cpp）：把后端 reply.data（JSON 文本）按命令排成固定模板的人读文本——

| cmd | 模板 |
|-----|------|
| list | 逐行列表 + 表头（模型名、类型/来源列） |
| show | 字段对齐块 |
| set / install / llama / search | 键值对齐、列表逐行 |
| 未知命令 | 回退通用键值块 |

辅助纯函数：`format_key_value_lines`（键左对齐补空格定宽）、`json_value_display`（字符串原样 / 数字整数化 / 布尔 true/false / null 缺省占位 `-` / 数组逗号分隔 / 对象紧凑 JSON）。data 缺字段或非法 JSON 一律显示占位，绝不抛出。

T5 新增 `format_task_progress(task_json)`：入参为 GET /api/task 的 data.tasks 单条任务对象 JSON 文本。llama 编译/下载与模型下载共用 download 字段，按协议 phase 字段做阶段文案映射（clone 克隆仓库、fetch 下载模型文件、build 编译等），字节换算复用 display_size，进度优先取协议 percent、否则按字节/文件折算；build 字段存在时追加编译阶段/进度/步数/末行。缺字段、非对象、非法 JSON 一律占位 `-`，绝不抛出。

`--task` 新增 `format_task_snapshot(const task_reply&)`：输出快照头（generated_at、运行中模型数、任务数）、运行中模型段（model/state/port/pid/last_access_at/idle_seconds，不显示 run_token）与任务列表段（逐条复用 `format_task_progress(view.raw_json)`）；空任务列表显示「当前无任务」，缺字段占位 `-`，绝不抛出。

**边界**：本模块只产出字符串，输出（std::cout）由调用方完成；失败路径（stderr）保持现有明确文案，不经本模块（约束 C1：只做展示映射，data 结构由后端定）。

## 4 测试与易错点

- 人读排版钉在 `tests/ling_shu/test_lingshu_reply_format.cpp`；前端协议钉在 `tests/ling_shu/test_lingshu_frontend.cpp`；`--task` 解析/互斥/帮助与快照展示钉在 `tests/ling_shu/test_lingshu_task_cmd.cpp`。
- 易错点：Bearer 令牌经 headers 原样设置（等价 TryAddWithoutValidation），含特殊字符的 token 不做 URL 编码；`--stop` 失败退 3（不是 2）——它是「停机目标不可达」而非参数矛盾。

## 5 run_session：--run 交互循环与 Ctrl+C

`role_run.cpp` 的 `run_session(opts)` 是本目录第 5 条接缝（§1 表末行）。T6 起它的定位是**后端 v1 API 客户端**（方案 §4 关键决策「所有权」，不得更改）：llama-server 进程、RunRegistry、资源闸门 acquire/release、任务 token 全归常驻后端，`--run` 与外部 `/v1/*` 都只是 API 客户端——本文件因此不再拉起 LlamaServer、不再登记 RunRegistry、不再走资源闸门、不再安装外部调控钩子。它按「前置校验 → 探活/复用或拉起后端 → 取 ctl 会话令牌 → 真流式交互 → 只停自启后端」推进；循环体抽在 `roles/run_chat.cpp`（`run_chat_loop`，外部依赖全部经 `run_chat.h` 的 `ChatIo` 注入），可中断的一行读抽在 `roles/interruptible_line_reader.h`。

### 5.1 主流程（role_run.cpp 顶部注释的 8 步）

| 步 | 内容 | 失败出口 |
|----|------|---------|
| 0 | 操作数与 socket 层：恰好 1 个模型名操作数（cli_parser 已保证，此处防御性兜底）+ `ensure_socket_layer()` | 缺操作数退 2 |
| 1 | config 就绪：`ensure_default_config`（失败不阻断，沿用既有范式）+ `load_config` | — |
| 2 | 运行参数：`load_runtime_params(exe_dir, model_name, …)`（T1 读 `config/model/<模型>/params.json`，未命中回内置默认；警告收集进 `param_warnings`） | — |
| 3 | 启动计划（**只读前置校验**）：`build_run_launch_plan(model_name, cfg.models_dir, params, 0, …, context_budget_tokens)`——定位模型目录、挑权重 gguf、固定内参；末参 `context_budget_tokens` 取自该模型 `params.json`（缺文件 0 = 不限，由 `role_run.cpp` 从 `params` 解析，不再读 `cfg`）。**llama 端口固定传 0**（端口归后端分配），闸门判定也已在后端 v1 侧（四参 `predict_requirement` + 模型侧预算，缺参数文件回落 config.json 兜底） | 按 `plan_exit`（1 = 模型/gguf 未找到） |
| 4 | 后端复用或拉起：`ctl_usable(exe_dir, 0, …)` 命中且 `/health` 健康 → 复用（`--port` 与 ctl 端口不同则打印「复用该实例（--port N 被忽略）」）；ctl 不可用 → 显式 `--port` 或 `launcher_resolve_port` 上 `probe_health` 健康即复用且不接管；否则 `spawn_self_server` + `wait_until_ready`（100 × 100ms）并置 `spawned_backend = true` | 拉起/就绪失败退 3（自启未就绪也收掉，不留残进程） |
| 5 | ctl 会话令牌：`ctl_usable(exe_dir, backend_port, …)` 取 `CtlInfo.token` | `v1_auth = true` 且取不到 → 明确报错退 3（**鉴权不绕过**）；`v1_auth = false` → 提示按匿名访问 |
| 6 | 交互循环接线：`SetConsoleCtrlHandler`（handler 只置位 `g_run_interrupted`）+ `InterruptibleLineReader` + `ChatIo`（`process_alive` = 后端 `/health` 探活；`stream_transport` = `make_stream_socket_transport()`；history 字符预算 = `history_char_budget(effective_context_tokens(params, gguf 上限))`）→ `run_chat_loop(model_name, backend_port, params, chat_io, history_budget_chars, ctl_token)` | — |
| 7 | 统一收尾 + 退出摘要：见 §5.3 | — |

### 5.2 请求、流式与 history 滑窗

- **请求**：`POST 127.0.0.1:<后端端口>/lingshu/v1/chat/completions`（`run_chat.cpp` 的 `kBackendChatPath`），请求体 `{"model":…,"messages":[全量历史 + 本轮 user],"stream":true,"max_tokens":…,"chat_template_kwargs":{"enable_thinking":false}}`；`bearer_token` 非空时附 `Authorization: Bearer <ctl 会话令牌>`（C11，与任务 token 严格分离）。`max_tokens` 由 `context_length` 推导（取 context/2，钳制 256–1024），流式请求超时 120s。`model` 取值顺序：`--run` 操作数 → params 的 `model` 键 → 占位名 `ling-shu-local`（仅测试注入场景出现）。
- **流式读法（C8）**：只用 `comm::llama::make_stream_socket_transport()` 读 SSE，禁 http_client（chunked 4096 静默截断缺陷）；结束判定只依据 SSE 事件边界（`done` 事件 / 传输层返回），**绝不依赖 EOF**；每轮结束无条件补一个换行收口。
- **错误载荷分类**（`classify_sse_payload`）：带 `choices` 数组 → 正文增量，`extract_stream_delta` 输出 `content`（`reasoning_content` 只在内存累计、默认折叠不显示）；JSON 字符串（闸门拒绝、未授权等）、带 `error` 字段的对象（中继失败）、裸文本 → 按 `[本轮失败] <文本>` 走 err 通道；`[DONE]`、空载荷与无害对象（如 usage 统计）→ 忽略。失败轮不写历史；连续 ≥3 轮失败追加「[提示] 已连续 N 轮失败…」；`process_alive()` 为假 → 打印 `[会话] 灵枢后端进程已退出…` 并结束循环。
- **history 滑窗（C12）**：`std::vector<HistoryTurn>` 只在前端内存，后端不保存对话历史；每轮**成功**回复后追加 user/assistant 一轮，下一轮请求全量带上；裁剪先按轮数砍最旧（`cil_max_history`，默认 8），再按字符预算砍最旧。字符预算由 `history_char_budget` 按 1.5 字节/token 推导，token 数走 `effective_context_tokens`（显式且非内置 4096 的 `context_length` 优先 → gguf 上限 → 4096 兜底）。

### 5.3 退出方式与统一收尾

| 方式 | 行为 |
|-----|------|
| 输入 `exit` / `quit` / `/bye`（大小写不敏感） | 本轮不再发出任何请求，直接退出循环 |
| Ctrl+C | 打印中断提示后**自动退出**，无需再按回车（见 §5.5） |
| stdin 关闭（EOF） | 静默按用户退出处理 |
| 后端 `/health` 不存活 | 打印 `[会话] …` 后结束循环 |

三条退出路径最终都汇到同一个 `cleanup()`（T7 引入、`CleanupGuard` 兜底、幂等 `cleaned_up` 标志），收尾只有一件事：**停掉本会话亲自拉起的后端**。

- `spawned_backend == true` 才调 `stop_spawned_backend(port, token, exe_dir)`：`POST /admin/shutdown`（Bearer ctl 令牌，与 `--stop` 同一端点）→ 轮询 `/health` 消失（100 × 100ms，10s 上限）→ 轮询 `run_registry.json` 的 `v1-jit-session` 条目清空（150 × 100ms，15s 上限，条目清空即证明后端退出链已收掉 llama）。任一步失败只打印提示并给出 `ling_shu --stop` 补救；取不到 ctl 令牌同样只提示。**任何失败路径都绝不按端口扫杀进程**（C6）。
- 复用的实例一律不动：退出摘要打印「复用的后端保持运行」；自启实例打印「本会话拉起的后端已停机」。
- 退出码（C3）：0 正常；3 = 后端拉起/就绪失败、`v1_auth` 下取不到 ctl 令牌；1/2 由前置校验按既有语义透传。

### 5.4 T11 强杀兜底在 T6 后的状态

`CleanupGuard` 只覆盖正常栈展开（析构即停掉自启后端，任何非 `std::exception` 异常被顶层 `catch (...)` 吞掉也不会漏）。T11 当时为 `--run` 补的两道强杀兜底——Job Object 收管（`roles/job_object_guard.h/.cpp`）与启动期 `RunRegistry::prune_dead_entries`——对象是 `--run` **自己拉起的** llama-server；T6 把 llama 与注册表移交常驻后端后，`run_session` 已无子进程可收管、无条目可登记，两处**不再被生产链调用**（源码树内无其他调用点），实现与单测原样保留（`tests/ling_shu/test_lingshu_job_object.cpp`、`tests/ling_shu/test_lingshu_registry.cpp` 的 `prune_dead_entries`），登记为遗留观察项。

强杀/崩溃的兜底语义改由后端承担：llama 由后端 jit 拉起并登记（`note = "v1-jit-session"`，见 [v1_api.md](./v1_api.md) §3、[external_memory.md](./external_memory.md) §7），回收路径是后端退出链、`model_ttl` 空闲卸载、`POST /api/resource/unload`（按任务 token，[external_memory.md](./external_memory.md) §6）与 `POST /api/resource/release`。`--server` 的 `g_running` → `http_server.stop()` 唯一停机链不动（C5）。

### 5.5 Ctrl+C 为什么现在能立刻退出（T8 修掉 T7 遗留④）

`SetConsoleCtrlHandler` 注册的 `on_console_ctrl` 只能置位 `std::atomic<bool> g_run_interrupted`。而主线程此前直接阻塞在同步的 `std::getline(std::cin, line)` 上——标志变化**不会**让一个已经卡在 stdin 上的阻塞读返回，于是按 Ctrl+C 后必须再敲一次回车，循环才有机会看到标志。

现在的读路径（`interruptible_line_reader.h`）：

- 一个**一次性后台线程**独占 `std::getline(std::cin, line)`，每读到一行就 push 进 `mutex + condition_variable` 保护的队列；读到 EOF 置 `eof` 哨兵并 notify；
- 注入给 `ChatIo::read_line` 的 lambda 以 `kPollIntervalMs = 50` 的粒度 `wait_for` 轮询，判定顺序为**中断标志优先** → 有行出队返回 true → EOF 返回 false → 继续等；
- 因此 Ctrl+C 后约 50–100ms `read_line` 即返回 false，`run_chat_loop` 在 `if (!io.read_line(line))` 分支里看到 `interrupted` 已置位，补打 `[中断] 收到 Ctrl+C，正在退出会话` 后退出（文案与循环顶部「标志已置位则不再读」那条一致，两条路径不会重复打印）；
- 读取线程 `detach`，**绝不 join**：join 一个仍阻塞在 stdin 上的线程会把退出重新卡住。代价是进程退出时可能残留一个 detach 线程阻塞在 stdin 上，这是刻意接受的——它不写任何输出、不碰 registry / llama-server / 资源闸门。

**编码口径不变**：仍然只用 `std::getline` 读原始字节流，没有改成 `ReadConsoleW` 自读一行（那要自己实现 UTF-16→UTF-8、回显、提示串时序，风险远大于收益），中文输入行为与 T7 完全一致。

### 5.6 测试

Ctrl+C 语义在无终端环境下这样证明（真实 stdin + 真 Ctrl+C 无法自动化复现）：

- `interrupt_flag_exits_immediately`：标志预置位 → 循环顶部直接退出，覆盖「标志已置位就不再读」；
- `interruptible_reader_aborts_blocked_read`：把阻塞读换成永远阻塞的内存假 stdin，150ms 后置位标志，断言 `read_line` 返回 false 且耗时在 100–1000ms 之间；
- `interruptible_reader_lines_then_eof`：假 stdin 推入两行后关闭，验证「先出队两行、第三次 EOF」，保证队列可被逐轮消费干净、不泄漏跨轮状态；
- `interrupt_during_read_line_notifies_and_exits`：真实 `run_chat_loop` + 阻塞假 stdin，读期间置位，断言退出码 0、**未发出任何** `/lingshu/v1/chat/completions` 请求、输出恰好是 `>>> ` + 中断提示。

T6 起 `--run` 分两层钉住（均在 `tests/ling_shu/`）：

| 文件 | 覆盖 |
|------|------|
| `test_lingshu_run_e2e.cpp` | 注入内存 IO + 进程内假 SSE 服务器：多轮流式、事件边界结束、退出指令不发请求、流错误恢复与连续失败提示、后端已死结束会话、history 滑窗（`history_sliding_window_configurable` / `history_char_budget_from_caller`）、Bearer 附与不附两态（`bearer_token_sent_as_authorization_header`）、后端错误载荷两形态（`backend_error_payload_reported`：闸门 JSON 字符串 + 裸文本）、Ctrl+C 四用例（上表） |
| `test_lingshu_run_api.cpp`（T6 新增） | `run_chat_loop` 生产代码 → **真实后端 v1 路由**（`stream_route` + 中继）→ 进程内 llama 桩：`stream_multi_turn_through_backend`（多轮流式、前端 history 逐轮携带、桩收到 llama 端点路径）、`v1_auth_true_requires_bearer`（匿名被拒且不打到 llama）、`backend_reject_surfaces_to_client`（jit=0 拒绝经 SSE 透出） |

进程级端到端（独立端口，非 8765 保护区）由 T9 终查复跑，见检查点。过滤器为等号形式 `--debug_filter=lingshu_run_e2e.interrupt_during_read_line_notifies_and_exits`（空格形式会被当未知参数而跑全部用例）。

## 6 role_tui：--TUI 终端界面角色（T3）

`roles/role_tui.h/.cpp` 的 `run_tui(opts)` 是本目录第 6 条接缝（§1 表倒数第二行）。它是 T3 新增的**终端 TUI 角色**，就绪链与 `run_launcher` 完全同口径，差别只在就绪后的去向：进全屏终端 TUI，而不是打印后端地址退出 0。

| 步 | 内容 | 失败出口 |
|----|------|---------|
| 1 | 取 exe 目录（`file::get_executable_path().parent_path()`，UTF-8 经 `path_text` 的 `to_utf8`） | — |
| 2 | 端口三档：`ctl_usable(exe_dir, 0, …)` → `load_config` → `launcher_resolve_port`（ctl 端口 > config 端口 > 默认 8765，与 launcher/stop/forward/run 共用同一 inline 纯函数） | — |
| 3 | 探活 `probe_health(port, 800)`（GET /health，契约 200 + status=ok + service=lingshu） | 健康 → 走第 5 步（后端已运行，直接进入） |
| 4 | 不健康 → `spawn_self_server(port, …)` 重入自身 `--server --port N`（detach）→ `wait_until_ready(port, 50, 100, …)` | 拉起失败或就绪超时：打印人读原因**退 3** |
| 5 | `lingshu_tui_run(exe_dir, port)` 进入 TUI 主循环（[tui.md](./tui.md)） | 正常退出 0 |

**边界与约束**：

- **不受 LINGSHU_BUILD_UI 管辖（方案 C1）**：本角色与 `ui/lingshu_tui.*` 不被该宏包裹、无 TUI 专属 CMake 选项；该宏仍只管无参启动器的 `ui_placeholder` 占位接口，无参启动器行为不变。
- **只依赖控制台 VT 输出与原始输入（方案 C10）**：不 include 任何窗口/声明式 UI 头，无 GUI、显示服务器依赖；链接 `mylib_UI` + `mylib_ui_terminal`（经 `mylib_UI` 传递 `mylib_message/mylib_config/mylib_rhi`）。
- **不接受 `--port`**：端口一律走 config 三档（解析期 4a 现有规则即拦下，退 2）。
- **退出路径只用 std::cout/std::cerr（约束 C2）**，不经 MES；TUI 主循环退出时由 RAII 恢复终端（原始模式、颜色、光标）。
- 与 `--server`/`--stop`/`#3-#8`/`--run` 全部互斥（解析期退 2，见 [cli.md](./cli.md) §3）。

**测试**：解析与互斥钉在 `tests/ling_shu/test_lingshu_tui.cpp`（已注册 CTest）；拉起失败退 3 与「后端已运行直接进入」两条角色链由人工/进程级验证记录在 T3 检查点，TUI 主循环本身不做自动化 UI 测试。

