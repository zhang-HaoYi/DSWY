# 网关主程序（examples/网关）

单 exe 网关示例：**默认角色是探活启动器**（探活成功即打印「网关服务正确」退出），**带 `--server` 字段则成为常驻网关后台**——提供 exe 目录 `web/` 静态托管、`sk-` token 全量治理鉴权（注册签发 / JSON 台账 / Cookie+Bearer 双轨 / 过期吊销限流审计 / admin·user 分层）、双目录 manifest 插件扫描与「接管网址前缀 → 反向代理透传」。

- target 名：`gateway`（ASCII），`OUTPUT_NAME`：`网关主程序`
- 产物落位（三级）：`build/bin/<Config>/网关/网关主程序/`，exe、`web/`、`插件/`、`log/` 与运行期 DLL 同居该目录
- 方案与各轮验收证据：`docs/compose/plans/2026-11-24-2026-11-24-网关主程序-网页托管-token鉴权与插件注册.md`；实现轮/质量轮/修复轮检查点在 `%TEMP%/dsh-checkpoints/` 与 `docs/compose/checkpoints/` 的会话目录下

---

## 1. 架构

单进程、单 exe、双角色；一次启动只有一条进程路径被执行（C1）。

```
用户双击/命令行
   │
   ├─ 无 --server ──► 探活启动器 run_launcher(main.cpp)
   │                    ├ GET http://127.0.0.1:<port>/health
   │                    │   200 且 status=ok 且 service=gateway
   │                    │   ⇒ 打印「网关服务正确：…」→ 退出 0
   │                    └ 否则 ⇒ ProcessPipe 拉起自身 {--server --port <port>}
   │                         → 50×100ms 轮询 /health 就绪 → 打印「网关后台已启动」→ 退出 0
   │
   ├─ --stop ──────► 停机控制端 run_stop(main.cpp)（T8）
   │                    ├ GET /health 探活：无健康实例 ⇒ 明确报错退出非 0
   │                    ├ 读 gateway.ctl：校验 PID 存活 + 端口匹配（不匹配/PID 死
   │                    │   ⇒ 明确报错「可删过期控制文件」，绝不误停其它进程，C5）
   │                    ├ 凭据：控制文件令牌优先；缺文件回退 env GW_ADMIN_TOKEN
   │                    ├ POST /admin/shutdown（Bearer）→ 200
   │                    └ 轮询 /health 确认退出 ⇒ 「停机完成」→ 退出 0
   │
   └─ --server ─────► 常驻网关后台 run_server(server.cpp)
                        ├ 入口再探活（已有健康实例 ⇒ 本实例让位退出 0，C3 兜底）
                        ├ gateway_config 加载（gateway.json 缺省/非法 → 全默认）
                        ├ auth_service.initialize（台账加载 / 审计绑定 / 首启 admin bootstrap）
                        ├ plugin_registry.scan（双目录 manifest，扫描不到只告警）
                        ├ register_routes（顺序敏感，见 §8.4；含 POST /admin/shutdown）
                        ├ 独占创建 gateway.ctl（一次性令牌 + PID + 端口，失败告警不阻断）
                        ├ http_server.start()（0.0.0.0:<port>，server_name=Gateway/1.0）
                        ├ Windows：GetExtendedTcpTable 只读观测，仅保留最小 PID（C3 兜底）
                        ├ while(running) 100ms 轮询 → 信号或停机指令 ⇒ http_server.stop()
                        └ 优雅退出后删除 gateway.ctl（删除失败吞错仅告警）
```

组成模块（`examples/网关/网关主程序/`，`add_executable(gateway ...)` 收录 **13 个 `.cpp`**：`main / auth / auth_session / gateway_config / health / ledger / local_control / password_hash / plugin_proxy / plugin_registry / process / server / static_web`；下表按模块把 `.hpp/.cpp` 合并列出）：

| 文件 | 职责 |
|------|------|
| `main.cpp` | argparse 三角色分发（启动器/`--server` 后台/`--stop` 停机控制端）、CLI `--port` 覆盖、`main()` 顶层 try/catch 兜底（返回 3，绝不 0xC0000409） |
| `server.cpp` | 常驻角色：`register_routes` 全部路由注册、信号处理、单实例兜底、退出期 stdout 静音、gateway.ctl 写入/退出清理、`/admin/shutdown` 端点（延迟置位时序见 §8.1 #14） |
| `gateway_config.hpp/.cpp` | `gateway.json` 解析（9 字段 + 未知字段告警 + 类型错误回默认 + 缺省不生成） |
| `health.hpp/.cpp` | `probe_health`：`http_client` GET `/health` 判 200 + `status=ok` + `service=gateway` |
| `process.hpp/.cpp` | `spawn_self_server`（ProcessPipe 拉起自身，detach）+ `wait_until_ready`（50×100ms） |
| `static_web.hpp/.cpp` | 静态托管：19 项 MIME、百分号解码、路径穿越 403、`check_web_root` 三段告警、404/403 页 |
| `path_text.hpp` | 路径 ↔ UTF-8 唯一转换入口（`to_utf8` / `path_from_utf8` / `to_native_narrow`） |
| `auth_types.hpp` | 扁平台账条目、角色/状态/来源/判定枚举、`token_mask` |
| `auth.hpp/.cpp` | `auth_service`（注册/登录/登出/me/双轨鉴权/管理分发/bootstrap）+ `admin_route_table`（C10 扩充点） |
| `auth_session.hpp/.cpp` | `session_store`（会话 id→用户+token，服务端 TTL 惰性清理）、`rate_limiter`（固定窗口）、`audit_log`（JSONL 追加） |
| `ledger.hpp/.cpp` | JSON 台账 `{version,entries[]}`，原子写（`.tmp`→rename），损坏降级 503 且不覆盖原文件 |
| `local_control.hpp/.cpp` | T8 本机控制文件 gateway.ctl：独占创建（`CREATE_NEW`/`O_EXCL`，已存在即拒）、行式解析、PID 存活探测（C5 防误杀）、控制令牌轨校验（`uid::sk_token_equal` 常量时间）、退出清理 |
| `password_hash.hpp/.cpp` | OpenSSL PBKDF2-HMAC-SHA256（120000 迭代 / 16B 盐 / 32B 输出），`CRYPTO_memcmp` 校验 |
| `plugin_registry.hpp/.cpp` | 双目录 manifest 扫描、重名规则、内存注册表、`to_json(detailed)` |
| `plugin_proxy.hpp/.cpp` | 接管前缀反向代理：逐字段透传 + 路径重写 + 逐跳头剥离 + 网关凭证头排除 + `dechunk_body`（分帧不完整 → 502） |

依赖库模块：`mylib_network`（http_server/http_client/url_parser，PUBLIC 传递 OpenSSL）、`mylib_file`、`mylib_communication`（ProcessPipe）、`mylib_parser`（json_value/argparse）、`mylib_message`（MES）、`mylib_runtime`（线程池）、`mylib_id`（`uid::generate_sk_token` 等，C13）。Windows 另链 `iphlpapi`。

---

## 2. 构建与运行

### 2.1 构建

```powershell
# 前置：必须先杀净所有网关进程，否则链接期报 LNK1104（exe 被占用）
Get-Process 网关主程序 -ErrorAction SilentlyContinue | Stop-Process -Force

cmake --build build --target gateway --config Release
```

产物：

```
build/bin/Release/网关/网关主程序/
├── 网关主程序.exe
├── libcrypto-3-x64.dll      # vcpkg applocal 自动部署
├── libssl-3-x64.dll
├── web/                     # POST_BUILD 从 examples/网关/网关主程序/res/web 复制
├── 插件/                    # POST_BUILD 从 examples/网关/插件 复制
└── log/                     # 运行期由 MES 创建
```

构建约定：

- 门禁：`examples/网关/CMakeLists.txt` 判 `MYLIB_BUILD_EXAMPLES`（默认值不动）；`网关主程序/CMakeLists.txt` 判 7 个依赖库 target 齐备，缺则 `message(WARNING)` + `return()`，不判失败。
- `examples/CMakeLists.txt` 只追加一行 `add_subdirectory(网关)`。
- **不要重新引入 `$<TARGET_RUNTIME_DLLS>`**：本工程该 genex 展开为空，`copy_if_different` 参数不足会导致构建失败（已踩过，注释留在 CMakeLists 里）。
- **exe 外拷必须带 `libcrypto-3-x64.dll` 与 `libssl-3-x64.dll`**，否则运行期 `0xC0000135`（DLL 未找到）；这两个 DLL 由 vcpkg applocal 在构建后自动部署到 exe 旁，不要手工维护复制规则。
- 中文 `OUTPUT_NAME` 与中文路径在 MSVC+CMake 下依赖 UTF-8 BOM / `/utf-8`；改动 CMake 文件请保持 BOM 与既有编码。

### 2.2 运行

```powershell
cd build\bin\Release\网关\网关主程序
.\网关主程序.exe                  # 首次：拉起后台并退出；再次：打印「网关服务正确」后退出
.\网关主程序.exe --port 8099      # 覆盖端口（也覆盖 gateway.json）
.\网关主程序.exe --server --port 8099   # 直接以常驻后台运行（正常由启动器拉起）
.\网关主程序.exe --stop           # 停机控制端：优雅停止本机后台实例（T8）
.\网关主程序.exe --stop --port 8099     # 停止指定端口的后台实例
```

后台就绪判据：`GET http://127.0.0.1:<port>/health` → `200` + `{"status":"ok","service":"gateway"}`。
优雅退出：Ctrl+C / Ctrl+Break / 关闭控制台 / 关机（Windows）或 SIGINT/SIGTERM（POSIX），或 `--stop` / `POST /admin/shutdown`（T8 停机指令），走 `http_server.stop()`，退出码 0。

### 2.3 本机控制文件 gateway.ctl（T8）

后台 `--server` 启动时在 **exe 目录**独占创建 `gateway.ctl`（已存在即告警不覆盖、不阻断启动），优雅退出时自动删除。格式为行式 `key=value`（UTF-8）：

```
token=<sk- 开头 35 字符一次性随机令牌（uid::generate_sk_token 生成，独立于台账 admin token）>
pid=<后台进程 PID>
port=<监听端口>
issued=<签发时间，epoch 秒>
```

`--stop` 读取该文件：校验 PID 存活 + 端口匹配后用其中令牌调 `POST /admin/shutdown`（免记 token —— 能用控制台的人员默认为运维）。文件缺失/不可读时回退环境变量 `GW_ADMIN_TOKEN`（台账 admin token）。安全边界见 §10 #60/#61。

---

## 3. 双角色用法

### 3.1 探活启动器（默认角色，无 `--server`）

| 情形 | 行为 | 退出码 |
|------|------|--------|
| `/health` 返回 200 且 `status=ok`、`service=gateway` | 打印 `网关服务正确：127.0.0.1:<port>/health 返回 200 且 status=ok、service=gateway` | 0 |
| 无应答 / 状态码非 200 / 状态字段不符 | 打印 `网关未就绪（<原因>），拉起后台：--server --port <port>`，经 ProcessPipe 拉起自身；就绪后打印 `网关后台已启动：127.0.0.1:<port>/health 就绪` | 0 |
| 拉起自身失败 | 打印 `网关后台启动失败：拉起自身进程失败 —— <原因>` | 1 |
| 拉起成功但 5s（50×100ms）内未就绪 | 打印 `网关后台启动失败：第 N/50 次探测失败：<原因>（等待 5000ms 超时）` | 1 |
| `--port` 非法（不在 1-65535） | 打印 `参数非法：--port 需在 1-65535 之间（收到 N）` | 2 |
| 参数解析异常 | 打印 `参数解析失败：<原因>` | 2 |
| 任何异常逃到 `main()` 顶层 | 打印 `网关异常终止：<原因>` | 3 |

启动器同时会打印 `[配置] <告警>` 与 `[网页] <缺页提示>`（C7：web_root 目录缺失 / 主 html 缺失时明示「网页不可用，服务其余功能正常」）。启动器是退出路径，**全程 `std::cout`，不调用 MES/LOG**（C2）。

### 3.2 常驻网关后台（`--server`）

| 情形 | 行为 | 退出码 |
|------|------|--------|
| 入口探活发现端口已有健康实例 | 打印 `网关后台: 端口 <port> 已有健康网关实例，本实例退出（防重复 C3）` | 0 |
| 绑定成功，但 GetExtendedTcpTable 观测到多个监听者且本进程非最小 PID | 打印 `网关后台: 端口 <port> 检测到 N 个监听实例，本实例 PID=<mine> 非最早（PID=<earliest>），退出以保证单实例（C3）` | 0 |
| `http_server.start()` 失败 | 打印 `网关后台启动失败：无法监听 0.0.0.0:<port>` | 1 |
| 收到退出信号或停机指令 | 打印 `网关后台: 收到退出信号，正在优雅关闭（等待在途请求）...`，随后 stderr 打印 `网关后台已停止，进程退出 0` | 0 |
| gateway.ctl 独占创建失败（已存在/不可写/熵源不可用） | `\|WAR\|控制文件: <原因>…本次启动继续（C7 降级）`；此时 `--stop` 需走 GW_ADMIN_TOKEN 回退 | 0（照常启动） |

### 3.3 停机控制端（`--stop`，T8）

| 情形 | 行为 | 退出码 |
|------|------|--------|
| 探活通过 + 控制文件令牌有效 + POST 200 + 后台确认退出 | 打印 `停机：向 127.0.0.1:<port>/admin/shutdown 发送停机指令（凭据：控制文件 gateway.ctl…）` → `停机指令已被接受（HTTP 200）…` → `停机完成：…已优雅退出` | 0 |
| 探活失败 | 打印 `停机失败：本机 <port> 无健康实例（<原因>）` | 1 |
| 控制文件 PID 已死（强杀残留） | 打印 `停机失败：控制文件过期 —— 记录的 PID <pid> 已不存在…未发起停机请求` + 删除指引，**绝不误停其它进程**（C5） | 1 |
| 控制文件端口与 `--port` 不匹配 | 打印 `停机失败：控制文件端口 <p1> 与目标端口 <p2> 不匹配（可能属另一实例）…`（C5） | 1 |
| 控制文件缺失且未设 `GW_ADMIN_TOKEN` | 打印 `停机失败：控制文件不可用（<原因>），且未设置 GW_ADMIN_TOKEN…` + 凭据指引 | 2 |
| 令牌不匹配 / 未持令牌 | `/admin/shutdown` 回 401，打印 `停机失败：…返回 HTTP 401…` | 1 |
| 指令已接受但 6s 后 `/health` 仍存活 | 打印 `停机异常：指令已接受（200）但 6 秒后 /health 仍有响应…`（无强杀升级，见 §10 #62） | 1 |
| `--server` 与 `--stop` 并存 | 打印 `参数矛盾：--server 与 --stop 不可同时使用` | 2 |

控制端是退出路径，全程 `std::cout`（C2，与启动器一致）。

### 3.4 字段说明

| 字段 | 形式 | 说明 |
|------|------|------|
| `--server` / `-s` | 布尔开关 | 以常驻网关后台角色运行；不带即探活启动器 |
| `--stop` | 布尔开关 | 停机控制端：探活 → 读 gateway.ctl（回退 `GW_ADMIN_TOKEN`）→ `POST /admin/shutdown`；与 `--server` 互斥（并存报参数矛盾退出 2） |
| `--port` / `-p` | 整数 1-65535 | HTTP 端口，**优先级：`--port` > `gateway.json` 的 `port` > 默认 8080**；`--stop` 用它定位目标实例并与控制文件端口比对 |

未知位置参数会被忽略并打印 `[参数] 忽略未知位置参数 …`。

### 3.5 并发拉起与单实例（C3：先探活后拉起，不引入锁文件/互斥量）

三道兜底，全部只观测、不终止任何其它进程（全源无 `TerminateProcess`；T8 的 `OpenProcess` 仅 `SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION` 只读探活，不杀进程）：

1. **启动器先探活**：已有健康实例则不拉起。
2. **后台入口再探活**：迟到的实例发现端口已有健康网关，直接退出 0。
3. **Windows 绑定后观测**：库 `tcp_server` 启用 `SO_REUSEADDR`，同一瞬间可多实例 bind 成功；绑定稳定后 500ms 用 `GetExtendedTcpTable(TCP_TABLE_OWNER_PID_LISTENER)` 列出该端口全部监听者，**仅 PID 最小者存活**，其余 `server.stop()` 后退出 0。Linux 下 `SO_REUSEADDR` 不允许同址双监听，天然单实例，无此步。

**已知边界**：若端口上存在「已监听但不健康、且 PID 更小」的僵死实例，新健康实例会让位导致启动器就绪失败（理论边界，未实测触发）。

---

## 4. gateway.json 配置

配置文件位置：**exe 目录下的 `gateway.json`**（`file::get_executable_path().parent_path()`）。

**缺省不生成**：文件不存在时全部使用默认值，只在启动器打印 `[配置] gateway.json 不存在，全部使用默认值（不自动生成）`，不会写出任何文件。手改出语法错误同样不致命——解析失败回退**全部默认值**并告警 `gateway.json 解析失败（<原因>），全部使用默认值`（早期版本会 exit 3，已修）。

### 4.1 九个字段

| JSON 键 | 类型 | 默认值 | 说明 |
|---------|------|--------|------|
| `port` | number 1-65535 | `8080` | 监听端口；越界回默认 8080 并告警。可被 CLI `--port` 覆盖 |
| `web_root` | string | `<exe>/web` | 静态网页根；相对路径按 exe 目录解析，绝对路径原样。缺目录只告警（C7），`GET /` 返回 404「主页缺失」 |
| `ledger_path` | string | `<exe>/gateway_ledger.json` | token 台账 JSON（`{version,entries[]}`）；不存在按全新台账启动；损坏/不可读 → 降级 503 且**不覆盖原文件** |
| `audit_path` | string | `<exe>/gateway_audit.jsonl` | 审计 JSONL，每动作一行（`ts/user/token(掩码)/ip/action/result/route/detail`）；打开失败只告警并丢弃该条 |
| `plugin_scan_dirs` | string 数组 | `[<exe>/插件, <exe>/web/plugins]` | 插件扫描目录，**顺序即优先级**（先扫到者胜出）；空数组 = 不扫描任何插件 |
| `rate_limit` | number > 0 | `120` | 每 token 每分钟配额（固定窗口）。⚠ 配置键是 `rate_limit`，结构体字段名是 `rate_limit_per_minute`（两者不同名，改配置用 `rate_limit`） |
| `token_ttl_seconds` | number > 0 | `604800` | 注册/签发 token 的有效期秒数（默认 7 天）；`0` 不通过配置表达「永不过期」，admin 签发时传 `ttl_seconds<=0` 才落 `expires_at=0` |
| `allow_register` | boolean | `true` | 是否开放自助注册；`false` 时 `POST /api/register` → 403 `register_disabled` |
| `admin_bootstrap` | boolean | `true` | 台账无 active admin 时是否自动签发并把 token 打印到控制台 |

### 4.2 解析规则

- **CLI 覆盖文件**：仅 `--port` 有覆盖能力（`--port` > `gateway.json.port` > 8080）。其余字段只能改文件，改后需重启（配置只在启动期读一次）。
- 未知字段：忽略并告警 `gateway.json 未知字段忽略: <key>`。
- 类型错误：告警 `gateway.json 字段 <key> 类型错误（应为 <expect>），使用默认值`，该字段回默认。
- 所有路径字段内部以 **UTF-8** 存储（`to_cfg_string`/`to_utf8`），下游一律经 `path_from_utf8` 还原——不要用 `fs::path(std::string)` 直接构造中文路径（窄构造按本地 ACP/GBK 解释 UTF-8 字面量，实测把「插件」变成「鎻掍欢」）。

### 4.3 示例

```json
{
  "port": 8099,
  "web_root": "web",
  "ledger_path": "gateway_ledger.json",
  "audit_path": "gateway_audit.jsonl",
  "plugin_scan_dirs": ["插件", "web/plugins"],
  "rate_limit": 60,
  "token_ttl_seconds": 86400,
  "allow_register": true,
  "admin_bootstrap": true
}
```

---

## 5. 目录与网页体系

源树 `examples/网关/网关主程序/res/web/` 是网页体系的**单一来源**，POST_BUILD `copy_directory` 到 exe 旁 `web/`（逐文件 SHA256 一致）。插件开发源目录 `examples/网关/插件/` 同样复制到 exe 旁 `插件/`。

```
web/
├── index.html          # 唯一壳：唯一拥有 <head>/<body> 的页面，<main id="app"> 为视图容器
├── views/              # 视图片段（纯 <main> 内容，无 head/body/script）
│   ├── dashboard.html  ├── transit-1.html  ├── transit-2.html
│   ├── transit-3.html  ├── admin.html      └── login.html
├── partials/           # 网关本体公共片段：sidebar.html / topbar.html / footer.html
├── css/gateway.css     # 网关本体样式
├── js/app.js           # 网关本体壳脚本（装配 partials、注入 views、hashchange、C7 降级）
├── js/views.js         # 网关本体视图行为（window.GatewayViews[视图名]）
└── plugins/            # 插件自维护区（插件自带 css/js/资源），网关只读不改
```

静态路由**只开放**：精确 `GET /`、`GET /index.html`，前缀 `/views/ /partials/ /css/ /js/ /plugins/`。其余路径落兜底 404；目录请求（如 `/css/`）一律 404（不列目录）；路径穿越（`../`、`%2e%2e`、`%5c`、盘符、UNC、`%00`）解码后一律 **403 且不打开文件**（`sanitize_request_path` 单一真源 + `weakly_canonical` 双防线）。

### 5.1 网页契约表

| 文件 | 归属 | 契约 |
|------|------|------|
| `index.html` | 网关本体 | **唯一壳**：唯一含 `<!DOCTYPE>`/`<html>`/`<head>`/`<body>` 的页面；含 `charset=UTF-8`、`lang="zh-CN"`、`<main id="app">`；按顺序引入 `js/views.js` → `js/app.js`；**不得**把视图正文写进壳；用 `<link rel="icon" href="data:,">` 抑制 favicon 404 噪音 |
| `views/*.html` | 视图（片段） | **纯 `<main>` 内容**，禁止 `<!DOCTYPE>`/`<html>`/`<head>`/`<body>`；**禁止内联 `<script>`**（见 §6.1）；由 `js/app.js` 以 `app.innerHTML = html` 注入 `#app`；单个文件缺失只降级，不影响其余视图（C7） |
| `partials/sidebar.html` | 网关本体 | 纯片段，注入 `#sidebar-slot`；导航项必须带 `data-view="<视图名>"`（与 `js/app.js` 的 `VIEWS` 表键一致）；不得含 `<script>` |
| `partials/topbar.html` | 网关本体 | 纯片段，注入 `#topbar-slot`；必须提供 `#topbar-title`、`#topbar-crumb`、`#menu-toggle`、`#health-pill`/`#health-text`、`#clock`；注入后壳会立即用当前视图重写标题（竞态修复） |
| `partials/footer.html` | 网关本体 | 纯片段，注入 `#shell-footer`；缺失静默 |
| `css/gateway.css` | 网关本体 | 常规样式表；`.code-line` 用 `pre-wrap + break-all`，否则多行目录树被裁切、长 JSON 撑破整页（已踩过） |
| `js/app.js` | 网关本体 | 壳脚本：`VIEWS` 表（键 = 视图名 = `views/<名>.html`）、`hashchange` 深链、`loadSeq` 请求序号防过期响应、`syncTopbar` 标题唯一入口、`initView` 调 `window.GatewayViews[名]`、C7 降级卡 + 重试按钮、`/health` 药丸轮询 |
| `js/views.js` | 网关本体 | 视图行为注册表：`window.GatewayViews = { 视图名: function(){} }`；**必须幂等**（每次注入都是全新 DOM，会重复调用） |
| `plugins/**` | 插件 | 插件自维护区：插件自带的 css/js/图片放这里，通过 `/plugins/...` 访问；网关只读不改；与 `examples/网关/插件/<插件名>/manifest.json` 是**两回事**（后者是注册表扫描源，前者是静态资源区） |
| `.gitkeep` | 网关本体 | 占位，保证 POST_BUILD `copy_directory` 对空目录也能成功 |
| `.git/`、`.web_builder/` | 构建器残留 | ⚠ 会随 POST_BUILD 一起复制进产物 `web/`，属已知挂账（见 §10 #4） |

### 5.2 视图清单

| 视图名 | 文件 | 侧栏编号 | 说明 |
|--------|------|----------|------|
| `dashboard` | `views/dashboard.html` | 01 概览 | 默认视图；`/health` 药丸 + SVG 面积图 + 统计卡 |
| `transit-1` | `views/transit-1.html` | 02 账号与会话 | 登录/注册/当前会话（真实接口） |
| `transit-2` | `views/transit-2.html` | 03 接口清单 | 接口表（文案含过时进度表述，见 §10 #9） |
| `transit-3` | `views/transit-3.html` | 04 静态资源 | 目录分工与静态区说明 |
| `admin` | `views/admin.html` | 05 管理台 | admin token 输入、台账/路由表/签发（真实接口） |
| `login` | `views/login.html` | 06 登录 / 注册 | 双表单（真实接口） |

---

## 6. 网页体系开发指引

### 6.1 ⚠ 最重要的一条：`views/*.html` 里写内联 `<script>` 会**静默失效**

片段由 `js/app.js` 通过 `app.innerHTML = html` 注入。按 HTML 规范，**`innerHTML` 注入的 `<script>` 不会执行**（脚本不参与解析执行），既不报错也没有任何提示——按钮点了没反应、表单没有 submit 监听，是**只能靠人眼/深挖才发现的静默缺陷**（T-WEB 轮真实踩中：`login.html`、`admin.html` 的内联脚本全部是死代码，`#app script` 元素存在但 `window.__loginScriptRan` 为 undefined）。

**正确做法**：

```js
// js/views.js（网关本体）—— 视图行为统一放这里
(function () {
  'use strict';
  function initMyView() {
    var btn = document.getElementById('my-btn');
    if (!btn) { return; }
    btn.addEventListener('click', function () { /* fetch(...) */ });
  }
  window.GatewayViews = window.GatewayViews || {};
  window.GatewayViews['my-view'] = initMyView;   // 键 = 视图名 = views/my-view.html
})();
```

壳在片段注入成功后调用 `window.GatewayViews[视图名]()`；钩子缺失或抛错只 `console.error`，不影响壳。**不要**用 `eval` 跑片段里的脚本（破坏「片段是纯 main 内容」的契约，且给片段开了可执行代码的口子）。

**当前无自动化守卫**：契约只写在 `index.html` 第 2 条注释、`js/views.js` 顶部、`js/app.js` 顶部与本文件。建议后续加一条构建期/质量门检查：`views/*.html` 出现 `<script` 即失败（见 §10 #20）。

### 6.2 新增一个视图的步骤

1. 写 `res/web/views/<名>.html`：纯 `<main>` 内容（首行通常是 `<header class="page-head">`），**无 head/body/script**。
2. 在 `js/app.js` 的 `VIEWS` 表加一项 `'<名>': { title: '…', crumb: 'NN / …' }`。
3. 在 `partials/sidebar.html` 加 `<a class="nav__item" href="views/<名>.html" data-view="<名>">…</a>`（`data-view` 必须与键一致）。
4. 需要交互就写 `js/views.js` 的 `window.GatewayViews['<名>']`。
5. 重新构建（POST_BUILD 会复制 `res/web` → 产物 `web/`），浏览器刷新；深链 `#/<名>` 可直接访问。

`VIEWS` 表键、侧栏 `data-view`、磁盘 `views/*.html` 三者必须一致（T3 质量轮已逐项核对过）。

### 6.3 归属规则

- `partials/`、`css/`、`js/` = **网关本体**，改这些是改网关。
- `views/` = 视图内容，可由 HTML 人员独立交付。
- `plugins/` = **插件自维护区**，网关只读；插件自带的样式/脚本放这里，通过 `/plugins/...` 引用。
- 网页最终视觉由专业 HTML 人员交付，机制（壳装配、片段注入、接口对接）已跑通。

### 6.4 C7 缺页降级

| 缺失项 | 表现 |
|--------|------|
| `web_root` 目录整体缺失 | 启动告警 `\|WAR\|网页: web_root 目录缺失…`；进程照常启动；`GET /` → 404；`/health` 正常；启动器打印 `[网页] web_root 目录缺失…` |
| `web/index.html` 缺失 | 告警 `\|WAR\|网页: 主 html 缺失…`；`GET /` → 404「主页缺失」；其余静态资源仍可访问 |
| `views/` 目录整体缺失 | 告警 `\|WAR\|网页: views 片段目录缺失…`；`GET /` 仍 200（壳能出），`/views/*.html` → 404 |
| 单个 `views/<名>.html` 缺失 | 该视图 404，壳内显示「视图加载失败 / C7 降级 / 重试」降级卡；侧栏、`/health`、其余视图不受影响；点「重试」可恢复 |
| `partials/*.html` 缺失 | 静默（对应槽位为空），壳与视图不受影响 |

### 6.5 静态托管的已知行为

- **HEAD 会返回完整响应体**：库 `send_response` 恒按 `resp.body` 计算 `Content-Length` 且不剥离 body，网关无权改库。头信息正确，`curl -I` 与浏览器不受影响，但严格按 RFC 7231 §4.3.2 属偏离（挂账 #21）。
- MIME 表 19 项（html/htm/css/js/mjs/json/map/txt/xml/png/jpg/jpeg/gif/svg/ico/woff/woff2/ttf/wasm），未知扩展 → `application/octet-stream`。
- 中文资源名可用（走 `file::read_bytes` 宽字符 I/O，字节原样回传，实测 SHA256 一致）。
- 无 favicon 白名单：壳用 `<link rel="icon" href="data:,">` 规避；若将来要放真实 `.ico`，需同时把它加入静态路由白名单或放进 `/plugins/`。

---

## 7. 插件开发指引

### 7.1 目录与扫描

插件是「插件名子目录 + `manifest.json`」：

```
examples/网关/插件/            # 开发源目录（POST_BUILD 复制到 exe 旁 插件/）
└── <插件名>/
    ├── manifest.json
    └── <entry 指向的文件，如 index.js / index.html / run.py>
<exe>/web/plugins/             # 网页体系运行时自维护区
└── <插件名>/
    ├── manifest.json
    └── ...
```

**双目录扫描**（`plugin_scan_dirs`，默认顺序即优先级）：

1. `<exe>/插件/`（源目录，**优先**）
2. `<exe>/web/plugins/`

**重名规则（C8）**：同名插件以**先扫描到的目录**（即 `插件/`）为准，后到的版本被丢弃并告警 `|WAR|插件: 插件重名 <name>：以先扫描到的目录为准（<被丢弃的目录> 的版本被丢弃）`。

扫描期只读，**无热加载**：改 manifest 或增删插件必须**重启**网关（方案明确不做热加载）。

### 7.2 manifest 字段

```json
{
  "name": "demo",
  "entry": "index.js",
  "role": "user",
  "mount": "/plugins/demo/",
  "takeover": "/tp/",
  "callback": "http://127.0.0.1:9100/api",
  "auth": "none"
}
```

| 字段 | 必填 | 说明 |
|------|------|------|
| `name` | 建议 | 插件名，**重名判定的键**；缺失时退回子目录名并告警 |
| `entry` | 建议 | 入口文件，相对插件目录；仅做**存在性检查**，网关不解析/不执行其内容（插件侧职责本期不做）；缺失只告警，插件仍登记（`entry_present=false`） |
| `role` | 否 | `"admin"` / `"user"`，默认 `user`；本期仅原样透出，不做门禁 |
| `mount` | 否 | 挂载点（前端/静态区路径，形如 `/plugins/demo/`）；仅原样透出，不参与路由 |
| `takeover` | 否 | **接管网址前缀**，如 `/tp/`；空 = 不接管。扫描期自动规范化为「以 `/` 开头且以 `/` 结尾」（写 `/tp` 会被补成 `/tp/`，避免 `/tpxxx` 被误吞） |
| `callback` | 否 | 回调 URL（`http://host:port/path`）。有 `takeover` 无 `callback` → 该前缀请求回 502 `plugin_callback_missing`；有 `callback` 无 `takeover` → 告警「不接管任何网址」 |
| `auth` | 否 | **预留**：`"token"` / `"none"`，默认 `none`；本期**不消费**，仅原样透出（admin 详版可见） |

非字符串字段按空串处理并告警；manifest 非法 JSON / 根非对象 → 告警并跳过该插件，不影响其它插件与进程启动。

### 7.3 接管前缀与路径重写

- 每个带 `takeover` 的插件注册一条**前缀路由**（`route_match_type::prefix`，库的裸前缀 `path.find(pattern) == 0`），并额外加一道段边界守卫（`request_path_only(req).compare(0, takeover.size(), takeover) != 0` → 交兜底 404）。
- **优先级：接管前缀优先于 `/plugins/` 静态区**。理由：`takeover` 是插件作者显式声明的「这段网址归我」，显式意图强于网关默认静态区；若反过来，插件声明的 `takeover` 一旦落在 `/plugins/` 下就永远收不到请求（静默失效）。接管前缀注册在 T3 静态前缀**之前**。
- **保留路径重叠守卫**：`takeover` 与 `/api/`、`/admin`、`/health`、`/views/`、`/partials/`、`/css/`、`/js/`、`/plugins/` 任一方向重叠时，扫描/注册期 `LOG_WARN` 并**跳过该前缀**，插件无法吞掉网关本体。
- **路径重写（C9）**：剥离接管前缀后与 `callback` 基址（去尾部 `/`）拼接，**保留客户端原始 query 不做重编码**。
  - `POST /tp/foo` + `callback=http://127.0.0.1:9100/api` → 回调收到 `POST /api/foo`
  - `GET /tp/foo?a=1&b=2` → 回调收到 `GET /api/foo?a=1&b=2`
- **透传范围**：方法（七种全覆盖）、自定义请求头、请求体（text/binary）原样转发；回写状态码、响应头、响应体。**逐跳头剥离**（`Connection`/`Keep-Alive`/`TE`/`Transfer-Encoding`/`Upgrade`/`Proxy-*`/`Trailer`/`Host`/`Content-Length`）；`Content-Length` 与 `Connection`/`Server` 由库按回写体重算（协议正确性优先）。**请求头另有一条例外（网关凭证头），见下一条。**
- **凭证头排除（对 C9「请求头透传」的实现裁定，待用户最终确认）**：`Authorization`、`Cookie`、`Proxy-Authorization` 三个头**不转发**给插件回调（判定函数 `plugin_proxy.cpp:81` 的 `is_gateway_credential_header`，在 `:244` 的透传循环里生效）。
  - **理由**：实测修复前回调会收到**完整明文 admin token**（`Authorization: Bearer sk-EboP1/…`）与 `gw_session` cookie —— 等于把网关最高权限凭证交给第三方插件进程，插件可反过来调 `/admin` 全权管理网关，且插件日志/崩溃转储即泄露。这是凭证泄露面，不是普通的头透传。
  - **现状**：其余头（自定义头 `X-Custom-Header`/`X-Trace-Id`、`Content-Type`、`Content-Length` 等）**仍原样透传**，方法/body/状态码/响应头/响应体不受影响。T5 修复轮实测回调侧只少了 `authorization` 与 `cookie`，`x-custom-header`/`x-trace-id`/`content-type`/`content-length` 与 24B POST body 全数到达。
  - **插件若需鉴权**：用 manifest 的 `auth` 字段语义，**不由透传提供**（该字段本期仅原样透出，见 §7.2）。
  - **回退点**：若用户否决该裁定，改动仅 `plugin_proxy.cpp:244` 一处条件（去掉 `&& !is_gateway_credential_header(...)`）。
- 回写时附加 `X-Gateway-Proxy: <插件名>` 便于排障（不影响回调头）。

### 7.4 降级与错误码

| 情形 | 表现 |
|------|------|
| 扫描目录不存在 / 不可读 | 告警一条，跳过该目录，进程照常启动 |
| 子目录无 `manifest.json` | 静默跳过（`web/plugins/` 里可能有纯静态插件） |
| manifest 读取失败 / JSON 非法 / 根非对象 | 告警并跳过该插件 |
| `entry` 文件缺失 | 告警 `插件 <name> 的 entry 文件缺失：<路径>（插件仍登记，功能可能不可用）`；`entry_present=false` |
| 有 `takeover` 无 `callback` | 该前缀请求 → **502** `plugin_callback_missing` |
| `callback` 无法解析 | **502** `plugin_callback_invalid` |
| 回调连接失败 / 连接池失败 | **502** `plugin_unreachable` |
| 回调连接超时（3s） | **504** `plugin_connect_timeout` |
| 回调读取超时（15s） | **504** `plugin_read_timeout` |
| 回调返回 `status_code == 0` | **502** `plugin_bad_response` |
| 回调返回 chunked 但分帧不完整（响应体 >4KB 被库截断） | **502** `plugin_chunked_incomplete`（message 带已解出字节数） |
| 其它异常 | **502** `plugin_proxy_error`（全部 try/catch，绝不逃逸到库请求线程） |

**已知库缺陷 · chunked**：库 `http_client` 只按 `Content-Length` 读响应体，**不处理 `Transfer-Encoding: chunked`**，且**只读首个 4096 字节缓冲**。回调若是 Node/nginx 这类默认分块的服务，`resp.body` 会带着 `112\r\n<json>\r\n0\r\n\r\n` 分帧字节。网关侧 `dechunk_body` 能正确处理**完整**分帧（实测 53B 分块响应 → 干净 53B、无分帧残留），但**响应体超过 4KB 的 chunked 会被截断**（实测回调 9022B 只解出 3927B）。

**当前行为（T5 修复轮改的，务必按此开发插件）**：检测到分帧不完整时**返回 502 `plugin_chunked_incomplete`**，而**不是**回写半包。修复前是「200 + 只回 3928B / 实际 9022B」的**静默数据损坏**——客户端拿到 200 和合法 `Content-Length`，无从察觉少了 5KB；现在改为显式失败，宁可报错也不交付错误的完整语义。

**对插件开发者的后果**：**超过 4KB 的 chunked 响应当前整体不可用（一律 502）**。规避方式——插件回调**改用 `Content-Length` 而非 chunked** 输出响应体（实测 plain `Content-Length: 20021` 完整回写 20021B，尾部无损；≤4KB 的 chunked 仍正常）。Node 侧典型做法是显式 `res.setHeader('Content-Length', Buffer.byteLength(body))` 后再 `res.end(body)`。

**库反哺线索**：`http_client` 不支持 chunked 是本仓库的**库级缺陷**（非网关引入），建议单独上报修库（`http_client::execute` 应识别 `Transfer-Encoding: chunked` 并读到终止块）；修好后网关可移除该限制（`dechunk_body` 与 502 分支可一并退化）。见 §10 #13。

### 7.5 插件查询接口

- `GET /api/plugins`（需 token）：`user` 得**简版**（`name/entry/role/mount/takeover/callback`），`admin` 得**全量**（另含 `entry_present/auth/source_dir/admin_url` + `admin_endpoints`）。无凭据 401，非 GET/HEAD 405。
- `GET /admin/plugins`（需 admin）：与 `GET /api/plugins` 的 admin 输出完全相同（都 `detailed=true`），但严格 admin-only（user 403、anon 401）。

**分层裁定（`GET /api/plugins` 的 user 层 = 200 简版，待用户最终确认）**：anon → **401**（带 `WWW-Authenticate: Bearer realm="gateway"`）；user → **200 简版**（**仅 C10 明列的 6 字段**：`name/entry/role/mount/takeover/callback`）；admin → **200 全量**（额外 `entry_present/auth/source_dir/admin_url` + `admin_endpoints`）。

- **依据**：C10 正文「返回全量字段；admin **额外**获得管理地址」，C10 明列的「全量字段」正是这 6 个，简版一个不少；剥掉的 4 项全是 C10 未列的 admin 附加项。且方案 T5 原文「user 简版/详版**按裁定**」明确授权裁定。
- **C10 验收的「user 查详版 403」由 `/admin/plugins` 满足**（实测：user 403、anon 401、admin 200），详版入口严格 admin-only，无越权泄露。
- `?detailed=1` / `?detail=1` **无法提权**（实测 scope 仍 `user`、无 `entry_present` 字段，参数被忽略）。
- **回退点**：若用户改为要求 user 直接 403，改动仅 `server.cpp:255` 的 `require_admin`（`false` → `true`）一处。

---

## 8. API 清单

约定：`Authorization: Bearer <token>` 或 `Cookie: gw_session=<会话 id>` 二选一（双轨）；下表「鉴权」列写 **匿名**（无凭据即 401）、**登录**（任一轨即可）、**admin**（须 admin 角色，user → 403）。

### 8.1 业务与管理接口（14 条）

| # | 方法 | 路径 | 鉴权 | 成功 | 说明 | 源码位置 |
|---|------|------|------|------|------|----------|
| 1 | 任意（`server.get` 通配） | `/health` | 匿名 | 200 `{"status":"ok","service":"gateway"}` | 心跳；启动器与就绪轮询的约定判据。**无方法门禁**，任何方法都得 200。`Cache-Control: no-cache`，`Access-Control-Allow-Origin: *` | `server.cpp:132` |
| 2 | POST | `/api/register` | 匿名 | 201 `{ok,username,role,token,issued_at,expires_at,quota_per_minute}` | 自助注册并签发 token（角色固定 `user`）；`allow_register=false` → 403 `register_disabled`；用户名已存在 409；非 POST → 405 `Allow: POST` | `server.cpp:153` → `auth.cpp handle_register` |
| 3 | POST | `/api/login` | 匿名 | 200 `{ok,username,role,token,expires_at}` + `Set-Cookie: gw_session=…` | 用户名+密码登录，建随机会话；同名多条目逐个 PBKDF2 校验。⚠ 用 `server.post` 注册，**非 POST 命不中本 handler**，会落到 `/api/` 兜底（anon 401 / 已鉴权 404），不是 405 | `server.cpp:157` → `handle_login` |
| 4 | POST | `/api/logout` | 匿名 | 200 `{ok,logged_out:true \| false}` + 清 cookie | 销毁会话（token 仍有效，可继续用 Bearer）。同样只有 POST 命中 | `server.cpp:161` → `handle_logout` |
| 5 | GET / HEAD | `/api/me` | 登录 | 200 `{ok,username,role,source,token_masked,expires_at,quota_per_minute}` | 回显身份；`source` = `cookie` / `bearer`。**门禁顺序：先鉴权（anon 任意方法 → 401）再判方法（已鉴权非 GET/HEAD → 405 `Allow: GET, HEAD`）** | `server.cpp:165` → `handle_me` |
| 6 | GET / HEAD | `/api/plugins` | 登录 | 200 `{ok,scope,count,plugins[],admin_endpoints?}` | 插件查询；admin 全量 / user 简版；非 GET/HEAD → 405 `Allow: GET, HEAD`。**分层裁定（待用户最终确认）**：anon → **401**（带 `WWW-Authenticate: Bearer realm="gateway"`）；user → **200 简版**（仅 C10 明列的 6 字段 `name/entry/role/mount/takeover/callback`）；admin → **200 全量**（额外 `entry_present/auth/source_dir/admin_url` + `admin_endpoints`）。理由与依据见 §7.5；`?detailed=1`/`?detail=1` 无法提权；若要改成 user 403，回退点仅 `server.cpp:255` 的 `require_admin` | `server.cpp:228` |
| 7 | 任意 | `/admin` | admin | 200 `{ok,user,routes[],ledger_entries,sessions}` | 管理索引：登记的管理接口 + 台账条目数 + 会话数。**一条 `server.get` prefix 注册即覆盖全部方法**（库 `method::get` 通配），方法分发在 `admin_route_table::dispatch` 内按真实 `req.method_` 进行 | `server.cpp:196`（前缀）→ `auth.cpp:1100` |
| 8 | GET | `/admin/tokens` | admin | 200 `{ok,count,tokens[]}` | 台账列表，**token 掩码**（`sk-abc…yz`），含 role/status/issued_at/expires_at/quota_per_minute | `auth.cpp:1121` |
| 9 | POST | `/admin/tokens` | admin | 201 `{ok,username,role,token,expires_at,quota_per_minute}` | 签发 token（`username`/`role`/`password`/`ttl_seconds`）；未给密码则随机 16 位且不回显 | `auth.cpp:1145` |
| 10 | DELETE | `/admin/tokens/{token}` | admin | 200 `{ok,revoked,username}` | 吊销指定 token，**会话轨同步失效**（双轨同时失效）。路径里的 token **必须百分号编码**（随机体含 `# & % / ?`） | `auth.cpp:1223` |
| 11 | PATCH | `/admin/tokens/{token}` | admin | 200 `{ok,token,quota_per_minute}` | 调整该 token 每分钟配额（正整数） | `auth.cpp:1255` |
| 12 | GET | `/admin/sessions` | admin | 200 `{ok,sessions,note}` | cookie 会话索引只读视图（只回计数，不回会话 id） | `auth.cpp:1288` |
| 13 | GET | `/admin/plugins` | admin | 200 与 `GET /api/plugins`(admin) 同体 | 插件注册表只读详版（C10 扩充点，经 `admin_route_table::add_route` 追加） | `server.cpp:202` |
| 14 | POST | `/admin/shutdown` | admin 或本机控制令牌 | 200 `{ok,action:"shutdown",user,message}` | **T8 停机指令**：置位优雅退出（走既有 `g_running=false → http_server.stop()` 唯一路径，C3）。鉴权双轨：① 台账 admin token（既有 Bearer/Cookie）；② 本机控制令牌轨 —— Bearer == exe 目录 gateway.ctl 中的一次性令牌即放行（身份记 `local_control`，仅授权本端点，不解锁其它 `/admin/**`）。未持任一令牌 401（审计照记）。⚠ 置位时序：handler 先回 200，**延迟 200ms** 后由分离线程置位 `g_running`（若直接置位，主循环 100ms 内 stop 会打断响应写回，客户端收不到 200）——实测约束见 `server.cpp` `request_graceful_shutdown_delayed` 注释 | `server.cpp`（`add_route`，紧跟 `/admin/plugins`） |

**条数核对**：14 条 = 1（`/health`）+ 5（`/api/register`、`/api/login`、`/api/logout`、`/api/me`、`/api/plugins`）+ 8（管理面）。其中管理面 8 条 = `auth.cpp register_default_admin_routes()` 的 **6 条** `add_route`（`/admin`、`/admin/tokens` GET、`/admin/tokens` POST、`/admin/tokens/{token}` DELETE、`/admin/tokens/{token}` PATCH、`/admin/sessions`）+ `server.cpp` 追加的 **2 条** `/admin/plugins` 与 `/admin/shutdown`。`server.cpp` 侧只注册了 7 条业务路由（`/health` + 4 条 `/api/*` + `/admin` 前缀 + `/api/plugins`），其余 7 条管理接口由管理路由表分发，不占 `server.get` 注册位。

### 8.2 管理面语义

- `/admin` 以 **prefix** 注册，`/admin` 与 `/admin/**` 全部交给 `admin_route_table` 分发；**段边界守卫**在路由层：只认 `path == "/admin"` 或以 `"/admin/"` 开头，`/administrator`、`/adminx`、`/admin-extra` 一律交兜底 **404 HTML 页**（与任意未匹配路径同语义，不是「被管理面吞掉的 401」）。
- `/admin/` 与 `/admin/nope` → **404 JSON** `admin_route_not_found`（管理表未登记该路径）；路径存在但方法不符 → **405** + `Allow: <该路径全部允许方法>`。
- 方法分发在 `admin_route_table::dispatch` 内按真实 `req.method_` 进行，`{token}` 占位符匹配任意非 `/` 段（服务端 `percent_decode`，审计统一归一为 `/admin/tokens/{token}` 防明文泄露）。
- **限流先于角色门禁**：配额耗尽的 user 访问 `/admin` 得 **429**（而非 403）。这是 `judge_token` 内先做限流判定的自然结果，属正常语义（默认配额下 user 得 403，已实测）。
- 新增管理接口只需 `auth.admin_routes().add_route(path, method, summary, handler)`，不改路由分发（C10 扩充点）；路径必须满足 `/admin` 段边界。T8 的 `/admin/shutdown` 即经此追加（`server.cpp`，紧跟 `/admin/plugins`）；其控制令牌轨例外判定写在 `auth_service::handle_admin` 内（先试既有台账双轨、失败且路径为 `/admin/shutdown` 时再比对 gateway.ctl 令牌，两条路径都在 handler 内）。

### 8.3 兜底与接管路由（非业务 API）

| 方法 | 路径 | 匹配 | 行为 | 源码位置 |
|------|------|------|------|----------|
| 任意 | `/api/` | prefix | `/api/` 前缀兜底：未鉴权 → 401/429/503；已鉴权但端点未登记 → **404 JSON** `api_not_found`（含已知端点清单）。⚠ **必须在具体 API 与 `/api/plugins` 之后、静态前缀之前注册**，否则具体路由被吞 | `server.cpp:266` |
| 任意 | `<takeover>` | prefix | 每个配了 `takeover` 的插件一条；段边界守卫 + 保留路径重叠跳过；命中 → 反代透传 | `server.cpp:310`（循环） |
| 任意 | `/`、`/index.html` | exact | 静态托管（`serve_static`） | `server.cpp:331-332` |
| 任意 | `/views/` `/partials/` `/css/` `/js/` `/plugins/` | prefix ×5 | 静态托管 | `server.cpp:334` |
| 任意 | `/` | prefix | 兜底 404 HTML 页（注册顺序最后） | `server.cpp:338` |

### 8.4 注册顺序（顺序敏感，改前必读）

`http_server::find_handler` 按注册顺序取**首个命中**，且 `method::get` 条目**匹配任意方法**（库既有语义，见 `docs/开发手册/network/08_api_http_server.md`）。故 `register_routes` 的顺序是硬约束：

```
/health(132)
 → /api/register(153) /api/login(157) /api/logout(161) /api/me(165)
 → /admin 前缀(196) + admin_route_table /admin/plugins(202) + /admin/shutdown(T8)
 → GET /api/plugins(228)          ⚠ 必须在下面那条 /api/ 兜底之前
 → /api/ 前缀兜底(266)
 → 接管前缀(310，每插件一条)
 → 静态 /(331) /index.html(332) + 5 个前缀(334)
 → 兜底 404(338)
```

**`GET /api/plugins` 若被挪到 `/api/` 兜底之后会静默 404**（已鉴权调用者拿到 `api_not_found`、未鉴权拿到 401），没有编译错误，只有实测才发现。守卫注释写在 `server.cpp:215-226`，但**无自动化断言**（挂账 #19）。

因为 `method::get` 是任意方法通配，**方法门禁只能写在 handler 里**：`/api/register`（仅 POST）、`/api/me`（GET/HEAD）、`/api/plugins`（GET/HEAD）都自判 `req.method_` 并回 405 + `Allow`。`server.post` 注册的路由只能命中 POST，非 POST 会漏到 `/api/` 兜底变成 404 —— 所以需要 405 语义的接口一律用 `server.get` 注册。

---

## 9. token 规格与鉴权语义

### 9.1 token 规格（C4）

- 总长 **35** = `sk-`（下标 0..2，固定小写）+ **恰好 32** 个 `0x21-0x7E` 可打印字符（下标 3..34）。
- 随机体字符集 **94** 个（含大小写、数字、特殊字符，不含空格）；CSPRNG 取熵 + 拒绝采样（`>= 188` 舍弃），保证 94 字符严格等概率。
- **大小写敏感**：`A` 与 `a` 是不同字符，全程不做归一化；前缀必须恰好 `sk-`（`SK-`/`Sk-` 判非法）。
- 随机体含 `# & % / ?` 等 URL 保留字符 → **管理接口路径里的 token 必须客户端百分号编码**，否则 `#` 截断 URL、`&` 串成新参数，吊销会静默失效（已实测踩中）。
- 生成/校验/比较统一由 `mylib_id` 提供：`uid::generate_sk_token()` / `uid::is_valid_sk_token()` / `uid::sk_token_equal()`（常量时间比较，防时序侧信道）。**网关侧零自研熵源**（C13：无 `BCryptGenRandom`/`random_device`/`rand` 调用）。
- 规格常量在 `include/id/uid.hpp`：`sk_token_printable_len=32`、`sk_token_total_len=35`，并有 `static_assert(printable_len + 3 == total_len)`。

### 9.2 Cookie + Bearer 双轨（C6）

| 轨 | 载体 | 内容 |
|----|------|------|
| Bearer | `Authorization: Bearer <token>` | 台账里的 sk- token，无状态，优先 |
| Cookie | `Cookie: gw_session=<会话 id>` | **32 字符随机会话 id**，服务端内存映射 → `{用户名, token}` |

- cookie 值**绝不是用户名**，也不是 token：仅凭用户名伪造 `gw_session=<用户名>` 一律 401「会话 id 无效或已失效（伪造/过期）」。
- 一切鉴权最终以**台账里的 token** 为准：token 吊销/过期后，两条轨**同时失效**（吊销时 `sessions_.erase_user(username)` 清掉该用户全部会话）。
- Cookie 属性：`Path=/; HttpOnly; SameSite=Lax; Max-Age=86400`（本期 HTTP 不加 `Secure`）。
- 服务端会话 TTL = `min(token 剩余有效期, 86400)`；剩余量 ≤0 时取 1 秒（避免把 0 当「永不过期」）。会话索引纯内存，**进程重启即失效**（旧 cookie 全部 401，需重新登录）。

### 9.3 判定与状态码

| 判定 | HTTP | 触发条件 |
|------|------|----------|
| ok | — | 双轨凭据命中台账中 `active` 且未过期条目，配额未超 |
| unauthorized | 401 | 无凭据 / 会话 id 无效 / token 不在台账 / 已吊销 / 已过期 / 密码不正确（含 `WWW-Authenticate: Bearer realm="gateway"`） |
| forbidden | 403 | 角色不足（user 访问 `/admin/**`）、`allow_register=false` |
| rate_limited | 429 | 该 token 本分钟计数超配额，响应含 `Retry-After: 60` |
| unavailable | 503 | 台账损坏/不可读（C7 降级）、密码哈希不可用 |

### 9.4 台账与审计

- 台账 `gateway_ledger.json`：`{"version":1,"entries":[...]}`，**一 token 一条**，字段 12 项：`username / role / password_algo / password_iterations / password_salt / password_hash / token / issued_at / expires_at / status / revoked_at / quota_per_minute`。原子写（`.tmp` → rename）。**token 明文存储**（方案已接受），密码只存 PBKDF2 四元组（`pbkdf2-hmac-sha256` / 120000 / 16B 盐 / 32B 哈希）。
- 审计 `gateway_audit.jsonl`：每动作一行 8 字段 `ts / user / token(掩码) / ip / action / result / route / detail`；`token` 一律 `token_mask()`（前 5 + `…` + 后 2），实测明文泄露 0。`ip` 取 `X-Forwarded-For`/`X-Real-IP` 首个地址，缺失记 `unknown`（库未把对端地址放进 request，可伪造）。
- 首启无 active admin 且 `admin_bootstrap=true` → 生成 admin token 并 `std::cout` 打印（**运行期非退出路径，C2 不禁止**；走 cout 是因为 MES 的 `|INF|` 只到 stdout、文件日志只落 `|LOG|` 级，双击运行时用户可能完全看不到）。**该 token 只打印一次**，初始密码随机不落盘不回显 —— 丢失只能手工改台账。

---

## 10. 挂账台账汇总

来源：T1-T6 各轮检查点（`docs/compose/checkpoints/s-8842801538/` 6 份、`%TEMP%/dsh-checkpoints/s-24e71647d6/` 13 份，含 T5 修复轮）去重合并。状态：**待裁定** = 需用户拍板；**已处置** = 已绕过/规避但根因未除；**已修** = 已闭环，仅留记录；**未覆盖** = 本轮未验证的能力面。

**本节共 62 条**：待裁定 **13** 条（#2-#12、#57、#58）、已处置 21 条（#13-#29、#59、#60-#62）、已修/已定 **18** 条（#30-#46 与 **#1**）、未覆盖 10 条（#47-#56）。#1（token 总长 35）已由用户 2026-11-25 裁定关闭，保留在 §10.1 表内留档（行内标注「已确认」），故「待裁定」由 14 降为 13、「已修/已定」由 17 升为 18，总数仍为 59。#57-#59 为 T5 修复轮后新增（两处实现裁定 + chunked 显式失败），#60-#62 为 T8 实现轮新增（gateway.ctl 安全边界 / 127.0.0.1 来源未实现 / stop 无强杀升级），编号顺延以免打乱既有引用（§5.1/§6.1/§6.5 等处按 #号互引）。

### 10.1 待用户裁定

| # | 问题 | 临时处置 | 待裁定项 |
|---|------|----------|----------|
| 1 | **token 总长 34 → 35**：原稿「总长 34」与「sk- + 恰好 32 随机字符」算术矛盾 | 方案 C4 已按 35 更正，代码/手册/README 全部为 35，`static_assert` 自洽 | **已确认 35**（用户 2026-11-25 裁定：原稿 34 为笔误，总长 35 = `sk-` + 恰好 32 个 `0x21-0x7E`；**本条关闭**）。回退点：若将来确需 34，须同时改 `sk_token_printable_len=31` 与 `sk_token_total_len=34`（单改一个会触发编译期断言失败） |
| 2 | 开发手册 `docs/开发手册/` 下**无 `id/uid` 专页**（sk-token 三 API 只在 `include/id/README.md` 有自然文档） | 按指令未新建目录/页面；模块 README 已同步（T1） | 是否补建手册页（或把 `include/id/README.md` 提升为手册页） |
| 3 | **`/admin/tokens/*` 等管理路径为方案自决** | 已实现并实测：`GET /admin`、`GET /admin/tokens`、`POST /admin/tokens`、`DELETE /admin/tokens/{token}`、`PATCH /admin/tokens/{token}`、`GET /admin/sessions`、`GET /admin/plugins` | 确认路径清单；后续扩 `/admin/audit` 等是否沿用 `add_route` 追加 |
| 4 | 产物 `web/.git`（嵌套仓库，`objects/` 下 **42 个对象文件**、2 次提交）与 `web/.web_builder/{project.json,snapshot.json}` 随 POST_BUILD 复制进交付物 | **已于 2026-11-26 收尾清理：源目录 `res/web/.git`（实际 121 对象）与 `.web_builder` 已删除**（`res/` 本就被根 `.gitignore:35` 忽略不入库，删源目录后 POST_BUILD `copy_directory` 复制的是纯净网页，交付物不再含嵌套仓库） | ~~是否在 POST_BUILD 排除、加 `.gitignore`，或直接从 `res/web` 删掉~~ **已删除，关闭** |
| 5 | `ui参考/屏幕截图 2026-11-25 124519.png`（282454B，与 views 同批落盘） | 保留在 `examples/网关/网关主程序/ui参考/`（收尾裁定：保留，作为设计参考输入） | ~~设计参考输入还是应删残留~~ **保留，关闭**（注意：`res/` 忽略规则不覆盖它，`git add examples/网关` 时会一并入库，275KB） |
| 6 | 历史日志 `log_2,026-11-24.txt`(81076B)、`log_2,026-11-25.txt`(139563B)：locale 污染期产物，文件名与正文含千分位（427+ 处） | 已被移到 `build/bin/Release/网关/网关主程序/log/log_moved/`（未删，避免误清历史数据） | 是否删除；若做日志解析必须先排除这两个文件 |
| 7 | 启动器退出窗口仍会出现**库自身** `\|INF\|` 行（`cleanup`、ProcessPipe、TCP_Client），非网关调用 | 未处理：启动器是退出路径，方案 C2 只禁网关自身 MES 调用 | 是否对启动器也做 `dup2` 静音（代价：连正常诊断一起吞掉） |
| 8 | 日志通道不统一：常驻期 `MES::print` 的 `\|INF\|` **只到 stdout**，而 ProcessPipe 拉起的后台 stdout 接无人读取的管道（写满/断开即丢失）；文件日志只落 `\|LOG\|` 级 | 审计已改走独立 JSONL（不依赖 MES）；首启 admin token 用 `std::cout` | 是否统一日志通道（MES 落全级别 / 后台重定向到文件 / 引入专用日志） |
| 9 | 网页文案与现状不一致：`dashboard`「T4 的登录和 token 治理还没上线」、`login`/`admin`「占位页」、`admin`「T5 待接」、`transit-1`「T4 接口未接入」、`transit-2`「T3–T5 规划」、`partials/topbar.html`「未接入鉴权 · T4」 | **本轮未改 views/partials**（改文案属网页交付范围，不属文档收口） | 由谁在何时统一收口文案 |
| 10 | `webtest_fixed.mjs`（56 项浏览器验收台，含 2 处测试台自身缺陷修正与 B2 断言）与 14 张截图仍在 `%TEMP%/webtest/` | 未入库（方案未要求） | 是否收进仓库作为长期回归脚手架（含硬编码 Edge 路径与固定 CDP 端口 9340 的清理） |
| 11 | `/api/plugins` 未纳入 `webtest_fixed.mjs` 断言集 | 只靠 curl 实测（T5 检查点） | 是否补断言 |
| 12 | **`admin_endpoints` 与实际管理路由不一致**：`plugin_registry.cpp:268-269` 把 `/admin/audit` 列进 `admin_endpoints`，但该接口**未实现**（`auth.cpp:1298` 只有一行注释示例） | 未改代码；本 README §8.1 只列**实际注册**的 7 条管理接口 | 是否从 `admin_endpoints` 移除 `/admin/audit`，或补实现审计查询接口（走 `admin_route_table::add_route` 一行即可，但需设计查询参数与分页） |
| 57 | **C9「请求头透传」的实现裁定：排除网关自身凭证头**（T5 修复轮改的）。`Authorization`、`Cookie`、`Proxy-Authorization` **不再转发**给插件回调（`plugin_proxy.cpp:81` 的 `is_gateway_credential_header`，`:244` 生效） | 已实现并实测：回调侧只剩 `host/accept/content-length/content-type/user-agent/x-custom-header/x-trace-id`，`authorization` 与 `cookie` 均未到达（修复前实测收到 `Bearer sk-EboP1/…` 完整明文 admin token 与 `gw_session=…`）。其余头仍原样透传，方法/body/状态码/响应头/响应体不受影响；插件鉴权改由 manifest 的 `auth` 字段语义承载（不由透传提供） | **对 C9 的实现裁定，待用户最终确认**。理由：原样转发等于把网关最高权限凭证交给第三方插件进程，插件可反调 `/admin` 全权管理网关，且插件日志/崩溃转储即泄露（凭证泄露面，非普通头透传）。**若用户否决，回退点仅 `plugin_proxy.cpp:244` 一处条件**（去掉 `&& !is_gateway_credential_header(...)`）。风险：黑名单是**精确匹配三个名字**，将来若新增其它凭证头（如 `X-Gateway-Token`）须同步该函数，当前无自动化守卫。详见 §7.3 |
| 58 | **`GET /api/plugins` 的 user 分层裁定：user = 200 简版**（非 403）。anon → 401（带 `WWW-Authenticate: Bearer realm="gateway"`）；user → 200 简版（仅 C10 明列的 6 字段 `name/entry/role/mount/takeover/callback`）；admin → 200 全量（额外 `entry_present/auth/source_dir/admin_url` + `admin_endpoints`） | 已实现并实测（user 498B 简版 / admin 1167B 全量）；`?detailed=1`、`?detail=1` 均**无法提权**（实测 scope 仍 `user`、无 `entry_present`）；C10 验收要求的「user 查**详版** 403」由 `/admin/plugins` 满足（实测 user 403、anon 401、admin 200） | **待用户最终确认**。依据：C10 正文「返回全量字段；admin **额外**获得管理地址」——C10 明列的「全量字段」正是这 6 个，简版一个不少；方案 T5 原文「user 简版/详版**按裁定**」明确授权。**若用户改为要求 403，改动仅 `server.cpp:255` 的 `require_admin`（`false` → `true`）一处**（会与 C10「user 简版」表述冲突）。详见 §7.5/§8.1 #6 |

### 10.2 已处置（绕过/规避，根因未除）

| # | 问题 | 临时处置 | 待裁定项 |
|---|------|----------|----------|
| 13 | **`http_client` 不处理 chunked**（T5 发现的**库缺陷**，非网关引入）：只按 `Content-Length` 读 body，且**只读首个 4096 缓冲**；chunked 响应把分帧字节带进 `body`（实测 286 vs 真实 274） | 网关侧 `plugin_proxy.cpp::dechunk_body` 能正确处理**完整**分帧（实测 53B 分块 → 干净 53B、无残留）；**超过 4KB 的 chunked 会被截断**，T5 修复轮起改为**返回 502 `plugin_chunked_incomplete`**（不再回写半包，见 #59 与 §7.4） | **建议作为库级 issue 单独上报**：`http_client::execute` 应支持 `Transfer-Encoding: chunked`（读到终止块）。修好后网关可移除该限制（`dechunk_body` 与 502 分支一并退化） |
| 59 | **chunked 响应 >4096B 由「静默数据损坏」改为「502 显式失败」**（T5 修复轮改的）：修复前回调 9022B 只回写 3928B，且仍报 **200 + 合法 `Content-Length: 3928`** —— 客户端**无从察觉**少了 5094B（网关仅 `\|WAR\|`），属静默数据损坏 | 已实现并实测：`plugin_proxy.cpp:279-295` 的 `dechunk_body` 返回 false 时不再回写已解部分，改为 `proxy_error(502, "plugin_chunked_incomplete", …)`，message 带已解出字节数（实测 body `{"ok":false,"error":"plugin_chunked_incomplete","message":"…仅解出 3927 字节…"}`，177B）；正常路径未破（小 chunked 仍 200 + 53B 干净回写） | **对插件开发者的后果：超过 4KB 的 chunked 响应当前整体不可用（一律 502）**，规避方式是插件回调**改用 `Content-Length` 而非 chunked**（实测 plain `Content-Length: 20021` 完整回写 20021B）。根因在库，故本项归「已处置」而非「已修」；是否接受「明确失败优于静默损坏」这一取舍、以及何时推动库修，待裁定。另：截断阈值未二分（只测 53B 与 9022B 两点），多 chunk 交错/chunk extension/trailer 未测 |
| 14 | **`0xC0000409` 根因仍未查实**（T3 结论）：移除 `locale::global` 后中文 exe 目录 5/5 不崩，但「不崩」≠「根因已定位」；原「`path::string()` 因 locale=C 抛 1113」的叙述已被反向对照实验证伪 | 三层防线：`path_text.hpp` UTF-8 通道 + 各调用点 try/catch + `main()` 顶层 try/catch 返回 3 | 是否在最终质量轮保留一次带调试器（cdb / WER LocalDumps）的复现取证。T4/T5 引入新的中文路径或异步日志场景仍可能复现 |
| 15 | 并发拉起兜底 = 入口探活 + `GetExtendedTcpTable` 仅自己让位；`SO_REUSEADDR` 允许瞬时多监听 | 三道兜底（§3.5），全部只观测不杀进程 | 边界：端口上存在「已监听但不健康、PID 更小」的僵死实例时，新健康实例会让位导致就绪失败（理论边界，未实测） |
| 16 | 退出静音 `dup2` → NUL 会**吞掉库内诊断**（含潜在 `\|ERR\|`）；MES 文件日志不落 `\|INF\|` 级，该窗口 stdout 是唯一出口 | `silence_stdout_for_exit()`；网关自己的收尾行走 `std::cerr`。另注：不能用 `_close(1)`（CRT 退出二次关闭会 `__fastfail` 出 0xC0000409，已踩中） | 可观测性代价是否接受 |
| 17 | **`$<TARGET_RUNTIME_DLLS>` 展开为空**导致 `copy_if_different` 参数不足、构建失败 | 已回退，改由 vcpkg applocal 部署 DLL；注释留在 `网关主程序/CMakeLists.txt` | **勿重新加回** |
| 18 | exe 外拷需带 `libcrypto-3-x64.dll` + `libssl-3-x64.dll` | vcpkg applocal 构建后自动部署到 exe 旁 | 分发/打包流程是否需显式带上这两个 DLL（缺则运行期 0xC0000135） |
| 19 | `/admin` 段边界与 `/api/` 兜底顺序**无自动化守卫**（仅注释 + 质量轮人工断言） | `server.cpp:165-198`、`215-226` 守卫注释；质量轮显式断言「admin Bearer `GET /api/plugins` 必须 200 且含全量字段」 | 是否加启动期自检（`find_handler` 为私有，需库侧配合或路由表自管）或编译期/单测守卫 |
| 20 | `views/*.html` 写内联 `<script>` 会**静默失效**（innerHTML 不执行脚本），无自动化守卫 | 契约写在 `index.html` 注释、`js/views.js`/`js/app.js` 顶部、本 README §6.1 | 是否加质量门检查：`views/*.html` 出现 `<script` 即失败 |
| 21 | HEAD 请求**不剥离响应体**（违反 RFC 7231 §4.3.2），根因在库 `send_response` 恒按 body 算 `Content-Length` 且不剥 body，网关无权改库 | `static_web.hpp` 已注明；`curl -I` 与浏览器不受影响 | 是否上报库级 issue |
| 22 | 台账**过期/吊销条目无清理机制**；`has_active_admin` 计入 `expires_at` 后，短 ttl + 反复重启会累积过期 admin 条目 | 未处理；`find_all_by_username` 使同名多条目登录代价按条目数线性增长（PBKDF2 120000 迭代/条） | 是否加归档/清理策略（过期条目移出或裁剪） |
| 23 | `/admin/plugins` 与 `GET /api/plugins`(admin) **输出完全重复**（都 `detailed=true`） | 未处理（`/admin/plugins` 严格 admin-only，`/api/plugins` user 可得简版） | 两者字段是否分化 |
| 24 | **反代嵌套 takeover 最长匹配未生效**：`plugin_registry::find_by_takeover` 实现了最长前缀优先，但 `server.cpp` 是「每 takeover 一条 prefix 路由、按注册顺序首个命中」，路由层不使用 `find_by_takeover` | 未处理；`/a/` 与 `/a/b/` 并存且 `/a/` 先注册时，`/a/b/x` 会落到 `/a/` 的 handler（handler 内不做二次分派） | 是否改成单条前缀路由 + handler 内 `find_by_takeover` 二次分派（消除语义不一致） |
| 25 | `callback` **未做启动期 URL 合法性校验**：写错要到首次请求才暴露（502） | 扫描期只告警「有 takeover 无 callback」「有 callback 无 takeover」 | 是否加启动期 `url::parse` 校验 |
| 26 | `sendctl.ps1` 须 `-ExecutionPolicy Bypass` 才能跑；且仅当目标进程独占控制台时 `GenerateConsoleCtrlEvent` 才安全 | 各轮改用自建 C# 注入器（FreeConsole → AttachConsole → `SetConsoleCtrlHandler(NULL,TRUE)` → `GenerateConsoleCtrlEvent`）以独立进程运行 | 测试脚手架是否入库（见 #10） |
| 27 | **构建前必须先杀净网关进程**，否则链接期 LNK1104（exe 被占用） | 各轮构建前置 `Stop-Process`；本 README §2.1 已写明 | 是否在 CMake 加预构建检查（跨平台困难，暂不做） |
| 28 | `examples/网关` **整目录 git 未跟踪**（`git status` 里是单条 `?? "examples/网关/"`），全部改动**无 git diff 可回溯** | 每轮以检查点 + 实测输出为证据 | 是否 `git add` 收进版本库（否则被覆盖无法从 git 恢复） |
| 29 | `http_client` 反代路径**每请求 new 一个 client**（连接池 size=2、`keep_alive=false`，为规避复用被回调关闭的死连接），连接不复用 | 功能正确；并发下开销大 | 是否改连接复用策略（需重新评估回调侧长连接行为） |
| 60 | **gateway.ctl 本机安全边界**（T8）：令牌是 sk- 规格 35 字符但**明文落盘** exe 目录（NTFS ACL 继承，无 0600 精细化——Windows 下独占创建用默认 ACL）；同机任意能读该目录的进程可取令牌停机（语义=本机运维，方案 §4 用户裁定接受该边界） | 独占创建（`CREATE_NEW`/`O_EXCL`）不覆盖已有文件；令牌不复用台账 admin token、不进台账、审计只掩码；优雅退出即删 | 是否做 ACL 精细化（限当前用户读）；多实例不同端口时文件互踩靠端口写入 + `--stop` 比对兜底（单实例 C3 已兜底） |
| 61 | **127.0.0.1 来源校验未实现**（T8，C4 如实挂账）：库 `http_server` 未把对端地址放进 request（与审计 `ip=unknown` 可伪造同源先例，§9.4/#13），网关无法在 handler 内判定请求来自本机回环 | 控制令牌轨只授权 `/admin/shutdown` 单点；0.0.0.0 监听下理论上其它主机可达该端口（需知道令牌——令牌只在本机文件里，跨机取令牌成本高）；README 明示限制不改代码 | 是否上报库级 issue（`request` 增加对端地址字段）；修好后 shutdown/审计 ip 判定可一并落地 |
| 62 | **`--stop` 无强杀升级策略**（方案 §3 明确不做）：指令已接受（200）但优雅退出卡死（如库 `stop()` 在途请求等待卡住）时，控制端 6s 超时后只报错退出 1，不升级为强杀 | 控制端明确报「后台可能优雅退出卡住（挂账）…可重试 --stop 或手动处理」；用户可 `Stop-Process` 手动强杀（残留 gateway.ctl 由 C5 读取侧兜底） | 是否加可选项（如 `--force-after <秒>`）；属新退出路径，需单独方案评审 |

### 10.3 已修 / 已定（闭环，留记录）

| # | 问题 | 处置 |
|---|------|------|
| 30 | **`/plugins/` 静态区与接管前缀的优先级**（方案要求 T5 定义并说明） | **已定：接管前缀优先于静态区** —— 接管前缀注册在 T3 静态前缀之前（manifest 的 `takeover` 是插件作者显式声明，强于网关默认静态区；若反过来，落在 `/plugins/` 下的 takeover 会永远收不到请求）。同时用保留路径重叠守卫（`/api/` `/admin` `/health` `/views/` `/partials/` `/css/` `/js/` `/plugins/` 双向重叠即跳过该前缀并 `\|WAR\|`）保证插件吞不掉网关本体。T5 实测：overlap 插件 takeover=`/api/` 被跳过、admin `GET /api/plugins` 仍 200。若后续要让插件接管 `/plugins/` 子路径，需先调整守卫名单 |
| 31 | `uid`「回退仅改一常量」措辞与 `static_assert` 冲突 | **本轮修**：`include/id/README.md` 措辞改为「须同时改 `sk_token_printable_len`，否则编译期断言失败」（只改措辞，未改代码） |
| 32 | `examples/网关/CMakeLists.txt:5` 注释仍是旧平铺路径 `build/bin/<配置>/网关主程序.exe` | **本轮修**：改为三级落位 `build/bin/<配置>/网关/网关主程序/网关主程序.exe` |
| 33 | admin token 过期后管理面**永久锁死**（`has_active_admin` 忽略 `expires_at`，初始密码随机不落盘） | T4 修复轮：`has_active_admin` 计入 `expires_at`；过期后重启会追加签发新 admin token |
| 34 | 吊销后同用户名重新签发**无法登录**（`find_by_username` 返回首个同名条目，可能是已吊销的） | T4 修复轮：`find_by_username` 两段式（优先 active 且未过期）；再改为 `find_all_by_username` 遍历逐条校验密码 |
| 35 | 同名多条 active 且密码不同时只认第一条密码 | T4 修复轮 A1：`handle_login` 遍历同名条目逐个 `verify_password` |
| 36 | `gateway.json` 一个逗号写错就 **exit 3**（`json_value::parse` 抛异常未捕获） | T4 修复轮：包 try/catch，回退全部默认值 + 告警 |
| 37 | `/admin` 裸前缀吞掉 `/administrator`、`/adminx`（anon 401 / admin 404 怪态） | T4 修复轮：路由层段边界守卫（只认 `/admin` 或 `/admin/` 前缀） |
| 38 | 会话索引只增不减（只有浏览器 `Max-Age`，服务端无 TTL） | T4 修复轮：`session_store` 加服务端 TTL + 三处惰性 purge |
| 39 | `/api/me` 方法门禁在鉴权之前 → anon POST 得 405 而非 401 | T4 修复轮 A3：门禁移到 `authenticate()` 之后 |
| 40 | `server.cpp` 三条 `/admin` 注册（post/del/route-patch）是**死代码**（`method::get` 通配已吃掉全部方法） | T4 修复轮 A2：删死代码并更正注释 |
| 41 | `init_locale_for_paths()` 的 `locale::global` 引入**千分位数字污染**（端口 `8,080`、日志文件名 `log_2,026-11-25.txt`、427 处受损） | T3 修复轮：整函数删除（含调用与 `<clocale>`/`<locale>` 头），注释改写为实测结论 |
| 42 | `views/login.html`、`views/admin.html` 内联脚本**全部死按钮** | T-WEB 轮：行为移入 `js/views.js` 的 `window.GatewayViews`，壳注入后调钩子 |
| 43 | 深链首屏 topbar 标题被片段默认值覆盖（`loadPartials` 与 `load` 并发） | T-WEB 轮：`syncTopbar` 唯一入口 + topbar 注入后补调 |
| 44 | 快速连切视图时**过期响应覆盖新视图** | T-WEB 轮：`loadSeq` 请求序号，过期 then/catch 一律丢弃 |
| 45 | `.code-line` 的 `white-space: nowrap` 导致多行目录树被裁切、长 JSON 撑破整页 | T-WEB 轮：改 `pre-wrap + break-all + overflow-wrap: anywhere` |
| 46 | favicon 404 控制台噪音 | T-WEB 轮：壳加 `<link rel="icon" href="data:,">` |

### 10.4 未覆盖 / 未验证

| # | 项 | 说明 |
|---|----|------|
| 47 | **Linux/POSIX 构建与信号路径** | 本机仅 Windows/MSVC + CP936；`sigaction` 分支、POSIX `dup2` 分支、`SO_REUSEADDR` 单实例语义均未实测（T3-T5 沿用） |
| 48 | **HEAD 剥离响应体** | 见 #21（根因在库，网关无权改） |
| 49 | **并发压测** | 只做过 8 并发登录冒烟与 3 并发拉起；限流器/会话索引的多线程正确性、反代并发（单实例连接池 size=2）均未压测 |
| 50 | **跨浏览器** | 只验了 Edge（Chromium）。Chrome/Firefox/Safari 未实测（用的都是标准 API，风险低） |
| 51 | **无障碍** | 只做了 `aria-expanded`/`aria-current`/skip-link 的 DOM 存在性检查，未跑 axe、未做读屏实测、未量对比度 |
| 52 | **移动端断点** | 只验 390×844 一个断点与抽屉展开；560/860/1080 三个 `@media` 断点未逐一验 |
| 53 | **chunked 大响应（>4096B）的边界与复杂分帧** | 「>4096B 会被截断」已在 T5 质量轮/修复轮**实测确认**（9022B → 仅解出 3927B，现回 502，见 #59），故本条收窄为「未覆盖」的部分：**截断阈值未二分**（只测 53B 完整与 9022B 截断两点）、**多 chunk 交错 / 带 chunk extension / 带 trailer** 三种分帧形态未测 |
| 54 | **HTTP/1.0 无 Content-Length 且非 chunked 的回调响应** | 库同样只读首缓冲，body 可能不完整，未实测 |
| 55 | **真实 GPU 合成/字体子像素渲染差异** | headless Edge 与用户桌面 Edge 渲染后端不同，截图不能替代用户本机观感确认 |
| 56 | 其它 | `plugin_registry::to_json` 手工拼 JSON（为守 C12 不引 JSON 头，字段全为字符串/bool，风险可控）；`directory_iterator` 对无权限子目录只记一条笼统告警；`entry` 仅存在性检查不解析内容；静态目录请求 404 不列目录属设计 |

---

## 11. 文档与代码一致性核对

本轮逐条比对了方案 T6 段、各轮检查点（T1-T5 与 T-WEB，含 T5 修复轮）与源码，发现并处置如下：

| 项 | 文档说法 | 代码实际 | 处置 |
|----|----------|----------|------|
| `gateway.json` 的限流键名 | 方案/任务书写 `rate_limit_per_minute` | **JSON 键是 `rate_limit`**，`gateway_config` 结构体字段才是 `rate_limit_per_minute` | 本 README §4.1 明确标注两者不同名；**未改代码** |
| `uid` 回退措辞 | `include/id/README.md` 与 `uid.hpp:75` 均称「回退仅改 `sk_token_total_len` 一个常量」 | `src/id/uid.cpp:275` 有 `static_assert(printable_len + 3 == total_len)`，单改一个会编译失败 | **本轮改 README 措辞**（`uid.hpp` 注释按「只改措辞不改代码」的边界未动，见挂账） |
| 产物路径注释 | `examples/网关/CMakeLists.txt:5` 写 `build/bin/<配置>/网关主程序.exe` | 实际三级落位 `build/bin/<配置>/网关/网关主程序/网关主程序.exe` | **本轮修注释** |
| token 长度 | 原稿「总长 34」 | 实现与手册均为 35（`sk-` + 恰好 32 个 `0x21-0x7E`） | **已确认 35**（用户 2026-11-25 裁定，原稿 34 为笔误，**#1 已关闭**） |
| `/api/plugins` user 口径 | C10 原文「返回全量字段；admin **额外**获得管理地址」；方案 T5 原文「user 简版/详版**按裁定**」 | user 得 **200 简版**（非 403），仅 C10 明列的 6 字段；anon 401、admin 200 全量；`?detailed=1` 无法提权 | T5 已裁定并留理由，**待用户最终确认**（#58）；本 README §7.5/§8.1 如实记录；若改 403 回退点仅 `server.cpp:255` |
| C9 请求头透传 | C9 原文要求「请求头透传」 | **实现上排除** `Authorization`/`Cookie`/`Proxy-Authorization`（`plugin_proxy.cpp:81` 的 `is_gateway_credential_header`，`:244` 生效）；其余头仍原样透传 | 属**对 C9 的实现裁定**，T5 修复轮已改并实测（回调不再收到明文 admin token 与 `gw_session`），**待用户最终确认**（#57）；若否决回退点仅 `plugin_proxy.cpp:244` |
| chunked 响应口径 | 原 README 称「截断时回写已解出部分并告警，不伪造」 | 实际「回写已解出部分」对客户端就是**静默数据损坏**（200 + 合法 Content-Length 的半包，实测 9022B→3928B） | T5 修复轮改为 **502 `plugin_chunked_incomplete`**；本 README §7.4 与 §10 #13/#59 已按新行为改写，并写明「>4KB 的 chunked 整体不可用、插件应改用 Content-Length」 |
| 管理接口清单 | 方案称「/admin 管理地址（签发/吊销/列表/配额）」 | 实际 7 条：`/admin`、`/admin/tokens`(GET/POST)、`/admin/tokens/{token}`(DELETE/PATCH)、`/admin/sessions`、`/admin/plugins` | 本 README §8.1 逐条列出；路径为方案自决，待确认（#3） |
| `web/` 网页契约 | 方案仅说「index 唯一壳 + views 片段」 | 实际还有 `js/views.js` 视图行为层（T-WEB 轮新增），且片段内联脚本会静默失效 | 本 README §5.1/§6.1 补齐契约与坑 |
| 开发手册同步 | C13 要求「手册同步对应页」 | `docs/开发手册/` 无 `id/uid` 专页；sk-token 三 API 只在 `include/id/README.md` | 挂账 #2 |
| `examples/网关/插件` 角色 | 方案称「后续插件开发目录」 | 既是 POST_BUILD 复制源，也是扫描目录 1（优先级最高）；与 `web/plugins/`（静态资源区）职责不同 | 本 README §5.1/§7.1 明确区分 |
| `admin_endpoints` 清单 | `plugin_registry.cpp:268-269` 的 `admin_endpoints` 里列了 **`/admin/audit`** | **该接口并未实现**（`auth.cpp:1298` 只有一行注释示例，未 `add_route`）；实际存在的管理接口是 7 条（§8.1 #7-#13） | 本 README 按**实际注册**列 7 条，不列 `/admin/audit`；该字段属预留给调用方的「计划清单」，与真实路由表不一致 —— **未改代码**，记为待裁定（是否从 `admin_endpoints` 移除或补实现 `/admin/audit`） |

---

## 12. 参考

- 方案与硬约束 C1-C14：`docs/compose/plans/2026-11-24-2026-11-24-网关主程序-网页托管-token鉴权与插件注册.md`
- 各轮检查点：`docs/compose/checkpoints/s-8842801538/`（T1/T2/T3 历史 6 份）、`%TEMP%/dsh-checkpoints/s-24e71647d6/`（T3-T6 与 T-WEB 共 13 份，含 T5 修复轮与 T6 实现轮/修复轮）
- 库侧文档：`include/id/README.md`（sk-token 三 API）、`docs/开发手册/network/07_api_http_client.md`、`docs/开发手册/network/08_api_http_server.md`（`method::get` 任意方法通配语义）、`docs/开发手册/message/*`（MES 日志级别）
