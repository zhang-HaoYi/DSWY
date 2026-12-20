# T1-baseline-profile-质量轮

生成时间：2026-12-19T08:57:58.079Z
> 会话：s-bb818523db

## 本轮目标
T1 质量轮：只读独立核验 OFF 干净基线、ON/C3 取证、热点复算、每批固定开销、4 条质量门与取证纪律，并判定总体 PASS/FAIL。

## 变更文件
- 未改任何生产源码、测试、文档或 T1 原始证据。
- 新增独立 QA 复跑证据（build/ 为忽略目录）：build/profile_on/evidence_qa/{off_batch8_qa.log,off_batch10_qa.log,on_probe_qa.log,on_probe_qa2.log,zhizhi_n8_qa/,zhizhi_n8_qa2/}；命令与起止时间记录在各 log 首部。

## 关键决策
- T1 总体 FAIL：Gate1 PASS、Gate2 FAIL、Gate3 FAIL、Gate4 PASS。
- Gate2 FAIL 判据：质量门要求 Top 10 节点 wall_ms fwd/bwd 分列；backward 节点计时不含 GPU 反向（V3TPROF_NODE_DECL train_session.cpp:2064 位于 GPU 块 1958-2062 之后），报告仅给出 ≤0.03ms CPU 尾行，不能算满足。
- Gate3 FAIL 判据：清单要素齐全，但量级证据取自非稳态 ON 运行，残差 18.05%/per-node ~4ms/sync 0.5-1.2s 均不能复现。
- 最小修复（待裁定）：backward_batched 的 V3TPROF_NODE_DECL/GRAD_BYTES_DECL 前移到 GPU 反向块之前、GRAD_BYTES_ADD/NODE_END 移到 close(2051) 之后，并处理块内早退路径；或把 backward 归因列为 T2 首位并改写 T1 Gate2。该改动触及 src/，与“T1 不改生产源码”冲突，需父会话在方案偏差台账/用户处裁定。
- 正确数：det 输出 D2H=17,472,000B/批；dPred=4,368,000 floats/批。
- 稳定复跑建议：首进程丢弃/至少两轮并取中位；QA 两次暖态复跑 backward stage 2401 vs 2830ms（约 18% 波动），提示须多轮取中位。

## 验证方式与结果
总体判定：FAIL（Gate1 PASS / Gate2 FAIL / Gate3 FAIL / Gate4 PASS）。
1) OFF 基线：off_batch8.log/off_batch10.log 显示 zhizhiworkroom（10 图=8train/2val）、take=8、samples=8/batches=1、epochs 0-4、backend=DirectX12、无 val/预览行。自重算 median_ms_per_img：batch8 epoch1-4=181.817/186.368/185.099/183.299→184.199；batch10=198.922/181.686/192.021/189.253→190.637，二者成立。exit=0 见 run_windows.txt（stdout 无 exit 行）。计数核对：dispatch_total=4655、fwd_gpu=37、bwd_gpu=32+5、fwd_batch_cpu=bwd_batch_cpu=0、cmd_batches=370、param_readbacks=90、param_resync=5/60,324,540B、up=515,878,356、down=147,892,540、lazy=5、gpu_grad_add=6、param_flush=37、batch_rejected=0，与检查点一致。同窗 16:42:59–16:43:28、电源 Turbo；当前 powercfg 仍为 Turbo GUID 6fecc5ae-f350-48a5-b669-b472cb895ccf 且 AC 供电，设备/CPU 与说明一致；驱动版本未知与说明一致。注意 bench stdout 不回显 --batch/--epochs/--take，命令只能在 T1_readout.md L13-14 看到；我以同命令于 16:54:51/16:55:04 复跑（证据 evidence_qa）：median 174.358（batch8）/183.085（batch10），计数完全一致，支持命令语义与可复现性。
2) ON/C3：build/profile_on/CMakeCache.txt 为 MYLIB_DEBUG_LAYER:BOOL=ON；现有 build/CMakeCache.txt 为 OFF 且 mtime 10:05:27（T1 窗口前，未改）；on_probe.log 首行 compile-time MYLIB_V3_PROFILE=1 MYLIB_DEBUG_PROFILE=1 RHI_DEBUG_ENABLE=1。唯一入口为 cmake/Variables.cmake:52-54 的 option+add_compile_definitions(MYLIB_V3_PROFILE=1)；train_profile_probe target 仅带 SOURCE_DIR（probe/CMakeLists.txt:244-271），生成 vcxproj 中 MYLIB_V3_PROFILE=1 来自全局；无目标级私带。profile 三件套+GPU csv 齐全；JSON schema=v3-train-profile/1、node_fields/stage_fields、nodes=148、stages=5；JSON epoch1 forward 节点和=1407.0902 与 CSV 一致。注：tests/ai/neural_network/v3/probe/CMakeLists.txt 的 M 状态为既有并行改动（mtime 2026-12-17，注释所称 T2 属更早任务），非 T1。
3) 热点复算（T1 数据内部自洽）：stages 五行 data 89.2655 / forward 5684.5944 / loss 208.7822 / backward 5371.9326 / step 17.1355，合计 11371.7102；fit wall=13.87661s（epoch_s 9.0891+4.78751），残差 2504.8998ms=18.05%，成立。未打点项经 trainer.cpp 核对成立：scheduler_->step(828，进批循环前)、data 记录后 preview_gate_/show_batch_preview(952-963)、forward 与 loss 间批统计(973-982)、inject_dpred(1021)、NaN 扫描(1040-1055)、zero_grad(1064)、sync_params_to_gpu(1069)、批次簿记/日志。epoch1 forward 节点和 1407.0902；Top10 为 n36 282.3642、n10 164.4803、n06 128.8057、n00 128.0512、n14 122.7759、n25 77.0390、n22 70.2946、n18 64.8351、n30 54.6880、n35 50.1380（合计 1143.472，81.27%），与报告一致；按 op（用 v3_train_gpu.csv 的 name→op_key）为 c2f 733.0566 / detect_head 282.3642 / conv2d 187.3005 / batch_norm 103.2746 / silu 36.9363 / sppf 36.2481 / concat 18.8249 / upsample 9.0850，与报告一致。backward 节点行 epoch0 0.0465+epoch1 0.0302=0.0767ms，148 行 grad_bytes 全 0；根因已核：backward_batched 的 V3TPROF_NODE_DECL 在 train_session.cpp:2064、位于 GPU 反向块 1958-2062（含 close 2051）之后，GPU 路径 gin 为空使 V3TPROF_GRAD_BYTES_ADD(2242) 恒 0。实现者对 backward“不可用”的结论诚实、非漏读。
4) 关键复现性问题：用同一 probe exe（mtime 16:45:50 未变）在 16:55 暖态复跑两次：wall_s=4.35919/4.64292，epoch_s=2.81287/1.54632 与 3.04951/1.5934；stages 合计 4107.0208/4397.5589，残差 252.17ms(5.79%)/245.36ms(5.28%)；epoch1 forward 节点和 401.4585/405.1820（T1 为 1407.0902）；QA1 按 op：c2f 163.7420(40.8%)/conv2d 111.8944(27.9%)/detect_head 92.5093(23.1%)/BN 19.3100(4.8%)；小节点 0.29–1.53ms（T1 3.66–9.04ms）。即 T1 ON 的 epoch1 4.79s/残差 18.05%/forward 40.97% 为异常值，稳定暖态约 1.55s、残差 5.3–5.8%、forward 27–33%、backward 55–61%，节点排序改变（暖态 n00 conv2d 最高）。报告把 4.79s 归于“插桩开销”不成立（暖态 ON 仅比 OFF 1.45s 高约 10%）；T1 ON 运行非稳态（首进程 shader/PSO 冷启和/或后台负载），必须重取并重算。
5) 每批固定开销：OFF 折算 cmd 370/5=74、readbacks 90/5=18、resync 5 次 60,324,540/5=12,064,908B、lazy 5/5=1、down 147,892,540/5=29,578,508、up 515,878,356/5=103,175,671.2B(103.18MB)、dispatch 4655/5=931；ON cmd 148/2=74、readbacks 36/2=18、resync 2/24,129,816=1/12,064,908B、down 59,157,016/2=29,578,508、up 294,557,232（含冷启）；gpu_grad_add=6、param_flush=37、ul=1/dl=0 是每次 backward 重置后的末批快照。74 submits=37 fwd+37 bwd 已由 close_gpu_command_batch 计数点(2546)与调用点核实。更正：29,578,508B/批不是 det 输出 D2H；按 loss_bridge.cpp:149-165 布局（nc=1、reg_max=16、strides{8,16,32}、img640→8400 锚点）expected_pred_size=8400×65=546,000 floats/样本→4,368,000 floats=17,472,000B/批；余 12,106,508B≈grad 读回 12,064,908+BN 统计 41,600（后者未单独打点，按字节差推断）。报告“dPred 每批 5,644,800 floats(22,579,200B)”亦错误，应为 4,368,000 floats(17,472,000B)。
6) 质量门：Gate1 PASS（OFF 8 图与 ON profile 均完成，日志+三件套+GPU csv 存在且检查点列全路径）。Gate2 FAIL：stages 五行、残差(含未打点项)、每批命令批/读回/重传计数都在，但“Top 10 节点（wall_ms，fwd/bwd 分列）”的 backward 侧不可用（只有 ≤0.03ms 的 CPU 尾行，报告 §2.3 自承），且 forward 比例建立在非稳态 ON 上。Gate3 FAIL：清单 8 项四要素（文件/函数、证据、预期收益、风险/回退）齐全，但量级证据失真——残差 18.05% 实为 5.3–5.8%、per-node ~4ms 下限实为 0.3–1.5ms、sync_params 预期 0.5–1.2s/epoch ON 明显高估、download/dPred 两处数值错误。Gate4 PASS：无 tracked 生产源码改动（include/src/examples/tests/docs 在 T1 窗口无改动；源文件 mtime 均早于窗口；bench exe 14:20、build/CMakeCache 10:05 未重建；最后 commit 15:13:45），探针 stdout 含 MYLIB_V3_PROFILE=1；build/ 已 gitignore。
7) 其他取证纪律：只用 zhizhiworkroom；未发现读图痕迹（工具日志不可见，仅能核对产物）；未碰并行会话文件；未 commit；docs/compose/plans 在 T1 窗口无改动（方案 mtime 16:35，属父会话）。T1 曾在仓库根产生 t1_evidence_tmp/、t1_git_status_end/final.txt（git status 可见）后清理；证据缺 git_status_start 开工快照。

## 未完成项
- T1 需在稳态窗口重取 ON profile 并重算 stages/Top10/按 op/残差/每批计数。
- backward 节点覆盖修复与“T1 不改生产源码”的冲突待父会话/用户裁定。
- 报告两处数值更正未落地（det D2H、dPred）。
- 缺 git_status_start；bench stdout 不回显命令参数；T1 曾写到仓库根 scratch。

## 遗留风险
- T2 若沿用 T1 ON 读数会错配优先级：暖态下 backward 55–61%、forward 27–33%、残差 5.3–5.8%（T1 报告为 39%/41%/18%）。
- V3PROF 宏前移属调试层插桩位置改动，OFF 展开为空但仍是生产源文件 diff；需例外/台账，且 GPU 块内早退路径须仍能 end_node（否则丢节点行）。
- ON 开态绝对耗时受进程冷启动/后台负载影响大，必须稳态取证；并行会话仍可能改动共享文件，T2 开工须重核基线。
- sppf/silu/concat/upsample 等小节点在暖态仅 0.3–1.5ms，基于 4ms 下限的 per-node 固定开销假设不成立，T2 若按此预期收益会落空。

## 下一步建议
父会话裁定后：①让 T1 以 warm-up 稳定窗口（首进程丢弃/至少两轮取中位）重跑探针，更新 T1_readout 与检查点全部派生数（可参考 build/profile_on/evidence_qa/ 的暖态数据）；②若批准宏前移，则补 backward 节点归因并复跑，否则修订 Gate2/把 backward 归因列为 T2 首项；③更正 det D2H=17,472,000B/批 与 dPred=4,368,000 floats/批；④补命令回显与开工 git 快照。完成前不建议派 T2；T2 首项应为 backward 归因（暖态 backward 占 55–61%），其次 forward c2f/conv2d/detect_head；BN 语义、loss/梯度口径不得改。
