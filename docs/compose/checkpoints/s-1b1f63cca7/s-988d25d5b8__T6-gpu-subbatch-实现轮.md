# T6-gpu-subbatch-实现轮

生成时间：2026-11-22T11:41:33.491Z
> 会话：s-988d25d5b8

## 本轮目标
在既有 M2 批实验面上实现子批粒度（GpuExecOptions::batch_chunk / env MYLIB_V3_GPU_BATCH_CHUNK，缺省关），扩展位级对拍用例，并完成 K∈{无批,2,4,8,16} 的同窗交错正式取数、flush 语义、显存与设计结论。

## 变更文件
- include/AI/neural_network/v3/run/gpu_executor.h — 新增 GpuExecOptions::batch_chunk（0/1 整帧批、K>=2 子批）、GpuBatchFrameStats 口径注释更新（calls/submits=段数，flushes 不计子批判点）、GpuExecSession::effective_batch_chunk()
- src/AI/neural_network/v3/run/gpu_executor.cpp — 构造期解析 MYLIB_V3_GPU_BATCH_CHUNK（严格十进制、批关时归 0）；frame_batch::restart()（begin 被拒=>V3R1016）；帧循环整节点末尾按 K 切批（末节点不切、submit 失败 V3R1016，RAII 兜底保留）；新增 effective_batch_chunk() 门面
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp — 新增 [BATCH-D2]：K=0 vs K=2/4/8 memcmp、calls==submits==ceil(37/K)、flushes、downloads==outputs 门；env 隔离同时清 BATCH_CHUNK
- tests/ai/neural_network/bench_inference_v1v2.cpp — [BENCH-V3-GPU-BATCH] 行尾追加 batch_chunk=%d（既有字段不动）
- old/t6_subbatch/ — REPORT.md、run_arm.ps1/run_all.ps1/run_all_b.ps1、k_table_raw.csv、26 跑 runs/<tag>/(console.log+cpu.csv)、logs/

## 关键决策
- 子批无性能收益：K<=4 与无批持平（0.95-1.04×，窗口噪声内），K>=8 明确回归 1.5-2.7×；探索性 K=4=157-168ms(0.85-0.93×) 不可复现，不作验收数据
- 唯一可复现收益是显存峰值随 K 单调下降（整帧 951 -> K4 550 -> K2 525 MB），但 office@640 显存非瓶颈，未变现成帧时
- 推荐：缺省保持 batch_kernels=false / batch_chunk=0；若必须开批选 K=4（唯一不回归点）
- flush 语义：子批判点走 end_batch_submit，不计 flush；K 档与整帧批 flushes 同为 0，区分看 calls/submits（19/10/5/3 每帧）

## 验证方式与结果
[BATCH-D2] PASS：K=2/4/8 与无批 outputs memcmp=0（bytes=4838400）、calls=submits=19/10/5=ceil(37/K)、flushes=0、gpu_nodes=37 相同、downloads==outputs==1。BATCH-D1（整帧批）仍 PASS。LAZY-D1..D4 PASS。test_v3_acceptance cpu 与 --device dx12 均 ALL PASSED failures=0，plan_hash=041c8bda42cf7007 与台账一致，dx12 max_abs=4.959e-05、回退 0。plan_hash：test office=bb0067336ec62d80、bench [BENCH-V3-PLAN-EQ] equal=1/5952f002b21f1ab6，26 跑全同。K 表（V3-manual p50，清洁窗口）：无批 184.8/188.1/190.6/194.5 ms，K2 179.0/181.6/183.5/210.3，K4 179.9/180.5/189.2/196.8（中位 0.98×），K8 286.6/403.6/472.7/584.1（1.5-2.1×），K16 353.5/391.3/419.2/522.1。显存峰值重复 ±2MB：无批 478-483、K2 521-527、K4 546-551、K8 581-588、K16 638-639 MB（M2 整帧批 951/1228）。flushes 26 跑全 0，calls/submits 区分档位。

## 未完成项
- pool stats 验证 64MB 驱逐假设（需动池/算子层，超出 T6 改动面）
- K=16 在真正清洁窗口的复测（本轮无干净样本）
- FALLBACK-B 既有断言与当前树的同步（归算子/测试所有者）

## 遗留风险
- 窗口污染：外部会话同时段构建，同一二进制无批 p50 跨窗口 184.8-372.9 ms（2 倍漂移）、typeperf CPU 峰 93-99.6%；已用三窗口 + typeperf + V1 基线双证，所有结论只用同窗数据，原始日志全留
- K=16 四跑基线 V1 527-623 ms（非清洁窗口），只有方向判断；K=8 有两个清洁跑支撑
- K>=8 掉速的 64MB 池驱逐假设未验证（需池 stats，超出本轮改动面）
- FALLBACK-B fp16 既有断言 FAIL 与本轮无关：工作树 18:50 的 conv_bn_silu/cbs_shader 改动使 detect_head 不再回退，测试期望未更新；本会话未触碰算子/期望

## 下一步建议
父会话按负结果收口：缺省保持批关/子批关；把「K<=4 持平、K>=8 回归 + 显存曲线」写进结论；若要继续榨 c2f 内部缓冲复用，需另立池层专项（先补池 stats 取证）。
