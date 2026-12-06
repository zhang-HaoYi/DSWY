# examples / 灵枢 · cli —— 命令矩阵解析分册

> **定位**：argv 解析与命令矩阵判定。方案 0.1 的 9 种启动模式 + 用户裁定追加的 `--stop` 落在本模块；互斥规则与退出码在解析期一次性判定，角色接缝只做分发。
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
| `RunMode`（enum class） | cli_options.h | `none`（无参）/ `server` / `help` / `cmd_stop` / `cmd_list` / `cmd_set` / `cmd_llama` / `cmd_search` / `cmd_install` / `cmd_show` |
| `mode_switch_name(mode)` | cli_options.h | 模式 → 对应命令行开关（无参返回空串） |
| `mode_command_name(mode)` | cli_options.h | 模式 → 后端 /api/command 的 cmd 字段名（仅 #3-#8 有值） |
| `CliOptions` | cli_options.h | `mode` + `port`（--port 原值，0=未给，只允许与 --server 同现）+ `update`（--update，只允许与 --install llama 同现）+ `force`（--force，只允许与 --search 同现，强刷搜索缓存）+ `operands`（位置操作数） |
| `CliParseResult` | cli_options.h | `ok` + `options` + `message`（错误说明）+ `exit_code`（参数类错误固定 2） |

## 3 解析四步法与互斥规则

`parse_cli`（cli_parser.cpp）按顺序判定：

| 步骤 | 规则 | 失败出口 |
|------|------|---------|
| 1. --help 优先 | argv 出现 `--help` 或 `-h` → help 模式，不再判任何矛盾 | 退出 0 |
| 2. 未知开关 | `-` 开头且未精确命中已登记开关的 token → 参数错误 | 退出 2 |
| 3. argparse 正式解析 | 矩阵开关全登记为布尔标志（`--port` 取整数）；操作数走位置参数收集（防「选项吞掉下一个开关」） | - |
| 4. 互斥与操作数校验 | 见下表 | 退出 2 |

互斥表：

| 组合 | 结果 |
|------|------|
| `--server` + `--stop`/`#3-#8` 任一 | 退 2 |
| `--stop` 与 `#3-#8` 彼此 | 退 2（单次一个；--set 多对 k=v 属同一命令参数） |
| `--port` 单独出现（不带 --server） | 退 2 |
| `--update` 单独出现 / 与非 --install llama 并存 | 退 2 |
| `--force` 单独出现 / 与非 --search 并存 | 退 2 |
| 操作数个数或 key=value 形态不符 | 退 2 |

开关须完整拼写（精确匹配堵住 argparse 前缀缩写，如 `--se` 不识别为 `--search`）。`--update` 解析通过后以约定 token 追加到 operands 末尾经 args 协议透传后端，不改 9 模式矩阵；`--force` 同理，仅当 `--search <关键字>` 同现时解析通过，token 追加到 operands 末尾（如 `{"Qwen", "--force"}`），后端 do_search 剥离该 token 后绕过缓存强刷。

## 4 API 参考

| API | 签名 | 说明 |
|-----|------|------|
| `parse_cli` | `CliParseResult parse_cli(const std::vector<std::string>& args)` | args 只收 argv[1..]（exe 路径已在 main.cpp 剔除） |
| `print_help` | `void print_help()` | argv 表驱动的静态帮助（互斥规则 + 退出码约定 + 输出平铺说明） |

## 5 示例

```cpp
#include "cli/cli_parser.h"

const lingshu::CliParseResult parsed =
    lingshu::parse_cli({"--install", "llama", "--update"});
// parsed.ok == true
// parsed.options.mode == lingshu::RunMode::cmd_install
// parsed.options.operands == {"llama", "<update-token>"}

const lingshu::CliParseResult bad = lingshu::parse_cli({"--server", "--list"});
// bad.ok == false，bad.exit_code == 2，bad.message 为人读原因
```

## 6 测试与易错点

- 退出码口径钉在 `tests/ling_shu/test_lingshu_frontend.cpp`（端口口径/请求组装/退出码映射同册覆盖）。
- `--help` 文本与命令矩阵一致性由 `examples/灵枢/src/cli/help_text.cpp` 的静态表 `k_rows` 单点维护；改矩阵先改该表。
- 易错点：`--port` 单独出现是参数矛盾退 2，不是「读 config」——无参/业务命令路径的端口一律读 config（三档见 [config.md](./config.md)）；`--port` 显式值只在 `--server` 启动路径参与三档。
