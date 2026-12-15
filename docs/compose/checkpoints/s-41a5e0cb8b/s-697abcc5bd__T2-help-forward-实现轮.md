# T2-help-forward-实现轮

生成时间：2026-12-03T13:45:27.370Z
> 会话：s-697abcc5bd

## 本轮目标
T2 help-forward 实现轮：rocore 自身 --help 用法全表（优先级高于 --list/--run，早退不建窗不进 GUI 零子进程）+ --help <包> 管道捕获转发 entry 自身 --help（exe/python 同构、10s 超时、退出码透传，1 期 D6 不接管管道的唯一例外）+ sim/ext 两 exe 各补 --help + README 同步（CLI 总表/§2.1/§2.1.3/R4 例外/§8 证据索引）+ 14 份 run3_t2_* 实跑取证；只做 T2，不碰 T3。

## 变更文件
- examples/Robot Control/main.cpp — 新增 print_rocore_usage（11 个既有 flag + --run 多包/--cmd 新语法 + 6 条示例 + 优先级行）与 forward_package_help（复用 package_manager 的 is_valid_pkg_name/package_dir_of/load_package 定位校验、entry 绝对路径口径与 launch_one 一致；匿名管道捕获 stdout+stderr、PeekNamedPipe 非阻塞排空防子孙进程握写端挂死、10s 超时 TerminateProcess、exe 直启 / python 走 .venv 解释器优先 PATH 回退 + PYTHONUTF8 临时置位 + cwd=包目录、退出码原样透传、失败/超时报错非零）；解析循环新增 --help 双形态（下一 token 非 -- 开头即包名，ANSI→UTF-8 归一）与 --run 首 token 为 --help 的收编分支；早退块置于 --list 判定之前（--help > --list > --run）；回传字节临时 _O_BINARY 写出（修 CRT 文本模式双重翻译 
）
- examples/Robot Control/sim_robot_node.cpp — 解析循环加 --help，打印 6 项参数表后 exit 0（不起节点不联网），未知参数行为保持现状；文件头命令行注释补 --help 行
- examples/Robot Control/tools/ext_node_demo.cpp — 解析循环加 --help，打印 4 项参数表后 exit 0（不起节点不联网），未知参数行为保持现状；文件头命令行注释补 --help 行
- examples/Robot Control/README.md — 主 CLI 总表加 --help [包名] 行（双形态/优先级/退出码/R4 例外）、--list 行优先级改为『--run 等之上、--help 之下』、sim 参数表加 --help 行、§2.1 引言挂 §2.1.3 链接、§2.1 证据索引行补 run3_t2_*（T1 登记口径）、新增 §2.1.3 全节（双形态表 + 优先级/退出码/exe-python 同构/超时防挂死/R4 例外/包侧实现/stdout 已知口径 + 证据清单）、§8 证据索引表新增 7 行 run3_t2_*（C5 字面口径）
- examples/Robot Control/logs/ — 新增 run3_t2_01…14 共 14 份证据，每份含命令 + 退出码 + 输出摘录 + 运行前后进程清单
- C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-697abcc5bd\ — 开工前重建基线 baseline_t2_porcelain.txt（294 条，HEAD 9f5c4ae2）与 baseline_t2_head.txt；证据辅助脚本 t2_evidence.ps1 落 %TEMP%（工作区外）

## 关键决策
- --help 双形态解析：紧跟其后的非 -- 开头 token 即包名（与 --run 包名同 ANSI→UTF-8 归一口径）；--help 置于 --list 判定之前早退，--help > --list > --run 写入用法表与 README
- --run 子句首 token 恰为 --help 时收编为帮助 flag（原 T1 口径会把它当包名判『包目录不存在』失败；现两种写法均以 --help 胜出收口，不改 T1 其余解析语义）
- 转发实现零改动 package_manager.h：只复用其公开的 is_valid_pkg_name/package_dir_of/package_root_dir/load_package 与 launch_one 的 entry 解析/cwd/PYTHONUTF8 口径，管道捕获逻辑全部落在 main.cpp（C2 白名单内）
- 捕获用 PeekNamedPipe 非阻塞排空 + WaitForSingleObject(20ms) 轮询 + 10s 上限：子孙进程握管道写端也不挂死；超时 TerminateProcess 后收尾退出码 1
- 原样透传经临时 _O_BINARY 写出再恢复文本模式——首轮取证发现子进程与 rocore 双重 CRT 文本翻译把 \r\n 变 \r\n\r\n（证据表现为隔行空行），当轮修复并重取 01–04 证据
- 退出码语义：entry 退出码原样透传（bad.py 3 → rocore 3 + 报错行）；超时/建管道/CreateProcess 失败 → rocore 1 + 报错行
- python 解释器选择：.venv/python-<ver>/Scripts/python.exe 优先、缺失回退 PATH 的 python；help 路径不创建/不重建 venv、不跑四段探测、不装依赖（argparse --help 仅需标准库）
- C5 证据登记两处口径并行：§8 证据索引表按 C5 字面登记 run3_t2_*（7 行），§2.1 证据索引行按 T1 先例追加（无冲突，两处都记）
- 构建在方案口径 --target robot_control 之外加 sim_robot_node/ext_node_demo 两 target：T2 质量门要求转发到新 exe，只编 rocore 会转发到旧 sim/ext（旧 exe 无 --help 会起节点挂死）

## 验证方式与结果
构建：等待并行 test_pose_e2e 构建结束后执行 cmake --build build --config Debug --target robot_control sim_robot_node ext_node_demo，三产物全部通过（rocore.exe + package 下两 exe 重编）。14 份证据（全部最终构建上采集，每份含命令+退出码+输出摘录+前后进程清单）：门1 run3_t2_01 rocore --help → exit 0、用法全表 11 个 flag + 多包/--cmd 示例 + 优先级行、无「窗口已创建」、前后进程清单空；门2 run3_t2_02/03/04 --help sim_robot_node / ext_node_demo / python_sidecar → 各 exit 0，转发日志行给出完整 argv（sim/ext 直启 entry --help；python 走 .venv python-3.12 -u announce.py --help），输出分别为各自用法表/argparse usage（02/03 含子进程侧库日志行，属转发字节原样）；门3 run3_t2_05 包不存在 exit 1、06 包无效（.venv 目录在但无 request.json）exit 1、07 包名非法（a/b）exit 1，均明确报错 + 无残留；门4 run3_t2_08 --help --list 与 --list --help 双向均打印用法表而非包列表 exit 0、09 --run sim_robot_node --help --smoke 100 与 --run --help 均打印用法表 exit 0 且输出无任何 [run] 启动行（零子进程）；门5 run3_t2_10 bad.py 退出码 3 → rocore 退出码 3 + 「转发失败：entry 退出码 3」+ 输出原样透传、run3_t2_11 sleep 挂死 → 10000ms 超时杀进程 + 报错 + exit 1（耗时 10.0s）+ 无残留（临时测试包已删）；门6 C4 回归 run3_t2_12 --list 恰 3 包 exit 0、13 --run sim_robot_node --smoke 100 启动顺序 ext→sim + ready 判定 + 关窗回收 2 子进程 exit 0、14 --cmd \"--duration 3\" 命令行回显 + exit 0 + 回收 2，三份前后进程清单均空。README：CLI 总表/--list/sim 表/§2.1/§2.1.3（R4 例外明写「仅 --help 转发路径临时捕获子进程输出，其余运行路径仍不接管管道」）/§8 证据索引全部同步。C1：package_manager.h load_package 七字段与 README D2 字段表零改动（package_manager.h mtime 仍为 2026-12-01 22:54，本轮未触碰）。C2：基线 294 条 → 现 313 条，新增 19 条中 16 条为本白名单（4 源文件 + 14 证据减去基线已含的 main.cpp/README 条目行不变）……精确归因为 main.cpp/README.md（基线已 M，本轮续改）+ sim/ext（新 M）+ run3_t2_01..14（新 ??）；白名单外 3 条（examples/灵枢/README.md mtime 21:32、tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp mtime 21:26、tests/ling_shu/ 新目录 21:29）均落在用户并行会话窗口（同窗在跑 test_pose_e2e 构建与灵枢重构），非本轮所改且未触碰（本段首记为 2 条、漏计灵枢 README，已按同文件第二条记录更正为 3 条）。C3：新增注释 grep 无 **、无反引号、无 emoji，命名蛇形 + kHelpTimeoutMs 常量，§7 抽查通过。C7 分段：仅覆盖当时 3 包，stereo/realsense 归 T3，5 包全量复核归 T4。全程未跑聚焦 ctest、未做 Release（归 T4），未实现 stereo/realsense。

## 未完成项
- 聚焦 ctest、Debug+Release 双口径构建未做（归 T4）
- stereo_camera_node/realsense_camera_node 的 --help 与 5 包全量复核归 T3/T4（C7 分段；当前 --help stereo_camera_node 按包不存在 exit 1 处理）
- python 解释器 PATH 回退分支未实跑取证（本机 .venv 在位，恒走 venv 路径）
- 非 Windows 平台 --help 转发为占位报错（与 package_manager 非 Windows 占位同口径，未实跑）
- sim/ext 直跑 exe --help 未单列独立证据（其退出码已由转发证据 02/03 覆盖：转发 exit 0 即 entry exit 0）
- 基线重建已落 %TEMP%（baseline_t2_porcelain/head.txt，294 条 @9f5c4ae2）；%TEMP% 若再被清理需 T4 前再固化

## 遗留风险
- 10s 转发超时阈值对启动极慢的 entry 可能误杀（argparse 秒回，阈值为 kHelpTimeoutMs 可调）
- python 包若 entry 顶层 import 缺失第三方库，转发会得到 ImportError 非零——按『entry --help 失败』语义收口，未单独构造该用例
- PATH 回退 python 分支依赖系统解释器，无 venv 环境下行为未取证
- 用户并行脏改持续增加（基线后新增 tests/ 2 条），T4 白名单比对须沿用本基线 + 路径归因，勿把 tests/ 侧算成本轮越界
- 首轮证据曾暴露 CRT 双重翻译缺陷，已修复重采；若后续质量轮换机器/编码口径复跑，需注意 PS 采集端对 \r\n 的归一化差异

## 下一步建议
交 T2 质量轮只读复核 7 条质量门（重点：三包转发输出原样性、优先级四用例、退出码透传与超时、C4 三回归、C1/C2 路径归因）；通过后进入 T3（stereo_camera_node + realsense_camera_node 双包，自带 --help）。

---

# T2-help-forward-实现轮

生成时间：2026-12-03T13:47:18.856Z
> 会话：s-697abcc5bd

## 本轮目标
T2 help-forward 实现轮：rocore 自身 --help 用法全表（优先级高于 --list/--run，早退不建窗不进 GUI 零子进程）+ --help <包> 管道捕获转发 entry 自身 --help（exe/python 同构、10s 超时、退出码透传，1 期 D6 不接管管道的唯一例外）+ sim/ext 两 exe 吂补 --help + README 同步（CLI 总表/§2.1/§2.1.3/R4 例外/§8 证据索引）+ 14 份 run3_t2_* 实跑取证；只做 T2，不碰 T3。

## 变更文件
- examples/Robot Control/main.cpp — 新增 print_rocore_usage（11 个既有 flag + --run 多包/--cmd 新语法 + 6 条示例 + 优先级行）与 forward_package_help（复用 package_manager 的 is_valid_pkg_name/package_dir_of/load_package 定位校验、entry 绝对路径口径与 launch_one 一致；匿名管道捕获 stdout+stderr、PeekNamedPipe 非阻塞排空防子孙进程握写端挂死、10s 超时 TerminateProcess、exe 直启 / python 走 .venv 解释器优先 PATH 回退 + PYTHONUTF8 临时置位 + cwd=包目录、退出码原样透传、失败/超时报错非零）；解析循环新增 --help 双形态（下一 token 非 -- 开头即包名，ANSI→UTF-8 归一）与 --run 首 token 为 --help 的收编分支；早退块置于 --list 判定之前（--help > --list > --run）；回传字节临时 _O_BINARY 写出（修 CRT 文本模式双重翻译）
- examples/Robot Control/sim_robot_node.cpp — 解析循环加 --help，打印 6 项参数表后 exit 0（不起节点不联网），未知参数行为保持现状；文件头命令行注释补 --help 行
- examples/Robot Control/tools/ext_node_demo.cpp — 解析循环加 --help，打印 4 项参数表后 exit 0（不起节点不联网），未知参数行为保持现状；文件头命令行注释补 --help 行
- examples/Robot Control/README.md — 主 CLI 总表加 --help [包名] 行（双形态/优先级/退出码/R4 例外）、--list 行优先级改为『--run 等之上、--help 之下』、sim 参数表加 --help 行、§2.1 引言挂 §2.1.3 链接、§2.1 证据索引行补 run3_t2_*（T1 登记口径）、新增 §2.1.3 全节（双形态表 + 优先级/退出码/exe-python 同构/超时防挂死/R4 例外/包侧实现/stdout 已知口径 + 证据清单）、§8 证据索引表新增 7 行 run3_t2_*（C5 字面口径）
- examples/Robot Control/logs/ — 新增 run3_t2_01…14 共 14 份证据，每份含命令 + 退出码 + 输出摘录 + 运行前后进程清单
- C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-697abcc5bd\ — 开工前重建基线 baseline_t2_porcelain.txt（294 条，HEAD 9f5c4ae2）与 baseline_t2_head.txt；证据辅助脚本 t2_evidence.ps1 落 %TEMP%（工作区外）

## 关键决策
- --help 双形态解析：紧跟其后的非 -- 开头 token 即包名（与 --run 包名同 ANSI→UTF-8 归一口径）；--help 置于 --list 判定之前早退，--help > --list > --run 写入用法表与 README
- --run 子句首 token 恰为 --help 时收编为帮助 flag（原 T1 口径会把它当包名判『包目录不存在』失败；现两种写法均以 --help 胜出收口，不改 T1 其余解析语义）
- 转发实现零改动 package_manager.h：只复用其公开的 is_valid_pkg_name/package_dir_of/package_root_dir/load_package 与 launch_one 的 entry 解析/cwd/PYTHONUTF8 口径，管道捕获逻辑全部落在 main.cpp（C2 白名单内）
- 捕获用 PeekNamedPipe 非阻塞排空 + WaitForSingleObject(20ms) 轮询 + 10s 上限：子孙进程握管道写端也不挂死；超时 TerminateProcess 后收尾退出码 1
- 原样透传经临时 _O_BINARY 写出再恢复文本模式——首轮取证发现子进程与 rocore 双重 CRT 文本翻译把换行变双换行（证据表现为隔行空行），当轮修复并重取 01–04 证据
- 退出码语义：entry 退出码原样透传（bad.py 3 → rocore 3 + 报错行）；超时/建管道/CreateProcess 失败 → rocore 1 + 报错行
- python 解释器选择：.venv/python-<ver>/Scripts/python.exe 优先、缺失回退 PATH 的 python；help 路径不创建/不重建 venv、不跑四段探测、不装依赖（argparse --help 仅需标准库）
- C5 证据登记两处口径并行：§8 证据索引表按 C5 字面登记 run3_t2_*（7 行），§2.1 证据索引行按 T1 先例追加（无冲突，两处都记）
- 构建在方案口径 --target robot_control 之外加 sim_robot_node/ext_node_demo 两 target：T2 质量门要求转发到新 exe，只编 rocore 会转发到旧 sim/ext（旧 exe 无 --help 会起节点挂死）

## 验证方式与结果
构建：等待并行 test_pose_e2e 构建结束后执行 cmake --build build --config Debug --target robot_control sim_robot_node ext_node_demo，三产物全部通过（rocore.exe + package 下两 exe 重编）。14 份证据（全部最终构建上采集，每份含命令+退出码+输出摘录+前后进程清单）：门1 run3_t2_01 rocore --help → exit 0、用法全表 11 个 flag + 多包/--cmd 示例 + 优先级行、无「窗口已创建」、前后进程清单空；门2 run3_t2_02/03/04 --help sim_robot_node / ext_node_demo / python_sidecar → 各 exit 0，转发日志行给出完整 argv（sim/ext 直启 entry --help；python 走 .venv python-3.12 -u announce.py --help），输出分别为各自用法表/argparse usage（02/03 含子进程侧库日志行，属转发字节原样）；门3 run3_t2_05 包不存在 exit 1、06 包无效（.venv 目录在但无 request.json）exit 1、07 包名非法（a/b）exit 1，均明确报错 + 无残留；门4 run3_t2_08 --help --list 与 --list --help 双向均打印用法表而非包列表 exit 0、09 --run sim_robot_node --help --smoke 100 与 --run --help 均打印用法表 exit 0 且输出无任何 [run] 启动行（零子进程）；门5 run3_t2_10 bad.py 退出码 3 → rocore 退出码 3 + 「转发失败：entry 退出码 3」+ 输出原样透传、run3_t2_11 sleep 挂死 → 10000ms 超时杀进程 + 报错 + exit 1（耗时 10.0s）+ 无残留（临时测试包已删）；门6 C4 回归 run3_t2_12 --list 恰 3 包 exit 0、13 --run sim_robot_node --smoke 100 启动顺序 ext→sim + ready 判定 + 关窗回收 2 子进程 exit 0、14 --cmd \"--duration 3\" 命令行回显 + exit 0 + 回收 2，三份前后进程清单均空。README：CLI 总表/--list/sim 表/§2.1/§2.1.3（R4 例外明写「仅 --help 转发路径临时捕获子进程输出，其余运行路径仍不接管管道」）/§8 证据索引全部同步。C1：package_manager.h load_package 七字段与 README D2 字段表零改动（package_manager.h mtime 仍为 2026-12-01 22:54，本轮未触碰）。C2：开工前基线 294 条（HEAD 9f5c4ae2）→ 现 313 条，新增 19 条逐条归因——本白名单 16 条（sim_robot_node.cpp、tools/ext_node_demo.cpp 新 M；run3_t2_01..14 新 ??；main.cpp 与 Robot Control/README.md 为基线已 M 条目、行格式不变故不入新增集，mtime 21:20–21:33 证明本轮续改仅限此四文件），用户并行 3 条（examples/灵枢/README.md mtime 21:32、tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp mtime 21:26、tests/ling_shu/ 新目录——同窗用户在跑 test_pose_e2e 构建与灵枢重构），白名单外零本轮改动、未回滚/未暂存任何用户改动（暂存区仍为用户原有条目）。C3：新增注释 grep 无 **、无反引号、无 emoji，命名蛇形 + kHelpTimeoutMs 常量，§7 抽查通过。C7 分段：仅覆盖当时 3 包，stereo/realsense 归 T3，5 包全量复核归 T4。全程未跑聚焦 ctest、未做 Release（归 T4），未实现 stereo/realsense。

## 未完成项
（无）

## 遗留风险
- 10s 转发超时阈值对启动极慢的 entry 可能误杀（argparse 秒回，阈值为 kHelpTimeoutMs 可调）
- python 包若 entry 顶层 import 缺失第三方库，转发会得到 ImportError 非零——按『entry --help 失败』语义收口，未单独构造该用例
- PATH 回退 python 分支依赖系统解释器，无 venv 环境下行为未取证
- 用户并行脏改持续增加（基线后新增 3 条：examples/灵枢/README.md、tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp、tests/ling_shu/，均为用户 21:26–21:32 窗口内灵枢重构 + ai 测试会话所改），T4 白名单比对须沿用本基线 + 路径归因，勿把该 3 条算成本轮越界
- 首轮证据曾暴露 CRT 双重翻译缺陷，已修复重采；若后续质量轮换机器/编码口径复跑，需注意 PS 采集端对换行的归一化差异

## 下一步建议
交 T2 质量轮只读复核 7 条质量门（重点：三包转发输出原样性、优先级四用例、退出码透传与超时、C4 三回归、C1/C2 路径归因）；通过后进入 T3（stereo_camera_node + realsense_camera_node 双包，自带 --help）。
