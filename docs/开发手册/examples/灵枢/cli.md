# examples / 灵枢 · cli —— 命令矩阵解析分册

> **定位**：argv 解析与命令矩阵判定。方案 0.1 的 9 种启动模式 + 用户裁定追加的 `--stop` + T7 建立、T6 改为 v1 API 客户端的 `--run` 本地运行会话落在本模块；互斥规则与退出码在解析期一次性判定，角色接缝只做分发。T7 另加 `--noui/--no_ui/--no-ui` 三别名（只修饰前端启动器的 UI 门，不是启动模式）；T3 加 `--TUI/--tui` 两别名（终端 TUI 角色开关，归一到同一启动模式 `RunMode::tui`）；另加 `--task`（单次 GET /api/task 任务快照查询，`RunMode::cmd_task`）。
> 模块文件：`examples/灵枢/src/cli/cli_options.h`、`cli_parser.h/.cpp`、`help_text.h/.cpp`
> 职责：模式枚举与数据承载（cli_options）、解析四步法与互斥校验（cli_parser）、静态帮助文本（help_text）。
> 交叉：角色分发 [roles.md](./roles.md)、总览 [README.md](./README.md)。

## 目录

- [1 模块定位](#1-模块定位)
- [2 类型定义](#2-类型定义)
- [3 解析四步法与互斥规则](#3-解析四步法与互斥规则)
- [4 API 参考](#4-api-参考)
- [5 示例](#5-示例)
- [6 测试与易错点](#6-测试与易错点)

## 1 模块定位

本目录是纯语法层（约束 C1）：不含任何业务逻辑，不读写 config、不访问网络、不碰文件系统。`--help` 是前端本地静态输出（展示层，非业务逻辑）；`--server` 是角色开关，非命令。

## 2 类型定义

| 类型 | 文件 | 内容 |
|------|------|------|
| `RunMode`（enum class） | cli_options.h | `none`（无参）/ `server` / `help` / `cmd_stop` / `cmd_list` / `cmd_set` / `cmd_llama` / `cmd_search` / `cmd_install` / `cmd_show` / `cmd_run`（`--run <模型名>`，T7 建立，非后端业务命令）/ `tui`（`--TUI`/`--tui`，T3 终端 TUI 角色）/ `cmd_task`（`--task`，单次任务快照查询，非后端业务命令） |
| `mode_switch_name(mode)` | cli_options.h | 模式 → 对应命令行开关（无参返回空串） |
| `mode_command_name(mode)` | cli_options.h | 模式 → 后端 /api/command 的 cmd 字段名（仅 #3-#8 有值；`cmd_run` 与其余模式返回空串——它只作后端 v1 客户端，不经业务路由；`cmd_task` 直接 GET /api/task，也返回空串） |
| `CliOptions` | cli_options.h | `mode` + `port`（--port 原值，0=未给，只允许与 --server 后端端口或 --run 灵枢后端端口同现，`--run` 下 8765 拒绝）+ `update`（--update，只允许与 --install llama 同现）+ `force`（--force，只允许与 --search 同现，强刷搜索缓存）+ `no_ui`（--noui/--no_ui/--no-ui 三别名统一映射，仅修饰前端启动器 UI 门）+ `tui`（--TUI/--tui 两别名统一映射，命中即置位、模式落 `RunMode::tui`）+ `backend_cuda`/`backend_rocm`/`backend_vk`/`backend_cpu`（四个强制后端附加限定，仅随 --install llama 合法、彼此互斥）+ `operands`（位置操作数；--install llama 的 --update 与后端开关以约定 token 追加末尾） |
| `CliParseResult` | cli_options.h | `ok` + `options` + `message`（错误说明）+ `exit_code`（参数类错误固定 2） |

## 3 解析四步法与互斥规则

`parse_cli`（cli_parser.cpp）按顺序判定：

| 步骤 | 规则 | 失败出口 |
|------|------|---------|
| 1. --help 优先 | argv 出现 `--help` 或 `-h` → help 模式，不再判任何矛盾 | 退出 0 |
| 2. 未知开关 | `-` 开头且未精确命中已登记开关的 token → 参数错误（登记集合含 `-h`、`--run`、`--task`、`--noui` 三别名与 `--TUI`/`--tui` 两别名） | 退出 2 |
| 3. argparse 正式解析 | 矩阵开关全登记为布尔标志（`--port` 取整数）；操作数走位置参数收集（防「选项吞掉下一个开关」） | - |
| 4. 互斥与操作数校验 | 见下表 | 退出 2 |

互斥表：

| 组合 | 结果 |
|------|------|
| `--server` + `--stop`/`#3-#8`/`--run`/`--task` 任一 | 退 2 |
| `--stop` 与 `#3-#8`/`--run`/`--task` 彼此 | 退 2（单次一个；--set 多对 k=v 属同一命令参数） |
| `--task` 携带操作数 / `--port` / `--update` / `--force` / 四后端开关 | 退 2（单次 GET /api/task，不接受附加限定；帮助文本规则 12） |
| `--port` 单独出现（不带 `--server` 或 `--run`） | 退 2 |
| `--run` 操作数不是恰好 1 个（模型名） | 退 2 |
| `--run --port 8765` | 退 2（8765 是保留端口，用户自有实例，C6） |
| `--port` 取值不在 1-65535 | 退 2 |
| `--update` 单独出现 / 与非 --install llama 并存 | 退 2 |
| `--force` 单独出现 / 与非 --search 并存 | 退 2 |
| 四个后端开关出现 2 个及以上（含重复） | 退 2（彼此互斥，单次只能给一个） |
| 后端开关单独出现 / 与非 `--install llama` 并存 | 退 2（可与 `--update` 并存） |
| 操作数个数或 key=value 形态不符 | 退 2 |
| `--noui` / `--no_ui` / `--no-ui` 任意组合 | **不判矛盾**：三别名任一命中即置 `no_ui = true`，不进 business 列表、不参与互斥矩阵，只在无参启动器路径修饰 UI 门 |
| `--TUI`/`--tui` + `--server` / `--stop` / `#3-#8` / `--run` / `--task` 任一 | 退 2（TUI 与启动器、后端、业务命令、本地运行、任务查询全部互斥，两别名同口径） |
| `--TUI`/`--tui` 携带位置操作数 | 退 2（TUI 无操作数） |
| `--TUI`/`--tui` + `--port` | 退 2（沿用「`--port` 只随 `--server` 或 `--run`」现规则，TUI 端口一律走 config 三档） |
| `--Tui` 等大小写变体 | 退 2（两别名大小写敏感、独立登记，未登记变体按未知开关处理） |

开关须完整拼写（精确匹配堵住 argparse 前缀缩写，如 `--se` 不识别为 `--search`）。

`--TUI` 与 `--tui` 是等价别名（T3，大小写敏感、各自独立登记为布尔标志、归一到同一标志 `CliOptions.tui` 与同一模式 `RunMode::tui`）：解析通过即进 `roles/role_tui.cpp` 的 `run_tui`（端口三档 → 探活 → 未就绪拉起 `--server` → 就绪后进全屏终端 TUI）。解析期只判语法与互斥，**拉起/就绪失败退 3 属角色层职责**，不在本模块判定；`--help` 与之并存时 `--help` 仍优先（第 1 步）。`--update` 解析通过后以约定 token 追加到 operands 末尾经 args 协议透传后端，不改 9 模式矩阵；`--force` 同理，仅当 `--search <关键字>` 同现时解析通过，token 追加到 operands 末尾（如 `{"Qwen", "--force"}`），后端 do_search 剥离该 token 后绕过缓存强刷。

`--cuda`/`--rocm`/`--vk`/`--cpu` 是 `--install llama` 的四个强制后端附加限定（不新增启动模式）：彼此互斥、可与 `--update` 并存，不指定则后端自动探测本机加速栈。解析通过后以约定 token 追加到 operands 末尾，顺序固定为 `--update` 在前、后端 token 在后（如 `{"llama", "--update", "--vk"}`），后端 do_install 从末尾循环剥离、按后端构建并写回 config 的 `llama_backend` 键（[llama_repo.md](./llama_repo.md) §3）。`--help` 与之并存时仍优先（第 1 步）。

`--run` 归入业务互斥组（单次只能给一个），但**不是后端业务命令**：`mode_command_name` 返回空串，由 `roles/role_run.cpp` 探活/复用（缺失则拉起）灵枢后端后作 v1 客户端（见 [roles.md](./roles.md) §5）。

`--task` 同样归入 business 互斥组、`mode_command_name` 返回空串，但不经 POST /api/command：`main.cpp` 分发到 `roles/role_forward.cpp` 的 `run_task_query`，单次 GET /api/task（Bearer 原样、短读超时 5s），按 `task_reply_exit_code` 映射退出码并走 `format_task_snapshot` 展示，不轮询、不拉起后端（见 [frontend.md](./frontend.md) §3.2）。`--help` 与之并存仍优先（第 1 步）。

> **T6 事实**：改为 v1 API 客户端只动了 `help_text.cpp` 的 `--run` 行与互斥规则 4 的 `--port` 描述、以及 `cli_parser.cpp` 的注释；**解析行为零变化**——开关登记集合、互斥判定、操作数校验、退出码与 8765 拒绝规则全部与 T7 一致（`--run` 下 `--port` 的语义从「llama-server 端口」改为「灵枢后端端口」是**文案语义**变化，取值与拒绝逻辑未动）。

## 4 API 参考

| API | 签名 | 说明 |
|-----|------|------|
| `parse_cli` | `CliParseResult parse_cli(const std::vector<std::string>& args)` | args 只收 argv[1..]（exe 路径已在 main.cpp 剔除） |
| `print_help` | `void print_help()` | argv 表驱动的静态帮助（命令表 + 互斥规则 + 退出码约定 + 输出平铺说明；T1 起尾部键白名单按**分流量口径**给出两段：全局键写 `config.json`、模型参数键写 `config/model/<模型>/params.json` 且必须带 `model=`；它仍是静态文本、不随新键自动增长，与 `write_config_pairs` / `write_model_params` 的真实白名单不同步，口径见 [config.md](./config.md) §1 展示口径） |

## 5 示例

```cpp
#include "cli/cli_parser.h"

const lingshu::CliParseResult parsed =
    lingshu::parse_cli({"--install", "llama", "--update"});
// parsed.ok == true
// parsed.options.mode == lingshu::RunMode::cmd_install
// parsed.options.operands == {"llama", "--update"}

const lingshu::CliParseResult backend =
    lingshu::parse_cli({"--install", "llama", "--update", "--vk"});
// backend.ok == true
// backend.options.operands == {"llama", "--update", "--vk"}

const lingshu::CliParseResult bad = lingshu::parse_cli({"--server", "--list"});
// bad.ok == false，bad.exit_code == 2，bad.message 为人读原因
```

## 6 测试与易错点

- 退出码口径与四个后端开关的互斥/组合/退 2/help 优先钉在 `tests/ling_shu/test_lingshu_frontend.cpp`（端口口径/请求组装/退出码映射同册覆盖）。
- `--TUI`/`--tui` 的解析、互斥与帮助文本钉在 `tests/ling_shu/test_lingshu_tui.cpp`（两别名等价、与 --server 及全部业务命令互斥退 2、--port 不随本开关、操作数与未知变体退 2、端口口径复用 `launcher_resolve_port`）。
- `--task` 的解析、互斥、帮助优先与规则 12 钉在 `tests/ling_shu/test_lingshu_task_cmd.cpp`（同册覆盖 `parse_task_reply` 的 running_models 容错与 `format_task_snapshot` 多任务/空任务/非法 JSON 展示）。
- `--help` 文本与命令矩阵一致性由 `examples/灵枢/src/cli/help_text.cpp` 的静态表 `k_rows` 单点维护；改矩阵先改该表。
- 易错点：`--port` 单独出现是参数矛盾退 2，不是「读 config」——无参/业务命令路径的端口一律读 config（三档见 [config.md](./config.md)）；`--port` 显式值只在 `--server` 与 `--run` 两条启动路径生效（`--server` 走 `resolve_port` 三档，`--run` 语义为灵枢后端端口，llama 端口由后端分配）。
- `--run` 的 `--port` 是**灵枢后端端口**（T6 文案语义），8765 保留拒绝；给复用中的后端传不同的 `--port` 只提示「被忽略」，不报错（[roles.md](./roles.md) §5.1）。
- 帮助文本的 `--run` 行、互斥规则 4 的 `--port` 描述与 `--noui` 三别名行都在 `help_text.cpp` 的静态表 `k_rows` / `print_help` 内，改口径先改该处再改本册。
