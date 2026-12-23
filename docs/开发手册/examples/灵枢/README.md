# examples / 灵枢 —— 单 exe 多角色本地 AI 工具示例手册

> **定位**：灵枢交付物的开发手册总览。灵枢是单 exe 多角色本地 AI 工具（前端启动器 / 后端常驻 / 业务命令 / 本地停机 / 本地运行），前后端经 127.0.0.1 本地 HTTP + `lingshu.ctl` 控制文件协作（网关先例同构）。
> 模块文件：`examples/灵枢/src/**`（唯一可执行目标 `ling_shu`，CMake `examples/灵枢/CMakeLists.txt`）
> 职责：本地模型搜索/安装/清单（魔搭免鉴权 API）、llama.cpp 按需 clone/构建、前端转发与人读排版、后端常驻服务（核心三端点 + `/api/task` + `/api/resource/*` 旁路 + `/lingshu/v1/*` OpenAI 兼容 API）、外部内存调控、`--run` v1 客户端会话、`--task` 一次性任务快照查询。
> 交叉：反哺库 [comm::git 手册](../../communication/git/git_client.md)、[comm::llama 手册](../../communication/llama/llama_server.md)；交付物 README [examples/灵枢/README.md](../../../../examples/灵枢/README.md)；方案 `docs/compose/plans/2026-12-02-2026-12-02-examples-灵枢-全量重构-前后端分离与llama模型管理.md`、专项二 `docs/compose/plans/2026-12-06-2026-12-06-灵枢专项二-外部内存调控-v1-API-流式反哺与noui.md`。

## 目录

- [1 最小开始](#1-最小开始)
- [2 架构总览](#2-架构总览)
- [3 分册索引](#3-分册索引)
- [4 约束速查](#4-约束速查)

## 1 最小开始

构建（`<build树>` 换成你的构建目录，如 `build/t3`）：

```bash
# 配置：LINGSHU_BUILD_UI 默认 OFF（UI 占位接口不编译）
cmake -S . -B <build树> -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DMYLIB_VCPKG_ROOT=E:/Environment/c++/vcpkg -DMYLIB_BUILD_EXAMPLES=ON

# 构建灵枢本体
cmake --build <build树> --config Release --target ling_shu

# 运行帮助（验证 9 种启动模式矩阵 + --stop + --run）
build/bin/Release/灵枢/ling_shu.exe --help
```

跑一次业务命令（先起后端再查列表）：

```bash
build/bin/Release/灵枢/ling_shu.exe --server    # 后端常驻（127.0.0.1:8765 端点面 + exe 旁 lingshu.ctl）
build/bin/Release/灵枢/ling_shu.exe --list      # 另开终端：列本地已安装模型，退出 0
build/bin/Release/灵枢/ling_shu.exe --stop      # 停掉常驻后端，退出 0
```

进一次交互会话（`--run`：复用或拉起后端后真流式对话；`--port` 指定**灵枢后端端口**，8765 保留不可用）：

```bash
build/bin/Release/灵枢/ling_shu.exe --run <发布者>/<模型名> --port 38765
# 输入回车提交；exit / quit / /bye 或 Ctrl+C 退出；本会话自启的后端随之停机
```

跑一次终端 TUI（`--TUI` 与 `--tui` 等价；后端未运行会自动拉起，Esc 或 Ctrl+C 退出）：

```bash
build/bin/Release/灵枢/ling_shu.exe --TUI   # 或 --tui：就绪后进入全屏终端 TUI
build/bin/Release/灵枢/ling_shu.exe --stop  # 收尾停掉常驻后端
```

单测（源文件位于 `examples/灵枢/src`，`tests/ling_shu/` 注册 CTest；`test_ling_shu` 为全量聚合目标）：

```bash
cmake --build <build树> --config Release --target test_ling_shu   # 或单点 --target test_lingshu_config …
ctest --test-dir <build树> -C Release -R "^test_lingshu_" --output-on-failure
```

预期输出：`--help` 打印 9 种启动模式 + `--stop` 本地停机 + `--run` 本地运行 + 互斥规则 + 退出码约定；`--list` 在模型目录为空时输出空列表（不算错）；ctest 全部 `Passed`，退出码 0。

## 2 架构总览

| 角色 | 触发 | 形态 | 接缝文件 |
|------|------|------|---------|
| 前端启动器 | 无参 | 临时进程：探活 → 拉起后端 → UI 分支或退出 | `examples/灵枢/src/roles/role_launcher.cpp` |
| 后端常驻 | `--server` | 常驻 HTTP（端点面 + ctl + 外部钩子 + 30s 增量扫描） | `examples/灵枢/src/roles/role_server.cpp` |
| 业务命令 | `--list/--set/--llama/--search/--install/--show` | 临时进程：转发 → 人读排版 → 退出 | `examples/灵枢/src/roles/role_forward.cpp` |
| 本地停机 | `--stop` | 临时进程：POST /admin/shutdown | `examples/灵枢/src/roles/role_stop.cpp` |
| 本地运行 | `--run <模型名> [--port N]` | 临时进程：复用/拉起后端 → `POST /lingshu/v1/chat/completions` 真流式交互 → 只停自启后端 | `examples/灵枢/src/roles/role_run.cpp` + `run_chat.cpp` |
| 终端 TUI | `--TUI` / `--tui` | 临时进程：端口三档 → 探活 → 未就绪拉起 `--server`（失败退 3）→ 就绪后进全屏终端 TUI（Esc/Ctrl+C 退出） | `examples/灵枢/src/roles/role_tui.cpp` + `src/ui/lingshu_tui.cpp` |

- 命令矩阵 9 种启动模式 + `--stop` 本地停机 + `--run` 本地运行 + `--task` 任务查询，互斥与退出码在解析期判定（[cli.md](./cli.md)）。
- 端点面：核心三端点（/health、/api/command、/admin/shutdown）+ `/api/task` 只读任务快照 + `/api/resource/*` 旁路 + `/lingshu/v1/*` 五端点，端口三档（ctl > config > 默认 8765）（[server.md](./server.md)、[task.md](./task.md)、[frontend.md](./frontend.md)）。
- config.json 首次自动生成、键白名单、models_dir 归一，T1 起每模型运行参数分目录读写与键归属（[config.md](./config.md)）。
- 模型目录两层扫描（一层旧形态 / 两层 发布者/模型）+ 30s 增量扫描（[commands.md](./commands.md)）。
- 魔搭下载 0.4 三层完整性策略（[model_scope.md](./model_scope.md)）。
- llama.cpp 判定表 + GPU 开关 + 产物整批拷贝（exe + 运行时 DLL + 可选 VC 运行库）（[llama_repo.md](./llama_repo.md)）。
- `/lingshu/v1/*` OpenAI 兼容五端点：jit 按需加载、真流式 SSE、cache_ttl/model_ttl、v1_auth 可选鉴权（[v1_api.md](./v1_api.md)）。
- 外部内存调控（注册 / acquire / release / 回调卸载）与任务 token 协议，fail-closed（[external_memory.md](./external_memory.md)）。

## 3 分册索引

| 分册 | 覆盖源码 | 内容 |
|------|---------|------|
| [cli.md](./cli.md) | `examples/灵枢/src/cli/` | 命令矩阵解析、互斥规则、退出码口径、--help 静态文本 |
| [roles.md](./roles.md) | `examples/灵枢/src/roles/` | 六角色接缝（含 `--run` 会话 `run_chat` 与可中断读）、frontend_protocol、reply_format 人读排版 |
| [config.md](./config.md) | `examples/灵枢/src/config/` | config.json 三档优先级、首次生成、键白名单、键归属表、每模型 params.json 分目录读写、path_text u8 通道 |
| [commands.md](./commands.md) | `examples/灵枢/src/commands/` | 六命令路由、两层扫描、快照增量缓存 |
| [model_scope.md](./model_scope.md) | `examples/灵枢/src/model_scope/` | 魔搭 API、chunked 解码、SHA-256、下载完整性三层策略 |
| [llama_repo.md](./llama_repo.md) | `examples/灵枢/src/llama_repo/` | llama.cpp 判定表、clone/构建、GPU 探测、版本推断 |
| [server.md](./server.md) | `examples/灵枢/src/server/` + role_server | 端点面（核心三端点 + `/api/task` + `/api/resource/*` + `/lingshu/v1/*`）、ctl 与 ctl token 分发、外部钩子安装、单实例观测、线程模型与优雅停机、增量扫描线程 |
| [task.md](./task.md) | `examples/灵枢/src/task/` + role_server + v1_runtime | 任务登记表（shared_ptr + mutex）、同指令去重、只读快照与滚动保留、GET /api/task、download/build 进度字段映射、401/405/前缀守卫 |
| [frontend.md](./frontend.md) | 前端路径（main/launcher/forward/stop/run） | 探活顺序、拉起与就绪轮询、转发、`--run` v1 客户端会话与流式读、退出码映射、C1 边界 |
| [tui.md](./tui.md) | `examples/灵枢/src/ui/` + role_tui | `--TUI` 终端 TUI：T3 主循环与终端恢复 + T4 五页框架（页结构/分发接缝、整屏布局与选型、完整键位表、T5-T7 最小开始）、CMake 链接、测试与人工验收清单 |
| [external_memory.md](./external_memory.md) | `examples/灵枢/src/resource/`（external_memory_client、resource_api、resource_gate）+ registry | 外部注册/acquire/release 协议、fail-closed、任务 token 协议、`/api/resource/unload` 九步卸载 |
| [v1_api.md](./v1_api.md) | `examples/灵枢/src/v1/` | `/lingshu/v1/*` 五端点、v1_auth 鉴权、jit 按需加载、cache_ttl/model_ttl、真流式 SSE、工具调用接缝 |

> 手册粒度：examples 侧按模块聚合（一个源码子目录一本分册），不按单头文件拆（库侧手册仍按「一个头文件一本同名 .md」口径）。

## 4 约束速查

| 约束 | 内容 | 检查面 |
|------|------|--------|
| C1 前后端分离 | 6 个业务命令一律前端 HTTP 转发；前端无业务逻辑（`--run` 只作后端 v1 客户端，只读模型定位例外，见 [frontend.md](./frontend.md) §6） | grep 前端源无魔搭/llama/config 写入/模型扫描 |
| C2 单 exe 多角色 | 唯一可执行目标 `ling_shu` | 不建双 exe；互斥规则实测 |
| C3 本地 HTTP + ctl | 127.0.0.1 端点面（核心三端点 + `/api/task` + `/api/resource/*` + `/lingshu/v1/*`）+ lingshu.ctl | 不用命名管道、不建双 exe |
| C4 LINGSHU_BUILD_UI | 默认 OFF；ON 进 UI 占位接口 | 两配置编译绿 |
| C5 输出平铺 | exe 根 config.json、bin/、ui/ | 三目标平铺 |
| C6 外部目录 | llama 在 %TEMP%/lingshu/llama.cpp；模型在 config models_dir | 不污染仓库 |
| C10 JSON 纪律 | 只含 json_value.h 不与 json_parser.h 同 TU；原子写；损坏回默认 | grep 混包含 |
| 方案 C1：TUI 不受 LINGSHU_BUILD_UI 管辖 | `--TUI` 源（role_tui、src/ui/lingshu_tui.*）无条件编译，无 TUI 专属 CMake 选项；无参启动器与 ui_placeholder 现状不变 | grep 两组源无 `#ifdef LINGSHU_BUILD_UI`；diff 启动器/占位无改动 |
| 方案 C10：TUI 无 GUI 依赖 | 终端 TUI 只依赖控制台 VT 输出与原始输入，不 include 窗口/声明式 UI 头 | grep 无 Window/declarative include；链接 mylib_UI + mylib_ui_terminal |
| 退出码 | 0 成功 / 2 参数矛盾 / 3 拉起可达失败或顶层异常 / 业务失败透传（≥1） | `--help` 尾部口径一致 |

易错点：

- `port` 变更需重启后端，运行中的 `--server` 不迁移监听端口。
- config 内路径 JSON 双反斜杠转义；建议经 `--set models_dir=...` 写入（正斜杠免转义）。
- 退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避）；`examples/灵枢/src/main.cpp` 顶层 catch 兜底退 3。
- Windows argv 经 `CommandLineToArgvW` 转 UTF-8 再解析；控制台先 `SetConsoleOutputCP(CP_UTF8)`。
