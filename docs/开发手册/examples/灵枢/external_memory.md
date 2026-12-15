# examples / 灵枢 · external_memory —— 外部内存调控分册

> **定位**：外部协调器与灵枢后端的两向协议：外部注册 base_url 与回调 token、灵枢 acquire/release 上传预算与任务 token、外部回调卸载 `/api/resource/unload`（T8）。
> 模块文件：`examples/灵枢/src/resource/external_memory_client.h/.cpp`（注册与 acquire/release 客户端）、`examples/灵枢/src/resource/resource_api.h/.cpp`（unload 端点）、`examples/灵枢/src/resource/resource_gate.h/.cpp`（外部钩子接缝）、`examples/灵枢/src/registry/run_registry.h/.cpp`（任务 token 登记与查询）、`examples/灵枢/src/v1/v1_runtime.cpp`（v1 jit 登记写入）
> 职责：注册信息进程内存存储；acquire/release HTTP 协议与 fail-closed 判定；任务 token 生成、回显校验与撤销；外部回调卸载的完整序列。
> 交叉：配置键 [config.md](./config.md)（外部四键与预算键）、闸门四参口径 [commands.md](./commands.md#4-run_plan启动计划纯函数)、v1 侧登记 [v1_api.md](./v1_api.md)、端点挂载 [server.md](./server.md)。

## 目录

- [1 端点总览与挂载](#1-端点总览与挂载)
- [2 注册](#2-注册)
- [3 acquire 与 release](#3-acquire-与-release)
- [4 闸门外挂与 fail-closed](#4-闸门外挂与-fail-closed)
- [5 任务 token 协议](#5-任务-token-协议)
- [6 外部回调卸载](#6-外部回调卸载)
- [7 注册表的外部任务 token 字段](#7-注册表的外部任务-token-字段)
- [8 测试与易错点](#8-测试与易错点)

## 1 端点总览与挂载

| 端点 | 方向 | 方法 | 鉴权 | 说明 |
|------|------|------|------|------|
| `/api/resource/external/register` | 外部 → 灵枢 | POST | Bearer ctl token | 注册 base_url 与回调 token |
| `/api/resource/unload` | 外部 → 灵枢 | POST | Bearer ctl token + 任务 token | 按任务 token 回调卸载（T8） |
| `{base_url}/acquire` | 灵枢 → 外部 | POST | Bearer 回调 token | 上传预算与任务 token，换取裁决 |
| `{base_url}/release` | 灵枢 → 外部 | POST | Bearer 回调 token | 上传任务 token 撤销 |

- 挂载点：`examples/灵枢/src/roles/role_server.cpp` 的 `register_routes()` 内——`register_external_memory_routes(server, g_ctl_token)`（注册端点）与 `register_resource_routes(server, exe_dir, g_ctl_token)`（含 unload）。
- 启动链：`configure_external_memory(cfg 的外部四键)` → `install_external_gate_hooks()`；退出链：`uninstall_external_gate_hooks()` → `external_clear_registration()`。注册信息只在进程内存里，**重启失效、无持久化**。
- `/api/*` 常驻 ctl 鉴权（C11）：失败一律 401；任务 token 从不参与会话鉴权，会话 token 也从不参与注册表定位。
- 路由坑规避：库 `method::get` 是任意方法通配，本分册的两个端点（register、unload）都用 exact 路由注册 + handler 内自判 POST，拒绝 GET 与 `queryevil` 这类前缀吞段路径。

## 2 注册

`POST /api/resource/external/register`（实现 `handle_external_register`，四态判定独立成函数便于单测）：

| 态 | 条件 | 响应 |
|----|------|------|
| 405 | 非 POST | `{"code":405,"error":"method_not_allowed"}` + `Allow: POST`（先于鉴权判定） |
| 401 | Bearer 缺失或与 ctl token 不匹配（`uid::sk_token_equal` 常量时间比对） | `{"code":401,"error":"未授权（Bearer 令牌缺失或不匹配）"}` |
| 400 | body 非法 JSON / 根非对象 / `base_url` 缺失或空 / `callback_token` 类型错 | `{"code":400,"error":...}` |
| 200 | 注册成功（幂等覆盖旧值） | `{"code":0,"data":{"registered":true,"base_url":"..."}}` |

- 请求体：`base_url`（必填，非空字符串）、`callback_token`（可选字符串，外部校验回调时使用）。
- 注册信息结构 `ExternalRegistration{base_url, callback_token, registered_at}`，互斥锁保护的进程内存态；响应不回显 ctl token。
- config 预置：`external_memory_control = 1` 且 `external_memory_base_url` 非空时，启动即视为已注册（callback_token 缺省沿用 `external_callback_token`）；此时无需再调注册端点，重复注册仍可覆盖。

## 3 acquire 与 release

触发点是 `try_acquire()`（见 §4），未注册时不发任何 HTTP。

**acquire 请求**（`external_acquire`）：

| 项 | 口径 |
|----|------|
| 任务 token | `external_make_task_token()` = `uid::generate_sk_token()`，**灵枢生成即权威**；生成失败直接 rejected（fail-closed） |
| 请求体 | `vram_bytes` / `ram_bytes` / `kv_cache_bytes` / `weights_bytes` / `hidden_estimate` / `context_estimate`（承载上下文预算的启发式基数，取 `hidden_estimate`）/ `task_token` |
| 目标 | `join_url(base_url, "acquire")`（自动补单斜杠），`Content-Type: application/json` |
| 鉴权 | `Authorization: Bearer <callback_token>`（回调 token 非空时）。acquire 与 release 对称携带——外部若校验回调 token，acquire 缺 token 会恒被拒，全部加载永久 fail-closed |
| 超时 | `external_memory_timeout_ms`（默认 2000ms）+ 250ms 库层宽限；等待超时即放弃并 detach worker（fail-closed）；遗留 worker 上限 8，超限直接 fail-closed 不再新开线程 |

**acquire 响应**要求（任一不满足即 rejected）：JSON 对象、`allowed == true`、回显的 `task_token` 字符串与灵枢生成的完全一致。放行时 `decision.task_token` 记灵枢生成值，`decision.reason = "外部内存调控：外部放行"`。

**release 请求**（`external_release`）：`POST {base_url}/release`，body `{"task_token":"..."}`，同样带 Bearer 回调 token；响应内容被忽略，失败只记日志不外抛（外部侧令牌有超时回收兜底）。

fail-closed 的拒绝原因清单（全部 `GateStatus::rejected`，reason 前缀「外部内存调控：」）：任务 token 生成失败、预算打包失败、HTTP 请求失败（含超时/连接失败）、响应非 JSON、响应非对象、`allowed=false`、未回显 `task_token`、回显不一致、钩子客户端异常。

## 4 闸门外挂与 fail-closed

`resource_gate.h` 暴露钩子接缝（闸门不反向依赖客户端模块，避免测试链接环）：

| API | 语义 |
|-----|------|
| `ExternalAcquireHook` / `ExternalReleaseHook` | 函数指针 typedef；acquire 返回 true 表示外部已裁决 |
| `set_external_acquire_hook` / `set_external_release_hook` | 安装（进程内存态）；`install_external_gate_hooks()` 一行接线 |
| `release_external_token(task_token)` | 撤销一次外部 acquire；空 token 或无钩子时空操作，异常吞掉只记日志 |

`try_acquire()` 的判定顺序：

1. 有钩子 → 调用钩子。`handled == true` 时**直接返回外部决策，旁路内部预算与 `g_committed_*` 记账**（外部存在时的旁路语义）；钩子抛异常也按 rejected 兜底（C3）。
2. 无钩子或 `handled == false`（未注册）→ 走内部 `evaluate()` + 并发记账，T4 预算键在此生效。

`can_load()` **不**触发外部 acquire（只做静态判定，`POST /api/resource/query` 走它）；只有 `try_acquire()` 这类**实际加载路径**才进外部协议——当前唯一生产调用方是后端 v1 的 jit 拉起（[v1_api.md](./v1_api.md) §3），进程/注册表/闸门/任务 token 全归常驻后端持有，前端与业务命令只是 API 客户端。

fail-closed 是硬约束（方案 C10）：外部已注册时，外部不可达 / 拒绝 / 超时 / 响应非法一律拒绝加载，绝不降级旁路内部预算——代价是可能阻塞加载请求，用 `external_memory_timeout_ms` 控制上限。

## 5 任务 token 协议

- **灵枢生成即权威**：token 由 `uid::generate_sk_token` 生成，外部只允许原样回显；外部指定或篡改的 token 一律拒绝（回显不一致 → rejected）。
- **与 ctl token 严格独立（C11）**：任务 token 只出现在 acquire 请求体、`RunRegistryEntry.external_task_token` 登记字段与 unload/release 请求体；ctl token 只做 Bearer 会话鉴权。两类 token 不可互换，测试 `task_token_is_not_ctl_token`、`task_token_independent` 钉死。
- **同源撤销**：T3 记账键 = `external_acquire` 生成并回显的 `task_token`；会话登记时原样写入 `entry.external_task_token`；unload 的撤销键取 `entry.external_task_token`（为空才回退请求带来的任务 token），保证撤销打在外部同一把键上。
- 消费方：闸门 `GateDecision.task_token`（放行时回显给调用方，供 cleanup 阶段撤销）、`RunRegistry` 登记与查询、`POST /api/resource/unload` 定位、`release_external_token` 上传撤销。

## 6 外部回调卸载

`POST /api/resource/unload`（T8，实现 `handle_unload`，exact 路由 + handler 自判 POST）：

| 步 | 动作 | 失败响应 |
|----|------|---------|
| 1 | Bearer ctl token 鉴权 | 401 |
| 2 | body 解析为 JSON 对象 | 400 |
| 3 | 取任务 token：`external_task_token` 字段**优先**，回退 `run_token` 字段或 `X-Run-Token` 头；仍为空 → 400；`uid::is_valid_sk_token` 格式校验失败 → 400 | 400 |
| 4 | `RunRegistry(exe_dir/run_registry.json)`：`query_by_external_task_token()` 命中优先，回退 `query_by_token()`；双双未命中 → 404 | 404 |
| 5 | PID 身份确认 `confirm_registered_process(entry.pid, entry.model)`：测试注入 `ProcessIdentityVerifier` 优先，内置实现 = `pid > 0` 且 `pid_alive()`（只观测，不杀）；确认失败**不终止** | 继续走清理，`identity_confirmed=false` |
| 6 | `terminate_pid(entry.pid)`（Windows `OpenProcess(PROCESS_TERMINATE)` + `TerminateProcess`；POSIX `SIGKILL`），随后最多 10 × 20ms 轮询等内核回收句柄 | — |
| 7 | 清注册表：用**命中条目自身**的 `run_token` 删除（为空回退 `pid`），绝不用请求带来的 token（防「格式合法但注册表不存在」的幽灵 token 误删） | 500 |
| 8 | `release_external_token(entry.external_task_token 空则回退请求任务 token)` 撤销外部预算；失败不外抛（C3） | — |
| 9 | 200 `{"code":0,"data":{unloaded, model, run_token, pid, identity_confirmed, process_terminated}}` | — |

- **C6：绝不按端口杀进程**——全链只按任务 token 查注册表定位 PID，无端口扫描、无「按监听端口找进程」路径；`terminate_pid` 在本模块只有 release 与 unload 两个调用点。
- 身份确认是防 PID 复用误杀的护栏：确认通过才终止，确认失败一律不杀（测试 `identity_rejection_never_terminates` 钉住）。内置确认当前只做存活判定，身份补强（Job Object 归属核验）是已登记的遗留风险项。
- 既有 `POST /api/resource/release` 端点**不**调用 `release_external_token`——外部预算不经该端点撤销，历史行为；外部撤销通道是 unload 与会话自身释放链。

## 7 注册表的外部任务 token 字段

`RunRegistryEntry`（`examples/灵枢/src/registry/run_registry.h`）：

| 字段 | JSON 键 | 说明 |
|------|---------|------|
| `run_token` | `run_token` | 会话令牌（`uid::generate_sk_token` 生成） |
| `model` | `model` | 模型名（可能为 `scope/name` 两段） |
| `params` | `params` | 运行参数键 → 数值字符串 |
| `pid` | `pid` | 后端进程 PID（0 = 未知） |
| `created_at` / `note` | `created_at` / `note` | 登记时间（ISO 8601 UTC）/ 附加说明（v1 登记为 `v1-jit-session`） |
| `external_task_token` | `external_task_token` | **T3 新增**：外部 acquire 回显的任务 token；内部会话为空串 |

- `query_by_external_task_token(task_token, out)`：入参空 → false；条目空字段跳过不比对；`uid::sk_token_equal` 常量时间比对。旧注册表 JSON 缺该键时读为空串（向后兼容，原子整文件写）。
- 写入方：`v1_runtime.cpp` 的 jit 拉起登记（`entry.external_task_token = decision.task_token`，内部模式为空串）。`--run` 与外部 `/v1/*` 都只是后端 v1 的客户端，会话条目统一由这条登记链产生（`note = "v1-jit-session"`），角色侧不再自行登记 RunRegistry。
- 全部读写仍走原子整文件替换 + 进程内互斥锁，损坏 JSON 按空表重建，不抛异常（`C3` / 上一期 JSON 纪律：本模块 TU 只含 `parser/json/json_value.h`）。

## 8 测试与易错点

- `tests/ling_shu/test_lingshu_external_memory.cpp`：`registration_process_memory` / `task_token_independent` / `closed_loop_allow_and_release` / `fail_closed_modes` / `unregistered_falls_back_internal` / `config_keys_roundtrip` / `real_socket_acquire_release` / `register_endpoint_four_states` / `acquire_times_out_on_hanging_stub` / `acquire_deadline_repeatable` / `acquire_hang_sweep_bounded`。
- `tests/ling_shu/test_lingshu_external_unload.cpp`：`unload_by_token_cleans_all` / `unload_by_external_decision_token` / `unload_by_run_token_revokes_external_key` / `identity_rejection_never_terminates` / `external_task_token_alias` / `token_failures_preserve_semantics`。
- `tests/ling_shu/test_lingshu_registry.cpp`：注册表原子写、损坏恢复、并发登记、`prune_dead_entries`（只删死条目，绝不终止进程）。
- 易错点：注册信息重启失效，外部协调器需在每次后端启动后重新 register（或依赖 config 预置）；fail-closed 会把加载请求拖到超时上限，`external_memory_timeout_ms` 是唯一的节流旋钮；acquire 与 release 都带回调 token，只配一侧会导致另一侧恒失败；测试用 `set_external_http_post_for_test` 注入假外部，用 `set_unload_identity_verifier_for_test` 覆盖身份确认分支，成对 install/uninstall 钩子避免污染后续用例。
