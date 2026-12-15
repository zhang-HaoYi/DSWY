# T1-probe-hwinfo-hardening-实现轮

生成时间：2026-12-10T14:06:36.457Z
> 会话：s-fe2b6dee03

## 本轮目标
探测链路加固：查清本机 GPU 探测两腿全空根因、shell 非零退出码不再假成功、gpu_usage 暴露 probe_failed/失败原因、按 C7 先证明后替换评估 hwinfo（对照不通过则降级只修前两项），并同轮同步手册。

## 变更文件
- src/communication/core/shell.cpp — shell() 退出码判定移到取码之后：非零退出先记 MES::_err（命令+退出码+输出预览）再抛 std::runtime_error（:82-86、:22-29），消灭「先报执行成功再取退出码」；新增 fail_on_empty_output 参数，退出码 0 但空输出按失败上抛（:88-91）；成功日志改为带退出码与输出预览（:93-94），补上「只记命令不记输出」的可观测性缺口；shell_w() 同口径补 _pclose 退出码判定（:120-129）。Linux 侧用 WIFEXITED/WEXITSTATUS 取码（:74-80）。
- include/communication/shell.hpp — shell() 签名加 fail_on_empty_output=false 默认参数，@throws 文档写明非零退出/空输出口径（:18-33），shell_w 文档同步（:35-45）。默认参数保证既有调用点源码兼容。
- include/runtime/device/gpu_discovery.hpp — gpu_usage 新增 probe_failed 与 probe_error 字段并写清判定规则（:21-38）；gpu_command_runner、default_gpu_command_runner、query_gpu_usage、文件头注释同步失败语义（:1-12、:33-37、:55-60、:76-80）。
- src/runtime/device/gpu_discovery.cpp — default_gpu_command_runner 由「吞异常返回空串」改为严格执行 comm::shell(command,true)（:207-213）；新增内部 cim_command_runner 只判非零退出，因 CIM 查询带过滤器、0 行输出是合法的无 GPU 答案（:215-224）；query_gpu_usage 逐腿捕获异常/空输出/解析不出设备并写入 probe_failed+probe_error，失败时打 MES::_war 留痕（:298-372）；新增 preview_line 输出预览（:37-52）；文件头注释补失败信号说明（:1-6）。语义：probe_failed = device_count==0 且至少一条腿报错；未定位到 nvidia-smi、CIM 正常返回 0 行都不算失败（C5 分流前提）。
- tests/runtime/test_gpu_discovery.cpp — 新增 7 个 DEBUG_TEST：shell_nonzero_exit_throws（C6 钉住非零退出上抛）、shell_empty_output_strict_flag（空输出默认放行/严格上抛）、smi_runner_exception_sets_probe_failed、smi_empty_output_sets_probe_failed、smi_unparseable_output_sets_probe_failed、cim_runner_exception_sets_probe_failed、clean_empty_probe_is_not_probe_failed、smi_success_is_not_probe_failed；default_query_is_safe 扩为本机实测读数打印 + 失败信号自洽断言（探到设备必不判失败）。文件已在 tests/runtime/CMakeLists.txt:48 注册 CTest。
- docs/开发手册/runtime/05_api_device.md — 新增「公共 GPU/显存探测（gpu_discovery.hpp）」章节：数据结构、probe_failed 三分流表、命令执行接缝与退出码口径表、使用示例、验收测试清单；页首引言同步（:3）。
- docs/开发手册/rhi/multi_gpu.md — §1 与 runtime::device 的职责边界补一条：query_gpu_usage 的 probe_failed/probe_error 与 rhi LUID 水位监控各守其职（:40）。
- 未改动（按裁定与 C7 降级）：vcpkg.json（hwinfo 对照不通过，不引入）；examples/灵枢/** 未触碰（消费 probe_failed 属 T2）；src/communication/python/*、src/AI/tool/* 未触碰（用户裁定「uv与python因为shell不可靠才改到管道的，不要动这些库文件」，本轮确实零改动）。
- temp 产物（C7 留档）：%TEMP%/t1_hwinfo_probe/hwinfo_probe.cpp 与 hwinfo_compare_2026-12-10.txt；原始脚本 C:/Users/Public/hwinfo_probe.cpp、shell_probe.cpp、build_hwinfo_probe.bat、build_shell_probe.bat。

## 关键决策
（无）

## 验证方式与结果
【构建】cmake --build build --config Release --target test_gpu_discovery test_communication test_device test_device_probe test_cpu_topology test_runtime test_runtime_integration 全部成功；test_ai_tool_init 成功；examples 聚合成功产出 ling_shu.exe（21:53:46）、ai_cli.exe（21:52:15）、phone.exe、rocore.exe、网关主程序.exe 等，仅 docker-helper 与 my-cloud-server 以 LNK1181「找不到 mylib_thread.lib」失败——HEAD 既有失效引用（git status 对 src/thread、examples/docker-helper、examples/my-cloud 全干净；src/thread 跟踪文件数 0；全仓无 add_library(mylib_thread)，引用见根 CMakeLists.txt:156、examples/docker-helper/CMakeLists.txt:30、examples/my-cloud/CMakeLists.txt:56），与本任务改动无关。构建期间两次 LNK1104/1181 为并发会话同时构建的文件锁冲突，重试后通过。【CTest】ctest -C Release -R \"^test_(gpu_discovery|communication|device|device_probe|cpu_topology|runtime|runtime_integration|ai_tool_init)$\" → 8/8 passed，exit 0（此前宽 regex 误纳 test_runtime_scheduler，其 exe 未构建属 neural_network 既有状态）。【本机实测】test_gpu_discovery 运行输出 [live probe] device_count=1 vram_total_mib=8151 vram_used_mib=1237 probe_failed=false probe_error= —— 质量门「RTX 5060 ~8151 MiB 且 probe_failed=false」达成。【shell 退出码实测】临时探针 shell_probe.exe（真实 CRT _popen/_pclose，C:/Users/Public/shell_probe.cpp）：powershell /c \"cmd.exe /c exit 7\" → _pclose=1 且 stdout 空；命令缺失 → exit=1 + 空 stdout + stderr 报错；cmd /c exit 7 → 7；当前构造两腿在本机 x64 正常上下文均可取数：nvidia-smi → \"12, 1096, 8151\" exit 0、CIM → \"512\"/\"4095\" exit 0（旧 HEAD 引号格式同样能取数）。【hwinfo 对照表，2026-12-10，留档 %TEMP%/t1_hwinfo_probe/hwinfo_compare_2026-12-10.txt】RAM 总量：GlobalMemoryStatusEx 15547.3 MiB vs hwinfo 16384.0 MiB → 不一致（口径：可用物理内存 vs 标称容量，差硬件保留约 837 MiB）；RAM 可用：6271.7 vs 6105.9 MiB → 不一致（另一轮 5943.3 vs 5948.4 一致，属瞬时波动）；NVIDIA 卡显存：nvidia-smi 8151.0 vs hwinfo 4095.0 → 不一致（hwinfo Windows GPU 后端读 WMI Win32_VideoController.AdapterRam，uint32 截断 >4GiB，源码见 E:/Environment/c++/vcpkg/buildtrees/lfreist-hwinfo/src/.../src/windows/gpu.cpp:59-62）；显存合计（含核显/虚拟）：8151.0 vs 4607.0 → 不一致（hwinfo 枚举 4 个适配器：GameViewer 0、MuMu 0、AMD610M 512、RTX5060 4095；不过滤核显与虚拟适配器）。结论：C7 对照不通过 → 降级只做 shell 退出码加固 + probe_failed 失败信号，不改 vcpkg.json、不接入 hwinfo。注：vcpkg 端口 lfreist-hwinfo 2025-07-10 本机已安装（installed/vcpkg/status:910-918，ports/lfreist-hwinfo 存在），放弃理由是读数口径不可靠，不是装不上。【两腿全空根因取证】(1) 已确认（代码+日志）：旧 shell.cpp 先打印「执行成功」再取 _pclose 且只判 -1，非零退出码被记成成功，日志不记输出与退出码；实测 _pclose 会返回非零 → 现场任一腿失败都表现为「执行成功」+空输出 → parse 得 0 设备 → have_gpu=false → 显存并入 RAM。现场日志 log_2026-12-10_19-16-10_0093.log:88-95（2026-12-08 23:28，旧命令格式）与 log_2026-12-10_19-56-19_0100.log:105-108、142-145（2026-12-10 19:16，新格式）均只有「收到命令/执行成功」，无输出无退出码。(2) 已确认：正常 x64 上下文用真实 CRT _popen 跑同两条命令两腿都能出数，确定性引号 bug 在当前环境复现不出来。(3) 已确认的可复现机制：本会话 pwsh 为 32 位，C:/Windows/System32/nvidia-smi.exe 被 WOW64 重定向后不存在（Test-Path False、Sysnative True），32 位探测进程的 nvidia-smi 腿定位必然失败；但 ling_shu.exe 是 x64（PE machine=0x8664），不适用此机制。(4) 未确认：现场具体拒绝点疑为受限/沙箱上下文导致命令失败或输出被拦截（方案风险 2 记录调研时 CIM 实测拒绝访问），本机当前环境复现不出，标注未确认；修复后该类失败会以 probe_failed+probe_error+MES::_war 显式暴露。【STANDARDS §7】命名/命名空间/头源分离/注释禁令（grep 三文件无 `**`、反引号、emoji，仅存 Doxygen 既有的 /** 开头）/新测试 debug::test+test_ 前缀+tests/runtime/+CTest/行为变更测试覆盖/聚合构建/手册同轮 逐项过。"]

## 未完成项
- hwinfo 未接入正式链：C7 对照不通过（GPU 4095 vs 8151、RAM total 口径不同），按方案降级路径执行，vcpkg.json 未改；temp 探针与对照输出已留档 %TEMP%/t1_hwinfo_probe/。
- 两腿全空的现场具体拒绝点未确认（受限/沙箱上下文本机复现不出），只确认了「失败被 shell 假成功吞掉 + 日志不记输出」这条可复现的机制链。
- examples 聚合中 docker-helper、my-cloud-server 未通过（既有 mylib_thread 失效引用，非本任务引入），未在本任务内修（超出清单范围）。
- probe_failed 尚未被消费：resource_gate.cpp/ResourceSnapshot 改造属 T2。

## 遗留风险
- shell() 非零退出码上抛是全局行为变更：src/communication/python/uv.cpp:88 auto_discover_uv 仍用 comm::shell，uv 不在 PATH 时 Get-Command 实测退出码 1（本机验证）→ 由原来的静默空串改为抛异常并沿 python::uv() 上抛；按用户裁定本轮未改 python/uv/venv 任何文件，建议后续在 uv 侧包 try/catch 或迁到已有的 run_powershell_via_process_pipe 管道。本机 uv 在 PATH（E:/Environment/cmd/UV/uv.exe），未触发。
- 同上 Linux 侧：auto_discover_uv 用 Windows 专用 Get-Command，非零退出同样从静默失败变抛异常；未在本机验证（未确认）。
- src/AI/tool/venv.cpp:46 init_venv_list 的 python 探测若 python 缺失会从静默 no_python 变为抛异常；本机 python 存在（实测 exit 0），未触发，该文件按裁定未改。
- CIM 腿空输出不判失败：无显卡 VM「过滤后 0 适配器」走确认无 GPU（符合 C5）；但若沙箱让 CIM 静默返回空且 exit 0，会漏判为确认无 GPU——nvidia-smi 腿的空输出已判失败，可部分覆盖。
- probe_error 在已探到设备时也可能带部分腿失败说明，判定必须以 probe_failed 为准（已在头注释与手册写明），T2 消费时需按此口径。
- 并发会话同时在 build/ 构建，曾出现 LNK1104/1181 文件锁冲突与半成品产物，回归结论以最终 8/8 CTest 为准。

## 下一步建议
T2 消费 probe_failed/probe_error：probe_resources_once 与 ResourceSnapshot 携带失败来源，evaluate 拿到失败信号走 probe_error 退 3，确认无 GPU 才 CPU 回退 degraded（C5）；T3 质量轮独立复跑 C6（非零退出码路径返回错误而非执行成功）与 C7（hwinfo 对照留档核验）落地检查。建议后续（非本任务）：uv.cpp auto_discover_uv 包 try/catch 或迁管道；清理 docker-helper/my-cloud 的 mylib_thread 失效引用。
