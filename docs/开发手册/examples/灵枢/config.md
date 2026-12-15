# examples / 灵枢 · config —— config.json 读写分册

> **定位**：config.json 的读取、首次自动生成与合并写入。T9 裁定后的口径（推翻 T4 缺省不生成 + 新增键白名单与 models_dir 归一）以本分册与源码为准。
> 模块文件：`examples/灵枢/src/config/lingshu_config.h/.cpp`、`path_text.h`
> 职责：三档优先级、首次自动生成、键白名单归一、损坏回默认、原子写；UTF-8 路径通道。
> 交叉：使用方 [commands.md](./commands.md)、[server.md](./server.md)、[frontend.md](./frontend.md)；协议分册 [external_memory.md](./external_memory.md)（外部内存调控四键的端点语义）、[v1_api.md](./v1_api.md)（v1 四键的运行期语义）。

## 目录

- [1 键面与默认值](#1-键面与默认值)
- [2 三档优先级](#2-三档优先级)
- [3 API 参考](#3-api-参考)
- [4 path_text（UTF-8 通道）](#4-path_textutf-8-通道)
- [5 测试与易错点](#5-测试与易错点)

## 1 键面与默认值

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `port` | 整数 1-65535 | 8765 | 后端 HTTP 端口；**变更需重启后端**（运行中的 --server 不迁移监听端口） |
| `models_dir` | 字符串（UTF-8） | exe 旁 `models` | 模型根目录；相对值按 exe 目录解析 |
| `models` | （读取别名） | - | `models_dir` 的同义别名：两键同现以 models_dir 为准并记告警；写入一律归一为 models_dir |

运行参数键（T4 + T10b，仿 lm studio 命名，数值一律 JSON number，开关量用 0/1）：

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

资源预算键（T4，**不是运行参数键**：不进 `runtime_param_defaults()`，走独立的 `budget_config_keys()` 键表，默认 0 一律表示不设限）：

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `kv_cache_budget_bytes` | 整数 >= 1（字节） | 0 = 不限 | KV 缓存字节预算。预测 KV 需求超过它时闸门**硬拒绝**（`GateStatus::rejected`，CLI 退 1 / HTTP 200 + allowed=false），不是 invalid_input（退 2 / 400） |
| `context_budget_tokens` | 整数 1-1048576（token） | 0 = 不限 | 上下文 token 预算。请求上下文超过它时**只钳制不拒绝**：先夹到预算值，再按钳制后的值算 KV |

两键的判定落点唯一：`resource_gate.cpp` 的 `evaluate()`（预算比较插在 input_valid 之后、快照探测之前），`ResourceRequirement` 只携带事实字段（`kv_budget_bytes` / `ctx_budget_tokens` / `ctx_tokens_requested` / `ctx_clamped`），不带任何 status 级状态。

固定三步串行（`predict_requirement` 4 参重载内实现）：① `effective_context_tokens(params, fixed.max_context_length)` 推请求值后，用 `context_budget_tokens` 钳制（只往下不往上）；② 用钳制后的 ctx 算 KV 字节（公式与未被钳制时一字不差，只换 ctx 来源）；③ 最后拿原始 KV 字节与 `kv_cache_budget_bytes` 比较决定 rejected。比较基准是 `kv_cache_bytes`，不是 `reserve()` 之后的 `vram_bytes`。

钳制与拒绝的分工是刻意的：`context_budget_tokens` 钳制保证 `--ctx-size` 实际下发值与预算一致（`build_server_extra_args` 在 add_arg 前夹逼，不新增 argv 项、顺序不变），`kv_cache_budget_bytes` 硬拒绝保证超预算的模型不会被加载。若把 ctx 预算也做成拒绝，`--ctx-size` 就永远不需要钳制，质量门「实际值与预算一致」会失去可验证路径。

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

键白名单展示口径：`--help` 输出平铺段的键白名单是**静态文本**（T7 冻结，只列 port、models_dir 与 8 个常用运行参数键，不含 cil_max_history、预算键、外部键与 v1 键），不随新键自动增长；**完整可写白名单**以 `write_config_pairs` 的 `allowed_keys_text()` 枚举为准 = port、models_dir + 9 运行参数键 + 2 预算键 + 4 外部键 + 4 v1 键（共 21 键）。

文件位置：exe 目录旁 `config.json`；UTF-8；原子写（先写 `config.json.tmp` 再 rename，读者不见半截文件）。

## 2 三档优先级

命令行显式值（`--port` / `--set` 结果）> config.json > 内置默认。`resolve_port(cli_port, cfg)`：cli_port > 0 用之，否则用 cfg.port（其默认即 8765；load 侧已夹逼 1-65535）。**单独 `--port` 退 2**（T7 检查点提示的欠账已修）；无参/业务命令路径的端口读 config。

## 3 API 参考

| API | 行为 |
|-----|------|
| `config_file_path(exe_dir)` | config.json 路径（exe 目录 / config.json） |
| `load_config(exe_dir)` | 只读不写；文件缺失或损坏一律回默认，绝不生成文件；models_dir 与 models 同义互认；未知键忽略并告警（读取侧不报错）；外部/预算/v1 键类型或值非法回默认并告警，不中断加载 |
| `ensure_default_config(exe_dir, error)` | **首次运行自动生成**（T9）：文件缺失时生成含 port 与 models_dir 默认值的配置（原子写）；已有文件哪怕损坏也不自动重写。生成点 = --server 启动路径、--run 启动路径与业务命令路径首次执行；--help / 无参探活命中等不落盘路径不调用 |
| `write_config_pairs(exe_dir, kvs, error)` | k=v 对合并写入（原子写；文件不存在则创建）。**键白名单**：port（校验 1-65535 存 JSON number）、models_dir（存 UTF-8 字符串）与上表 9 个运行参数键（形态校验见 `lingshu_config.h`）均可写；T4 起再加两个资源预算键（**不属运行参数键**，见上表预算段：校验 1-1048576 / >= 1，写入走 `std::stoll` + double，避免 3 GiB 这类大值被 int 截断或 `std::stoi` 抛 out_of_range）；T3 四个外部键（`external_memory_control`/`external_memory_timeout_ms` 存 JSON number，base_url/callback_token 存字符串；校验 0/1、正整数、非空串）与 T5 四个 v1 键（`jit`/`v1_auth` 存 0/1 的 JSON number，两个 ttl 存非负整数秒）同样可写；models 别名归一；**白名单外键直接报错**（error 列出合法键名），不再静默写废键。底稿损坏以空对象为底重写（修复语义）；其余既有键原样保留 |
| `LingshuConfig` | 快照结构：port / models_dir / from_file / warnings，T3 外部内存四键，T4 预算键 `kv_cache_budget_bytes` / `context_budget_tokens`，T5 v1 键 `jit` / `model_ttl` / `cache_ttl` / `v1_auth` |
| `budget_config_keys()` | 资源预算键表（当前两键），与 `runtime_param_defaults()` 的 9 键互不相交 |
| `external_config_keys()` | T3 外部内存调控键表（当前四键）；写入白名单、形态校验与 `--show` 展示共用同一静态键表 |
| `v1_config_keys()` | T5 v1 API 键表（当前四键）；写入白名单、形态校验与 `--show` 展示共用同一静态键表 |

## 4 path_text（UTF-8 通道）

`examples/灵枢/src/config/path_text.h`（inline，无 CMake 登记）：配置字段与 JSON 一律存 UTF-8；fs::path 与窄串互转只走 u8 通道（u8string / path(u8string)），与进程 locale、系统 ACP 无关，round-trip 不丢字。禁止用 `path::string()` 取配置值（本地 ACP 语义，中文路径缺字时抛 system_error，逃逸到 main 即 0xC0000409）。

**路径转义提示**：config 内路径是 JSON 字符串，Windows 反斜杠须写成双反斜杠（`E:\\models`）；建议经 `--set models_dir=E:/models` 写入（正斜杠免转义，且走归一与校验链路）。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_config.cpp` 与 `tests/ling_shu/test_lingshu_runtime_params.cpp`：三档优先级 resolve_port / load 只读不写 / ensure_default_config 首次生成 / models-models_dir 键归一 / 白名单（含 9 个运行参数键的合法形态与非法值拒绝）/ 损坏 JSON 回默认不崩 / 原子写后可读回 / UTF-8 中文路径。
- T4 资源预算的覆盖钉在 `tests/ling_shu/test_lingshu_memory_budget.cpp`：两预算键 round-trip 与非法值拒绝 / `kv_cache_budget_bytes = 3221225472`（3 GiB）写入读回不截断 / `runtime_param_defaults()` 仍为 9 键且不含预算键 / 超 KV 预算 rejected 退 1 且 reason 含「KV 缓存预算」/ 拒绝不记账 / `--ctx-size` 被钳制且位置不变 / 先钳制后算 KV。
- T3 外部键与 T5 v1 键的配置面覆盖钉在 `tests/ling_shu/test_lingshu_external_memory.cpp` 的 `config_keys_roundtrip` 与 `tests/ling_shu/test_lingshu_v1_api.cpp` 的 `config_keys_defaults` / `config_keys_write_readback` / `config_keys_validate_reject`：四键默认值、写入读回、0/1 与 ttl 形态的非法值拒绝。
- C10：本 TU 只包含 `parser/json/json_value.h`，不与 `json_parser.h` 混包含。
- 易错点：损坏文件不会被自动重写（首次生成只在文件缺失时触发）；`--set` 未知键是**业务失败退 1**，不是退 2（参数语法没错，是键不合法）；`--help` 的键白名单是静态文本，与 `write_config_pairs` 的真实白名单不同步（见 §1 展示口径），排查「能不能写」一律以报错信息与本页键表为准。
