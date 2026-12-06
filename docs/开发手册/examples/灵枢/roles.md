# examples / 灵枢 · roles —— 角色接缝与人读排版分册

> **定位**：五个角色（launcher / server / forward / stop / run）的接缝层，加上前端协议辅助与业务命令的人读排版展示层。main.cpp 只做分发，全部角色行为落在本目录。
> 模块文件：`examples/灵枢/src/roles/role_launcher.h/.cpp`、`role_server.h/.cpp`、`role_forward.h/.cpp`、`role_stop.h/.cpp`、`role_run.h/.cpp`、`run_chat.h/.cpp`、`interruptible_line_reader.h`、`cleanup_guard.h`、`frontend_protocol.h/.cpp`、`reply_format.h/.cpp`、`stage_placeholder.h/.cpp`
> 职责：角色入口接缝；探活/拉起/转发/停机的协议搬运；`--run` 会话循环与可中断读；成功结果的人读排版。
> 交叉：协议细节 [server.md](./server.md)、[frontend.md](./frontend.md)；解析 [cli.md](./cli.md)。

## 目录

- [1 角色接缝表](#1-角色接缝表)
- [2 frontend_protocol](#2-frontend_protocol)
- [3 reply_format（T9 人读排版）](#3-reply_formatt9-人读排版)
- [4 测试与易错点](#4-测试与易错点)
- [5 run_session：--run 交互循环与 Ctrl+C](#5-run_session--run-交互循环与-ctrlc)

## 1 角色接缝表

| 接缝函数 | 触发 | 行为概要 |
|---------|------|---------|
| `run_launcher(opts)` | 无参 | 读 ctl/config 端口探活 → 未就绪重入自身 `--server`（ProcessPipe + detach + 就绪轮询）→ 就绪后 UI=ON 进占位接口 / OFF 打印后端地址退出 0；重复启动探活命中不重复拉起 |
| `run_server(opts)` | `--server` | 后端常驻：三端点 + ctl + config + 业务路由 + 30s 增量扫描（详见 [server.md](./server.md)） |
| `run_business_command(opts)` | `#3-#8` | 读 ctl 取 port/token → POST /api/command → reply_format 人读排版打印 → 按退出码退出 |
| `run_stop(opts)` | `--stop` | 读 ctl → 探活 → POST /admin/shutdown → 退 0；探活失败打印提示退 3，不拉起后端 |
| `run_session(opts)` | `--run` | 全链路拉起：模型解析 → 资源闸门 → llama-server → 运行注册表 → 交互循环 → 统一收尾（Ctrl+C 自动退出，详见 [§5](#5-run_session--run-交互循环与-ctrlc)） |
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
| `request_shutdown(port, token, …)` | I/O | POST /admin/shutdown（--stop 本地停机用，不经业务路由） |

## 3 reply_format（T9 人读排版）

`format_command_data(cmd, data_text)`（reply_format.cpp）：把后端 reply.data（JSON 文本）按命令排成固定模板的人读文本——

| cmd | 模板 |
|-----|------|
| list | 逐行列表 + 表头（模型名、类型/来源列） |
| show | 字段对齐块 |
| set / install / llama / search | 键值对齐、列表逐行 |
| 未知命令 | 回退通用键值块 |

辅助纯函数：`format_key_value_lines`（键左对齐补空格定宽）、`json_value_display`（字符串原样 / 数字整数化 / 布尔 true/false / null 缺省占位 `-` / 数组逗号分隔 / 对象紧凑 JSON）。data 缺字段或非法 JSON 一律显示占位，绝不抛出。

**边界**：本模块只产出字符串，输出（std::cout）由调用方完成；失败路径（stderr）保持现有明确文案，不经本模块（约束 C1：只做展示映射，data 结构由后端定）。

## 4 测试与易错点

- 人读排版钉在 `tests/ling_shu/test_lingshu_reply_format.cpp`；前端协议钉在 `tests/ling_shu/test_lingshu_frontend.cpp`。
- 易错点：Bearer 令牌经 headers 原样设置（等价 TryAddWithoutValidation），含特殊字符的 token 不做 URL 编码；`--stop` 失败退 3（不是 2）——它是「停机目标不可达」而非参数矛盾。

## 5 run_session：--run 交互循环与 Ctrl+C

`role_run.cpp` 的 `run_session(opts)` 是本目录第 5 条接缝（§1 表末行）：与其余四条不同，它依赖真实的模型门控、资源闸门与 llama-server 子进程，属于「全链路拉起的交互角色」。它按「模型解析 → 闸门 → 拉起 llama-server → 登记运行注册表 → 等就绪 → 交互循环 → 统一收尾」推进；循环体抽在 `roles/run_chat.cpp`（`run_chat_loop`，外部依赖全部经 `run_chat.h` 的 `ChatIo` 注入），可中断的一行读抽在 `roles/interruptible_line_reader.h`。

交互循环直连 llama 端口的 `POST /v1/chat/completions`（不再走原始续写端点 `/completion`），请求体带 `messages` 全量历史、`stream:true` 与 `chat_template_kwargs.enable_thinking=false`；多轮 history 由前端 `run_chat_loop` 自身在内存维护（成功轮追加 user/assistant 一轮，按轮数与文本长度裁剪最旧轮次），不经后端 `/api/command`。T10b 起轮数上限取 `cil_max_history`（默认 8）；文本预算由有效上下文 token 数 × 1.5 字节/token（UTF-8 中文偏保守估算）推导：context_length 显式设置（非默认 4096）优先，否则兜底引用 gguf 模型的最大上下文，两者都缺才回落 4096。`reasoning_content` 默认折叠不显示，只留结构供测试断言。

### 5.1 会话内的退出方式

| 方式 | 行为 |
|-----|------|
| 输入 `exit` / `quit` / `/bye`（大小写不敏感） | 本轮不再发出 `/v1/chat/completions` 请求，直接退出循环 |
| Ctrl+C | 打印中断提示后**自动退出**，无需再按回车（见 5.2） |
| stdin 关闭（EOF） | 静默按用户退出处理 |
| llama-server 进程已死 | 打印 `[会话] …` 后结束循环 |

三条退出路径最终都汇到同一个 `cleanup()`（T7 引入、`CleanupGuard` 兜底、幂等 `cleaned_up` 标志）：`srv.stop()` → `run_registry.remove_by_token()` → 资源闸门 `release(requirement)`。Ctrl+C 走的正是这条链，**不会**跳过任何一步。

### 5.1.1 外部强杀与崩溃时的兜底（T11）

`CleanupGuard` 只覆盖正常栈展开。若 `--run` 进程被 `Stop-Process -Force` 外部强杀或异常崩溃，栈不会展开、`cleanup()` 不执行，llama-server 会成孤儿进程，`run_registry.json` 也会留下死 PID。T11 补两道兜底：

- **Job Object 收管**（`roles/job_object_guard.h/.cpp`）：`srv.start()` 成功后用 `srv.native_process_handle()`（CreateProcessW 的原始 HANDLE，非 `OpenProcess`，无 PID 复用竞态）把本次自己启动的 llama-server `AssignProcessToJobObject` 进一个带 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 Job。进程被强杀时 OS 在最后一个 Job 句柄关闭时自动收割子进程；创建/收管失败只打日志，回退到原 `cleanup()` 强杀链。**只对本次 srv 亲自启动的进程 assign**，绝不扫描或收管 8765/8081/8082 上用户自有的实例（C6）。
- **启动期注册表 prune**（`RunRegistry::prune_dead_entries`）：`run_session` 在登记本会话新条目之前调用一次，删除确认已退出的进程条目（`OpenProcess` + `GetExitCodeProcess`，任一失败视为死亡），只删条目、绝不 kill 任何进程；判定函数可注入，便于单测。PID<=0 的条目保留不猜删；权限不足导致的误判风险由「只删确认死亡的」口径与可注入判定控制。

`--server` 的 `g_running` → `http_server.stop()` 唯一停机链不动（C5）；`/api/resource/release` 仍是唯一显式 kill 路径。强杀收割无法在单测里安全模拟（会杀测试进程）：单测只钉 Job Object 创建 + flag 设置成功与 prune 逻辑，收割行为靠人工验收 + 代码审查。

### 5.2 Ctrl+C 为什么现在能立刻退出（T8 修掉 T7 遗留④）

`SetConsoleCtrlHandler` 注册的 `on_console_ctrl` 只能置位 `std::atomic<bool> g_run_interrupted`。而主线程此前直接阻塞在同步的 `std::getline(std::cin, line)` 上——标志变化**不会**让一个已经卡在 stdin 上的阻塞读返回，于是按 Ctrl+C 后必须再敲一次回车，循环才有机会看到标志。

现在的读路径（`interruptible_line_reader.h`）：

- 一个**一次性后台线程**独占 `std::getline(std::cin, line)`，每读到一行就 push 进 `mutex + condition_variable` 保护的队列；读到 EOF 置 `eof` 哨兵并 notify；
- 注入给 `ChatIo::read_line` 的 lambda 以 `kPollIntervalMs = 50` 的粒度 `wait_for` 轮询，判定顺序为**中断标志优先** → 有行出队返回 true → EOF 返回 false → 继续等；
- 因此 Ctrl+C 后约 50–100ms `read_line` 即返回 false，`run_chat_loop` 在 `if (!io.read_line(line))` 分支里看到 `interrupted` 已置位，补打 `[中断] 收到 Ctrl+C，正在退出会话` 后退出（文案与循环顶部「标志已置位则不再读」那条一致，两条路径不会重复打印）；
- 读取线程 `detach`，**绝不 join**：join 一个仍阻塞在 stdin 上的线程会把退出重新卡住。代价是进程退出时可能残留一个 detach 线程阻塞在 stdin 上，这是刻意接受的——它不写任何输出、不碰 registry / llama-server / 资源闸门。

**编码口径不变**：仍然只用 `std::getline` 读原始字节流，没有改成 `ReadConsoleW` 自读一行（那要自己实现 UTF-16→UTF-8、回显、提示串时序，风险远大于收益），中文输入行为与 T7 完全一致。

### 5.3 测试

Ctrl+C 语义在无终端环境下这样证明（真实 stdin + 真 Ctrl+C 无法自动化复现）：

- `interrupt_flag_exits_immediately`：标志预置位 → 循环顶部直接退出，覆盖「标志已置位就不再读」；
- `interruptible_reader_aborts_blocked_read`：把阻塞读换成永远阻塞的内存假 stdin，150ms 后置位标志，断言 `read_line` 返回 false 且耗时在 100–1000ms 之间；
- `interruptible_reader_lines_then_eof`：假 stdin 推入两行后关闭，验证「先出队两行、第三次 EOF」，保证队列可被逐轮消费干净、不泄漏跨轮状态；
- `interrupt_during_read_line_notifies_and_exits`：真实 `run_chat_loop` + 阻塞假 stdin，读期间置位，断言退出码 0、**未发出任何** `/v1/chat/completions` 请求、输出恰好是 `>>> ` + 中断提示。

所在文件 `tests/ling_shu/test_lingshu_run_e2e.cpp`；过滤器为等号形式 `--debug_filter=lingshu_run_e2e.interrupt_during_read_line_notifies_and_exits`（空格形式会被当未知参数而跑全部用例）。
