# examples / 灵枢 · config —— config.json 读写分册

> **定位**：config.json 的读取、首次自动生成与合并写入。T9 裁定后的口径（推翻 T4 缺省不生成 + 新增键白名单与 models_dir 归一）以本分册与源码为准。
> 模块文件：`examples/灵枢/src/config/lingshu_config.h/.cpp`、`path_text.h`
> 职责：三档优先级、首次自动生成、键白名单归一、损坏回默认、原子写；UTF-8 路径通道。
> 交叉：使用方 [commands.md](./commands.md)、[server.md](./server.md)、[frontend.md](./frontend.md)。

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

文件位置：exe 目录旁 `config.json`；UTF-8；原子写（先写 `config.json.tmp` 再 rename，读者不见半截文件）。

## 2 三档优先级

命令行显式值（`--port` / `--set` 结果）> config.json > 内置默认。`resolve_port(cli_port, cfg)`：cli_port > 0 用之，否则用 cfg.port（其默认即 8765；load 侧已夹逼 1-65535）。**单独 `--port` 退 2**（T7 检查点提示的欠账已修）；无参/业务命令路径的端口读 config。

## 3 API 参考

| API | 行为 |
|-----|------|
| `config_file_path(exe_dir)` | config.json 路径（exe 目录 / config.json） |
| `load_config(exe_dir)` | 只读不写；文件缺失或损坏一律回默认，绝不生成文件；models_dir 与 models 同义互认；未知键忽略并告警（读取侧不报错） |
| `ensure_default_config(exe_dir, error)` | **首次运行自动生成**（T9）：文件缺失时生成含 port 与 models_dir 默认值的配置（原子写）；已有文件哪怕损坏也不自动重写。生成点 = --server 启动路径与业务命令路径首次执行；--help / 无参探活命中等不落盘路径不调用 |
| `write_config_pairs(exe_dir, kvs, error)` | k=v 对合并写入（原子写；文件不存在则创建）。**键白名单**：port（校验 1-65535 存 JSON number）、models_dir（存 UTF-8 字符串）与上表 9 个运行参数键（形态校验见 `lingshu_config.h`）均可写；models 别名归一；**白名单外键直接报错**（error 列出合法键名），不再静默写废键。底稿损坏以空对象为底重写（修复语义）；其余既有键原样保留 |
| `LingshuConfig` | 快照结构：port / models_dir / from_file / warnings |

## 4 path_text（UTF-8 通道）

`examples/灵枢/src/config/path_text.h`（inline，无 CMake 登记）：配置字段与 JSON 一律存 UTF-8；fs::path 与窄串互转只走 u8 通道（u8string / path(u8string)），与进程 locale、系统 ACP 无关，round-trip 不丢字。禁止用 `path::string()` 取配置值（本地 ACP 语义，中文路径缺字时抛 system_error，逃逸到 main 即 0xC0000409）。

**路径转义提示**：config 内路径是 JSON 字符串，Windows 反斜杠须写成双反斜杠（`E:\\models`）；建议经 `--set models_dir=E:/models` 写入（正斜杠免转义，且走归一与校验链路）。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_config.cpp` 与 `tests/ling_shu/test_lingshu_runtime_params.cpp`：三档优先级 resolve_port / load 只读不写 / ensure_default_config 首次生成 / models-models_dir 键归一 / 白名单（含 9 个运行参数键的合法形态与非法值拒绝）/ 损坏 JSON 回默认不崩 / 原子写后可读回 / UTF-8 中文路径。
- C10：本 TU 只包含 `parser/json/json_value.h`，不与 `json_parser.h` 混包含。
- 易错点：损坏文件不会被自动重写（首次生成只在文件缺失时触发）；`--set` 未知键是**业务失败退 1**，不是退 2（参数语法没错，是键不合法）。
