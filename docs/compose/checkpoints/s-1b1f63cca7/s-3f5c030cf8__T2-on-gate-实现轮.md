# T2-on-gate-实现轮

生成时间：2026-11-22T02:06:09.081Z
> 会话：s-3f5c030cf8

## 本轮目标
把 MYLIB_V3_PROFILE 临时置 1（仅改 profile_switch.h:18 的一个字符）并定向重建 v3 executor + test_v3_profile_layer（Release），让此前从未真正执行的 ON 侧硬门（layer-present/absent diff=0、schema/CSV/JSON/并发度）实跑一次并留下证据；随后回滚宏为 0 并重建，确认 build/ 不留 ON 产物、OFF 指纹复现、git status 与基线一致。

## 变更文件
- include/AI/neural_network/v3/run/profile_switch.h:18：`#  define MYLIB_V3_PROFILE 0` → `1`（ON 验证），验证后改回 `0`。仅此一个字符往返，文件最终内容与第 1 步记录的基线逐字相同。
- 无其它源码/CMake/cmake/tests/include-runtime/src-runtime 改动；未修改任何测试断言或库逻辑。
- 产物侧：build/src/AI/neural_network/Release/mylib_ai_neural_network_v3_executor.lib 与 build/tests/Release/neural_network/test_v3_profile_layer.exe 被重建两次（ON 一次、OFF 回滚一次）。
- 仓库外日志：%TEMP%/v3_on_gate_20261122_100451.log（ON 完整 stdout）、%TEMP%/v3_off_restore_100547.log（回滚后 OFF）、%TEMP%/v3_exit_smoke_100456/（三份产物）。

## 关键决策
- 按用户裁定用头文件宏开关而非 CMake option / -D，规避 C7 禁区：全程未加 -D、未改 CMake 缓存、未动 CMakeLists 与 cmake/。
- 构建严格定向 target + --config Release（VS 18 2026 多配置），先 executor 再 test，不用 ALL_BUILD、不用 --clean-first。
- 构建/运行全程未传 sandbox_permissions；未出现权限、沙箱或完整性级别拒绝，故无需也无法提权，未做任何绕过。
- ON 断言若失败即如实报错不回改代码；实际首跑即全绿，无需此分支。
- 先取 OFF 指纹做基线，再取 ON 指纹，最后回滚后第三次跑 OFF，形成 OFF→ON→OFF 三点闭环，使「ON 与 OFF 位级同一」与「回滚无回归」同时被证明。
- exit-smoke 使用 %TEMP% 下新建空目录，避免污染仓库，并顺带验证退出期静态析构直接 I/O 无竞态。

## 验证方式与结果
OFF 指纹（第 2 步）：`[v3-profile][gate] diff=0 outputs=1 fnv1a64=116892407060c9e3`，exit=0，PASS，并出现关闭态行 `MYLIB_V3_PROFILE=0：关闭态只做位级门`。
ON 指纹（第 4 步，日志 %TEMP%/v3_on_gate_20261122_100451.log）：`[v3-profile][gate] diff=0 outputs=1 fnv1a64=116892407060c9e3`（与 OFF 逐字符相等），exit=0，`[  PASSED  ] 1`，1 test ran。
ON 侧实证行齐备：`[v3-profile] rows=2 frames=1 csv=ok frames_csv=ok json=ok -> ...mylib_v3_profile_on/v3_profile.json`；`[v3-profile] rows=2 plan_nodes=2`；逐算子 `[v3-profile][row] node=0 op=conv2d path=pool peak=8 tasks=8 wall_ms=3.8825 p50=3.7428 p90=3.876`、`[v3-profile][row] node=1 op=t2_profile_scale_op path=inline peak=1 tasks=1 wall_ms=0.3598 p50=0.3598 p90=0.3598`；`[v3-profile] csv-json cross-check rows=2 fields=13 mismatches=0`；`[v3-profile][frame] frame_ms=4.4902 nodes=2 tasks=9`。
关闭态行 `MYLIB_V3_PROFILE=0：关闭态只做位级门` 在 ON 输出中**未出现**（宏确实生效）。
exit-smoke：`test_v3_profile_layer.exe --exit-smoke C:\Users\QQ302\AppData\Local\Temp\v3_exit_smoke_100456` exit=0，目录产出 v3_profile.json(1053B) / v3_profile.csv(281B) / v3_profile_frames.csv(85B)，无 0xC0000409/0xC00005。
回滚后 OFF（第 6 步，%TEMP%/v3_off_restore_100547.log）：fnv1a64=116892407060c9e3 复现、diff=0、ON 分支行消失、关闭态行回归、exit=0、PASS。
静态核对：profile_switch.h:18 已回 `#  define MYLIB_V3_PROFILE 0`，全文与基线逐字相同；`git status --porcelain` 91 行，与基线行数一致，无新增/消失条目。

## 未完成项
- 无（用户列出的 7 个步骤全部完成）
- 可选后续：若父会话要留可复跑的 ON 证据，可在改 1 构建后复制 exe 到仓库外（本轮按「不许留 ON 产物」要求未做）。

## 遗留风险
- ON 构型跑出的数值只是该合成用例的样本（rows=2、plan_nodes=2、单帧），不代表真实模型工作负载；不能据此下性能结论，只能作位级/契约硬门证据。
- ON 构建产物已被 OFF 重建覆盖，build/ 中已无 ON exe 可复跑；若需再次取证必须重走「改 1 → 重建 → 改 0 → 重建」流程（或另行保留 exe 副本）。
- ON 日志中 wall_ms/p50/p90 为单次采样，无重复测量，抖动未评估。
- 本次未验证并发度断言在异常路径下的行为，仅见证正常 PASS。

## 下一步建议
父会话把两个指纹登记进数值/位级台账：OFF=116892407060c9e3、ON=116892407060c9e3（两者相同，diff=0，plan_nodes=2，rows=2，frames=1，csv-json mismatches=0，exit-smoke exit=0）。T2 ON 侧硬门结论为 PASS；如需性能数值台账，应改用真实模型而非本合成用例另行测量。
