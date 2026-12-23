# examples / 灵枢 · server —— 后端常驻分册

> **定位**：`--server` 后端常驻角色：本地 HTTP 端点面（核心三端点 + `/api/resource/*` 旁路 + `/lingshu/v1/*` 五端点）、lingshu.ctl 控制文件、config 读写、外部内存钩子安装、业务路由接线与 30s 周期增量扫描线程。
> 模块文件：`examples/灵枢/src/roles/role_server.h/.cpp`、`examples/灵枢/src/server/ctl_file.h/.cpp`
> 职责：端点路由与鉴权；ctl 生命周期与 ctl token 分发；外部钩子安装/卸载；单实例只观测不杀；优雅停机；模型缓存扫描线程。
> 交叉：config [config.md](./config.md)、命令路由 [commands.md](./commands.md)、v1 端点 [v1_api.md](./v1_api.md)、外部调控 [external_memory.md](./external_memory.md)、前端 [frontend.md](./frontend.md)、角色接缝 [roles.md](./roles.md)。

## 目录

- [1 端点表与鉴权](#1-端点表与鉴权)
- [2 lingshu.ctl 控制文件与 ctl token 分发](#2-lingshuctl-控制文件与-ctl-token-分发)
- [3 启动链路与端口](#3-启动链路与端口)
- [4 线程模型与停机](#4-线程模型与停机)
- [5 测试与易错点](#5-测试与易错点)

## 1 端点表与鉴权

绑定 **127.0.0.1**（本机工具，不对外）。`register_routes()`（role_server.cpp）按下列顺序挂载，`/lingshu/v1/*` 在**末尾只读追加**，既有 `/health`、`/api/command`、`/admin/shutdown`、`/api/resource/*` 零修改（C13）：

| 方法 | 路径 | 鉴权 | 请求体 | 响应 |
|------|------|------|--------|------|
| GET（HEAD 同） | `/health` | 无 | - | 200 `{"status":"ok","service":"lingshu"}` |
| POST | `/api/command` | `Authorization: Bearer <ctl token>` | `{"cmd":"list|set|llama|search|install|show","args":[…]}` | 200 `{"code":0,"data":…}` 或 `{"code":N,"error":"msg"}`；install 立即回 `{"code":0,"data":{"task_id":…}}`（T2） |
| GET（HEAD 同） | `/api/task` | `Authorization: Bearer <ctl token>` | - | 200 `{"code":0,"data":{generated_at,running_models,tasks}}`（只读快照、读不删、实时，[task.md](./task.md)） |
| POST | `/admin/shutdown` | `Bearer <ctl token>` | - | 先回 200，延迟 200ms 置退出位（不打断在途响应） |
| POST | `/api/resource/query` | `Bearer <ctl token>`（+ 可选 `run_token` 只做格式校验） | `{"model":…, 可选 params / run_token}` | 200 `{"code":0,"data":{allowed,reason,detail,vram_bytes,ram_bytes,degraded,status,gate_exit_code}}`（`invalid_input` → 400，其它闸门异常态 → 503） |
| POST | `/api/resource/release` | `Bearer <ctl token>` | `{"run_token" 或 "pid"}`（或头 `X-Run-Token`） | 200 终止**注册表命中条目**的进程并清册；404 未找到；500 终止失败 |
| POST | `/api/resource/unload` | `Bearer <ctl token>` + 任务 token | `{"external_task_token"（优先）/ "run_token"}` | 九步序列，见 [external_memory.md](./external_memory.md) §6 |
| POST | `/api/resource/external/register` | `Bearer <ctl token>` | `{"base_url","callback_token"}` | 四态 405/401/400/200，见 [external_memory.md](./external_memory.md) §2 |
| GET（HEAD 同） | `/lingshu/v1/models` | `v1_auth=1` 时 `Bearer <ctl token>` | - | 已加载模型 ∪ ModelCache 扫描清单 |
| POST | `/lingshu/v1/chat/completions` | 同上 | OpenAI 兼容 body（`stream:true`） | SSE 真流式，中继到 llama `/v1/chat/completions` |
| POST | `/lingshu/v1/completions` | 同上 | 同上 | SSE 真流式，中继到 `/v1/completions` |
| POST | `/lingshu/v1/responses` | 同上 | OpenAI 兼容 body | JSON 透传（`cache_ttl` 缓存），中继到 `/v1/responses` |
| POST | `/lingshu/v1/embeddings` | 同上 | OpenAI 兼容 body | JSON 透传（`cache_ttl` 缓存），中继到 `/v1/embeddings` |

- 协议版本：/health 的 `service` 字段固定 `"lingshu"` 作为握手契约；后续扩展只增字段不改语义。
- 鉴权分两层：`/health` 匿名；`/api/command`、`/api/task`、`/admin/shutdown`、`/api/resource/*` 恒需 ctl token（401）；`/lingshu/v1/*` 仅在 `v1_auth = 1` 时需要（默认 0 匿名，[v1_api.md](./v1_api.md) §2）。
- 路由坑：库 `method::get` 是任意方法通配、prefix 路由会吞段；`/api/task` 与 `/api/resource/*`、`/api/resource/external/register`、`/lingshu/v1/models` 均用 exact 路由注册 + handler 内自判方法（GET/HEAD 才放行，其余 405）与精确路径（拒绝 `/api/task/extra` 这类前缀命中）；守卫为 task_registry 模块的可单测纯函数（[task.md](./task.md) §4）。

## 2 lingshu.ctl 控制文件与 ctl token 分发

exe 旁 `lingshu.ctl`（网关 gateway.ctl 同构），行式 `key=value`：

| 字段 | 内容 |
|------|------|
| `token=` | 一次性随机令牌（sk-32 规格，`uid::generate_sk_token`） |
| `pid=` | 签发进程 PID |
| `port=` | 签发端口 |
| `issued=` | 签发 epoch 秒 |

生命周期：写侧独占创建（CREATE_NEW，已存在即失败不覆盖）→ 读取侧校验（PID 存活 + 端口匹配）→ 退出清理（幂等，不存在视为成功）。**单实例只观测不杀**：本模块绝不终止任何进程（`pid_alive` 只探测）。

**ctl token 分发**（`g_ctl_token`，进程内存单值，与写进文件的 `token=` 同一个）：

| 消费方 | 用法 |
|--------|------|
| `/api/command`、`/api/task`、`/admin/shutdown` | `authorized(req)` 的 Bearer 比对基准（`/api/task` 另用 task_registry 的 `task_api_authorized` 纯函数，语义一致） |
| `/api/resource/*`、`/api/resource/external/register` | 注册时传入的 `ctl_token`，失败 401 |
| `/lingshu/v1/*` | `v1_auth = 1` 时的 Bearer 比对基准（`v1_auth = 0` 不校验） |
| `--run` / `--stop` 前端 | 从文件读 `CtlInfo.token` 作会话令牌：`--run` 附到 v1 请求的 `Authorization`，`--stop` 附到 `/admin/shutdown`（C11：与注册表里的任务 token 严格分离，`task_token_is_not_ctl_token` 钉住） |

## 3 启动链路与端口

`run_server(opts)` 启动链（顺序即代码顺序）：

1. `--port` 越界检查（1-65535，非法退参数类错误 2）→ `load_config`。
2. **外部内存钩子安装（T3，进程内存态、重启失效）**：`configure_external_memory(cfg 的外部四键)` → `install_external_gate_hooks()`——位于端口解析之前，使后端从第一个请求起就走外部裁决口径。
3. `resolve_port(opts.port, cfg)` 三档（--port 显式值 > config port > 默认 8765）→ 越界兜底退 2。
4. `ModelCache` 声明（供 `--list` 缓存与扫描线程）→ `ensure_default_config`（首次落盘点，失败不阻断）→ `network::init()`。
5. 单实例只观测不杀：ctl 存活 → 打印已运行信息退 0（过期残留只删文件）；同端口 `/health` 健康 → 同样退 0。
6. MES 日志（exe 旁 `log/`）→ 线程池 `thread::get_pool().init(4, false, 8)`（4 初始 / 8 上限）→ 注册控制台退出处理。
7. 生成 ctl 令牌（熵源不可用退 3）→ 装配 `v1::V1Runtime`（jit/model_ttl/cache_ttl/预算键）→ 构造 `http_server` → `register_routes()`（§1 顺序）→ `write_ctl_exclusive`（并发实例复探端口健康即视为已有实例，退 0）。
8. `server.start()` 失败 → remove_ctl + 静默标准流退 3；成功 → 启动 30s 增量扫描线程 → 常驻轮询退出位。

## 4 线程模型与停机

- **线程池（C9 底座）**：`thread::get_pool().init(4, false, 8)`——4 个初始 worker、8 上限，普通路由 handler 跑在池 worker 上（非流式 `ensure_model` 的同步 jit `wait_ready` 最长 60s 会占用 worker，已知限制见 [v1_api.md](./v1_api.md) §3）。
- **流式专用线程（C9）**：`/lingshu/v1/chat/completions` 与 `/lingshu/v1/completions` 经 `server.stream_route(...)` 注册，handler 跑在 http_server 为流式任务拉起的**专用 std::thread** 上，不占线程池 worker；结束自动 `finish()`，失败 `shutdown_socket()`，`stop()` 交换任务表等待（详见 [v1_api.md](./v1_api.md) §5）。
- **扫描线程**：周期常量 30s（`k_model_scan_interval`）；每轮对 models_dir 取快照比对（[commands.md](./commands.md) §3），无变动不重扫；每周期同时调 `v1_runtime->sweep_idle()` 做 model_ttl 空闲卸载；线程每 100ms 检查退出位，避免 30s 粒度拖慢停机。
- **任务线程（T2）**：`TaskRegistry::submit` 为每个 install 任务拉起独立 std::thread，不占线程池 worker（避免同步 clone/build 饿死 /health 与 /api/task）；同指令去重命中时不新建线程；`shutdown()` 置取消位并 join 全部在途任务线程，先于 model_cache 析构（[task.md](./task.md) §3）。
- **优雅停机**：唯一退出链 = `/admin/shutdown` 或 Ctrl+C 信号置位 → 打印退出提示并静默标准流 → `http_server.stop()`（等待在途请求）→ `task_registry.shutdown()`（T2：置取消位并 join 在途任务线程）→ `uninstall_external_gate_hooks()` → `external_clear_registration()` → 扫描线程 join → `model_cache.shutdown()` → `remove_ctl` → 退出 0。**退出路径只用 std::cout/cerr 不走 MES**（0xC0000409 规避）。

## 5 测试与易错点

- ctl 与端口覆盖钉在 `tests/ling_shu/test_lingshu_frontend.cpp`（读取侧校验口径）与 `tests/ling_shu/test_lingshu_config.cpp`（三档）。
- 端点面按模块分册各有测试：[v1_api.md](./v1_api.md) §9（`test_lingshu_v1_api`）、[external_memory.md](./external_memory.md) §8（`test_lingshu_external_memory`、`test_lingshu_external_unload`）、`test_lingshu_resource_api`（query/release 端点、401/405/前缀守卫、`run_token` 与 `pid`/`X-Run-Token` 双通道）、`test_lingshu_memory_budget`（预算键与闸门）、`test_lingshu_task_api`（T2：task JSON 形状、读后不删、去重、滚动保留、running_models 现算、build 进度、401/405/前缀守卫，[task.md](./task.md) §7）。
- 易错点：`--set port=N` 只写 config，运行中的 `--server` 不迁移监听端口，**port 变更需重启后端**；ctl 已存在且记录进程存活时不强写、不强杀；`--help` 帮助里「三端点」的措辞指**核心三端点**（`/health`、`/api/command`、`/admin/shutdown`），实际端点面以本册 §1 为准。
