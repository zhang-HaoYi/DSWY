# examples / 灵枢 · roles —— 角色接缝与人读排版分册

> **定位**：四个角色（launcher / server / forward / stop）的接缝层，加上前端协议辅助与业务命令的人读排版展示层。main.cpp 只做分发，全部角色行为落在本目录。
> 模块文件：`examples/灵枢/src/roles/role_launcher.h/.cpp`、`role_server.h/.cpp`、`role_forward.h/.cpp`、`role_stop.h/.cpp`、`frontend_protocol.h/.cpp`、`reply_format.h/.cpp`、`stage_placeholder.h/.cpp`
> 职责：角色入口接缝；探活/拉起/转发/停机的协议搬运；成功结果的人读排版。
> 交叉：协议细节 [server.md](./server.md)、[frontend.md](./frontend.md)；解析 [cli.md](./cli.md)。

## 目录

- [1 角色接缝表](#1-角色接缝表)
- [2 frontend_protocol](#2-frontend_protocol)
- [3 reply_format（T9 人读排版）](#3-reply_formatt9-人读排版)
- [4 测试与易错点](#4-测试与易错点)

## 1 角色接缝表

| 接缝函数 | 触发 | 行为概要 |
|---------|------|---------|
| `run_launcher(opts)` | 无参 | 读 ctl/config 端口探活 → 未就绪重入自身 `--server`（ProcessPipe + detach + 就绪轮询）→ 就绪后 UI=ON 进占位接口 / OFF 打印后端地址退出 0；重复启动探活命中不重复拉起 |
| `run_server(opts)` | `--server` | 后端常驻：三端点 + ctl + config + 业务路由 + 30s 增量扫描（详见 [server.md](./server.md)） |
| `run_business_command(opts)` | `#3-#8` | 读 ctl 取 port/token → POST /api/command → reply_format 人读排版打印 → 按退出码退出 |
| `run_stop(opts)` | `--stop` | 读 ctl → 探活 → POST /admin/shutdown → 退 0；探活失败打印提示退 3，不拉起后端 |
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
