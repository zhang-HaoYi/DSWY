# T6-gpu-batch-实现轮

生成时间：2026-11-22T10:10:59.446Z
> 会话：s-988d25d5b8

## 本轮目标
M2 命令批：GpuExecOptions::batch_kernels（缺省关，env MYLIB_V3_GPU_BATCH 可开）+ 帧初 begin_batch/帧末（下载 outputs 之前）end_batch_submit + 帧内 flush 取证（目标 0）+ 同 plan 同帧 batch=off/on 位级对拍。

## 变更文件
- include/AI/neural_network/v3/run/gpu_executor.h — GpuExecOptions 加 batch_kernels=false（env 覆盖、与 eager/对拍正交、数值承诺注释）；新增 GpuBatchFrameStats{calls,submits,flushes} 并作为 GpuFrameStats::batch（每帧从 0 起算，不改既有字段）；会话新增 effective_batch_kernels() / last_frame_batch()（失败帧唯一通道）；头注释加 T6 M2 条目（含已知拆批点清单）
- src/AI/neural_network/v3/run/gpu_executor.cpp — 匿名命名空间新增 frame_batch（RAII：帧初 begin_batch、帧末显式 submit、任何早退由析构兜底 end_batch_submit，已在批中则不抢）与 batch_flush_probe（读 diagnostics::gpu_flush_count() 增量）；ctor 解析 env MYLIB_V3_GPU_BATCH(0/1)；帧循环批模式下**一律不逐节点物化**（含 plan.outputs，want_mirror_now 加 !batch_effective_），新增 ④ 关批（下载 outputs 之前，失败给 V3R1016）并把收输出改为 ⑤；report.stats.batch 填 calls/submits/flushes
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp — 追加 [BATCH-D1]（office 37 节点同一 plan 同一帧、惰性档固定、batch=off vs on）：outputs memcmp==0 + 批臂 calls/submits>=1 + flushes==0 + 关臂三计数=0 + 两臂 gpu_nodes/downloads 相同；fp16 档同门但 flush 只记录（已知回退）；env 覆盖时 SKIP 不判 FAIL；main 注册
- tests/ai/neural_network/bench_inference_v1v2.cpp — 纯追加 [BENCH-V3-GPU-BATCH] 行（mode/batch_frames/batch_calls/batch_submits/flushes/measured），既有 COUNT/LAZY/CFG/FRAME 行字段一字未改
- old/t6_gpu_batch/ — REPORT.md、run_arm.ps1（EAGER=0 固定 + BATCH=0/1 + typeperf 窗口质量）、runs/{off1,on1,off2,on2,dbg_on,dbg2,dbg3,dbg4}、logs/（对拍日志与验收日志）

## 关键决策
- 整帧一批仍按设计实现并保留（缺省关）；结论=位移安全但性能证伪（~2×），不强推缺省开
- 批模式下 plan.outputs 也推迟到关批后物化（否则首个输出节点就 flush，批必被拆）
- 批状态用 RAII frame_batch 收口：run_frame 有十几处早退，留一个开着的批会让后续帧 begin_batch 被拒、本帧已录制 dispatch 永不执行
- 帧内 flush 用现成 diagnostics::gpu_flush_count() 增量取证，不新增库 API（不改 rhi/compute 任何文件）
- 批与 eager/compare_per_node 不做互斥（正交通道），由 batch.flushes 自证；eager 档下 = 逐节点 flush，结果仍正确
- 已知拆批点（c2f:989/995、pooling:1301/1305、1812/1816）核实全在反向路径，前向帧不触发，未改任何算子
- 临时 DBG 探针（[DBG-BATCH]/[DBG-BATCH-KEY]/MYLIB_DBG_SUB）只用于根因定位，收尾前已从源码全部删除并重建

## 验证方式与结果
位级：test_gpu_parity_fallback exit 0 / ALL PASSED（[BATCH-D1] fp32 off: gpu_nodes=37 downloads=1 calls=0 submits=0 flushes=0 | on: gpu_nodes=37 downloads=1 calls=1 submits=1 flushes=0，outputs=1 bytes=4838400 memcmp=0；fp16 off/on gpu_nodes=36 downloads=3 memcmp=0，on flushes=3 = detect_head 已知回退的按需物化；plan_hash=bb0067336ec62d80 与 M1 台账同）。回归：test_v3_acceptance（cpu）exit 0 / ALL PASSED failures=0、plan_hash=041c8bda42cf7007 同台账；test_v3_acceptance --device dx12 exit 0 / ALL PASSED failures=0、3 帧 gpu_nodes=37、max_abs=4.959e-05（同改前）、compared=111、回退 0；四跑 [BENCH-V3-PLAN-EQ] equal=1、plan_hash=5952f002b21f1ab6。性能（同窗交错两对，EAGER=0）：p50 off1 213.673/182.934、on1 434.740/424.192、off2 387.223/389.296、on2 738.880/796.668 ⇒ on/off = manual 2.034 / 1.908、ONNX 2.319 / 2.046（整帧一批慢 ~2 倍，两窗口方向一致）；窗口 cpu_avg 33.3/33.5/33.1/29.9%（off2 被干扰 p95 2.1–2.6 s）。计数门四跑全过：gpu_nodes=370/10 帧、cpu_nodes=0、fallback_nodes=0、downloads=10(1/帧)；deferred off=360(36/帧)、on=370(37/帧)；lazy_mirror off=0、on=10；[BENCH-V3-GPU-BATCH] off mode=off batch_frames=0，on mode=batch batch_frames=10 calls=10 submits=10 flushes=0；显存峰值 off 506.5 MB、on 951.2/1228.4 MB。根因（临时探针，已全部删除）：节点循环算子墙钟和 off 156–223 ms → on 270–370 ms，批尾 132–163 ms；按 op_key 增量集中在 c2f(93→163/182)、detect_head(29→39)、sppf(6.5→8/12)，conv2d/bn/silu/concat 基本不变；临时子批 K=4 回到 ~157–168 ms/帧（≈0.85–0.93×）、批尾仅 ~18 ms、flushes 仍 0；K=8/16 居中。机理：非批路径每次 dispatch 都 on_pool_advance_+retire_all（retire_until(watermark) 无 −1）⇒ 帧内缓冲立刻可复用；批路径只在批尾 retire_batch(retire_until(watermark−1)) 且批内复用明文禁止 ⇒ 整帧一个批时本帧 ~150–170 个中间缓冲一个都不能复用，只能新建 DX12 committed resource。构建串行定向：mylib_ai_neural_network_v3_executor → bench_inference_v1v2/test_gpu_parity_fallback/test_v3_acceptance，exe 时间戳均晚于源码（18:01 源码 → 18:03–18:05 产物）。

## 未完成项
- 文档未同步：gpu_backend.md 需登记 MYLIB_V3_GPU_BATCH / [BENCH-V3-GPU-BATCH] / batch.flushes 口径；executor.h 错误码表需加 V3R1016
- 子批（K≈4 按节点边界 flush）方案未实现、未做位级与同窗 A/B 验收
- 池联动改造（批尾 retire_until(watermark) / GPU 空闲时允许批内复用）未做，属 rhi/池范围，需单独设计
- 未测 batch 模式下的 20+ 帧长跑（显存峰值收敛性）

## 遗留风险
- 整帧一批使显存峰值 506→951/1228 MB（中间缓冲帧内不可复用），大图上膜风险需在开批前评估
- fp16 档含 detect_head 回退 ⇒ flushes=3、批收益缩水；含回退节点的图无法达到 flushes=0
- 批内上传会触发 note_batch_io("upload") 的『Compute 段违规传输』告警行（推理期上传先于批执行，顺序正确，属日志口径问题）
- 子批 K=4 的 ~0.85–0.93× 只是临时探针 4 帧读数，不是验收数据（受窗口干扰，需独立设计轮重新取数）
- V3R1016（帧末批提交失败）与 MYLIB_V3_GPU_BATCH 尚未进错误码表/开发手册
- 本轮期间工作区另有 3 个非本代理修改（docs/.../batch_norm_operator.md、v3/demo.md、include/.../v3/run/executor.h）——未触碰、未回滚

## 下一步建议
质量轮独立验收本轮的位级与计数口径（[BATCH-D1] 复跑、plan_hash、flushes==0、run_arm.ps1 再取一对比值），并复核 frame_batch 的早退兜底（可用失败注入让某节点 GPU 抛异常 + 批模式，确认下一帧仍能开批）；随后由用户/父会话裁定：M2 是否转为「子批 K≈4」或先修池联动，并补文档与 V3R1016 错误码登记。
