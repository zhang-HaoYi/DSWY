# T3-camera-packages-质量轮

生成时间：2026-12-05T15:25:05.923Z
> 会话：s-96bbeca8a1

## 本轮目标
只读质量轮：逐条核方案 §6 T3 的 16 条质量门（stereo/realsense 两深度相机包，真机取证），并独立复核点云轴向修复、C4 回归、README 同步、C1/C2、C5 索引，输出通过/未通过/未验证判定与问题清单。

## 变更文件
- examples/Robot Control/logs/run3_t3_q01_list.log（门① --list 恰5包 exit0）
- examples/Robot Control/logs/run3_t3_q02_stereo_run.log（门②③④ stereo 真机75s：3节点、depth/cloud RX 4→240 持续增长 tx_match 全等、[unit]断言、[calib]快照、[check]反解与cloud样本全OK零MISMATCH、image TX+frag全收但重组0=库侧超时）
- examples/Robot Control/logs/run3_t3_q06_stereo_cmd65.log（门⑥ --baseline 65 --rate 5：baseline=0.0650m 覆盖回显+5Hz行为差异+MISMATCH 0）
- examples/Robot Control/logs/run3_t3_q07_help_stereo.log（门⑦ exit0 完整参数表16行）
- examples/Robot Control/logs/run3_t3_q08_realsense_run.log（门⑧⑨⑩ D435i真机：3节点、depth/cloud/image RX 增长、unit/内参/color直通、cloud样本OK、无红外、exit0）
- examples/Robot Control/logs/run3_t3_q11_realsense_cmd_rate5.log（门⑪ --rate 5 回显+5Hz行为差异+WM_CLOSE回收 exit0）
- examples/Robot Control/logs/run3_t3_q12_init_failfast.log（门⑫ --device 9 → exit1 整链中止无残留）
- examples/Robot Control/logs/run3_t3_q13_help_realsense.log（门⑬ exit0 完整参数表）
- examples/Robot Control/logs/run3_t3_q14_realsense_dll.log（门⑭：Debug exe 实际依赖 realsense2d.dll+lz4d.dll 加载+rs2_create_context 解析 PASS+真机跑通；release 副本缺 lz4.dll 单独加载 err=126 诊断闭环，记偏差观察项）
- 本轮检查点（本文件）
- 仓外工具 %TEMP%\t3cap\{cap_main.cs,capdump.exe,run_gate.ps1,dllcheck.cs,peimports.cs}（子控制台捕获与DLL诊断，未动仓库）

## 关键决策
- 门⑭ 判定口径：以 Debug exe 实际导入链（realsense2d.dll+lz4d.dll）在位可加载+真机跑通（q08/q11 exit0）为 PASS，release 副本缺 lz4.dll 作偏差观察项而非门失败
- 门②⑤ 的 image 子流缺口归因库侧 500ms 重组超时（README 已记录观察项、C2 禁改库），不做仓内绕过
- 取证脚本/诊断工具一律放 %TEMP%\t3cap，OutLog 用绝对路径并写后校验（后台任务曾因相对路径产物失踪）
- 子控制台捕获用独立 capdump.exe（ReadConsoleOutputCharacterW 结构体传 COORD），进程内 P/Invoke 曾 0xC0000005 崩溃
- 构建前查活跃 cmake/ninja/make，用 build 工具执行（pwsh 直跑被 BUILD-EXEC-GUARD 拦，按 AGENTS.md 提权通道）

## 验证方式与结果
16 门判定：14✅（①③④⑥⑦⑧⑨⑩⑪⑫⑬⑭⑮⑯）+ 2⚪（②部分：image 子流 RX 恒0=库侧500ms重组超时、depth/cloud 两路已实证；⑤RX侧像素抽样未跑，看门狗截断）。四份真机 run 日志均含 [procs:after] none + [windows:after] residual procs=none（门⑮两包回收闭环）。C1：4 个 request.json 字段词汇 ⊆ D2 七字段（name/type/entry/packages/models），零新增；config/robot_control.json 含 image_stereo/image_realsense 两话题（D16）。本轮我方仅写白名单内 examples/Robot Control/logs/run3_t3_q* 与检查点，零源码/CMake/README/config 改动。点云轴向源码级一致：两节点发布前 xyz=(z,-x,-y)（stereo :566-568 / realsense :535-537）↔ data_bridge.h:279-286 透传、view_data.h:306-312 bx=p.z;by=-p.x;bz=-p.y、sim 机体系，真机 [check] 全 OK 零 MISMATCH 支撑。

## 未完成项
- 门⑤ RX 侧像素级抽样（image 外部组播监听器重组+fnv1a hash 对比）未跑——看门狗 23:21 截断
- 门② image 子流 RX 增长未实证（同上；depth/cloud 已有硬证据）
- C4 回归四复跑（--list优先/多包失败/单包关窗回收/venv四段 uv=E:\Environment\cmd\UV\uv.exe）未独立复验（参考 run3_t3_12/13/14）
- 点云轴向 run3_t3_06/07 日志原文回读 + run3_t3_08_gate8_gui.png 查看未完成（源码级三约定一致性已独立核对）
- README §1-§8 逐项比对、C5 §8 索引逐条核对、C1/C2 逐路径三重归因仅部分完成
- 观察项待 T4 裁定：release realsense2.dll 包内缺 lz4.dll 单独不可加载（Debug exe 不导入，冗余副本）；stereo 包内 realsense2{,d}.dll 12-03 遗留且无 lz4d；logs/run3_t3_07_cloud_axis_after_g9_g10.log.err 0字节；image 组播重组超时（库侧 C2 禁改）

## 遗留风险
- 看门狗截断留下 2 条 ⚪ 未验证门，均非实现缺陷证据；若父会话要求闭环需补一个只读补证小轮（image 外部监听器+C4 复跑+README/C5/归因收尾）
- image 外部取证若实施仍受组播超时影响，需 patient 重组器（绕过库 500ms 限制，仓外实现）
- HEAD=77c086c5、porcelain 375 条用户并行脏改，后续归因需三重法逐路径，勿回滚 include/CV 等用户侧

## 下一步建议
建议父会话裁定：不派修复轮（本轮未发现实现缺陷）；若接受 14✅+2⚪（缺口均为看门狗截断的证据项）则进 T4 最终质量轮，由 T4 裁定 image 取证口径与 4 项观察项；若要求门②-image/门⑤硬闭环，派只读补证小轮完成外部监听器取证、C4 四复跑、README/C5/归因收尾。
