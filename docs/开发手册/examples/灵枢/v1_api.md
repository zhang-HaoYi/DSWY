# examples / 灵枢 · v1_api —— /lingshu/v1 OpenAI 兼容 API 分册

> **定位**：后端新增的 OpenAI 兼容端点层——`GET /lingshu/v1/models` + 4 个 POST（chat/completions、completions、responses、embeddings），承载 jit 按需拉起、真流式 SSE、非流式缓存、空闲卸载与工具调用提示接缝。
> 模块文件：`examples/灵枢/src/v1/v1_api.h/.cpp`（路由注册、鉴权门、转发与中继）、`examples/灵枢/src/v1/v1_runtime.h/.cpp`（加载状态、闸门记账、缓存、卸载）、`examples/灵枢/src/v1/tool_call_detector.h`（工具调用接缝）；挂载点 `examples/灵枢/src/roles/role_server.cpp` 的 `register_routes()`
> 职责：五端点路由与 v1_auth 鉴权；模型按需拉起与进程持有；SSE 中继；请求体哈希缓存；空闲卸载。
> 交叉：配置键 [config.md](./config.md)（jit/model_ttl/cache_ttl/v1_auth）、启动计划纯函数 [commands.md](./commands.md#4-run_plan启动计划纯函数)、任务 token 协议与外部旁路 [external_memory.md](./external_memory.md)、端点挂载与扫描线程 [server.md](./server.md)、[roles.md](./roles.md)。

## 目录

- [1 端点总览](#1-端点总览)
- [2 鉴权](#2-鉴权)
- [3 jit 按需加载](#3-jit-按需加载)
- [4 非流式与 cache_ttl](#4-非流式与-cache_ttl)
- [5 真流式 SSE](#5-真流式-sse)
- [6 model_ttl 空闲卸载](#6-model_ttl-空闲卸载)
- [7 工具调用接缝](#7-工具调用接缝)
- [8 请求级覆盖字段](#8-请求级覆盖字段)
- [9 测试与易错点](#9-测试与易错点)

## 1 端点总览

| 方法 | 挂载路径 | 形态 | 缓存 | 下游路径 |
|------|---------|------|------|---------|
| GET（HEAD 同） | `/lingshu/v1/models` | JSON | 否 | 本进程加载清单 ∪ ModelCache 扫描清单 |
| POST | `/lingshu/v1/chat/completions` | SSE（stream_route） | 否 | `/v1/chat/completions` |
| POST | `/lingshu/v1/completions` | SSE（stream_route） | 否 | `/v1/completions` |
| POST | `/lingshu/v1/responses` | JSON 透传 | `cache_ttl` | `/v1/responses` |
| POST | `/lingshu/v1/embeddings` | JSON 透传 | `cache_ttl` | `/v1/embeddings` |

- 挂载路径前缀 `/lingshu/v1`，由 `register_v1_routes(server, exe_dir, runtime, cfg, ctl_token)` 在 role_server 的 `register_routes()` 末尾追加；**附加路由，既有 `/health`、`/api/command`、`/admin/shutdown`、`/api/resource/*` 零修改**（C13）。
- `GET /lingshu/v1/models`：`runtime->list_loaded_models()` 返回**已加载模型 ∪ `ModelCache` 已扫描清单**（按名去重，已加载优先），每项 `{"id":..., "object":"model","owned_by":"lingshu"}`，根 `{"object":"list","data":[...]}`；非 GET/HEAD 回 405 + `Allow: GET, HEAD`。
- v1 错误体统一 `{"error":{"message":...,"type":"invalid_request_error"}}`；未命中路径由库回裸 404（与 v1 错误 JSON 可区分）。
- 请求体一律原样转发给 llama-server，**后端不保存跨请求对话 history**（C12）。
- **单一来源（T6 收口）**：本层是会话数据面的唯一入口——`--run` 自 T6 起同样先探活/复用或拉起后端，再经 `POST /lingshu/v1/chat/completions` 真流式交互（[roles.md](./roles.md) §5），前端不再直连 llama 端口；外部 `/v1/*` 与 `--run` 都只是本层的客户端。

## 2 鉴权

| 配置 | 行为 |
|------|------|
| `v1_auth = 0`（默认） | `/lingshu/v1/*` 匿名可访 |
| `v1_auth = 1` | 每个 v1 端点校验 `Authorization: Bearer <ctl token>`（`uid::sk_token_equal` 常量时间比对），失败 401 |

- **只作用于 `/lingshu/v1/*`**：`/health`、`/api/command`、`/api/resource/*`、`/admin/shutdown` 的 ctl 鉴权常驻，不受 `v1_auth` 影响（C11）。
- 任务 token（`run_token` / `external_task_token`）从不参与 v1 鉴权，ctl token 也从不用于注册表定位；测试 `task_token_is_not_ctl_token` 钉住。
- 鉴权失败的表达随形态不同：非流式端点回标准 401 JSON；流式端点的 handler 在响应头（200 `text/event-stream`）发出后才校验，失败以 `data: "未授权"` 事件写出并结束（见 §5 易错点）。

## 3 jit 按需加载

`V1Runtime::ensure_model(model, error, http_status, overrides)` 是所有数据面端点的入口：

| 序 | 判定 | 结果 |
|----|------|------|
| 1 | `model` 为空 | 400 |
| 2 | 已在 `loaded_` 命中 | `touch()` 重置空闲计时，直接返回 llama 端口（不走闸门） |
| 3 | `jit = 0`（config 或请求覆盖，且模型未加载） | 404「模型未加载且 jit=0，拒绝自动拉起：<model>」，不发闸门、不拉进程 |
| 4 | `build_run_launch_plan(model, models_dir, 空 params, 0, …, context_budget_tokens)` | 与 `--run` 同一纯函数口径（模型两层定位 → 挑权重 gguf → 选端口 → 参数映射），失败 404 |
| 5 | 装载 `MemoryBudget{kv_cache_budget_bytes, context_budget_tokens}` → 四参 `predict_requirement()` | `input_valid=false` → 400；**超 kv/context 预算拒绝加载（判定在后端 acquire 侧加载 MemoryBudget）**——超 KV 预算硬拒绝、超上下文预算先钳制再算 KV，明细见 [config.md](./config.md) §1 预算段 |
| 6 | `try_acquire(requirement)` | 非 ok → 503「资源闸门拒绝加载：\<reason\>」；外部已注册时由外部协议裁决（fail-closed，见 [external_memory.md](./external_memory.md) §4） |
| 7 | `LlamaServer::start()` + `wait_ready()` | `bin/llama-server.exe`、就绪超时 60s（探测间隔 200ms）、停机宽限 3s；任一失败 → 503 并回滚 `release()` + `release_external_token()` |
| 8 | `RunRegistry::register_entry()` | `run_token` 自动生成、`note = "v1-jit-session"`、`pid` 取 `process_id()`、`external_task_token = decision.task_token`；失败 → 503 同样回滚 |
| 9 | `LoadedModel` 登记 | port / run_token / external_task_token / server / requirement / gate_acquired / last_access |

- 失败路径统一回滚（闸门记账 + 外部任务 token 撤销），不留幽灵记账。
- 与 `--run` 的所有权口径一致：llama-server 进程、注册表、闸门、任务 token 全归后端持有。
- 已知限制：非流式端点的 `ensure_model` 跑在线程池 worker 上，jit 同步 `wait_ready` 最长 60s，高并发可挤占 worker（C9 约束的是长 SSE，此路径建议后续异步化）。

## 4 非流式与 cache_ttl

`register_json_post`（responses、embeddings）：

1. `cache_ttl > 0` 且请求非流式 → `request_cache_key(req.body)`（FNV-1a 64 位，16 位十六进制文本）命中且未过期 → 直接 200 返回缓存体。
2. 未命中 → `ensure_model()` → `touch()` → `LlamaApi("127.0.0.1", port).post(下游路径, 原始 body)` 原样透传；失败 → 502「llama-server 转发失败」。
3. 非流式成功后 `cache_put()`，TTL 取请求覆盖值（见 §8），否则取 config `cache_ttl`。

口径：

| 项 | 行为 |
|----|------|
| 缓存键 | **请求体原文**哈希（同 body 才命中），进程内存态，重启失效 |
| `cache_ttl = 0`（默认） | 恒不命中、不写入 |
| 流式请求 | **不缓存**：chat/completions 与 completions 走 stream_route，路径里没有 cache_get/cache_put；json 端点内 `stream=true` 的请求也被 `!is_stream()` 分支跳过 |
| 过期 | 读到过期条目即删除并按未命中处理 |

## 5 真流式 SSE

- 注册：`server.stream_route(path, method::post, stream_response{status=200, content_type="text/event-stream", handler})`。库在收包后**流式路由优先**，命中即 `handle_stream`，不再走普通路由（所以这两个路径的 POST 一律按流式处理）。
- 线程模型（C9）：handler 跑在 http_server 的**专用 std::thread** 上，不占 `thread::get_pool()`（4 初始 / 8 上限）worker；结束自动 `finish()`，失败 `shutdown_socket()`；`stop()` 交换任务表等待，未完成的 detach。
- 中继（C8）：`comm::llama::make_stream_socket_transport()` 读 llama SSE——**禁止 http_client 读 SSE**（其 chunked 4096 静默截断）。`HttpRequest` 填 `127.0.0.1` / 选定端口 / POST / 下游路径 / 原始 body / `content_type=application/json` / `timeout_ms=600000`（长 SSE 总超时 10 分钟）。
- 事件映射：

| StreamEvent | 写出 |
|-------------|------|
| `data` | 经 §7 检测器后逐块 `data: <payload>\n\n`（未命中原样透传） |
| `done` | `data: [DONE]\n\n` |
| `error` | `data: {"error":"<信息>"}\n\n` |

- handler 内不自建线程、不做除转发外的业务；拉起/闸门/登记在 `ensure_model` 内完成后才进入中继。

## 6 model_ttl 空闲卸载

- 触发链：role_server 的模型清单扫描线程（`k_model_scan_interval = 30s`，与增量扫描同一条专用线程）每周期调用 `v1_runtime->sweep_idle()`；`model_ttl = 0`（默认）直接返回 0 不卸载。
- 空闲判定：`now - last_access >= model_ttl` 秒；`touch()` 在 `ensure_model` 命中与每次请求后调用，重置计时。
- 卸载 `unload_one_locked(model, verify_pid=true)`：**PID 身份确认**（`process_matches_and_alive(server->process_id())`——本进程持有且仍 `STILL_ACTIVE`，POSIX `kill(pid,0)`）→ `server->stop()` → `remove_by_token(run_token)` → `release(requirement)` + `release_external_token(external_task_token)`。
- **C6：绝不按端口杀进程**——只终止本实例亲自拉起并登记的进程，身份不确认不终止。
- 退出链：`V1Runtime::shutdown()`（析构兜底）卸载全部已加载模型并清缓存。
- `sweep_all_idle()` 提供全量卸载扫描，当前生产链未调用（测试/诊断口径）。
- 扫描粒度 30s：生产空闲卸载延迟最多 30s（已知限制）。

## 7 工具调用接缝

`examples/灵枢/src/v1/tool_call_detector.h`（纯函数 + 有状态检测器，只依赖标准库）：

- 标记集（`tool_call_detected` 文本命中即触发）：`to=functions.`、`to=knowledge`、`knowledge_search`、`tool_calls`、`recipient=`、`<|tool_call|>`。
- 有状态 `ToolCallDetector::feed(delta)`：跨块保留可能被切断的标记前缀（`keep_partial_suffix`），解决 SSE 分块切断标记的边界问题。
- **命中后**：外部收不到任何调用片段（后续 `feed` 一律抑制、不产生文本），提示只在命中当次发一次；以独立 `chat.completion.chunk` 事件下发（`id=chatcmpl-v1`、`choices[0].delta.role=assistant`、`content=提示`）。
- 提示文本：`"\n**模型正在查询知识库，请稍候。**\n"`（另起一行加粗；字符串字面量，不受注释禁令约束）。
- 未命中：`data` 行原样透传，不改动任何 delta 文本；`reset()` 开新一轮消息。
- 明确不做：不接真实知识库/RAG 后端，本接缝只做文本识别与提示（方案 §3 明确不做）。

## 8 请求级覆盖字段

请求体可带 OpenAI 兼容扩展字段（`request_overrides` 解析，number 或字符串数字，-1 表示未指定）：

| 字段 | 生效范围 | 说明 |
|------|---------|------|
| `jit` | 本请求 | 覆盖 config 的 jit，只影响本次 `ensure_model`，不写回 config |
| `cache_ttl` | 本请求 | json 端点的缓存 TTL 覆盖（`>= 0` 时替代 config 值） |
| `model_ttl` | — | 字段被解析进 `V1RequestOverride`，但空闲卸载当前只按 config `model_ttl` 判定，覆盖值暂不参与 sweep（观察项） |

## 9 测试与易错点

- `tests/ling_shu/test_lingshu_v1_api.cpp`：`config_keys_defaults` / `config_keys_write_readback` / `config_keys_validate_reject` / `jit_zero_rejects_unloaded` / `model_ttl_sweeps_idle` / `cache_ttl_nonstream_hit` / `cache_ttl_zero_never_hits` / `task_token_is_not_ctl_token` / `v1_auth_config_default_and_true` / `stream_transport_delivers_events`（经 `make_stream_socket_transport` 消费 fake llama 的 SSE）/ `tool_call_detector_hit_and_hint` / `tool_call_detector_passthrough`。
- 易错点：
  - 流式端点鉴权失败没有 401 状态码可用——响应头（200 + `text/event-stream`）已先发出，失败走 `data: "未授权"` 事件；客户端要按内容判定而不是只看状态码。
  - `chat/completions`、`completions` 的 POST 全量进流式 handler（流式路由优先），响应恒为 SSE 形态；需要 JSON 直答用 `responses`/`embeddings` 端点。
  - `cache_ttl` 只覆盖非流式 JSON 端点；请求体哈希意味着同 body 才命中，字段顺序变化即 miss。
  - `v1_auth` 依赖 config 读取成功：config 带 UTF-8 BOM 时解析失败回默认（`v1_auth` 静默回退 false 匿名可访），这是既有 config 加载行为，排查鉴权问题先看后端启动期的配置告警日志。
  - 任务 token 与 ctl token 形状相同（都是 `sk` 前缀令牌）但用途隔离，混用会被 401 或 404 拒绝——外部协调器回调卸载要用 `external_task_token`（见 [external_memory.md](./external_memory.md) §6）。
