# T1-run-multi-cmd-质量轮

生成时间：2026-12-03T12:56:23.251Z
> 会话：s-697abcc5bd

## 本轮目标
T1 只读质量轮：按方案 §6 T1 质量门 7 条逐条独立复核（先读代码 diff 再下结论，关键用例在最新构建上复跑取证），并核对 C1/C2/C3 硬约束落地检查；不修码、不回滚、不碰用户并行脏改。

## 变更文件
- 只读复核，未改动文件
- （允许范围）仅新增复跑证据：examples/Robot Control/logs/run3_t1_q01_list / q02_fail_nonexistent / q03_fail_cmd_no_root / q04_fail_second_root / q05_multi_root_dedup / q06_cmd_duration(+_stdout/_stderr) / q07_interleaved_cmd(+_stdout/_stderr) / q08_dup_root / q09_control_no_cmd(+_stdout/_stderr) / q10_ready_ms / q11_venv_python / q12_list_priority 共 18 个文件
- （允许范围）写入本质量轮检查点

## 关键决策
- 基线缺失改用三重归因（git 28a1dfd3 diff + 文件 mtime 窗口 + T1 唯一标识符 grep），不回滚、不触碰任何用户脏改
- HEAD 已由 28a1dfd3 前移至 9f5c4ae2（用户 2026-12-02 四次提交），但 git diff 28a1dfd3..HEAD 对 examples/Robot Control/ 为空，故示例侧 diff 基线仍等价
- 门2/门3 采用 [run] 命令行留证 + 1s 进程采样 + 无 --cmd 对照组三重证据（子进程 stdout 落在 CREATE_NEW_CONSOLE 独立控制台，无法直接捕获回显）
- 只跑 Debug robot_control 单目标；不跑聚焦 ctest、不跑 Release、不做 --help（分属 T4/T2）

## 验证方式与结果
构建 cmake --build build --config Debug --target robot_control 通过（仅重编 main.cpp，产物 build/bin/Debug/Robot Control/rocore.exe）。七门复核结论=全部通过：门1 复跑 --run sim_robot_node ext_node_demo --smoke 100（q05）启动顺序 ext_node_demo -> sim_robot_node、ext 仅一次、2 包全部启动、exit 0、退出回收 2 子进程、无残留；门2 复跑 --run sim_robot_node --cmd "--duration 5" --smoke 600（q06）：[run] 命令行 [sim_robot_node]: ...sim_robot_node.exe --duration 5，1s 采样 sim 在 rocore/ext 仍存活时自行消失，对照组 q09（不带 --cmd，同 smoke）sim 全程存活至 rocore 退出 → argv 收到并消费成立（sim_robot_node.cpp:139-140/627-629 解析并到时退出）；门3 复跑交错 --run sim --cmd "--duration 4" ext --cmd "--duration 12" --smoke 900（q07）：ext 拿 12、sim 拿 4（ext 同为 sim 依赖不串参），采样 sim 先于 ext 消失、rocore 全程存活、exit 0；门4 q06 中依赖包 ext 命令行无附加词（只绑显式根包），q08 重复根包 [run] WARN 重复根包，首见生效 + 启动顺序只一次 + exit 0；门5 q02/q03/q04 三失败用例均 exit 1、输出无「窗口已创建」（不进 GUI）、运行前后 tasklist 进程清单为空（含非 ASCII 包名用例），中途回收路径由历史 run_t2_09_chain_abort.log（失败中止已终止 1 个子进程）+ 代码审阅 launch_one 失败即 reap 佐证；门6 q01 --list 恰 3 包 exit 0、q12 --list --run --cmd 同传仍只列包不启动（--list 优先，main.cpp:375 先于 :404 判定）、q10 --ready-ms 300 生效（存活探测窗口 300ms 且 run 子句遇已知 flag 正确结束）、q11 python_sidecar venv 四段探测 1 PASS→REUSE+幂等装依赖+启动、q05/q09/q10/q11 均含「已分配独立控制台窗口 (CREATE_NEW_CONSOLE)」与关窗「[run] rocore 退出，回收子进程」；门7=本检查点。C1：package_manager.h load_package（:121-198）读取键集合仍为 type/entry/python/requirements/name/models/packages 七字段，diff 未触碰该函数体，无 help/args/env/official；README D2 字段表行集合不变（仅 models 行描述改为多根取首根，无字段增删）。C2：基线文件缺失改用 git(28a1dfd3) + mtime 窗口 + 唯一标识符三重归因——基线时间 2026-12-01 22:15:15 之后至当日 24:00 内变更的路径恰 13 条且全在白名单（main.cpp/package_manager.h/README.md/run3_t1_01..10/phase3 方案文件）；白名单外 85 条基线后路径 mtime 全部落在 2026-12-02 15:42–23:18（用户并行会话），T1 窗口外零越界；T1 唯一标识符（argv_bytes_to_utf8/roots_seen/set_root_args/extra_args_for/run_pkgs）全仓仅命中两个 Robot Control 文件；暂存区仍为用户原有 3 个 rhi 头（未被本轮触碰）；`git diff 28a1dfd3 HEAD -- examples/Robot Control/` 为空（用户 12-02 四次提交未动本示例）。C3：T1 新增 262 行中 `**`=0、反引号=0、emoji=0，命名全蛇形+成员尾下划线（root_args_ 等），package_manager.h 内 10 处 `**`/反引号注释均位于本轮未触碰的历史行（STANDARDS §0 存量容忍）。

## 未完成项
- 基线文件 %TEMP%/dsh-checkpoints/s-41a5e0cb8b/baseline_porcelain.txt、baseline_head.txt 与实现轮原件已被 %TEMP% 清理（载体副本仍在 docs/compose/checkpoints/s-41a5e0cb8b/），无法做 228 条逐行白名单比对，改用 mtime+内容归因（结论一致但非原口径）
- 门5「已启动子进程后某步失败→reap」的中途路径本轮未复现（start() 先展开全部根再逐包启动，展开期失败时无子进程；venv 失败需删 .venv 属禁止操作），仅由历史 run_t2_09_chain_abort.log + 代码审阅佐证
- 门2/门3 进程证据为 1s 轮询采样，存在时序漂移（sim 实际退出时刻落在相邻两档之间），已用无 --cmd 对照组 q09 与交错双参数差异补强
- 聚焦 ctest、Debug+Release 双口径、README §8 证据索引行未新增 run3_t1 条目（T1 按 2 期先例记入 §2.1 证据索引）——前者属 T4，后者待 T4 一并裁定
- T1 实现轮检查点原件（%TEMP%）已丢失，本轮仅能基于载体副本复核

## 遗留风险
- T1 窗口归因依赖 mtime，若用户在 2026-12-01 22:15–24:00 期间恰好也改过白名单外文件会被漏判（本轮已用唯一标识符 grep 交叉验证，未发现）
- 1s 采样粒度对 duration 边界档位可能漏判，已用对照组与双参数差异补强
- 非 ASCII 包名 ANSI→UTF-8 归一口径依赖中文 Windows + /utf-8 编译（实现轮已记遗留风险）
- 方案文件在本轮复核期间（2026-12-03 20:48）被父会话 plan-amend 增补（D12–D16/T3 双包/C7 五包），T1 段与 C1/C2/C3/C5/C8 未变，本轮按现行方案复核

## 下一步建议
结论交父会话：T1 质量门 7 条全部通过、C1/C2/C3 通过（附上述遗留项）；可进入 T2（--help 转发）。建议父会话在 T4 白名单比对前重新固化 baseline_porcelain/baseline_head（当前 %TEMP% 已清理、HEAD 已前移至 9f5c4ae2）。
