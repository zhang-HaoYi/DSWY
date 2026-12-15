# T8-stop-control-实现轮

生成时间：2026-11-26T12:06:56.650Z
> 会话：s-3d2c2e8d2d

## 本轮目标
--stop+shutdown端点+控制文件

## 变更文件
- 新增 local_control.hpp/cpp：gateway.ctl 独占创建（Windows CreateFileW CREATE_NEW 不共享 / POSIX O_CREAT|O_EXCL，路径经 u8string→MultiByteToWideChar(CP_UTF8) 还原宽字符，避开 ACP 丢字坑）、行式解析、PID 存活探测（OpenProcess SYNCHRONIZE 只读探活）、控制令牌轨校验（uid::sk_token_equal 常量时间）、退出幂等清理
- server.cpp：① register_routes 追加 POST /admin/shutdown（admin_route_table::add_route）；② 关键时序——handler 只构造 200 响应并调度分离线程延迟 200ms 置位 g_running（request_graceful_shutdown_delayed），确保响应写回后才转入既有优雅退出链路（若直接置位，主循环 100ms 内 server.stop() 会打断响应写回，客户端收不到 200）；③ 启动期独占创建 gateway.ctl（失败 LOG_WARN 不阻断，C7）；④ 启动失败分支、让位退出分支、优雅退出路径三处清理 .ctl
- auth.cpp：handle_admin 实现方案 C2 双轨细节——先走既有台账双轨 authenticate，失败且路径为 /admin/shutdown 时再比对 gateway.ctl 控制令牌（verify_local_control_token），匹配则改写身份为 local_control/admin 放行（仅授权 shutdown 单点，不解锁其它 /admin/**）；审计走既有 audit_.append（token 掩码）
- main.cpp：argparse 加 --stop（与 --server 并存报参数矛盾退出 2）；run_stop 控制端角色——探活失败报错退出 1 → 读 .ctl 校验 PID 存活+端口匹配（不匹配/PID 死明确报错不发起请求，C5）→ 凭据优先控制文件令牌、回退 env GW_ADMIN_TOKEN、再无退出 2 → http_client POST /admin/shutdown（Bearer，参照 plugin_proxy 用法）→ 200 后 30×200ms 轮询探活确认退出；全程 std::cout（C2）
- CMakeLists.txt：源列表加 local_control.cpp（12→13 个 TU）
- README.md：§1 架构图/模块表、§2.2 运行 + 新 §2.3 控制文件格式、§3.2/§3.3 行为表 + §3.4 字段、§3.5 重编号、§8.1 第 14 条 POST /admin/shutdown + 条数核对更新、§8.2/§8.4 注册顺序、§10 新增挂账 #60（.ctl 本机安全边界）/#61（127.0.0.1 来源校验未实现，库不含对端地址如实挂账）/#62（stop 卡死无强杀升级），总数 59→62

## 关键决策
- 置位时序（本任务最关键点）：handler 先回写 200 + 分离线程延迟 200ms 置位 g_running。200ms > 主循环 100ms 轮询周期 + 响应写回余量；信号路径（console_handler）行为不变。C3 守住唯一优雅退出路径（只置位 g_running，不新造退出逻辑）
- 控制令牌轨落点在 auth_service::handle_admin 内（方案口径：先试台账校验、失败再试控制令牌比对，两条路径都在 handler 内）；控制令牌不在台账，直接走 judge_token 必 401，故为独立回退判定；仅对 /admin/shutdown 生效（最小权限）
- 127.0.0.1 来源校验：库 request 不含对端地址（audit 挂账同源先例「可伪造」），不在代码里伪造来源判定，如实挂账 #61；跨机取令牌成本高（令牌只在本机文件）
- gateway.ctl 独占创建走平台 API（std::filesystem 无 CREATE_NEW 语义）；Windows 路径用 u8string + CP_UTF8 转宽字符而非 path::string()（中文 exe 目录 ACP 丢字/1113 崩溃先例）
- PID 存活探测用 OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION) 只读探活，不杀任何进程（§3.5 纪律）；探活失败一律按「文件过期」报错，宁可误报死亡不误发停机（C5）
- 启动失败分支与重复实例让位分支也清理本实例的 .ctl（本实例从未提供服务，不应遗留无主文件）；若既有实例已写过文件则独占创建本就失败、无覆盖风险
- --stop 凭据回退链：控制文件 → env GW_ADMIN_TOKEN → 明确报错退出 2（不做交互输入，控制端可能被脚本调用，交互提示既不可靠也违背可测性）
- 停机确认轮询 30×200ms（6s）超出延迟置位 200ms + 优雅退出数百 ms 的预期余量；超时只报错不升级强杀（方案 §3 明确不做，挂账 #62）

## 验证方式与结果
cmake --build build --target gateway --config Release 三轮通过（最终轮 0 错、网关源码 0 警告；argparse.hpp 2 条 C4101 为库头既有豁免，如实记录）。静态自查：/admin/shutdown 注册在 /api/ 兜底之前的管理路由表内（方法分发在 dispatch）；无参/--server/--port 分支代码路径逐字节未动（C1）；main.cpp run_stop 全程 std::cout；git status 全仓 181 行（含用户并行改动），本次任务触碰 7 个文件：M examples/网关/README.md、M examples/网关/网关主程序/{CMakeLists.txt,auth.cpp,main.cpp,server.cpp}、?? local_control.hpp/cpp（examples/网关 整目录此前未跟踪，实际显示为目录级 ??，无逐文件 diff）

## 未完成项
- 功能实测未跑（质量轮职责）：--stop 端到端、未持令牌 401、audit admin.shutdown 掩码、webtest 冒烟
- 客户端确实收到 200 的实测（置位时序的落地检查）未做，需质量轮验证
- webtest_fixed.mjs 未加 --stop/shutdown 断言（挂账 #10/#11 同类，未扩）

## 遗留风险
- 延迟置位 200ms 与客户端响应接收的竞态：若库 send_response 写回极慢（>200ms），主循环 stop 仍可能打断——质量轮须实测 --stop 客户端确实收到 200，若偶发收不到需加大延迟或改为握手式（如置位前探活确认连接关闭）
- gateway.ctl 在 exe 目录=bin 目录，多实例不同端口时后启动实例独占创建失败（文件已存在）→ 后启动实例无 .ctl，其 --stop 用先启动实例的文件（端口比对会拦，C5 兜底）；README 已注明单实例 C3 兜底
- auth.cpp handle_admin 现在对 /admin/shutdown 的台账轨失败会多读一次 .ctl 文件（请求线程 fs I/O）——低频管理接口可接受
- Windows OpenProcess 探活对退出码恰为 STILL_ACTIVE(259) 的进程有理论误报（进程已死仍判活）——此时 --stop 会对死实例发请求失败并明确报错，不会误停其它进程（C5 未破）
- webtest 台与网关 exe 旁运行期文件（gateway.ctl）在质量轮需注意清理顺序，避免残留影响冒烟

## 下一步建议
质量轮：/W3 全量构建 + 方案 T8 质量门八项实测（启动→.ctl 生成→--stop 优雅退出→.ctl 清理；无 .ctl 时 GW_ADMIN_TOKEN 回退；未持令牌 401；.ctl PID 死不误杀；audit admin.shutdown 掩码；webtest 冒烟回归）
