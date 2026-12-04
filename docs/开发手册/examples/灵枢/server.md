# examples / 灵枢 · server —— 后端常驻分册

> **定位**：`--server` 后端常驻角色：本地 HTTP 三端点、lingshu.ctl 控制文件、config 读写、业务路由接线与 30s 周期增量扫描线程。
> 模块文件：`examples/灵枢/src/roles/role_server.h/.cpp`、`examples/灵枢/src/server/ctl_file.h/.cpp`
> 职责：三端点路由与鉴权；ctl 生命周期；单实例只观测不杀；优雅停机；模型缓存扫描线程。
> 交叉：config [config.md](./config.md)、命令路由 [commands.md](./commands.md)、前端 [frontend.md](./frontend.md)。

## 目录

- [1 端点表与鉴权](#1-端点表与鉴权)
- [2 lingshu.ctl 控制文件](#2-lingshuctl-控制文件)
- [3 启动链路与端口](#3-启动链路与端口)
- [4 增量扫描线程与停机](#4-增量扫描线程与停机)
- [5 测试与易错点](#5-测试与易错点)

## 1 端点表与鉴权

绑定 **127.0.0.1**（本机工具，不对外）。

| 方法 | 路径 | 鉴权 | 请求体 | 响应 |
|------|------|------|--------|------|
| GET | /health | 无 | - | 200 `{"status":"ok","service":"lingshu"}` |
| POST | /api/command | `Authorization: Bearer <ctl token>` | `{"cmd":"list|set|llama|search|install|show","args":[…]}` | 200 `{"code":0,"data":…}` 或 `{"code":N,"error":"msg"}` |
| POST | /admin/shutdown | `Bearer <ctl token>` | - | 先回 200，延迟 200ms 置退出位（不打断在途响应） |

协议版本：/health 的 `service` 字段固定 `"lingshu"` 作为握手契约；后续扩展只增字段不改语义。

## 2 lingshu.ctl 控制文件

exe 旁 `lingshu.ctl`（网关 gateway.ctl 同构），行式 `key=value`：

| 字段 | 内容 |
|------|------|
| `token=` | 一次性随机令牌（sk-32 规格，`uid::generate_sk_token`） |
| `pid=` | 签发进程 PID |
| `port=` | 签发端口 |
| `issued=` | 签发 epoch 秒 |

生命周期：写侧独占创建（CREATE_NEW，已存在即失败不覆盖）→ 读取侧校验（PID 存活 + 端口匹配）→ 退出清理（幂等，不存在视为成功）。**单实例只观测不杀**：本模块绝不终止任何进程（`pid_alive` 只探测）。

## 3 启动链路与端口

`run_server(opts)` 启动链：`--port` 越界检查（1-65535，非法退参数类错误）→ ensure_default_config → `resolve_port(opts.port, cfg)` 三档（--port 显式值 > config port > 默认 8765）→ ctl 可用则打印已运行信息（单实例观测）→ 探活命中同端口亦直接返回 → 建 http_server + 独占写 ctl（失败但探活命中视为另一实例在跑，成功返回）→ 注册三端点 → 启动扫描线程 → 常驻，日志走 MES（`<lingshu>` 状态行）。

## 4 增量扫描线程与停机

- 扫描线程：周期常量 30s（`k_model_scan_interval`）；每轮对 models_dir 取快照比对（[commands.md](./commands.md) §3），无变动不重扫；线程每 100ms 检查退出位，避免 30s 粒度拖慢停机。
- 优雅停机：唯一退出链 = /admin/shutdown 或信号置位标志 → 扫描线程 join → `http_server.stop()` → remove_ctl → 退出。**退出路径只用 std::cout/cerr 不走 MES**（0xC0000409 规避）。

## 5 测试与易错点

- ctl 与端口覆盖钉在 `tests/ling_shu/test_lingshu_frontend.cpp`（读取侧校验口径）与 `tests/ling_shu/test_lingshu_config.cpp`（三档）。
- 易错点：`--set port=N` 只写 config，运行中的 `--server` 不迁移监听端口，**port 变更需重启后端**；ctl 已存在且记录进程存活时不强写、不强杀。
