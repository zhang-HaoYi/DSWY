# examples / 灵枢 · commands —— 后端命令路由与模型清单分册

> **定位**：/api/command 的后端七命令路由（#3-#8 本地部分 + T10C variants），加模型目录两层扫描与快照增量缓存（T9），以及 v1/会话共用的启动计划纯函数 run_plan。
> 模块文件：`examples/灵枢/src/commands/command_router.h/.cpp`、`search_cache.h/.cpp`、`model_inventory.h/.cpp`、`model_cache.h/.cpp`、`runtime_params.h/.cpp`、`model_resolve.h/.cpp`、`run_plan.h/.cpp`、`model_scope/model_variants.h`
> 职责：命令分发与 data JSON 组装；--search 结果缓存；模型目录扫描；常驻侧缓存与定期增量扫描；运行参数键到 llama-server argv 的映射与启动计划组装。
> 交叉：魔搭链路 [model_scope.md](./model_scope.md)、llama 链路 [llama_repo.md](./llama_repo.md)、常驻侧 [server.md](./server.md)、配置键 [config.md](./config.md)、v1 按需加载 [v1_api.md](./v1_api.md)。

## 目录

- [1 command_router](#1-command_router)
- [2 model_inventory（两层扫描）](#2-model_inventory两层扫描)
- [3 model_cache（快照增量扫描）](#3-model_cache快照增量扫描)
- [4 run_plan（启动计划纯函数）](#4-run_plan启动计划纯函数)
- [5 测试与易错点](#5-测试与易错点)

## 1 command_router

`route_command(cmd, args, exe_dir, cache = nullptr, progress = {})` → `CommandResult{code, data, error}`（code==0 时 data 为 JSON 文本，code>=1 业务失败透传退出码；T2 起 progress 为可选 TaskProgressFn，任务线程写 TaskJob，默认空时既有调用方不变，见 [task.md](./task.md)）：

| cmd | 行为 | data 关键字段 |
|-----|------|--------------|
| `list` | 列已安装模型；常驻后端（cache 非空）读缓存，直连场景现扫现答；目录不存在 = 空列表不算错 | models[] / kinds[]（one_level/two_level）/ models_dir / from_cache（仅缓存路径为 true） |
| `set` | k=v 对写配置（T1 分流）：全局键写 exe 旁 `config.json`，9 个运行参数键与 2 个预算键（共 11 个模型参数键）必须带 `model=` 写 `config/model/<模型>/params.json`；模型参数键缺 `model=` 报错退 1。键归属与白名单见 [config.md](./config.md) §1/§6；models 别名在展示层同样归一 | written[] / config / params_file（仅写了模型参数键时出现） |
| `llama` | llama.cpp 安装信息（版本/路径/构建状态，按 config 的 llama_backend 定位活动后端，[llama_repo.md](./llama_repo.md)） | installed / backend / version / built / … |
| `search` | 模型名走魔搭；字面量 llama 走 GitHub releases（[model_scope.md](./model_scope.md) / [llama_repo.md](./llama_repo.md)）。结果按关键字缓存到 `%TEMP%/lingshu/search/<关键字>/result.json`，命中直接返回不联网；带 `--force` 绕过缓存强刷（T3） | 分支各自字段；魔搭 `models[].size`、`releases[].assets[].size`（人读排版另见大小列） |
| `install` | 模型下载（0.4 三层策略 + 两层落盘，失败回滚）；魔搭分支第二参数可选，传 `<repo_id> <variant_path>` 时先经 `narrow_install_variant` 把下载集合收窄到该 `.gguf` + 根级 1MB 内元数据小文件，非法或仓库中不存在明确报错且不进入下载/进度上报，不传第二参数与既有完全一致（下载全部量化变体）；llama 按判定表 clone/构建且不接受变体参数，do_install 从 args 末尾循环剥离 `--update` 与后端 token（重复/冲突/未知尾部 token 退 2），显式后端写回 config 的 `llama_backend` 白名单键；T2 起经 /api/command 投递时异步执行并立即回 task_id（同指令去重续接），llama 编译进度经 progress 上报 build 字段、T1 git clone/pull 进度经 progress 上报 download 字段（clone|pull，未知总量 -1） | copied / path / …；llama 增 backend；带变体时增 variant 字段（原始 path）；异步路径 data.task_id（[task.md](./task.md) §5） |
| `variants`（T10C） | 只读列出同一魔搭仓库的 `.gguf` 量化变体；参数 `[repo_id]`，裸名先经 `resolve_repo_id` 补全命名空间；走 `ModelScopeClient::list_repo_files` + `variants_from_files`；按 repo_id 缓存到 `%TEMP%/lingshu/variants/<search_cache_key(repo_id)>.json`（复用 `search_cache_read/write`，命中 0 网络，损坏缓存按 miss 重取）；无网络、无 `.gguf` 或解析失败返回明确 error 而不崩；llama 分支无变体 | repo_id / variants[]（path / size / quant） |
| `show` | 本地详情 + llama_run_config（含按活动后端定位的 exe 与 backend 字段）+ 该模型运行参数与预算现值 + 外部/v1 配置现值 + 模型固定内参 + 魔搭远端详情；定位口径：先按安装落盘口径拼两层或裸名单层路径，裸名再回退扫两层找模型段命中；本地未装且远端不可达 → 业务失败退 1 | exists / path / files / llama_run_config / model_runtime_params / model_params_file / model_params_source / model_runtime_warnings（有告警才出现） / external_memory_config / memory_budget_config / v1_api_config / model_fixed_params / repo_id / remote（或 remote_error） |

### 1.1 --show 输出段（配置现值展示）

`--show <模型名>` 的 data 里三段配置为**纯追加**（不改动既有段），只读不写（写入只走 `--set`，见 [config.md](./config.md)）。T1 起运行参数段与预算段按模型读 `config/model/<模型>/params.json`，外部/v1 两段仍读自 `load_config` 快照：

| data 段 | 来源 | 内容 |
|---------|------|------|
| `model_runtime_params` | `load_runtime_params(exe_dir, 模型名, …)` → `config/model/<模型>/params.json` | 11 个模型参数键（9 运行参数 + 2 预算）的该模型现值；目录或文件缺失时为内置默认 |
| `model_params_file` | `model_params_file(exe_dir, 模型名)` | 该模型 params.json 的绝对路径（模型名畸形时为空串） |
| `model_params_source` | 同上文件是否存在的判定 | `file`（读到文件）或 `defaults`（无 model 上下文 / 缺目录缺文件，值为内置默认） |
| `model_runtime_warnings` | 读取期告警 | 仅在解析失败或单键类型/值非法时出现的字符串数组 |
| `external_memory_config` | `LingshuConfig` 外部四键 | `external_memory_control` / `external_memory_base_url` / `external_memory_timeout_ms` / `external_callback_token`（T3，语义见 [external_memory.md](./external_memory.md)） |
| `memory_budget_config` | 同一模型 `params.json` 的预算两键（T1；缺目录缺文件为 0 = 不限） | `kv_cache_budget_bytes` / `context_budget_tokens`（T4，语义见 [config.md](./config.md) §1/§6） |
| `v1_api_config` | `LingshuConfig` v1 四键 | `jit` / `model_ttl` / `cache_ttl` / `v1_auth`（T5，语义见 [v1_api.md](./v1_api.md)） |
| `model_fixed_params` | `inspect_model_fixed_params_in_dir` | model / gguf / source / max_context_length / total_layers / note |
| `remote` / `remote_error` | 魔搭详情（裸名先搜索解析） | remote = id / chinese_name / license / downloads / storage_size / description；失败不拖垮本地详情，只补 `remote_error` |

## 2 model_inventory（两层扫描）

扫描口径（T9，LM Studio / 魔搭落盘全口径兼容）：

| 形态 | 识别规则 | 展示名 |
|------|---------|--------|
| 一层目录 | 根下目录内含 `.gguf` 等模型文件即一个模型（灵枢旧单层安装落盘） | 目录名 |
| 两层目录 | 根下目录全是子目录时下探一层，各子目录内含 `.gguf` 即一个模型 | `发布者/模型` 复合名 |

- 模型文件判定：扩展名 `.gguf`（大小写不敏感）；含模型文件的目录即模型终态。
- 层数防呆：最多下探两层，不递归更深，防循环扫描。
- 快照条目 `DirSnapshotEntry`：路径（UTF-8）+ mtime（epoch 秒，取不到为 0）+ 直接子项数。
- API：`is_model_file_name`（.gguf 判定）、`scan_installed_models`（产出按展示名排序的清单）、`take_dir_snapshot`（根 + 一层 + 二层快照，各记 mtime + child_count；level2 下探修复 level2 内部文件增删跨周期不可见的增量盲区）、`snapshots_equal`（顺序不敏感比对纯函数）。

## 3 model_cache（快照增量扫描）

`ModelCache`（后端常驻侧，互斥锁保护）：

| API | 行为 |
|-----|------|
| `start(models_dir_utf8)` | 设定扫描根并立即首扫（调用时 HTTP 未在跑） |
| `refresh()` | 一次增量扫描步：快照比对，无变动跳过重扫，有变动重建清单；返回是否有变动 |
| `list()` | 读缓存清单（未初始化退化为现扫现答，T9 兜底） |
| `shutdown()` | 干净收线（本类无自有线程，线程属 role_server 侧，退出 join 不拦优雅停机） |

扫描周期：常量 30s（`examples/灵枢/src/roles/role_server.cpp` 的 `k_model_scan_interval`）；扫描线程每 100ms 检查一次退出位，避免 30s 粒度拖慢停机。

## 4 run_plan（启动计划纯函数）

`examples/灵枢/src/commands/run_plan.h/.cpp` 只放值与纯函数：运行参数键 → llama-server argv 映射、一行输入分类、SSE 增量解析、端口选择、模型目录/权重定位。除一次端口 bind 探测与只读文件系统访问外**无任何副作用**——进程拉起、闸门记账、注册表登记都不在本头（调用点见 [v1_api.md](./v1_api.md) 与 [roles.md](./roles.md)）；本分册不描述 `--run` 交互循环本身。

| API | 行为 |
|-----|------|
| `RunLaunchPlan` | 值结构：model / model_dir / gguf_path / llama_port / extra_args |
| `build_server_extra_args(params, context_budget_tokens = 0)` | 8 个运行参数键 → 稳定顺序 argv（下表）；越界或非数字**跳过该键**，不产生半截参数，校验责任在 `--set` 与闸门侧 |
| `build_run_launch_plan(model, models_dir, params, preferred_port, &exit, &error, context_budget_tokens = 0)` | 定位目录 → 挑权重 gguf → 选端口 → 组 argv；exit 0 成功、1 模型/gguf 未找到、3 端口分配失败 |
| `resolve_run_model_dir` / `find_weight_gguf` | 模型定位与权重挑选，实现在 `commands/model_resolve.cpp`，与 `resource_api`、`command_router` 两处逐分支等价（T8 归一）；多候选按文件名排序优先非 `mmproj*`，目录里只有 mmproj 时报「无权重」而不是把投影文件当权重 |
| `pick_llama_port(preferred)` / `is_port_bindable(port)` | **8765 为保留端口**（C6：用户自有 llama 实例，任何情况不 bind、不探测、不写停止逻辑，`pick_llama_port` 显式返回 0）；显式 1-65535 且非 8765 原样返回（不 bind 试探），未给时从 8081 起逐个单次 bind/close 探测 |
| `classify_user_line(line)` | `exit` / `quit` / `/bye`（大小写不敏感、去首尾空白）→ quit；空与纯空白 → ignore；其余 → prompt |
| `extract_stream_delta(event_json)` | 从 SSE data 载荷取 `choices[0].delta.content` / `reasoning_content` / `finish_reason`；非 JSON、空串、choices 缺失一律空增量不抛异常 |
| `ensure_socket_layer()` | 进程内一次 Winsock 初始化（流式 socket 与 bind 探测都需要） |

运行参数键 → llama-server 尾部 argv（顺序固定：ctx → gpu_layers → threads → batch → mlock → kv offload → flash attn → kv cache type，与 `runtime_param_defaults()` 键面一致，便于按位置断言）：

| 运行参数键 | llama-server argv | 取值范围 |
|-----------|-------------------|---------|
| `context_length` | `--ctx-size N` | (0, 1048576] |
| `gpu_layers` | `--n-gpu-layers N`（-1 写成 999，llama.cpp 社区惯用写法） | [-1, 1024] |
| `thread_count` | `--threads N` | [1, 1024] |
| `n_batch` | `--batch-size N` | [1, 65536] |
| `mlock` | 值为 1 加 `--mlock`，0 不加 | 0/1 |
| `offload_kv_to_gpu` | 值为 0 加 `--no-kv-offload`，1 不加（主线默认已开 KV offload） | 0/1 |
| `flash_attn` | 值为 1 加 `--flash-attn`，0 不加 | 0/1 |
| `kv_cache_type` | `--cache-type-k` 与 `--cache-type-v` 各带 T | f16 / bf16 / f32 / q8_0 / q4_0 / q4_1 / q5_0 / q5_1 |

**上下文预算钳制（T4）**：`context_budget_tokens > 0` 时，`--ctx-size` 的值在 `add_arg` **之前**夹到预算值（只往下不往上）；不新增 argv 项、不改变任何参数的位置与顺序，预算 0（默认）等价既有行为。钳制**不拒绝加载**——上下文预算只钳制，KV 预算的硬拒绝由资源闸门 `evaluate()` 裁决（三步串行口径与分工理由见 [config.md](./config.md) §1）。

**四参 `predict_requirement` 口径**：`predict_requirement(path, params, const MemoryBudget& budget, error)` 把 `kv_cache_budget_bytes` / `context_budget_tokens`（0 = 不设限）带进预测，预算字段原样写入 `ResourceRequirement` 的事实字段，由 `evaluate()` 做唯一超预算判定；三参重载委托四参，等价于预算全 0。带预算的调用方 = 后端 v1 jit 拉起（装载 config 预算后 acquire，见 [v1_api.md](./v1_api.md) §3）；`POST /api/resource/query` 的静态可满足性判定走三参（不装预算）。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_inventory.cpp`（一层/两层形态、层数防呆、.gguf 判定、快照比对、增量 refresh、并发最小验证）、`tests/ling_shu/test_lingshu_model_scope.cpp`（install 路径解析）与 T10C 新增 `tests/ling_shu/test_lingshu_variants.cpp`（CTest `test_lingshu_variants`：量化标签解析、变体筛选与排序、variants data JSON、install 第二参数校验与下载集合收窄、前端键位/命中几何/下载载荷）。
- run_plan 纯函数覆盖钉在 `tests/ling_shu/test_lingshu_run.cpp`：`build_server_extra_args` 顺序/布尔开关/极值/非法值跳过、`pick_llama_port` 拒 8765 与 8081 起自动段、`classify_user_line`、`extract_stream_delta`、模型定位与 `find_weight_gguf`、`build_run_launch_plan` 成功与失败退出码；预算钳制钉在 `tests/ling_shu/test_lingshu_memory_budget.cpp` 的 `ctx_size_mapped_to_budget` / `predict_clamps_before_kv`。
- C10：model_inventory 头不包含 parser/json 头，JSON 组装在 command_router 侧完成。
- 易错点：`from_cache` 字段只在常驻后端缓存路径的 data 里出现；两层扫描以「目录内是否含 .gguf」定终态，不是看目录深度数字；`--show` 的三段配置（external/memory_budget/v1）是只读展示，改配置只能走 `--set`（白名单见 [config.md](./config.md)）；`--ctx-size` 钳制后仍在 argv 首位，按位置断言的测试不受预算有无影响。
