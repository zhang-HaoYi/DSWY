# T2-help-forward-质量轮

生成时间：2026-12-03T14:24:01.565Z
> 会话：s-697abcc5bd

## 本轮目标
T2 help-forward 只读质量轮：按方案 §6 T2 质量门 5 条（--help 自身全表/三包转发/三类失败报错/优先级定义与实跑/检查点）逐条独立复核，并核对 C1/C2/C3/C4/R4/README 同步；先读 run3_t2_01..14 原始证据与代码 diff，再在最终构建（cmake --build build --config Debug --target robot_control sim_robot_node ext_node_demo，等待并行构建结束后执行）上复跑门 1–4 与 C4 回归。

## 变更文件
- 只读复核，未改动任何已有代码/文档（main.cpp/package_manager.h/README.md/sim/ext 的 mtime 均停在 T2 实现轮窗口，本轮未触碰）
- （允许范围）新增复跑证据 15 份：examples/Robot Control/logs/run3_t2_q01_help_self / q02_help_sim / q03_help_ext / q04_help_python / q05_fail_nonexistent / q06_fail_invalid / q07_fail_bad_name / q08_priority_over_list / q08b_priority_list_first / q09_priority_over_run / q09b_run_help_only / q10_c4_list / q11_c4_run_smoke / q12_c4_cmd_duration / q13_c4_fail_nonexistent
- （允许范围）写入本质量轮检查点
- 未 git checkout/stash/reset/暂存，未删除文件，未触碰用户并行脏改；终止过一次本轮自己误启的 rocore（q12 首跑因执行者脚本引号转义 bug 传参被破坏，argv 只剩 --duration，非产品缺陷，已修正重跑并覆盖该证据文件）

## 关键决策
（无）

## 验证方式与结果
五门全通过：门1 q01 rocore --help exit 0、11 flag+--run 多包/--cmd 新语法+6 示例+优先级行（main.cpp:269-309 print_rocore_usage），无「窗口已创建」、前后进程清单空，早退块 main.cpp:654-660 位于 --list(:666) 与启动(:674)之前；门2 q02/q03/q04 三包转发全 exit 0——sim/ext 走 exe 直启、python 走 .venv python-3.12 -u announce.py --help（main.cpp:356-375 两分支），输出分别为各自用法表/argparse usage；门3 q05 包不存在/q06 包无效(.venv 无 request.json)/q07 包名非法(a/b) 均明确报错+exit 1+无残留（报错分支 main.cpp:324-349）；门4 q08/q08b --help↔--list 双向、q09/q09b --run <包> --help 与 --run --help 四用例全 exit 0 打印用法表、无包列表、无 [run] 启动行（零子进程），优先级 --help > --list > --run 定义于 main.cpp:298 与 README:247；门5=本检查点。C4 回归（同构建复跑）：q10 --list 恰 3 包 exit 0；q11 单包 --run sim_robot_node --smoke 100 → 启动顺序 ext→sim、ready 判定、回收 2 子进程、exit 0；q12 --run sim --cmd \"--duration 3\" --smoke 300 → [run] 命令行回显 --duration 3、rocore 正常退出 frames=300、回收 2、exit 0；q13 --run no_such_pkg_q13 → 「定位/校验/展开失败，中止: 包目录不存在」exit 1、不进 GUI、无残留；代码面 T1 的 --run 子句解析(main.cpp:605-638)/root_args+set_root_args(:544,:566,:699)/argv_bytes_to_utf8 归一(:220,:240,:566,:622,:633)/models[0] 首根(:841-864) 均在且未被改坏。C1：package_manager.h mtime 仍 2026-12-01 22:54（早于本轮）、load_package(:121-198) 读取键恰为 type/entry/python/requirements/name/models/packages 七字段无 help/args/env/official、git diff 与基线一致（基线已含 T1 改动行）；README D2 字段表(:106-114) 恰 7 行无增删。C2：基线 294 条→现 313→348 条（含本轮 15 份 q 证据），新条目逐条归因——T2 白名单 16 条（sim/ext 两 M + run3_t2_01..14）+ 本轮证据 15 条（run3_t2_q*，全在 logs/）= 31 条落白名单；白名单外 4 条全为用户并行（examples/灵枢/README.md mtime 21:32、tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp mtime 22:00、examples/灵枢/src/model_scope/ mtime 22:07-22:17、tests/灵枢/），GONE 30 条为用户会话 22:00:37/22:03:56 两次 CV 提交（84113e31/502434af，HEAD 9f5c4ae2→502434af）所收编，非本轮动作（本轮零暂存零提交）；实现者「白名单外 3 条」的更正与我方独立比对一致。C3：T2 新增注释（main.cpp:262-517/548-653、sim:33/138/159-160、ext:22/74/89-101）grep 无 ** / 反引号 / 三反引号 / emoji（命中项全在历史行），命名蛇形+常量 kHelpTimeoutMs（k+大驼峰），§7 逐项抽查通过。R4：README.md:251「仅 --help 转发路径临时捕获子进程输出；--run 其余运行路径仍不接管管道」（另见 :74 CLI 总表同义句），代码注释 main.cpp:316-319 同步写明。README 同步：CLI 总表 --help 行 :74、--list 优先级行 :70、§2.1.3 全节 :236-255、§2.1 证据索引 :203 已登记 run3_t2_01..14、§8 证据索引 :460-465 六行覆盖全部 14 份实现轮证据，两处口径一致无遗漏。

## 未完成项
- python 解释器 PATH 回退分支未实跑取证（本机 .venv 在位恒走 venv 路径，实现轮已记）
- 非 Windows --help 转发占位分支未实跑
- stereo_camera_node/realsense_camera_node 的 --help 与 5 包全量复核归 T3/T4（C7 分段，本轮仅覆盖既有 3 包）
- 聚焦 ctest、Debug+Release 双口径归 T4
- 实现轮自述「§8 新增 7 行 run3_t2_*」与实际 6 行（README:460-465）不符——覆盖 14 份证据无遗漏、C5 达成，属自述计数笔误非缺陷

## 遗留风险
- 10s 转发超时阈值对启动极慢 entry 可能误杀（实现轮已记，kHelpTimeoutMs 可调）
- 用户并行脏改持续增加（HEAD 已前移至 502434af，灵枢 model_scope 新目录 22:07+ 在写），T4 白名单比对须沿用本基线+路径归因，勿把用户侧算成越界
- q12 首跑因执行者脚本转义 bug 误判为挂起并终止过一个 rocore——重跑已通过；复跑采集端参数拼接需用单引号避免 \" 破坏 PS 字符串

## 下一步建议
结论交父会话：T2 质量门 5 条全部通过，C1/C2/C3/C4/R4/README 同步全部通过（附上述遗留项与 1 条自述计数偏差）；可进入 T3（stereo_camera_node + realsense_camera_node 双包，自带 --help）。
