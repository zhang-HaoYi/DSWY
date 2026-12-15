# T1-run-multi-cmd-实现轮

生成时间：2026-12-01T15:07:50.988Z
> 会话：s-41a5e0cb8b

## 本轮目标
T1 实现轮：--run 多包链式启动（跨根共享去重）+ --cmd 按包名绑定追加 entry argv + README 同步 + 验收证据全部实跑落盘 logs/run3_t1_*

## 变更文件
- examples/Robot Control/main.cpp：解析循环改 --run 子句消费（第 1 token=根包；--cmd 取下一 token 整体为值并按空白拆词绑定最近根包；非 -- 开头 token 追加为新根；其他 -- 开头 token 结束子句交回主循环）；新增 root_args（map<包名,词序列>）与 run_pkgs/run_last_root/run_has_root；--cmd 前无根包或缺值、--run 缺包名 → run_arg_bad 退出 1（--list 仍优先）；模型跟随注释改为多根取首个 CLI 根包
- examples/Robot Control/main.cpp：新增 argv_bytes_to_utf8（argv ANSI→UTF-8 归一）用于包名与 --cmd 值 —— 修复非 ASCII 包名（--run 不存在的包）在 std::filesystem 窄串转换处触发 C 运行库 abort 弹框挂住的问题（修复前 exit 3 + 弹框，修复后 exit 1 干净退出）
- examples/Robot Control/src/package_manager.h：expand_launch_order 改为调用方持有并跨根共享 done 集（追加式，in_stack 仍私有检环）；package_launcher::start 扩为多根（按 CLI 顺序逐根展开、roots_seen 重复根记 [run] WARN 后跳过、启动顺序只打一次、失败中止/reap/Job 回收/日志格式不变）；root_package 改取首个 CLI 根包（模型跟随首根，R7）
- examples/Robot Control/src/package_manager.h：launch_one 增 extra_args 形参（根包 --cmd 词序列，按包名查表 extra_args_for，依赖包恒空），exe/python 同构逐词追加（含空白/引号整体加引号 quote_cmd_word），并新增 [run] 命令行 [<包名>]: <完整 argv> 留证行（既有日志行格式不变）；新增 set_root_args 与非 Windows 占位同签名；新增 package_dir_of（包名按 CP_UTF8 显式转宽再拼路径）
- examples/Robot Control/README.md：CLI 参数总表 --run 行改多包语法并新增 --cmd 行；§2.1 引言补多根；新增「多根 --run 与 --cmd 传参」规则表 + 交错示例 + 编码口径；request.json models 行改为多根取首根；证据索引补 run3_t1_*
- examples/Robot Control/logs/：run3_t1_01..10 十份证据（每份含命令 + 退出码 + 输出/采样）

## 关键决策
（无）

## 验证方式与结果
构建 cmake --build build --config Debug --target robot_control 通过。验收证据（均在最终构建上）：① run3_t1_02 --run ext_node_demo sim_robot_node → 启动顺序 ext_node_demo -> sim_robot_node，ext 只出现一次，exit 0；② run3_t1_03 --run sim_robot_node --cmd "--duration 3" --smoke 300 → [run] 命令行 [sim_robot_node] 带 --duration 3，t=+4/+6s sim 存活、+8s sim 消失而 ext 与 rocore 仍存活，exit 0；对照 run3_t1_05（不带 --cmd）sim 全程存活至 rocore 退出；③ run3_t1_04 交错 --run sim --cmd "--duration 4" ext --cmd "--duration 12" → 两条 [run] 命令行各自带各自参数（ext 拿 12、sim 拿 4，ext 先作为依赖展开仍按包名归位），采样 +3s 双活 / +8s sim 消失 ext 活 / +14s ext 消失 rocore 活，exit 0；④ run3_t1_03/04 依赖包 ext 命令行无附加参数；run3_t1_06 重复根包 → [run] WARN 重复根包首见生效 + 启动顺序只一次 + exit 0；⑤ run3_t1_07 --run 不存在的包 → exit 1、运行前后进程清单无残留；run3_t1_08 --cmd 无前置根包 → exit 1；run3_t1_09 --run --cmd 值（--cmd 前无根包）→ exit 1；⑥ run3_t1_01 --list 恰 3 包名 exit 0；run3_t1_10 单包 --run sim_robot_node exit 0、退出后无残留进程；⑦ 关 rocore 后子进程全消失（各证据运行后进程清单 + [run] rocore 退出回收 N 个子进程）。

## 未完成项
- ctest 聚焦回归未跑（T1 无库改动、白名单外零改动，方案把聚焦 ctest 归 T4 全量质量轮）
- Debug+Release 双口径构建未做（属 T4）
- --help 相关能力属 T2，本任务不做
- run3_t1_04/05 为采样型证据，时序随机器负载漂移（已用多点采样覆盖）；如质量轮要求可复跑

## 遗留风险
- argv 编码归一按「ANSI(GBK)→UTF-8」实现，依赖仓库 /utf-8 编译口径与中文 Windows；若换 ANSI 环境需复验非 ASCII 包名路径
- 非 ASCII 包名 abort 是修复前就存在的隐患（基线同样会中招），已按白名单在示例侧修复并写入 README 编码口径
- run3_t1_03/04/05 的进程采样依赖 ~1s 轮询粒度，临界时刻可能漏一档（已用相邻两点覆盖）

## 下一步建议
交给质量轮只读复核 T1 七条验收；后续 T2（--help 转发）→ T3（双目相机包）→ T4 全量质量轮
