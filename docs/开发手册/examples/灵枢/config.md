# examples / 灵枢 · config —— config.json 与每模型 params.json 读写分册

> **定位**：全局 config.json 的读取、首次自动生成与合并写入，以及 T1 起每模型运行参数的分目录读写。T9 裁定后的口径（推翻 T4 缺省不生成 + 新增键白名单与 models_dir 归一）与 T1 分目录迁移口径以本分册与源码为准。
> 模块文件：`examples/灵枢/src/config/lingshu_config.h/.cpp`（全局 config.json）、`model_config.h/.cpp`（每模型 params.json）、`path_text.h`
> 职责：三档优先级、首次自动生成、键白名单归一、键归属分流、损坏回默认、原子写；UTF-8 路径通道。
> 交叉：使用方 [commands.md](./commands.md)、[server.md](./server.md)、[frontend.md](./frontend.md)、[roles.md](./roles.md)；协议分册 [external_memory.md](./external_memory.md)（外部内存调控四键的端点语义）、[v1_api.md](./v1_api.md)（v1 四键的运行期语义）。

## 目录

- [1 键面与默认值](#1-键面与默认值)
- [2 三档优先级](#2-三档优先级)
- [3 API 参考](#3-api-参考)
- [4 path_text（UTF-8 通道）](#4-path_textutf-8-通道)
- [5 测试与易错点](#5-测试与易错点)
- [6 每模型参数目录](#6-每模型参数目录)

## 1 键面与默认值

键归属表（T1 模型参数分目录迁移后，两类文件各管一段键面）：

| 键面 | 归属文件 | 可写键数 | 说明 |
|------|----------|----------|------|
| 全局键：`port`、`models_dir`（`models` 读取别名）、`llama_backend`、`external_memory_control`、`external_memory_base_url`、`external_memory_timeout_ms`、`external_callback_token`、`jit`、`model_ttl`、`cache_ttl`、`v1_auth` | exe 旁 `config.json` | 11 | `--set` 不带 `model=` 的键一律写这里；`load_config` 仍读既有预算两键作后端全局兜底（见下方预算段） |
| 模型参数键：9 个运行参数键（`context_length` … `cil_max_history`）+ 2 个资源预算键（`kv_cache_budget_bytes`、`context_budget_tokens`） | `config/model/<模型>/params.json`（两级名两级目录、裸名单级目录） | 11 | `--set` 必须带 `model=`；`--show` / `--run` 与 v1 jit 拉起读这里，目录或文件缺失回内置默认（预算为 0 = 不限）且不写盘 |

路径拼装、读写规则与 C4 兼容裁定见 [6 每模型参数目录](#6-每模型参数目录)。

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `port` | 整数 1-65535 | 8765 | 后端 HTTP 端口；**变更需重启后端**（运行中的 --server 不迁移监听端口） |
| `models_dir` | 字符串（UTF-8） | exe 旁 `models` | 模型根目录；相对值按 exe 目录解析 |
| `models` | （读取别名） | - | `models_dir` 的同义别名：两键同现以 models_dir 为准并记告警；写入一律归一为 models_dir |
| `llama_backend` | 字符串 `auto\|cuda\|rocm\|vk\|cpu` | auto | 活动 llama 后端；`--install llama --cuda/--rocm/--vk/--cpu` 显式指定时写回此键（[llama_repo.md](./llama_repo.md) §3），`--run`/`--show` 按它定位 `bin/llama_<backend>/` 产物；非法值回 auto 并告警 |

运行参数键（T4 + T10b，仿 lm studio 命名，数值一律 JSON number，开关量用 0/1）。
**T1 起这 9 键存于每模型 `config/model/<模型>/params.json`，不再读写 config.json**（键面与路径见本节键归属表与 [6 每模型参数目录](#6-每模型参数目录)）：

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `context_length` | 整数 > 0 | 4096 | 生成上下文长度（token） |
| `gpu_layers` | 整数 >= -1 | -1 | GPU 卸载层数，-1 表示全部 |
| `thread_count` | 整数 > 0 | 4 | CPU 线程池大小 |
| `n_batch` | 整数 > 0 | 512 | 批处理大小 |
| `mlock` | 0 或 1 | 0 | 锁定模型内存 |
| `offload_kv_to_gpu` | 0 或 1 | 1 | KV 缓存驻留 GPU |
| `flash_attn` | 0 或 1 | 0 | Flash Attention |
| `kv_cache_type` | 非空字符串 | f16 | KV 缓存量化类型 |
| `cil_max_history` | 整数 > 0 | 8 | cil 前端每对话窗最大历史轮数（T10b） |

TUI 设置页中文展示标签（T10B 靠齐 LM Studio 分组，仅影响展示，键名与 --set 口径均不变）：context_length 上下文长度、gpu_layers GPU 卸载层数、offload_kv_to_gpu 将 KV 缓存卸载到 GPU 内存、kv_cache_type KV 缓存类型、thread_count CPU 线程池大小、n_batch 评估批处理大小、mlock 保持模型在内存中、flash_attn Flash Attention、cil_max_history cil 最大历史轮数、kv_cache_budget_bytes KV 缓存字节预算、context_budget_tokens 上下文 token 预算。分组与折叠口径见 [tui.md](./tui.md) §10.2。

资源预算键（T4，不进 `runtime_param_defaults()`，走独立的 `budget_config_keys()` 键表，默认 0 一律表示不设限）。**T1 起主来源是每模型 `config/model/<模型>/params.json`**（与运行参数键同待遇：`--set` 必须带 `model=`，`--show` 展示该模型值，缺目录缺文件回 0 = 不限）；`config.json` 里既有的预算键**降级为后端全局兜底**——`--server` 启动时无模型上下文，`role_server` 把它装进 `V1Config`，v1 jit 拉起命中模型参数文件时优先模型侧预算（含 0），缺该文件才用兜底值：

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `kv_cache_budget_bytes` | 整数 >= 1（字节） | 0 = 不限 | KV 缓存字节预算。预测 KV 需求超过它时闸门**硬拒绝**（`GateStatus::rejected`，CLI 退 1 / HTTP 200 + allowed=false），不是 invalid_input（退 2 / 400） |
| `context_budget_tokens` | 整数 1-1048576（token） | 0 = 不限 | 上下文 token 预算。请求上下文超过它时**只钳制不拒绝**：先夹到预算值，再按钳制后的值算 KV |

两键的判定落点唯一：`resource_gate.cpp` 的 `evaluate()`（预算比较插在 input_valid 之后、快照探测之前），`ResourceRequirement` 只携带事实字段（`kv_budget_bytes` / `ctx_budget_tokens` / `ctx_tokens_requested` / `ctx_clamped`），不带任何 status 级状态。

固定三步串行（`predict_requirement` 4 参重载内实现）：① `explicit_context_tokens(params, configured_ctx)` 推请求值（显式且落在 [1,1048576] 的 `context_length` 原样采用，含内置缺省 4096；缺键/非法回落 4096，与 `--ctx-size` 下发同源，不走 `effective_context_tokens` 的 4096 哨兵回落 gguf 上限），再用 `context_budget_tokens` 钳制（只往下不往上）；② 用钳制后的 ctx 算 KV 字节（公式与未被钳制时一字不差，只换 ctx 来源）；③ 最后拿原始 KV 字节与 `kv_cache_budget_bytes` 比较决定 rejected。比较基准是 `kv_cache_bytes`，不是 `reserve()` 之后的 `vram_bytes`。

钳制与拒绝的分工是刻意的：`context_budget_tokens` 钳制保证 `--ctx-size` 实际下发值与预算一致（`build_server_extra_args` 在 add_arg 前夹逼，不新增 argv 项、顺序不变），`kv_cache_budget_bytes` 硬拒绝保证超预算的模型不会被加载。若把 ctx 预算也做成拒绝，`--ctx-size` 就永远不需要钳制，质量门「实际值与预算一致」会失去可验证路径。

### 1.1 资源闸门三级判定与探测失败分流（2026-12-10 bugfix）

`examples/灵枢/src/resource/resource_gate.cpp` 的 `evaluate()` 在预算硬拒绝之后按以下顺序判定；入口快照由 `probe_resources_once()` 填充，`ResourceSnapshot` 带 `probe_failed` / `probe_error` / `ram_commit_bytes` 三字段（外部注入快照时默认 0 / false，保持兼容）：

| 级别 | 条件 | 结果 |
|------|------|------|
| 探测失败分流 | `probe_failed=true`（`device_count==0` 且至少一条探测腿报错，由 `runtime::device::query_gpu_usage` 的 `probe_failed` / `probe_error` 带出） | `GateStatus::probe_error`（退 3，fail-closed），显存需求不并入 RAM；与「确认无 GPU」分开 |
| 确认无 GPU | `probe_failed=false` 且无可用显存 | 走 CPU 回退，显存需求并入 RAM 并置 `degraded`；内存与显存数据均不可用时同样 `probe_error` |
| 三级判定第一级 | 权重本体 + 最小驻留脚注（`ram_footnote_bytes` 默认 64 MiB；CPU 回退时显存侧权重一并计入）超过可用 RAM，或权重本体超过总显存 | `rejected`（退 1），文案带「硬拒」与 RAM / 显存口径；KV 等动态估算项不参与本级 |
| 三级判定第二级 | 总需求（权重 + KV + 25% 余量）超过 `ram_commit_bytes`（Windows 取 `GlobalMemoryStatusEx` 的 `ullTotalPageFile`，即物理内存 + 页面文件提交上限；非 Windows 或外部快照为 0 时跳过本级） | `rejected`（退 1），文案带「离谱」与提交上限口径 |
| 三级判定第三级 | 权重放得下但 KV 等动态估算项超出可用 RAM / 显存 | `allowed=true`，`reason` / `detail` 含「告警（放行）」，不拒绝加载 |

易错点：`probe_error` 在已探到设备时也可能带部分腿失败说明，判定必须以 `probe_failed` 为准；未定位 nvidia-smi 且 CIM 正常返回 0 行不算探测失败，会走 CPU 回退 degraded 而非退 3。

外部内存调控键（T3，写入白名单成员；端点与协议见 [external_memory.md](./external_memory.md)）：

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `external_memory_control` | 0 或 1 | 0 | 外部内存调控总开关。为 1 且 base_url 非空时，启动即把 config 地址预置为「已注册」（重启失效） |
| `external_memory_base_url` | 非空字符串 | 空 | 外部调控服务地址；acquire/release 的 POST 目标（`{base_url}/acquire`、`{base_url}/release`） |
| `external_memory_timeout_ms` | 整数 1-2147483647 | 2000 | acquire/release HTTP 超时（毫秒）。超时即 fail-closed 拒绝加载，不会降级走内部预算 |
| `external_callback_token` | 非空字符串 | 空 | 灵枢回调外部时携带的 Bearer 令牌（acquire 与 release 对称携带） |

v1 API 键（T5，布尔量用 0/1、ttl 为非负整数秒；运行期语义见 [v1_api.md](./v1_api.md)）：

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `jit` | 0 或 1 | 1 | 未加载模型时按需拉起；0 时只转发已加载模型（未加载返回 404） |
| `model_ttl` | 整数 >= 0（秒） | 0 | 模型空闲卸载秒数，0 表示不卸载；挂 30 秒扫描链 |
| `cache_ttl` | 整数 >= 0（秒） | 0 | 非流式响应缓存秒数，0 表示不缓存 |
| `v1_auth` | 0 或 1 | 0 | `/lingshu/v1/*` 是否需要 Bearer ctl token；只作用于 v1 路径，`/api/*` 鉴权不受影响（C11） |

读取侧对 `jit`/`v1_auth` 额外接受 JSON boolean 字面量（`true`/`false`）；`model_ttl`/`cache_ttl` 与 `external_memory_control`/`external_memory_timeout_ms` 接受数字或字符串形式；写入侧这四个 v1 键与两个外部数值键一律存 JSON number（base_url/callback_token 存字符串）。读取侧类型或值非法一律回默认并记告警（读取不报错）。

键白名单展示口径：`--help` 输出平铺段在 T1 改为**分流量口径**的静态文本——先给两段归属（全局键写 `config.json`；模型参数键写 `config/model/<模型>/params.json` 且必须带 `model=`，并逐个列出 11 个模型参数键），但它仍是静态文本、不随新键自动增长，排查「能不能写」一律以报错信息与本页键表为准。`--set` 表格行同口径说明了分流与 `model=` 约束。**完整可写白名单**按文件分两段：`config.json` 以 `write_config_pairs` 的 `allowed_keys_text()` 枚举为准 = port、models_dir、llama_backend + 4 外部键 + 4 v1 键（共 11 键）；`params.json` 以 `write_model_params` 的键面为准 = 9 个运行参数键 + 2 个预算键（共 11 键）。

文件位置：exe 旁 `config.json`（全局键）与 `config/model/<模型>/params.json`（模型参数键 = 运行参数 + 预算，见 [6 每模型参数目录](#6-每模型参数目录)）；UTF-8；原子写（先写 `.tmp` 再 rename，读者不见半截文件）。

## 2 三档优先级

命令行显式值（`--port` / `--set` 结果）> config.json > 内置默认。`resolve_port(cli_port, cfg)`：cli_port > 0 用之，否则用 cfg.port（其默认即 8765；load 侧已夹逼 1-65535）。**单独 `--port` 退 2**（T7 检查点提示的欠账已修）；无参/业务命令路径的端口读 config。

## 3 API 参考

| API | 行为 |
|-----|------|
| `config_file_path(exe_dir)` | config.json 路径（exe 目录 / config.json） |
| `load_config(exe_dir)` | 只读不写；文件缺失或损坏一律回默认，绝不生成文件；models_dir 与 models 同义互认；未知键忽略并告警（读取侧不报错）；外部/v1 键类型或值非法回默认并告警，不中断加载。**T1：命中 9 个运行参数键时记迁移告警且一律不作为参数来源**（C4 裁定：不迁移、不读取）；**预算两键仍读入 `LingshuConfig`，但只作后端全局兜底**（v1 jit 拉起优先模型参数文件），命中存量预算键时记一条降级告警 |
| `ensure_default_config(exe_dir, error)` | **首次运行自动生成**（T9）：文件缺失时生成含 port 与 models_dir 默认值的配置（原子写）；已有文件哪怕损坏也不自动重写。生成点 = --server 启动路径、--run 启动路径与业务命令路径首次执行；--help / 无参探活命中等不落盘路径不调用 |
| `write_config_pairs(exe_dir, kvs, error)` | k=v 对合并写入（原子写；文件不存在则创建）。**键白名单（T3 起 11 键）**：port（校验 1-65535 存 JSON number）、models_dir（存 UTF-8 字符串）、llama_backend（限 `auto/cuda/rocm/vk/cpu` 五值，存 UTF-8 字符串）；T3 四个外部键（`external_memory_control`/`external_memory_timeout_ms` 存 JSON number，base_url/callback_token 存字符串；校验 0/1、正整数、非空串）与 T5 四个 v1 键（`jit`/`v1_auth` 存 0/1 的 JSON number，两个 ttl 存非负整数秒）同样可写；models 别名归一；**白名单外键直接报错**（error 列出合法键名），不再静默写废键。**9 个运行参数键与 2 个预算键命中即报错并提示带 `model=` 写 `config/model/<模型>/params.json`**（改道走 `write_model_params`，本函数不写它们；预算大值的 `std::stoll` + double 口径也移到 `write_model_params`）。底稿损坏以空对象为底重写（修复语义）；其余既有键原样保留 |
| `LingshuConfig` | 快照结构：port / models_dir / llama_backend（默认 auto）/ from_file / warnings，T3 外部内存四键，T4 预算键 `kv_cache_budget_bytes` / `context_budget_tokens`（T1 起只作后端全局兜底），T5 v1 键 `jit` / `model_ttl` / `cache_ttl` / `v1_auth` |
| `budget_config_keys()` / `is_budget_config_key(key)` | 资源预算键表与判定（当前两键），与 `runtime_param_defaults()` 的 9 键互不相交；判定供模型参数 11 键键面与写入改道共用 |
| `external_config_keys()` | T3 外部内存调控键表（当前四键）；写入白名单、形态校验与 `--show` 展示共用同一静态键表 |
| `v1_config_keys()` | T5 v1 API 键表（当前四键）；写入白名单、形态校验与 `--show` 展示共用同一静态键表 |
| `read_text_file(path, out, error)` | 一次性读入文本文件（失败给原因）；config.json 与 params.json 共用 |
| `validate_config_value(key, text, error)` | 键值形态校验统一入口（内部按运行参数 / llama_backend / 预算 / 外部 / v1 键分流；llama_backend 接受 auto/cuda/rocm/vk/cpu 五值）；`write_config_pairs` 与 `write_model_params` 共用，避免两处口径漂移 |
| `atomic_write_text_file(path, text, error)` | 原子写文本（先写 `<path>.tmp` 再 rename 覆盖）；两个配置文件共用 |
| `model_params_relative_dir(model_name)` / `model_params_dir` / `model_params_file` / `model_readme_file` / `is_model_param_key(key)` | T1 路径拼装：`exe_dir/config/model/<相对名>`（参数根多套一层 model，用户裁定）、其下 `params.json` 与 `README.md`；两级名展开两级、裸名单级，空名/空段/点点段/多余斜杠返回空路径（与 `resolve_model_dir` 的 `model_dir_name` 规则对齐）。README.md 只给路径与建目录能力，内容回写归后续任务 |
| `load_model_params(exe_dir, model_name, warnings)` | 读侧唯一实现：11 键（9 运行参数 + 2 预算，预算默认 0）；目录或 params.json 缺失回内置默认且不写盘；文件存在按键合并，单键类型或值非法回默认并记告警，解析失败不抛不崩（C10）；预算键按 long long 解析（kv 允许 > 2GiB） |
| `write_model_params(exe_dir, model_name, kvs, error)` | 写侧：键面校验（只收 11 个模型参数键）→ 自动创建目录 → 内置默认打底（已有文件键覆盖默认）→ 合并 k=v → 原子写；预算键存 JSON number（`std::stoll` + double，3 GiB 不截断）；键面外键与非法值拒绝且不落盘 |
| `load_runtime_params(exe_dir, model_name, warnings)` | `--show` / `--run` 的读侧入口（commands/runtime_params.h），实现委托 `load_model_params`；模型名为空或畸形时回内置默认 |

## 4 path_text（UTF-8 通道）

`examples/灵枢/src/config/path_text.h`（inline，无 CMake 登记）：配置字段与 JSON 一律存 UTF-8；fs::path 与窄串互转只走 u8 通道（u8string / path(u8string)），与进程 locale、系统 ACP 无关，round-trip 不丢字。禁止用 `path::string()` 取配置值（本地 ACP 语义，中文路径缺字时抛 system_error，逃逸到 main 即 0xC0000409）。

**路径转义提示**：config 内路径是 JSON 字符串，Windows 反斜杠须写成双反斜杠（`E:\\models`）；建议经 `--set models_dir=E:/models` 写入（正斜杠免转义，且走归一与校验链路）。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_config.cpp` 与 `tests/ling_shu/test_lingshu_runtime_params.cpp`：三档优先级 resolve_port / load 只读不写 / ensure_default_config 首次生成 / models-models_dir 键归一 / 全局键白名单（11 键）与 llama_backend 五值往返及未知值拒绝 / 运行参数/预算键改道拒绝 / 9 个运行参数键经 `write_model_params` 的合法形态与非法值拒绝 / 损坏 JSON 回默认不崩 / 原子写后可读回 / UTF-8 中文路径。
- T1 分目录迁移的覆盖钉在 `tests/ling_shu/test_lingshu_model_config.cpp`：两级与一级路径拼装及 README 路径 / 畸形模型名返回空路径 / 缺目录读内置默认且不写盘 / 写侧自动建目录、默认打底合并与二次写入不丢键 / 键面外键与非法值拒绝 / 预算两键在模型侧的 round-trip 与 3 GiB 不截断 / 旧 config.json 运行参数键不迁移不读取、预算键只作全局兜底仍可读、全局键照常生效 / 损坏 params.json 回默认记告警。
- T4 资源预算的覆盖钉在 `tests/ling_shu/test_lingshu_memory_budget.cpp`：两预算键经 `write_model_params`/`load_model_params` 的 round-trip（T1 改写到 `config/model/<模型>/params.json`）与非法值拒绝、config.json 侧改道报错 / `kv_cache_budget_bytes = 3221225472`（3 GiB）写入读回不截断 / `runtime_param_defaults()` 仍为 9 键且不含预算键 / 超 KV 预算 rejected 退 1 且 reason 含「KV 缓存预算」/ 拒绝不记账 / `--ctx-size` 被钳制且位置不变 / 先钳制后算 KV。
- T3 外部键与 T5 v1 键的配置面覆盖钉在 `tests/ling_shu/test_lingshu_external_memory.cpp` 的 `config_keys_roundtrip` 与 `tests/ling_shu/test_lingshu_v1_api.cpp` 的 `config_keys_defaults` / `config_keys_write_readback` / `config_keys_validate_reject`：四键默认值、写入读回、0/1 与 ttl 形态的非法值拒绝。
- T6 设置页编辑链路的覆盖钉在 `tests/ling_shu/test_lingshu_tui_settings.cpp`：`settings_validate_edit` / `settings_apply_edit` 与 `--set` 同源（键面外键拒绝、形态非法拒绝、缺 `model=` 拒绝且不落盘）、伪造最小 GGUF 走完整 apply 链拦 `context_length` 超训练上限与 `gpu_layers` 超总层数、写入成功默认打底且二次写入不丢键、取值三来源（模型侧含 0 优先 / config.json 兜底降级告警 / 内置默认）与 11 键面顺序；T10B 另补分组/折叠/只读采样占位测试（`lmstudio_param_groups_cover_eleven_keys`、`grouped_display_lines_fold_and_toggle`、`lmstudio_llama_and_global_cards`、`grouped_fold_key_mouse_and_edit`，见 [tui.md](./tui.md) §9.1）。
- C10：本 TU 只包含 `parser/json/json_value.h`，不与 `json_parser.h` 混包含。
- 易错点：损坏文件不会被自动重写（首次生成只在文件缺失时触发）；`--set` 未知键与「运行参数键缺 `model=`」都是**业务失败退 1**，不是退 2（参数语法没错，是键不合法或归属文件不对）；`--help` 的键白名单平铺段已改为分流量口径（全局键写 `config.json`、模型参数键写 `config/model/<模型>/params.json` 且须带 `model=`），但仍是静态文本、不随新键自动增长（见 §1 展示口径），排查「能不能写」一律以报错信息与本页键表为准；同一模型用不同写法（`Qwen/x` 与裸名 `x`）会落到两个不同的 params.json，`--set` 与 `--show`/`--run` 必须用同一套模型名写法。

## 6 每模型参数目录

T1 模型参数分目录迁移：运行参数键与资源预算键从 exe 旁 `config.json` 拆出，按模型落到 LM Studio `hub/models` 同构的两级目录（参数根多套一层 `model`，用户裁定）。模块文件 `examples/灵枢/src/config/model_config.h/.cpp`。

### 6.1 路径拼装

| 输入模型名 | 参数目录 | 参数文件 | 同目录 README |
|-----------|----------|----------|----------------|
| `Qwen/Qwen2.5-7B-Instruct`（两级） | `exe_dir/config/model/Qwen/Qwen2.5-7B-Instruct/` | 上述目录 `params.json` | 上述目录 `README.md` |
| `my-local-model`（裸名） | `exe_dir/config/model/my-local-model/` | 上述目录 `params.json` | 上述目录 `README.md` |
| 空名 / `.` / `..` / `a//b` / `a/b/c` / `/abs` | 空路径（不落盘） | 空路径 | 空路径 |

目录键口径与 `commands/model_resolve.cpp` 的 `resolve_model_dir` 对齐：含斜杠展开两级、裸名单级、空段与点点段判非法（与 `model_scope_client.cpp` 的 `model_dir_name` 同一规则，两处改动须同步）。`config/model/` 与 `config.json` 分层隔离：读侧缺目录不建，写侧一次 `create_directories` 建齐。README.md 只提供路径与目录创建能力，内容回写由后续任务负责。

### 6.2 键面与读侧规则

参数键面 11 键（`is_model_param_key`）= 9 个运行参数键 + 2 个资源预算键。

- 目录或 `params.json` 缺失 → 返回 11 键内置默认（运行参数同 `runtime_param_defaults()`，预算两键为 0 = 不限），**不写盘、不记告警**。
- 文件存在 → 按键合并；单键类型或值非法则该键回默认并记告警；根非对象或解析失败整体回默认并记告警（C10 不抛不崩）；预算键按 long long 解析（`kv_cache_budget_bytes` 允许 > 2GiB，不用 `as_int`）。
- 模型名为空或畸形 → 返回内置默认（`--show` 按 `model_params_file` 为空判断，并以 `model_params_source=defaults` 注明）。
- 兼容裁定（C4）：旧 `config.json` 里已存在的 9 个运行参数键**一律不迁移、不读取**，`load_config` 只记迁移告警，绝不作为参数来源；全局键照常生效。
- 预算键的双来源语义（T1 裁定）：`config/model/<模型>/params.json` 是主来源（缺该文件 = 0 不限）；`config.json` 里既有的预算键降级为**后端全局兜底**，只在 v1 jit 拉起找不到该模型参数文件时生效（`role_server` 把 `LingshuConfig` 快照装进 `V1Config`，`v1_runtime.ensure_model` 按模型名优先读参数文件）。**命中存量预算键时 `load_config` 记一条降级告警**（文案含「已降级为全局兜底，按模型写入 config/model/<模型>/params.json」），只告警、不改数据流（预算值仍进兜底快照）。

### 6.3 写侧规则

- `--set` 分流：带 `model=` 时运行参数键与预算键写 `params.json`，其余键照旧写 `config.json`；**模型参数键不带 `model=` 直接报错退 1**（报错提示带 `model=`），全局键不带 `model=` 行为不变。
- 落盘内容 = 内置默认打底（已有文件的键面内键覆盖默认）→ 合并本次 k=v → 原子写，因此首次写入即写出完整 11 键；预算键存 JSON number（`std::stoll` + double，3 GiB 不截断）。
- 键面外键（如 `port`）与非法值在写入前拒绝，不创建目录、不写文件。
- 同一次 `--set` 两侧都写时的顺序：先做形态与固定内参校验 → 写 `config.json` → 写 `params.json`。键值类错误在写入前即被拒绝，不会半程写；**边界（据实修正）**：`model=` 名本身畸形（空名、`a/b/c`、点点段）要到 `write_model_params` 才判出（`command_router.cpp` 先写 `config.json`、后校验模型名），此时全局键已落盘、模型键未写，属**跨文件边缘半程写**；模型键侧此时尚未创建任何目录或文件，修正 `model=` 后重试即可，无需回滚。

### 6.4 四条链路

| 链路 | 读写 | 说明 |
|------|------|------|
| `--set` | 写 | `examples/灵枢/src/commands/command_router.cpp` 的 `do_set` 按键面分流（9 运行 + 2 预算 → params.json），响应新增 `params_file` 字段 |
| `--show` | 读 | 同文件 `do_show` 产出 `model_runtime_params`（11 键），`memory_budget_config` 也改读该模型预算两键；附 `model_params_file` / `model_params_source`（file 或 defaults）/ `model_runtime_warnings`（有告警才出现） |
| `--run` | 读 | `examples/灵枢/src/roles/role_run.cpp` 第 2 步 `load_runtime_params(exe_dir, model_name, …)`；上下文预算改取该模型 `context_budget_tokens`（缺文件 0），未命中回内置默认 |
| v1 jit 拉起 | 读 | `examples/灵枢/src/v1/v1_runtime.cpp` 的 `ensure_model` 按模型名读 `params.json`：文件存在则用模型侧预算（含 0），缺文件回落 `V1Config` 全局兜底 |
| TUI 设置页（T6 / T10B） | 读写 | `examples/灵枢/src/ui/tui_page_settings.cpp` 的 `settings_apply_edit` 按 `--set` 同一口径分流（缺 `model=` 拒绝 → `is_model_param_key` 键面 → `validate_config_value` 形态 → gguf 固定内参越界 → `write_model_params`）；读侧展示按模型侧优先（含 0）、`config.json` 历史值兜底带降级告警、再内置默认；T10B 按 LM Studio 三层分组折展展示并标注中文标签，见 [tui.md](./tui.md) §10.2 |
