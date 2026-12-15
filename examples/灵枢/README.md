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
| 后端常驻 | `--server` | 常驻本地 HTTP 服务（核心三端点 + `/api/resource/*` + `/lingshu/v1/*`，exe 旁 lingshu.ctl），不退出 |
| 业务命令 | `--list` `--set` `--llama` `--search` `--install` `--show` | 临时进程：HTTP 转发后端执行，打印结果即退 |
| 本地停机 | `--stop` | 临时进程：探活命中 → POST /admin/shutdown → 退出 0 |
| 本地运行 | `--run <模型名> [--port N]` | 临时进程：复用/拉起后端 → `POST /lingshu/v1/chat/completions` 真流式交互 → 只停本会话自启的后端 |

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

单测目标：`test_lingshu_config`（config 三档/首次生成/键归一/白名单/损坏回默认/原子写）、`test_lingshu_inventory`（两层扫描/快照增量比对）、`test_lingshu_reply_format`（人读排版模板）、`test_lingshu_model_scope`（魔搭 chunked/SHA-256/解析）、`test_lingshu_llama_repo`（GitHub releases/版本推断/判定表）、`test_lingshu_frontend`（端口口径/请求组装/退出码映射）。**全量聚合目标 `test_ling_shu`**（`tests/ling_shu/CMakeLists.txt` 的 `add_custom_target`，专项二追加依赖并入）另含：`test_lingshu_runtime_params`、`test_lingshu_search_cache`、`test_lingshu_registry`、`test_lingshu_job_object`、`test_lingshu_resource_gate`、`test_lingshu_resource_api`、`test_lingshu_run`、`test_lingshu_run_e2e`、`test_lingshu_run_api`（T6）、`test_lingshu_external_memory`（T3）、`test_lingshu_external_unload`（T8）、`test_lingshu_memory_budget`（T4）、`test_lingshu_v1_api`（T5）、`test_lingshu_noui` / `_gate_off` / `_gate_on`（T7）。反哺库测试：`test_git`（tests/communication/git）、`test_llama`（tests/communication/llama）、`test_http_server_stream`（tests/network，T1 流式反哺）。

产物：`build/bin/<配置>/灵枢/ling_shu.exe`；运行期在 exe 旁平铺 `config.json`（首次自动生成）、`bin/`（llama 产物）、`ui/`（UI 构型占位）。

## 3. 命令矩阵（9 种启动模式 + --stop）

| # | 启动方式 | 角色 | 语义 |
|---|---------|------|------|
| 1 | `ling_shu`（无参） | 前端启动器 | 探活 → 拉起 `--server` → UI=ON 进占位接口 / OFF 打印后端地址退出 0 |
| 2 | `ling_shu --server [--port N]` | 后端常驻 | 常驻 HTTP 服务（127.0.0.1 端点面：核心三端点 + `/api/resource/*` + `/lingshu/v1/*`，exe 旁 lingshu.ctl），不退出 |
| 3 | `ling_shu --list` | 业务命令 | 列本地已安装模型（两层扫描口径；常驻后端读缓存 `from_cache`） |
| 4 | `ling_shu --set k=v [k=v …]` | 业务命令 | key=value 对写入 config.json（多对 k=v 属同一命令参数） |
| 5 | `ling_shu --llama` | 业务命令 | 当前 llama.cpp 信息（版本/路径/构建状态） |
| 6 | `ling_shu --search <名称\|llama> [--force]` | 业务命令 | 模型名走魔搭搜索；字面量 llama 走 GitHub releases；结果缓存到 `%TEMP%/lingshu/search/<关键字>/result.json`，命中不联网，带 `--force` 强刷 |
| 7 | `ling_shu --install <名称\|llama> [--update]` | 业务命令 | 模型下载到 config 的 models_dir（两层落盘）；llama 按判定表 clone/构建入 bin/ |
| 8 | `ling_shu --show <名称>` | 业务命令 | 模型详情 + 对应 llama 运行配置 |
| 9 | `ling_shu --help`（`-h`） | 帮助 | 静态帮助文本（argv 表驱动，无业务逻辑），优先级最高 |
| — | `ling_shu --stop` | 本地停机 | 前端本地停机（不经后端业务路由）：探活命中 → POST /admin/shutdown → 退 0；后端未起 → 明确提示退 3；不拉起后端 |
| — | `ling_shu --run <名称> [--port N]` | 本地运行 | 复用或拉起灵枢后端进入交互会话（`POST /lingshu/v1/chat/completions` 逐 token 真流式；llama-server / 注册表 / 闸门全由后端持有，本进程只作 v1 客户端）；`--port` 为灵枢后端端口（8765 保留不可用，显式给不同端口只提示被忽略）；`v1_auth=1` 时从 `lingshu.ctl` 取会话令牌附 Bearer，取不到明确报错退 3；退出只停本会话自启的后端，复用实例保持运行 |

互斥规则（`examples/灵枢/src/cli/cli_parser.cpp`，违反即退 2）：

- `--help` / `-h` 优先级最高，与任何参数并存都只输出帮助退 0。
- `--server` 与 `--stop`/`#3–#8`/`--run` 任一并存 → 退 2；`--stop` 与 `#3–#8`/`--run` 之间互斥（单次一个）。
- `--port` 只允许与 `--server` 或 `--run` 同现，单独出现退 2；无参启动 / 业务命令路径的端口一律读 config（见 §4），`--run` 下 `--port` 是灵枢后端端口（llama 端口由后端分配）。
- `--run` 需恰好 1 个位置操作数（模型名）；`--run --port 8765` 按参数错误退 2（8765 保留给用户自有实例，C6）。
- `--noui` / `--no_ui` / `--no-ui` 三别名任一命中即置 `no_ui`：只修饰无参启动器的 UI 门，不是启动模式、不参与互斥矩阵，可与任意模式并存（非启动器模式无效果）。
- `--update` 是 `--install llama` 的附加限定参数（不新增启动模式），单独出现或与其他模式并存退 2。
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
| POST | `/api/command` | `Authorization: Bearer <ctl token>` | `{"cmd":"list\|set\|llama\|search\|install\|show","args":[…]}` | 200 `{"code":0,"data":…}` 或 `{"code":N,"error":"msg"}` |
| POST | `/admin/shutdown` | `Bearer <ctl token>` | - | 先回 200，延迟 200ms 置退出位（不打断在途响应） |

**旁路与 v1 端点（专项二追加，完整清单与鉴权分层见手册 [server.md](../../docs/开发手册/examples/灵枢/server.md) §1）**：`POST /api/resource/query`、`POST /api/resource/release`、`POST /api/resource/unload`（外部回调卸载）、`POST /api/resource/external/register`（均需 `Bearer <ctl token>`），以及 `/lingshu/v1/*` 五端点（`v1_auth = 1` 时需 `Bearer <ctl token>`，默认匿名）。

**探活顺序**（前端）：读 exe 旁 lingshu.ctl（取 port/token）→ GET /health（校验 `service=lingshu` 握手契约）→ ctl 缺失按 config port 尝试 → 均失败视为后端未起，走拉起路径（ProcessPipe 重入 `--server --port N` + detach + 50×100ms 就绪轮询，`examples/灵枢/src/roles/frontend_protocol.cpp`）。**停机**：`--stop` 前端本地执行，或 Ctrl+C 信号路径；优雅停机唯一退出链 = 置位标志 → `http_server.stop()` → 卸载外部钩子并清注册信息 → 扫描线程 join → 模型缓存清空 → remove_ctl（`examples/灵枢/src/roles/role_server.cpp`）。

## 5. 前端 / 后端职责边界

**前端职责**（非 `--server` 路径，临时进程）：argv 解析与角色分发（`examples/灵枢/src/cli/`）；探活/拉起/就绪轮询（`examples/灵枢/src/roles/role_launcher.cpp`）；业务命令读 ctl → POST /api/command → 人读排版打印 → 按退出码退出（`role_forward.cpp` + `reply_format.cpp`）；`--help` 静态输出（`help_text.cpp`）；`--stop` 本地停机（`role_stop.cpp`）；`--run` 会话（`role_run.cpp` + `run_chat.cpp`：复用/拉起后端 → `/lingshu/v1/chat/completions` 真流式 → 只停自启后端，history 前端滑窗）。

**前端禁止**（C1 检查面）：写 config.json、扫描模型目录、访问魔搭/GitHub、clone/构建 llama、任何文件系统业务操作。

**后端职责**（`--server` 常驻）：HTTP 端点面路由与鉴权（`examples/灵枢/src/roles/role_server.cpp`：核心三端点 + `/api/resource/*` + `/lingshu/v1/*`）；ctl 独占创建/退出清理与 ctl token 分发；config 读写（三档优先级、首次自动生成、原子写）；外部内存钩子安装/卸载（进程内存态，重启失效）；全部业务——模型扫描、魔搭搜索/下载、GitHub releases 查询、llama clone/构建、**llama-server 进程与 RunRegistry/闸门/任务 token 的持有与回收**（`examples/灵枢/src/commands/`、`model_scope/`、`llama_repo/`、`v1/`、`resource/`、`registry/`）；30s 周期增量扫描模型目录并顺带 `sweep_idle` 空闲卸载（§7）。运行期日志走 MES（exe 旁 log/）；退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避）。

## 6. config.json 口径

**设计意图不变声明（专项二 C1，T9 复核）**：灵枢专项二新增的全部能力（外部内存调控、KV/上下文预算、`/lingshu/v1/*` API、`--run` 改 v1 客户端、`--noui` 三别名、`/api/resource/unload`）**只用仓库内现成 SDK 与标准库**，不引入任何三方库；**配置写入仍仅经 `--set` / `--install`**，不新增旁路写入路径——新增 config 键一律进既有白名单并走 `--set` 校验。本节既有口径保持不变。

位置：exe 目录旁 `config.json`；UTF-8；原子写（先写 `.tmp` 再 rename）。

| 键 | 类型 | 默认 | 说明 |
|----|------|------|------|
| `port` | 整数 1-65535 | 8765 | 后端 HTTP 端口；**变更需重启后端**（运行中的 `--server` 不迁移监听端口） |
| `models_dir` | 字符串（UTF-8） | exe 旁 `models` | 模型根目录；相对值按 exe 目录解析 |
| `models` | （读取别名） | - | `models_dir` 的同义别名（同义互认；两键同现以 models_dir 为准并告警）；**写入一律归一为 models_dir** |

行为口径（T9 裁定后，`examples/灵枢/src/config/lingshu_config.cpp`）：

- **首次运行自动生成**：`--server` 启动路径、`--run` 启动路径与业务命令路径首次执行时调用 `ensure_default_config` 生成默认 config.json；`--help`、无参探活命中等不落盘路径不生成；**已有文件哪怕损坏也不自动重写**（修复语义只走 `--set`）。
- **键白名单**：`port`、`models_dir`（含 `models` 别名归一）+ 9 个运行参数键 + 2 个预算键 + 4 个外部键 + 4 个 v1 键，共 21 键可写（完整清单与形态校验见手册 [config.md](../../docs/开发手册/examples/灵枢/config.md) §1/§3；本表只列最常用两键）；`--set` 未知键报错退 1，不再静默写废键。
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

clone/构建目标：`%TEMP%/lingshu/llama.cpp`（C6 外部目录，T1 GitClient argv 化 clone/pull），产物拷 exe 旁 `bin/`（C5 输出平铺）。**已拷贝产物为整批：`bin/llama-server.exe` + 构建树运行时 DLL（`llama*.dll`/`ggml*.dll`/`mtmd*.dll`，含 `llama-server-impl.dll`）+ 可选 VC 运行库**（按 `build/bin/Release` → `build/Release` → `build/bin` → build 根取命中目录；按小写文件名去重后逐个 `cmake -E copy_if_different`，成功项记入 `copied_artifacts`；构建树未产出 DLL 时只告警提示 `--update` 重编，不判失败）。

`--install llama` 判定表（纯函数 `decide_llama_install`，`examples/灵枢/src/llama_repo/llama_repo_client.cpp`）：

| 条件 | 动作 |
|------|------|
| 带 `--update`，仓库完整 | pull 更新后 cmake 构建 |
| 带 `--update`，半截残目录 / 仓库缺失 | 清理后 clone（或直接 clone）后构建 |
| 不带 `--update`，bin/ 已有 llama-server | 零 git/cmake，直接返回已安装状态（含版本） |
| 不带 `--update`，bin/ 无产物，完整本地仓库 | 本地源码直接 cmake 构建（不 pull） |
| 不带 `--update`，bin/ 无产物，半截残目录 | 清理 → clone → 构建 |
| 不带 `--update`，bin/ 无产物，仓库缺失 | clone → 构建 |

- 构建：`cmake -S <源> -B <源>/build -DCMAKE_BUILD_TYPE=Release` + 加速栈开关，再 `cmake --build --config Release --target llama-server`；产物按 `build/bin/Release` → `build/Release` → `build/bin` → build 根顺序取首个命中目录（该目录须有 llama-server 可执行文件），把其中的 exe 与运行时 DLL 一并拷 exe 旁 `bin/`。
- **GPU 开关**：cmake 配置期探测本机加速栈（`detect_gpu_stack`，查 PATH 上 nvcc/nvidia-smi/rocminfo/hipcc 与 CUDA_PATH；CUDA 优先于 ROCm）——CUDA 追加 `-DGGML_CUDA=ON`、ROCm 追加 `-DGGML_HIP=ON`，均无走默认 CPU 构建。
- `--llama`：未安装报 installed=false；已装从 git describe --tags --always 推断版本（回退 CMakeLists VERSION），bin/ 产物存在性判 built。
- `--show` 的 llama_run_config：not_installed / source_only / built 三态，built 含 version/exe/model 与 note；用户裁定当前阶段不支持模型运行，不输出启动参数建议，运行配置接口占位（exe 路径字段保留供参考）。
- GitHub releases（`--search llama`）：GET api.github.com/repos/ggml-org/llama.cpp/releases，403/429 限速转人读原因不崩；本链路专用取回不发 Connection: close（发则 GitHub 改 chunked 且 schannel 报 missing close_notify 截断，2026-12-03 实测坑）。
- 沙箱拒绝 %TEMP%/lingshu 操作时按 AGENTS 提权，实现报明确错误停步上报，不换目录不降完整性。

## 10. 输出平铺与外部目录

| 路径 | 内容 |
|------|------|
| exe 旁 `config.json` | 运行期首次执行自动生成（§6） |
| exe 旁 `bin/` | llama 构建产物（llama-server.exe + llama*/ggml*/mtmd* 运行时 DLL，含 llama-server-impl.dll；可选 VC 运行库） |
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
| 3 | 后端拉起/可达/停机目标失败，或顶层未捕获异常（`--run` 另含：后端就绪等待失败、`v1_auth=1` 时取不到 ctl 会话令牌） |

## 12. 目录结构与模块分册

```
examples/灵枢/
├── CMakeLists.txt                  # 唯一可执行目标 ling_shu；LINGSHU_BUILD_UI 默认 OFF；输出平铺占位
├── README.md                       # 本文件
├── src/
│   ├── main.cpp                    # 入口：UTF-8 argv -> 解析 -> 角色分发 -> 顶层异常兜底（退 3）
│   ├── cli/                        # 命令矩阵解析（cli_options/cli_parser/help_text）
│   ├── roles/                      # 角色接缝：launcher/server/forward/stop/run + run_chat + frontend_protocol + reply_format + stage_placeholder
│   ├── config/                     # lingshu_config（三档/首次生成/白名单/原子写）+ path_text（UTF-8 通道）
│   ├── server/                     # ctl_file（lingshu.ctl 独占创建/校验/清理）
│   ├── commands/                   # command_router（六命令路由）+ model_inventory（两层扫描）+ model_cache（增量缓存）
│   ├── resource/                   # resource_gate（预算与外部钩子）、resource_api（/api/resource/*）、external_memory_client（T3/T8）
│   ├── v1/                         # /lingshu/v1/* 五端点 + V1Runtime（jit/ttl/缓存/预算）+ 工具调用接缝（T5）
│   ├── registry/                   # RunRegistry 运行会话注册表（run_token 与外部任务 token；T6 起由后端持有）
│   ├── model_scope/                # 魔搭客户端 + chunked_decode + sha256 + http_fetch
│   ├── llama_repo/                 # llama.cpp 判定表/clone/构建/GPU 探测/版本推断
│   └── ui/                         # UI 占位接口（LINGSHU_BUILD_UI=ON 才编译）
└── (tests/ling_shu/ 侧挂单测)
```

开发手册分册（engine 样式，路径自仓库根）：[总览](../../docs/开发手册/examples/灵枢/README.md) · [cli](../../docs/开发手册/examples/灵枢/cli.md) · [roles](../../docs/开发手册/examples/灵枢/roles.md) · [config](../../docs/开发手册/examples/灵枢/config.md) · [commands](../../docs/开发手册/examples/灵枢/commands.md) · [model_scope](../../docs/开发手册/examples/灵枢/model_scope.md) · [llama_repo](../../docs/开发手册/examples/灵枢/llama_repo.md) · [server](../../docs/开发手册/examples/灵枢/server.md) · [frontend](../../docs/开发手册/examples/灵枢/frontend.md) · [external_memory](../../docs/开发手册/examples/灵枢/external_memory.md) · [v1_api](../../docs/开发手册/examples/灵枢/v1_api.md)

## 已知边界

- UI 分支为占位接口（`examples/灵枢/src/ui/ui_placeholder.cpp`），本体待下阶段声明式 UI 接入；LINGSHU_BUILD_UI=ON/OFF 两配置均须编译绿。
- `port` 变更需重启后端：`--set port=N` 只写 config，运行中的 `--server` 不迁移监听端口。
- config.json 已有文件损坏时不自动重写；修复走 `--set`。
- `--list` 的 `from_cache` 仅在常驻后端路径出现；前端直连（后端未起）现扫现答。
- 网关先例坑位继承：中文路径 UTF-8 全链转换（`examples/灵枢/src/config/path_text.h` u8 通道）、退出路径不走 MES、单实例只观测不杀。
