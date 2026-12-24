# examples / 灵枢 · frontend —— 前端路径分册

> **定位**：非 `--server` 的全部前端路径：入口分发（main.cpp）、无参启动器、业务命令转发、--stop 本地停机、`--run` 本地运行会话（后端 v1 API 客户端）。前端是临时进程，只做协议搬运与展示。
> 模块文件：`examples/灵枢/src/main.cpp`、`roles/role_launcher.cpp`、`role_forward.cpp`、`role_stop.cpp`、`role_run.cpp`、`run_chat.cpp`、`interruptible_line_reader.h`、`frontend_protocol.*`、`reply_format.*`、`ui/ui_placeholder.*`
> 职责：argv UTF-8 归一、角色分发、探活/拉起/就绪轮询、转发与人读排版、停机、`--run` 会话与流式读、UI 分支占位。
> 交叉：协议纯函数 [roles.md](./roles.md)、后端 [server.md](./server.md)、解析 [cli.md](./cli.md)。

## 目录

- [1 入口 main.cpp](#1-入口-maincpp)
- [2 无参启动器](#2-无参启动器)
- [3 业务命令转发与 --stop](#3-业务命令转发与---stop)
- [3.1 install 异步任务轮询（T5）](#31-install-异步任务轮询t5)
- [3.2 --task 一次性任务快照查询](#32---task-一次性任务快照查询)
- [3.3 TUI 页面接缝（T7）](#33-tui-页面接缝t7)
- [3.4 T10C 量化变体命令协议](#34-t10c-量化变体命令协议)
- [4 --run 本地运行会话（T6：后端 v1 客户端）](#4---run-本地运行会话t6后端-v1-客户端)
- [5 UI 分支（C4）](#5-ui-分支c4)
- [6 C1 边界与易错点](#6-c1-边界与易错点)

## 1 入口 main.cpp

- Windows argv 经 `CommandLineToArgvW` 转全 UTF-8 再解析（窄 argv 走系统 ANSI，中文路径/操作数会失真）；argv[0]（exe 路径）剔除后才交给 `parse_cli`。
- 控制台先 `SetConsoleCP`/`SetConsoleOutputCP(CP_UTF8)`（/utf-8 编译 + 退出路径只用 std::cout/cerr，不切页中文乱码）。
- 顶层 catch：任何未捕获异常只打印并返回 3，绝不让异常逃出 main（逃逸触发 std::terminate → 0xC0000409）。
- 分发表：`none` → run_launcher；`server` → run_server；`cmd_stop` → run_stop；`cmd_run` → run_session（T6：只作后端 v1 客户端，绝不落到 `run_business_command`——那会 POST `/api/command`「run」，违 C1）；`cmd_task` → run_task_query（单次 GET /api/task）；其余 → run_business_command。

## 2 无参启动器

`run_launcher`（方案 0.1 #1，T7）：

1. 探活：读 exe 旁 lingshu.ctl（取 port/token）→ GET /health（`service=lingshu` 契约校验）；ctl 缺失按 config port 尝试（端口三档见 [roles.md](./roles.md) §2）。
2. 探活命中：不重复拉起后端（重复启动语义）。
3. 均失败：ProcessPipe 重入自身 `--server --port N` + detach + 50×100ms 就绪轮询。
4. 就绪后：LINGSHU_BUILD_UI=ON 进 UI 占位接口；OFF 打印后端地址退出 0。

## 3 业务命令转发与 --stop

- `run_business_command`（#3-#8）：读 ctl 取 port/token → `forward_command`（POST /api/command，Bearer 原始令牌）→ `format_command_data` 人读排版打印 → `command_reply_exit_code` 映射退出（非 200/非法 → 3；code==0 → 0；code>0 透传；code<0 → 3）。
- `run_stop`（--stop，用户裁定追加、推翻原方案 §3「不加 --stop」）：读 ctl → 探活命中 → POST /admin/shutdown → 退 0；探活失败（无 ctl / 后端未起）打印明确提示退 3，不拉起后端。

### 3.1 install 异步任务轮询（T5）

install 的 POST /api/command 响应 data 带 task_id 时进入轮询；不带 task_id 时按旧同步后端直接走 `format_command_data` 展示，保持兼容。

| 项 | 口径 |
|----|------|
| 触发 | cmd=install 且 reply.data.task_id 非空且 code=0；其它命令不轮询 |
| 轮询请求 | GET /api/task，Bearer ctl 令牌原样进 headers（不做 URL 编码），复用 send(req) |
| 节奏 | 10s 一次，单次 GET 读超时 5s（2-10s 区间），避免慢请求吃掉总预算 |
| 总预算 | 40 分钟（steady_clock）；耗尽停止、退 3，并提示后端同指令去重、重发相同 install 可续接同一任务 |
| 进度展示 | format_task_progress 输出任务、目标、状态、阶段、进度、文件、字节、编译阶段；文本无变化不重复打印；std::cout + flush |
| 完成态 | state=succeeded：task.result 走 format_command_data(cmd, result) 汇入既有结果展示，退 0 |
| 失败态 | state=failed/canceled：stderr 打印 task.error，退 3 |
| 异常 | HTTP 非 200 / 协议错 / 任务不在快照 / 状态未知 / 后端不可达：退 3；GET 响应 code>0 业务码透传 |
| C1 | 只读协议字段做搬运与展示映射，不按模型名分流业务、不写 config、不访问魔搭/GitHub |

### 3.2 --task 一次性任务快照查询

`run_task_query`（`roles/role_forward.cpp`）与 `run_business_command` 共用文件内静态辅助 `resolve_ctl_endpoint` 解析 port/token（保持既有 `ensure_default_config` / `ctl_usable` / `launcher_resolve_port` / `probe_health` 口径），随后只发一次 GET /api/task：

| 项 | 口径 |
|----|------|
| 请求 | `forward_task`（GET /api/task，Bearer 原始令牌，短读超时 5000ms），单次、不轮询、不重试、不拉起后端 |
| 退出码 | `task_reply_exit_code`：HTTP 非 200 或非法协议退 3；code==0 退 0；code>0 透传；code<0 退 3；ctl/后端不可达退 3 |
| 展示 | `format_task_snapshot(reply)`：快照头（generated_at、运行中模型数、任务数）、运行中模型段（model/state/port/pid/last_access_at/idle_seconds，不显示 run_token）、任务列表段逐条复用 `format_task_progress(view.raw_json)`；空任务列表显示「当前无任务」，缺字段占位 `-` 不抛出 |
| C1/C2 | 仅协议搬运与展示映射；退出路径只用 std::cout/std::cerr，不走 MES |

### 3.3 TUI 页面接缝（T7）

TUI 模型服务页与对话页只复用本册既有接缝，不新增协议、不新增端点（页面细节见 [tui.md](./tui.md) 第 12 章）：

| 页面动作 | 接缝 | 口径 |
|----------|------|------|
| 状态回读、对话前探活 | `probe_health` | 一次性 GET /health，不轮询；整屏状态条仍显示入口探活口径 |
| 启动后端 | `spawn_self_server` + `wait_until_ready` | 与第 2 章同口径：重入自身 `--server --port N`，50×100ms 就绪轮询 |
| 停止后端 | `request_shutdown` | 与 `--stop` 同口径：POST /admin/shutdown，Bearer ctl 令牌，永不拉起后端 |
| 模型清单与命令通道自检 | `forward_command` | cmd=list 取 data.models；按 `command_reply` 展示业务码与错误 |
| 对话 | `comm::llama::make_stream_socket_transport()` | 只作后端 v1 客户端（第 4 章与 v1_api.md 同口径），前端内存保存对话 history（C12） |
| ctl 令牌 | `ctl_usable` | 读取侧校验（PID 存活 + 端口匹配），令牌原样进 Authorization |

- Server Logs 口径：本册端点面（server.md 第 1 章）没有日志读取端点，TUI 模型服务页的 Server Logs 降级为页内只读操作记录，不读 log/ 文件、不轮询；tasks 与 running_models 的轮询展示归 T5 的全局下载覆盖层（tui.md 第 11.3 节），TUI 页面不自建 GET /api/task 轮询。
- C1：页面侧只做协议搬运与展示映射——不写 config、不扫模型目录（模型清单取自后端 cmd=list 响应）、不访问魔搭/GitHub、不落任何文件系统业务操作。

### 3.4 T10C 量化变体命令协议

搜索页的变体清单与按变体下载继续复用 `forward_command`（POST /api/command，不新增端点、不新增 CLI 命令），遵守 C1 与「搜索页不轮询 /api/task」裁定：

| 动作 | 请求 | 响应与页面处理 |
|------|------|----------------|
| 取变体清单 | `cmd=variants, args=[repo_id]`（同步命令，不进任务队列） | `code=0` 时 data 为 `{repo_id, variants:[{path, size, quant}]}`，由 `parse_variants_data` 解析并按 `format_variant_line` 展示；`code!=0` 只把 error 写进状态行，不阻断 README 渲染；页面状态按 repo_id 缓存，后端另有 `%TEMP%/lingshu/variants` 缓存，重复打开 0 网络 |
| 按变体下载 | `cmd=install, args=[repo_id, variant_path]`（异步任务，回 task_id） | `install_command_args` 组装参数；未选变体仍发 `[repo_id]`，与既有 6 个 CLI 业务命令及开关矩阵等价；页面只按响应回显「下载已开始（…，task …），Ctrl+D 查看进度」，进度归 Ctrl+D 覆盖层轮询 |

## 4 --run 本地运行会话（T6：后端 v1 客户端）

`run_session`（`examples/灵枢/src/roles/role_run.cpp`，分发见 §1）是前端路径里唯一进交互循环的角色：不经 `/api/command`、不拉起 llama-server、不走资源闸门、不登记 RunRegistry——这些全归常驻后端，它只作后端 v1 API 客户端（所有权裁定）。完整主流程与收尾见 [roles.md](./roles.md) §5；本册只记前端侧四个面：

| 面 | 口径 |
|----|------|
| 后端获取 | `ctl_usable`（exe 旁 `lingshu.ctl`）命中且 `/health` 健康 → 复用；`--port` 与已有实例不同只打印「被忽略」不报错 → 否则显式 `--port` 或 config 端口探活（健康即复用且不接管）→ `spawn_self_server` 重入自身 `--server` + `wait_until_ready`（100 × 100ms） |
| 流式读法 | 每轮 `POST 127.0.0.1:<后端端口>/lingshu/v1/chat/completions`（`stream:true`，`v1_auth=1` 时附 `Authorization: Bearer <ctl 令牌>`）；只用 `comm::llama::make_stream_socket_transport()` 逐事件读 SSE（C8 禁 http_client），结束只依事件边界（done / 传输层返回）不等 EOF；每轮结束无条件补一个换行 |
| 错误载荷分类 | `classify_sse_payload` 把每个 `data` 载荷分三类：带 `choices` 数组 → 正文增量逐 token 输出；JSON 字符串 / 带 `error` 字段的对象 / 裸文本 → 后端错误，按 `[本轮失败] <文本>` 走 stderr；`[DONE]`、空载荷与无害对象 → 忽略。连续 ≥3 轮失败追加提示；`/health` 探活判定后端已死则打印 `[会话] …` 结束循环 |
| history 滑窗（C12） | `std::vector<HistoryTurn>` 前端内存态，后端不保存对话历史：**成功**轮才追加 user/assistant 一轮，下一轮全量带上；裁剪先按轮数（`cil_max_history`，默认 8）再按字符预算（`history_char_budget`，由 `effective_context_tokens` 推导）；失败轮不进历史 |

- 退出：`exit` / `quit` / `/bye`、Ctrl+C（`InterruptibleLineReader` 置位后 ~50-100ms 返回，见 [roles.md](./roles.md) §5.5）、stdin EOF、后端 `/health` 不存活。
- 收尾只停**本会话亲自拉起**的后端（`POST /admin/shutdown` + 轮询），复用的实例保持运行；全程绝不按端口扫杀进程（C6）。
- 探活、拉起、就绪轮询与停机全部复用 §2/§3 的 `probe_health` / `spawn_self_server` / `wait_until_ready` / `request_shutdown` 接缝，未新增协议。

## 5 UI 分支（C4）

- `LINGSHU_BUILD_UI` 默认 OFF；ON 时 `examples/灵枢/src/ui/ui_placeholder.cpp` 收进源列表并加编译定义。
- UI 分支只可能落在无参路径：带命令（#3-#8、`--run`）与 --server 启动一律不进 UI。
- **`--noui` / `--no_ui` / `--no-ui` 三别名（T7）**：任一命中即 `CliOptions.no_ui = true`，`run_launcher` 里 `if (!opts.no_ui) enter_ui_placeholder();`——拉起后端后跳过 UI 循环；三别名不是启动模式、不参与互斥矩阵，与任意模式并存（非启动器模式无效果）；无 UI 编译（默认 OFF）下整条分支不存在，三别名零副作用。
- 本阶段为占位接口（`stage_placeholder`），本体待下阶段声明式 UI 接入；两配置均须编译绿。

## 6 C1 边界与易错点

**前端禁止**（C1 检查面）：写 config.json、扫描模型目录、访问魔搭/GitHub、clone/构建 llama、任何文件系统业务操作——前端源文件 grep 不得出现上述调用。

易错点：

- `parse_cli` 只收 argv[1..]，exe 路径不剔除会被当成位置操作数污染角色判定。
- 转发请求的令牌原样进 headers（不做 URL 编码、不额外校验）。
- `--stop` 后端未起退 3 而非 2（停机目标不可达 ≠ 参数矛盾）；--stop 永不拉起后端。
- 退出路径不走 MES（0xC0000409 规避）；探活失败 detail 是人读原因，直接进 std::cout。
- `--run` 的只读例外：它会读 config、读 `lingshu.ctl`，并按模型名做**只读**的目录/权重定位（`build_run_launch_plan`，与后端同一纯函数），但不写 config、不扫全量模型清单、不联网、不拉起 llama——C1 禁止的是副作用面（写 config、模型扫描清单、魔搭/GitHub、clone/构建），不是只读路径解析。
