# 灵枢 · 单 exe 多角色本地 AI 工具示例

灵枢是 My_lib 的本地 AI 工具交付物：**单 exe 多角色**（前端启动器 / 后端常驻 / 业务命令），前后端经 127.0.0.1 本地 HTTP + ctl 控制文件协作（网关先例同构）。旧「AI 聊天客户端」实现（五视图 / llm_chat_service / chat_storage / model_selector / api.h / code.html）已全量删除重建（方案 C7），本 README 描述的是 2026-12-02 全量重构（T1–T9）后的新架构。

- 方案：`docs/compose/plans/2026-12-02-2026-12-02-examples-灵枢-全量重构-前后端分离与llama模型管理.md`（0.1 命令矩阵 / 0.2 协议 / 0.3 边界 / 0.4 下载策略 / §7 偏差台账）
- 开发手册：[docs/开发手册/examples/灵枢/README.md](../../docs/开发手册/examples/灵枢/README.md)（分册索引）
- 反哺库手册：[docs/开发手册/communication/git/](../../docs/开发手册/communication/git/git_client.md)、[docs/开发手册/communication/llama/](../../docs/开发手册/communication/llama/llama_server.md)

## 目录

1. [架构：单 exe 多角色](#1-架构单-exe-多角色)
2. [构建与测试](#2-构建与测试)
3. [命令矩阵（9 种启动模式 + --stop）](#3-命令矩阵9-种启动模式--stop)
4. [本地控制协议摘要](#4-本地控制协议摘要)
5. [前端 / 后端职责边界](#5-前端--后端职责边界)
6. [config.json 口径](#6-configjson-口径)
7. [模型目录两层扫描与 LM Studio 兼容](#7-模型目录两层扫描与-lm-studio-兼容)
8. [魔搭模型搜索与安装](#8-魔搭模型搜索与安装)
9. [llama.cpp 仓库链路](#9-llamacpp-仓库链路)
10. [输出平铺与外部目录](#10-输出平铺与外部目录)
11. [退出码约定](#11-退出码约定)
12. [目录结构与模块分册](#12-目录结构与模块分册)

## 1. 架构：单 exe 多角色

同一可执行文件按命令行参数进入角色之一：

| 角色 | 触发 | 形态 |
|------|------|------|
| 前端启动器 | 无参 | 临时进程：探活 → 拉起后端 → UI=ON 进占位接口 / OFF 打印后端地址退出 0（`--noui`/`--no_ui`/`--no-ui` 三别名可跳过 UI 循环） |
| 后端常驻 | `--server` | 常驻本地 HTTP 服务（核心三端点 + `/api/task` + `/api/resource/*` + `/lingshu/v1/*`，exe 旁 lingshu.ctl），不退出 |
| 业务命令 | `--list` `--set` `--llama` `--search` `--install` `--show` | 临时进程：HTTP 转发后端执行，打印结果即退 |
| 本地停机 | `--stop` | 临时进程：探活命中 → POST /admin/shutdown → 退出 0 |
| 本地运行 | `--run <模型名> [--port N]` | 临时进程：复用/拉起后端 → `POST /lingshu/v1/chat/completions` 真流式交互 → 只停本会话自启的后端 |
| 终端 TUI | `--TUI` / `--tui` | 临时进程：端口三档探活 → 未就绪自动拉起 `--server`（拉起/就绪失败退 3）→ 就绪后进全屏终端 TUI（Esc 或 Ctrl+C 退出并恢复终端；后端已运行直接进入） |
| 任务查询 | `--task` | 临时进程：单次 `GET /api/task` 获取一次任务快照，解析后显示运行中模型与任务列表即退；不轮询、不拉起后端，后端不可达退 3 |

数据边界：前端→后端仅 JSON `{"cmd","args"}`；后端→前端仅 JSON `{"code","data"|"error"}`；人类可读排版属前端展示层固定模板（`examples/灵枢/src/roles/reply_format.cpp`），不含业务判断（T9 裁定：业务命令默认输出人读排版）。

## 2. 构建与测试

```bash
# 配置（示例构建树 build/t3；LINGSHU_BUILD_UI 默认 OFF）
cmake -S . -B build/t3 -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DMYLIB_VCPKG_ROOT=E:/Environment/c++/vcpkg -DMYLIB_BUILD_EXAMPLES=ON

# 构建灵枢本体（唯一可执行目标，C2 不建双 exe）
cmake --build build/t3 --config Release --target ling_shu

# UI 占位接口（下阶段声明式 UI 基建）：配置期 -DLINGSHU_BUILD_UI=ON 时
# 才把 examples/灵枢/src/ui/ui_placeholder.cpp 收进源列表并加编译定义
cmake -S . -B build/t3-ui -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DMYLIB_VCPKG_ROOT=E:/Environment/c++/vcpkg -DMYLIB_BUILD_EXAMPLES=ON -DLINGSHU_BUILD_UI=ON
cmake --build build/t3-ui --config Release --target ling_shu

# 灵枢单测（源文件位于 examples/灵枢/src，tests/ling_shu/ 注册 CTest；全量聚合目标为 test_ling_shu）
cmake --build build/t3 --config Release --target test_lingshu_config test_lingshu_inventory
ctest --test-dir build/t3 -C Release -R "^test_lingshu_" --output-on-failure
```

单测目标：`test_lingshu_config`（config 三档/首次生成/键归一/白名单/损坏回默认/原子写）、`test_lingshu_inventory`（两层扫描/快照增量比对）、`test_lingshu_reply_format`（人读排版模板）、`test_lingshu_model_scope`（魔搭 chunked/SHA-256/解析）、`test_lingshu_llama_repo`（GitHub releases/版本推断/判定表）、`test_lingshu_frontend`（端口口径/请求组装/退出码映射）。**全量聚合目标 `test_ling_shu`**（`tests/ling_shu/CMakeLists.txt` 的 `add_custom_target`，专项二追加依赖并入）另含：`test_lingshu_runtime_params`、`test_lingshu_search_cache`、`test_lingshu_registry`、`test_lingshu_job_object`、`test_lingshu_resource_gate`、`test_lingshu_resource_api`、`test_lingshu_run`、`test_lingshu_run_e2e`、`test_lingshu_run_api`（T6）、`test_lingshu_external_memory`（T3）、`test_lingshu_external_unload`（T8）、`test_lingshu_memory_budget`（T4）、`test_lingshu_v1_api`（T5）、`test_lingshu_noui` / `_gate_off` / `_gate_on`（T7）、`test_lingshu_tui`（T3，--TUI 解析/互斥/帮助文本/端口口径）、`test_lingshu_task_api`（T2，任务登记/去重/GET /api/task 与进度解析）、`test_lingshu_tui_pages`（T4，五页路由分发表/导航与页枚举映射/分栏钳制/状态机/绘制烟雾）、`test_lingshu_task_cmd`（--task 解析/互斥/帮助优先/规则 12、running_models 解析容错、format_task_snapshot 多任务/空任务/非法 JSON 展示）、`test_lingshu_model_search`（T5，搜索页版面切分/双分支结果解析/键位分发、README 双级缓存命中 0 网络与路径推导、下载覆盖层开合与 10s 轮询节流、tasks+running_models 渲染行、markdown 中文按码点与裁剪回归）、`test_lingshu_tui_server_chat`（T7，v1 请求体与 SSE 载荷分类、模型清单解析、历史裁剪、模型服务页与对话页布局与键位分派、离线绘制烟雾）、`test_lingshu_model_config`（T1，每模型参数两级/一级路径拼装、读写与旧 config.json 不迁移）、`test_lingshu_tui_settings`（T6 新增、T10B 扩充，11 键面/参数编辑校验与落盘/llama 与全局卡片/分组折叠与只读采样占位，17/17）、`test_lingshu_variants`（T10C 新增，量化变体标签解析/清单筛选/变体键鼠命中与状态行优先级/安装清单与 resolve 进度，13/13）。tests/ling_shu/CMakeLists.txt 共注册 31 个灵枢 CTest 目标（另有夹具目标 test_lingshu_fake_llama_fixture），全部并入聚合目标 `test_ling_shu`。反哺库测试：`test_git`（tests/communication/git）、`test_llama`（tests/communication/llama）、`test_http_server_stream`（tests/network，T1 流式反哺）、Terminal 分支 `test_terminal_ctrl_keys`（T2 Ctrl 组合键码翻译）、`test_terminal_mouse`（T9 VT 鼠标跟踪与报文解码）、`test_terminal_layout`（T9 分栏比例钳制与矩形二分）、`test_terminal_control_mouse`（T10A 统一鼠标虚接口/hover/点击命中/滚轮，8/8），后四项注册在 tests/ui/CMakeLists.txt。

产物：`build/bin/<配置>/灵枢/ling_shu.exe`；运行期在 exe 旁平铺 `config.json`（首次自动生成）、`bin/`（llama 产物）、`ui/`（UI 构型占位）。

## 3. 命令矩阵（9 种启动模式 + --stop）

| # | 启动方式 | 角色 | 语义 |
|---|---------|------|------|
| 1 | `ling_shu`（无参） | 前端启动器 | 探活 → 拉起 `--server` → UI=ON 进占位接口 / OFF 打印后端地址退出 0 |
| 2 | `ling_shu --server [--port N]` | 后端常驻 | 常驻 HTTP 服务（127.0.0.1 端点面：核心三端点 + `/api/task` + `/api/resource/*` + `/lingshu/v1/*`，exe 旁 lingshu.ctl），不退出 |
| 3 | `ling_shu --list` | 业务命令 | 列本地已安装模型（两层扫描口径；常驻后端读缓存 `from_cache`） |
| 4 | `ling_shu --set k=v [k=v …]` | 业务命令 | key=value 分流写入：全局键写 `config.json`，运行参数与预算键写 `config/model/<owner>/<name>/params.json` 且须带 `model=<名>`（多对 k=v 属同一命令参数，见 §6） |
| 5 | `ling_shu --llama` | 业务命令 | 当前 llama.cpp 信息（版本/路径/构建状态） |
| 6 | `ling_shu --search <名称\|llama> [--force]` | 业务命令 | 模型名走魔搭搜索；字面量 llama 走 GitHub releases；结果缓存到 `%TEMP%/lingshu/search/<关键字>/result.json`，命中不联网，带 `--force` 强刷 |
| 7 | `ling_shu --install <名称\|llama> [--update] [--cuda\|--rocm\|--vk\|--cpu]` | 业务命令 | 模型下载到 config 的 models_dir（两层落盘）；llama 按判定表 clone/构建入 `bin/llama_<backend>/`；四个后端开关互斥、仅随 llama 合法，可与 --update 并存，不指定则自动探测并写回 config 的 llama_backend；install 异步投递立即返回 task_id，前端每 10s 轮询 GET /api/task（总预算 40min） |
| 8 | `ling_shu --show <名称>` | 业务命令 | 模型详情 + 对应 llama 运行配置 |
| 9 | `ling_shu --help`（`-h`） | 帮助 | 静态帮助文本（argv 表驱动，无业务逻辑），优先级最高 |
| — | `ling_shu --stop` | 本地停机 | 前端本地停机（不经后端业务路由）：探活命中 → POST /admin/shutdown → 退 0；后端未起 → 明确提示退 3；不拉起后端 |
| — | `ling_shu --TUI`（等价 `--tui`） | 终端 TUI | 端口三档（ctl > config > 8765）探活 → 未就绪自动拉起 `--server` 并等就绪（拉起/就绪失败打印原因退 3）→ 进入全屏终端 TUI（五页：对话/模型服务/模型库/模型搜索/设置，1-5 与 Ctrl 语义键切页；五页均支持鼠标 hover/点击/滚轮、Tab 三面板与分区焦点循环、Esc 回导航，库侧控件按反哺路径补齐统一鼠标虚接口与分栏件；Ctrl+D 开关下载信息覆盖层并填充背景，打开期间 10s 轮询 GET /api/task 解析渲染任务进度与运行中模型，Esc 关闭即停；模型搜索详情列同时展示魔搭 README 与同仓库量化变体 Download Options）；后端已运行直接进入；Esc / Ctrl+C 退出并恢复终端。不受 LINGSHU_BUILD_UI 管辖，无 GUI 依赖 |
| — | `ling_shu --run <名称> [--port N]` | 本地运行 | 复用或拉起灵枢后端进入交互会话（`POST /lingshu/v1/chat/completions` 逐 token 真流式；llama-server / 注册表 / 闸门全由后端持有，本进程只作 v1 客户端）；`--port` 为灵枢后端端口（8765 保留不可用，显式给不同端口只提示被忽略）；`v1_auth=1` 时从 `lingshu.ctl` 取会话令牌附 Bearer，取不到明确报错退 3；退出只停本会话自启的后端，复用实例保持运行 |
| — | `ling_shu --task` | 任务查询 | 单次 `GET /api/task` 获取一次任务快照，解析后显示运行中模型与任务列表即退；不轮询、不拉起后端、不接受操作数/--port/附加限定；后端不可达退 3 |

互斥规则（`examples/灵枢/src/cli/cli_parser.cpp`，违反即退 2）：

- `--help` / `-h` 优先级最高，与任何参数并存都只输出帮助退 0。
- `--server` 与 `--stop`/`#3–#8`/`--run`/`--task` 任一并存 → 退 2；`--stop` 与 `#3–#8`/`--run`/`--task` 之间互斥（单次一个）。
- `--task` 不接受位置操作数、`--port` 及 `--update`/`--force`/四后端开关等附加限定；单次 GET 不轮询、不拉起后端，后端不可达或协议错退 3（帮助文本规则 12）。
- `--port` 只允许与 `--server` 或 `--run` 同现，单独出现退 2；无参启动 / 业务命令路径的端口一律读 config（见 §4），`--run` 下 `--port` 是灵枢后端端口（llama 端口由后端分配）。
- `--run` 需恰好 1 个位置操作数（模型名）；`--run --port 8765` 按参数错误退 2（8765 保留给用户自有实例，C6）。
- `--noui` / `--no_ui` / `--no-ui` 三别名任一命中即置 `no_ui`：只修饰无参启动器的 UI 门，不是启动模式、不参与互斥矩阵，可与任意模式并存（非启动器模式无效果）。
- `--TUI` 与 `--tui` 是等价别名（大小写敏感、独立登记、归一到同一模式）：与 `--server`/`--stop`/`#3–#8`/`--run`/`--task` 任一并存退 2；不接受位置操作数；`--port` 不随本开关（端口走 config 三档），后端拉起/就绪失败退 3。
- `--update` 是 `--install llama` 的附加限定参数（不新增启动模式），单独出现或与其他模式并存退 2。
- `--cuda`/`--rocm`/`--vk`/`--cpu` 是 `--install llama` 的四个强制后端附加限定（不新增启动模式）：彼此互斥（出现 2 个及以上退 2），单独出现或与非 llama 模式并存退 2，可与 `--update` 并存；不指定则自动探测本机加速栈。产物按后端分目录并存（`bin/llama_cuda|llama_rocm|llama_vk|llama_cpu/`），`--run`/`--show` 按 config 的 `llama_backend` 定位活动后端。
- `--force` 是 `--search <名称|llama>` 的附加限定参数，强刷搜索缓存；单独出现或与其他模式并存退 2。
- 开关须完整拼写，不支持前缀缩写；未识别开关退 2。
- 带命令启动与 `--server` 启动都不进 UI；只有无参启动才可能进 UI 分支。

## 4. 本地控制协议摘要

绑定 **127.0.0.1**（本机工具，不对外）。端口三档：**ctl 文件 port 字段 > config.json port 字段 > 默认 8765**；`--port` 显式值在 `--server`（`resolve_port` 三档）与 `--run`（灵枢后端端口）两条启动路径参与（`examples/灵枢/src/config/lingshu_config.cpp` 的 `resolve_port`、`roles/role_run.cpp`）。

**ctl 文件**（exe 旁 `lingshu.ctl`，网关 gateway.ctl 同构）：行式 `key=value`，字段 `token=`（一次性随机令牌，sk-32 规格）、`pid=`、`port=`、`issued=`（签发 epoch）。写侧独占创建（CREATE_NEW，已存在不覆盖）；退出清理；读取侧先校验 PID 存活与端口匹配再用（`examples/灵枢/src/server/ctl_file.cpp`）。单实例只观测不杀。

**端点表：**

| 方法 | 路径 | 鉴权 | 请求体 | 响应 |
|------|------|------|--------|------|
| GET | `/health` | 无 | - | 200 `{"status":"ok","service":"lingshu"}` |
| POST | `/api/command` | `Authorization: Bearer <ctl token>` | `{"cmd":"list\|set\|llama\|search\|install\|show","args":[…]}` | 200 `{"code":0,"data":…}`（`install` 异步返回 `{"task_id":"task-…"}`）或 `{"code":N,"error":"msg"}` |
| GET | `/api/task` | `Authorization: Bearer <ctl token>` | - | 200 `{"code":0,"data":{"generated_at","running_models","tasks"}}`；只读快照不删、`running_models` 现算；非 GET/HEAD 回 405、前缀路径回 404、无令牌回 401 |
| POST | `/admin/shutdown` | `Bearer <ctl token>` | - | 先回 200，延迟 200ms 置退出位（不打断在途响应） |

**task 轮询口径**（T2/T5，完整 schema 见手册 [task.md](../../docs/开发手册/examples/灵枢/task.md)）：`POST /api/command` 收到 `install` 后投递任务并立即返回 `task_id`（同指令按 cmd + 归一化 args 去重，重发续接同一任务不重复 clone/build）；其它命令保持同步。仅当响应带 `task_id` 时前端进入轮询：每 **10s** 调 `GET /api/task`，总预算 **40 分钟**，按 `state`（succeeded/failed/canceled）收口或超时退 3；`download` 字段统一承载 llama clone/pull 与模型下载进度，`build` 字段单独承载 llama 编译 `[n/m]` 进度，未知总量记 -1。无 `task_id` 的旧同步后端仍走原响应排版。另提供一次性 `ling_shu --task`：单次 `GET /api/task`（Bearer 原样、短读超时 5s），解析后显示快照头、运行中模型段与任务列表段即退，不轮询、不拉起后端。

**旁路与 v1 端点（专项二追加，完整清单与鉴权分层见手册 [server.md](../../docs/开发手册/examples/灵枢/server.md) §1）**：`POST /api/resource/query`、`POST /api/resource/release`、`POST /api/resource/unload`（外部回调卸载）、`POST /api/resource/external/register`（均需 `Bearer <ctl token>`），以及 `/lingshu/v1/*` 五端点（`v1_auth = 1` 时需 `Bearer <ctl token>`，默认匿名）。

**探活顺序**（前端）：读 exe 旁 lingshu.ctl（取 port/token）→ GET /health（校验 `service=lingshu` 握手契约）→ ctl 缺失按 config port 尝试 → 均失败视为后端未起，走拉起路径（ProcessPipe 重入 `--server --port N` + detach + 50×100ms 就绪轮询，`examples/灵枢/src/roles/frontend_protocol.cpp`）。**停机**：`--stop` 前端本地执行，或 Ctrl+C 信号路径；优雅停机唯一退出链 = 置位标志 → `http_server.stop()` → 卸载外部钩子并清注册信息 → 扫描线程 join → 模型缓存清空 → remove_ctl（`examples/灵枢/src/roles/role_server.cpp`）。

## 5. 前端 / 后端职责边界

**前端职责**（非 `--server` 路径，临时进程）：argv 解析与角色分发（`examples/灵枢/src/cli/`）；探活/拉起/就绪轮询（`examples/灵枢/src/roles/role_launcher.cpp`）；业务命令读 ctl → POST /api/command → 仅在 `install` 响应带 `task_id` 时按 10s/40min 轮询 `GET /api/task` 并展示进度 → 人读排版打印 → 按退出码退出（`role_forward.cpp` + `reply_format.cpp`，轮询只按协议字段映射、不做业务判断）；`--help` 静态输出（`help_text.cpp`）；`--stop` 本地停机（`role_stop.cpp`）；`--run` 会话（`role_run.cpp` + `run_chat.cpp`：复用/拉起后端 → `/lingshu/v1/chat/completions` 真流式 → 只停自启后端，history 前端滑窗）。

**前端禁止**（C1 检查面）：写 config.json、扫描模型目录、访问魔搭/GitHub、clone/构建 llama、任何文件系统业务操作。

**后端职责**（`--server` 常驻）：HTTP 端点面路由与鉴权（`examples/灵枢/src/roles/role_server.cpp`：核心三端点 + `/api/task` + `/api/resource/*` + `/lingshu/v1/*`）；任务登记与 `install` 异步线程（`examples/灵枢/src/task/task_registry.cpp`，去重/只读快照/滚动保留/进度汇总）；ctl 独占创建/退出清理与 ctl token 分发；config 读写（三档优先级、首次自动生成、原子写）；外部内存钩子安装/卸载（进程内存态，重启失效）；全部业务——模型扫描、魔搭搜索/下载、GitHub releases 查询、llama clone/构建、**llama-server 进程与 RunRegistry/闸门/任务 token 的持有与回收**（`examples/灵枢/src/commands/`、`model_scope/`、`llama_repo/`、`v1/`、`resource/`、`registry/`、`task/`）；30s 周期增量扫描模型目录并顺带 `sweep_idle` 空闲卸载（§7）。运行期日志走 MES（exe 旁 log/）；退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避）。

## 6. config.json 口径

**设计意图不变声明（专项二 C1，T9 复核）**：灵枢专项二新增的全部能力（外部内存调控、KV/上下文预算、`/lingshu/v1/*` API、`--run` 改 v1 客户端、`--noui` 三别名、`/api/resource/unload`）**只用仓库内现成 SDK 与标准库**，不引入任何三方库；**配置写入仍仅经 `--set` / `--install`**，不新增旁路写入路径——新增 config 键一律进既有白名单并走 `--set` 校验。本节既有口径保持不变。

位置：exe 目录旁 `config.json`（全局键）与 `config/model/<模型>/params.json`（运行参数键，T1 模型参数分目录迁移）；UTF-8；原子写（先写 `.tmp` 再 rename）。

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `port` | 整数 1-65535 | 8765 | 后端 HTTP 端口；**变更需重启后端**（运行中的 `--server` 不迁移监听端口） |
| `models_dir` | 字符串（UTF-8） | exe 旁 `models` | 模型根目录；相对值按 exe 目录解析 |
| `models` | （读取别名） | - | `models_dir` 的同义别名（同义互认；两键同现以 models_dir 为准并告警）；**写入一律归一为 models_dir** |
| `llama_backend` | 字符串（`auto`/`cuda`/`rocm`/`vk`/`cpu`） | `auto` | 活动 llama 后端（同一时间仅一个生效）；`--install llama` 的 `--cuda/--rocm/--vk/--cpu` 显式指定并写回，`--run`/`--show` 按此定位 `bin/llama_<backend>/` |

行为口径（T9 裁定后，`examples/灵枢/src/config/lingshu_config.cpp`）：

- **首次运行自动生成**：`--server` 启动路径、`--run` 启动路径与业务命令路径首次执行时调用 `ensure_default_config` 生成默认 config.json；`--help`、无参探活命中等不落盘路径不生成；**已有文件哪怕损坏也不自动重写**（修复语义只走 `--set`）。
- **键白名单（T3 分文件）**：`config.json` 可写 11 键 = `port`、`models_dir`（含 `models` 别名归一）、`llama_backend`（auto/cuda/rocm/vk/cpu，默认 auto）+ 4 个外部键 + 4 个 v1 键；`config/model/<模型>/params.json` 可写 11 个模型参数键 = 9 个运行参数键 + 2 个预算键（完整清单与形态校验见手册 [config.md](../../docs/开发手册/examples/灵枢/config.md) §1/§3/§6；本表只列最常用三键）；`--set` 未知键与「模型参数键缺 `model=`」都报错退 1，不再静默写废键。
- **键归属表（T1 模型参数分目录迁移）**：

| 键面 | 归属文件 | `--set` 写法 |
|------|----------|--------------|
| 全局键：`port`、`models_dir`、`llama_backend`、外部四键、v1 四键 | exe 旁 `config.json` | `ling_shu --set port=9000`（不带 `model=`） |
| 模型参数键：`context_length`、`gpu_layers`、`thread_count`、`n_batch`、`mlock`、`offload_kv_to_gpu`、`flash_attn`、`kv_cache_type`、`cil_max_history`、`kv_cache_budget_bytes`、`context_budget_tokens` | `config/model/<模型>/params.json`（参数根多套一层 model；两级名两级目录、裸名单级，LM Studio 同构） | `ling_shu --set model=Qwen/Qwen2.5-7B context_length=8192`；**不带 `model=` 报错退 1** |

- **读侧口径（T1/C4）**：`--show`/`--run` 只读 `params.json`（11 键，预算缺省 0 = 不限），目录或文件缺失回内置默认且不写盘；旧 `config.json` 里的运行参数键**不迁移、不读取**，`load_config` 只记迁移告警，全局键照常生效。**预算键双来源**：`config.json` 里既有的预算键降级为后端全局兜底，v1 jit 拉起命中模型参数文件时优先模型侧（含 0）。写侧自动创建目录、先写内置默认再合并 k=v（原子写），同目录 `README.md` 只提供路径（内容回写归后续任务）。
- **损坏回默认**：解析失败不抛出不崩（C10），记 warnings 并回默认值。
- **路径转义**：config 内路径是 JSON 字符串，Windows 反斜杠须写成双反斜杠（`E:\\models`）；**建议经 `--set models_dir=E:/models` 写入**（正斜杠免转义，且走归一与校验链路）。

三档优先级：命令行显式值（`--port` / `--set` 结果）> config.json > 内置默认。

## 7. 模型目录两层扫描与 LM Studio 兼容

扫描口径（T9，`examples/灵枢/src/commands/model_inventory.cpp`，LM Studio / 魔搭落盘全口径兼容）：

| 形态 | 识别规则 | `--list` 展示 |
|------|---------|---------------|
| 一层目录 | 根下目录内含 `.gguf` 等模型文件即一个模型 | 目录名（自家旧安装形态） |
| 两层目录 | 根下目录全是子目录时下探一层，各子目录含 `.gguf` 即一个模型 | `发布者/模型` 复合名（LM Studio 同构） |

- 模型文件判定：扩展名 `.gguf`（大小写不敏感）；含模型文件的目录即模型终态。
- 层数防呆：最多下探两层，不递归更深。
- `--install` 落盘同改两层：`models_dir/<发布者>/<模型名>`（`examples/灵枢/src/model_scope/model_scope_client.cpp` 的 `model_dir_name` / `resolve_install_dir`）。
- `--show` 定位：复合名与裸名都能命中（裸名回退扫两层找模型段匹配）。

**定期增量扫描**（T9）：`--server` 常驻侧每 30s 对 models_dir 做一次快照比对（路径 + mtime + 子项计数），无变动不重扫、有变动才重建清单缓存（`examples/灵枢/src/commands/model_cache.cpp`）；`--list` 命中后端时直接读缓存，data 带 `from_cache=true`；扫描线程不阻塞 HTTP，退出时干净收线。前端直连场景（后端未起）退化为现扫现答。

**业务命令默认人读排版**（T9 裁定）：`--list` 逐行列表 + 表头、`--show` 字段对齐块、set/install/llama/search 键值块；模板固定不含业务判断，缺字段显示占位 `-` 不崩（`examples/灵枢/src/roles/reply_format.cpp`）。

## 8. 魔搭模型搜索与安装

后端模型链路走魔搭公开 API，全程免鉴权、纯 C++（无 python 运行时依赖）。2026-12-03 实测结论：

| 用途 | 方法与路径 | 响应特征 |
|------|-----------|----------|
| 搜索 | PUT /api/v1/dolphin/models | 200，chunked；结果在 Data.Model.Models[]，总数在 Data.Model.TotalCount |
| 详情 | GET /api/v1/models/{namespace}/{name} | 200，chunked；字段在 Data（Path/Name/License/Downloads/StorageSize/Description） |
| 文件清单 | GET /api/v1/models/{namespace}/{name}/repo/files?Revision=master&Root= | 200，chunked；条目在 Data.Files[]，Type=blob 为文件 |
| 小文件下载 | GET /models/{ns}/{name}/resolve/master/{path} | 200 直出，带 Content-Length |
| LFS 文件下载 | 同上 | 302 到 cdn-lfs-cn-*.modelscope.cn 签名 URL，匿名可用；应用侧追重定向后落盘 |

下载完整性（方案 0.4 三层策略，库缺陷本体不修，规避落在灵枢应用层）：

1. 首选库 `http_client::download` 流式落盘；3xx 由应用侧追重定向（库不跟随）。
2. chunked 响应按灵枢应用层解码（`examples/灵枢/src/model_scope/chunked_decode.h` 增量状态机），不改库。
3. 完整性断言：Content-Length 时落盘字节数须精确相等；chunked 路径断言解码累计自洽且 >0；魔搭给 Sha256 时逐文件哈希复核（`examples/灵枢/src/model_scope/sha256.cpp`）。任一步失败删残文件并报错，绝不静默交付截断文件。

`--install` 失败时回滚本轮已写文件与空目录。安装清单按质量轮裁定口径过滤（`filter_install_files`，`examples/灵枢/src/model_scope/model_scope_client.cpp`）：.gguf 文件全要（含全部量化变体），仓库根级 1MB 内元数据小文件（config.json/README.md/LICENSE/tokenizer 配置等）也装；其余（深层重复 LICENSE、无关 md、杂项、超阈值根级文件）跳过，result 的 skipped/skipped_count 字段回传清单，人读排版显示「已跳过 N 个非模型文件」。

## 9. llama.cpp 仓库链路

clone/构建目标：`%TEMP%/lingshu/llama.cpp`（C6 外部目录，T1 GitClient argv 化 clone/pull），产物拷 exe 旁 `bin/llama_<backend>/`（C5 输出平铺 + C9 多后端并存，同一时间仅一个活动后端；后端由 `--install` 的 `--cuda/--rocm/--vk/--cpu` 显式指定并写回 `config.json` 的 `llama_backend`，不指定则自动探测；各后端独立 `build_<backend>` 目录）。**已拷贝产物为整批：`bin/llama-server.exe` + 构建树运行时 DLL（`llama*.dll`/`ggml*.dll`/`mtmd*.dll`，含 `llama-server-impl.dll`）+ 可选 VC 运行库**（按 `build/bin/Release` → `build/Release` → `build/bin` → build 根取命中目录；按小写文件名去重后逐个 `cmake -E copy_if_different`，成功项记入 `copied_artifacts`；构建树未产出 DLL 时只告警提示 `--update` 重编，不判失败）。

`--install llama` 判定表（纯函数 `decide_llama_install`，`examples/灵枢/src/llama_repo/llama_repo_client.cpp`）：

| 条件 | 动作 |
|------|------|
| 带 `--update`，仓库完整 | pull 更新后 cmake 构建 |
| 带 `--update`，半截残目录 / 仓库缺失 | 清理后 clone（或直接 clone）后构建 |
| 不带 `--update`，活动后端 bin/ 已有 llama-server | 零 git/cmake，直接返回已安装状态（含版本）；强制后端时有效 exe_exists 折算 false，不误 skip |
| 不带 `--update`，bin/ 无产物，完整本地仓库 | 本地源码直接 cmake 构建（不 pull） |
| 不带 `--update`，bin/ 无产物，半截残目录 | 清理 → clone → 构建 |
| 不带 `--update`，bin/ 无产物，仓库缺失 | clone → 构建 |

- 构建：`cmake -S <源> -B <源>/build_<backend> -DCMAKE_BUILD_TYPE=Release` + 后端开关，再 `cmake --build --config Release --target llama-server`；auto 保持原口径（CUDA 仅 `-DGGML_CUDA=ON`、ROCm 仅 `-DGGML_HIP=ON`、无栈无开关），强制 cuda/rocm/vk/cpu 显式给三个开关 ON/OFF 抑制旧缓存（Vulkan 用 `-DGGML_VULKAN=ON`，缺依赖由 cmake 报错不回退）。产物按 `build_<backend>/bin/Release` → `build_<backend>/Release` → `build_<backend>/bin` → build_<backend> 根顺序取首个命中目录，把其中的 exe 与运行时 DLL（`llama*`/`ggml*`/`mtmd*`，含 ggml-vulkan.dll）一并拷 `bin/llama_<backend>/`。clone/pull 进度经 T1 回调上报到 `task.download`（phase=clone|pull，未知总量 -1）。
- **GPU 开关**：cmake 配置期探测本机加速栈（`detect_gpu_stack`，查 PATH 上 nvcc/nvidia-smi/rocminfo/hipcc 与 CUDA_PATH；CUDA 优先于 ROCm）——CUDA 追加 `-DGGML_CUDA=ON`、ROCm 追加 `-DGGML_HIP=ON`，均无走默认 CPU 构建。
- `--llama`：未安装报 installed=false；已装从 git describe --tags --always 推断版本（回退 CMakeLists VERSION），bin/ 产物存在性判 built。
- `--show` 的 llama_run_config：not_installed / source_only / built 三态，built 含 version/exe/model 与 note；用户裁定当前阶段不支持模型运行，不输出启动参数建议，运行配置接口占位（exe 路径字段保留供参考）。
- GitHub releases（`--search llama`）：GET api.github.com/repos/ggml-org/llama.cpp/releases，403/429 限速转人读原因不崩；本链路专用取回不发 Connection: close（发则 GitHub 改 chunked 且 schannel 报 missing close_notify 截断，2026-12-03 实测坑）。
- 沙箱拒绝 %TEMP%/lingshu 操作时按 AGENTS 提权，实现报明确错误停步上报，不换目录不降完整性。

## 10. 输出平铺与外部目录

| 路径 | 内容 |
|------|------|
| exe 旁 `config.json` | 运行期首次执行自动生成（§6） |
| exe 旁 `bin/llama_<backend>/` | 活动后端 llama 构建产物（llama-server.exe + llama*/ggml*/mtmd* 运行时 DLL，含 llama-server-impl.dll/ggml-vulkan.dll；可选 VC 运行库）；多后端子目录并存 |
| exe 旁 `ui/` | UI 构型占位（下阶段声明式 UI） |
| exe 旁 `lingshu.ctl` | 后端常驻期间的控制文件（退出清理） |
| exe 旁 `log/` | MES 运行期日志 |
| `%TEMP%/lingshu/llama.cpp` | llama.cpp 源码仓（clone+构建，C6） |
| config 的 models_dir | 模型安装根（默认 exe 旁 models/） |

## 11. 退出码约定

| 退出码 | 语义 |
|--------|------|
| 0 | 成功（含 --help、无参启动、--server 正常拉起、--stop 停机成功） |
| 1 | 业务失败：后端错误码透传（取值 ≥ 1） |
| 2 | 参数矛盾或参数缺失（参数类错误） |
| 3 | 后端拉起/可达/停机目标失败，或顶层未捕获异常（`--run` 另含：后端就绪等待失败、`v1_auth=1` 时取不到 ctl 会话令牌；`--TUI` 另含：拉起自身 `--server` 失败、就绪轮询 50×100ms 超时） |

## 12. 目录结构与模块分册

```
examples/灵枢/
├── CMakeLists.txt                  # 唯一可执行目标 ling_shu；LINGSHU_BUILD_UI 默认 OFF；输出平铺占位
├── README.md                       # 本文件
├── src/
│   ├── main.cpp                    # 入口：UTF-8 argv -> 解析 -> 角色分发 -> 顶层异常兜底（退 3）
│   ├── cli/                        # 命令矩阵解析（cli_options/cli_parser/help_text）
│   ├── roles/                      # 角色接缝：launcher/server/forward/stop/run/tui + run_chat + frontend_protocol + reply_format + stage_placeholder
│   ├── config/                     # lingshu_config（三档/首次生成/白名单/原子写）+ path_text（UTF-8 通道）
│   ├── server/                     # ctl_file（lingshu.ctl 独占创建/校验/清理）
│   ├── commands/                   # command_router（六命令路由）+ model_inventory（两层扫描）+ model_cache（增量缓存）
│   ├── task/                       # task_registry（任务登记/同指令去重/只读快照/进度字段）
│   ├── resource/                   # resource_gate（预算与外部钩子）、resource_api（/api/resource/*）、external_memory_client（T3/T8）
│   ├── v1/                         # /lingshu/v1/* 五端点 + V1Runtime（jit/ttl/缓存/预算）+ 工具调用接缝（T5）
│   ├── registry/                   # RunRegistry 运行会话注册表（run_token 与外部任务 token；T6 起由后端持有）
│   ├── model_scope/                # 魔搭客户端 + chunked_decode + sha256 + http_fetch + model_variants（量化变体）
│   ├── llama_repo/                 # llama.cpp 判定表/clone/构建/GPU 探测/版本推断
│   └── ui/                         # ui_placeholder（LINGSHU_BUILD_UI=ON 才编译）+ lingshu_tui（--TUI 主循环）+ lingshu_tui_pages 与 tui_page_*（五页与鼠标/Ctrl+D 覆盖层，均无条件编译）
└── (tests/ling_shu/ 侧挂单测)
```

开发手册分册（engine 样式，路径自仓库根）：[总览](../../docs/开发手册/examples/灵枢/README.md) · [cli](../../docs/开发手册/examples/灵枢/cli.md) · [roles](../../docs/开发手册/examples/灵枢/roles.md) · [config](../../docs/开发手册/examples/灵枢/config.md) · [commands](../../docs/开发手册/examples/灵枢/commands.md) · [model_scope](../../docs/开发手册/examples/灵枢/model_scope.md) · [llama_repo](../../docs/开发手册/examples/灵枢/llama_repo.md) · [server](../../docs/开发手册/examples/灵枢/server.md) · [frontend](../../docs/开发手册/examples/灵枢/frontend.md) · [external_memory](../../docs/开发手册/examples/灵枢/external_memory.md) · [v1_api](../../docs/开发手册/examples/灵枢/v1_api.md) · [tui](../../docs/开发手册/examples/灵枢/tui.md) · [task](../../docs/开发手册/examples/灵枢/task.md)

## 已知边界

- UI 分支为占位接口（`examples/灵枢/src/ui/ui_placeholder.cpp`），本体待下阶段声明式 UI 接入；LINGSHU_BUILD_UI=ON/OFF 两配置均须编译绿（本期按用户裁定只构建改动测试，未建 ON 全量独立树，由 gate_on/gate_off 门禁代替）。`--TUI` 终端 TUI 与该宏无关（无条件编译，不引入 Window UI 构型）：T3 交付主循环骨架，T4 交付五页框架（`lingshu_tui_pages`：五页枚举与注册表、左导航右内容分栏、焦点管理、键位路由），T5–T7 交付五页真实后端业务；T9/T10A/B/C 交付鼠标操作与库控件反哺（五页 hover/点击/滚轮、导航 hover、Tab 焦点循环、搜索页退格/Delete 与详情列滚轮隔离、Ctrl+D 覆盖层背景填充、设置页靠齐 LM Studio 分组、搜索页量化变体）。键位/焦点/鼠标命中与分栏纯逻辑已有 `test_lingshu_tui_pages`、`test_lingshu_tui_settings`、`test_lingshu_model_search`、`test_lingshu_variants` 与库侧 `test_terminal_ctrl_keys`/`_mouse`/`_layout`/`_control_mouse` 自动化；真机控制台鼠标/视觉与真实魔搭网络验收归用户按手册 [tui.md](../../docs/开发手册/examples/灵枢/tui.md) §9.2 等清单确认。对话界面问题按用户原话第 5 项「对话界面，有些问题，后续在说」挂账待补充。
- `port` 变更需重启后端：`--set port=N` 只写 config，运行中的 `--server` 不迁移监听端口。
- config.json 已有文件损坏时不自动重写；修复走 `--set`。
- `--list` 的 `from_cache` 仅在常驻后端路径出现；前端直连（后端未起）现扫现答。
- 网关先例坑位继承：中文路径 UTF-8 全链转换（`examples/灵枢/src/config/path_text.h` u8 通道）、退出路径不走 MES、单实例只观测不杀。
