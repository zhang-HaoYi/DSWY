# T10-plan-final-修复审查轮

生成时间：2026-11-20T12:12:31.206Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读复核 T10.1 上一轮质量轮「2 个必须修 + 6 条建议」是否真正闭环：实读方案/manual/frontend_json 与 dense_shader.h、dense_operator.cpp、探针源、19:48 日志，做 ≥6 处语义抽查，三份文档复跑 check_anchors.ps1，核对用户 2026-11-20 四条裁定落地情况。

## 变更文件
- （只读审查轮：未修改任何文件、未构建、未改 git；仅读取 + 运行 check_anchors.ps1 + git diff 只为查看）

## 关键决策
- 必须修 1 判 PASS：dense_shader.h 实读 764 行、9 个 k_dense_*_hlsl 精确落在 409/443/476/509/537/589/636/677/711（GLSL 仍在 :30/32，layout 恰在 buffer 声明 34-37 之前）；dense_operator.cpp 四处 pick_shader 在 401/574/625/675，判后端在 407/580/631/681，与文档逐字一致。旧表述只残留在明确标注「修复前（19:06 批）」的上下文（方案 :95、manual :171），「不分后端」零残留。
- 必须修 2 判 PASS：19:48 日志逐项复核——[THRESH] fp32 samples=33 max_abs=8.34465e-07 ulp[全体]=6017893 ulp[>=5e-2]=92 worst=dense@(4,256)；fp16-A samples=30 max_abs=2.32124e-3 max_rel=0.511 ulp@5e-2=176924 ulp@5e-1=18719；fp16-B samples=6 max_abs=2.35534e-3（conv2d(1,3,320,320)）max_rel=0.521 ulp@5e-2=235888 ulp@5e-1=24766；[SUM] rows=73 OK=69 SKIP=3 N/A=1 hard_failures=0。文档写 8.34e-7/92/6,017,893/120×/2.35534e-3/1.77e5~2.36e5/1.87e4~2.48e4 与日志吻合；旧批 4.76837e-07/66/OK=63/GPU-FAIL=6 均显式标「修复前」，无未标注残留。
- 六条建议：①14b7eef57e92e6dd 全仓两文档 grep 为 0（§9.4 只留 threads=4 → 041c8bda42cf7007），PASS；②try/catch 文字已精确为「只包 get_device_info（:92-96），:60 create_with_fallback 未受保护」，但当前工作树已被并行 T10.2 改动（compute_context.h 20:10:45 起改为 try 包住 select_with_report、排除 vk）⇒ 该「现状」现树已失配，锚点 :93 为 EMPTY，不能算语义闭环；③skip 串 [SKIP] 无可用 GPU 上下文: <last_error> + exit 77 与探针 :1640-1642/:1773-1776 一致，PASS；④T10.3 门已是 single_device_calls == 11 / multi_device_calls == 2（方案 :162），PASS；⑤方案 §10-4 已删并留「随 T10.0b 关闭」注记（:284）、manual §10 同理（:228），attention 升号为 §10-4 / manual §10-5，PASS；⑥frontend_json.md nofuse 已改 9e329b572655bcbb 并注明 LastTest.log 来源与旧值作废，G2 grep 限定 -- src/ include/，PASS。
- 用户裁定四条：前两条（fp32 1e-4 + 良态 ULP 256/|ref|≥5e-2 + 朴素 ULP 只打印；fp16 5e-3 + ULP 只打印 + 双参考以 CPU fp32 判定）在方案 §1 G2 / manual §4.2/§4.3 完整落地且一致；后两条（无 DX12 机器「对拍/bench 硬失败、单测 skip(77)」；验收机型固定本机 RTX 5060 Laptop + 取证）**均未落地**——方案 §10-1/:279 仍写「未定」、§10-2/:280 仍写「需裁定；未定前按 skip」、manual §10-2/:223 与 §10-3/:224 仍写「未裁定」，属待补项。
- 锚点复跑：frontend_json.md PASS（SCALE=24 OK=24 MISMATCH=0）；方案 VERDICT=FAIL（SCALE=160 OK=146 MISMATCH=7 EMPTY=7）、manual VERDICT=FAIL（SCALE=57 OK=49 MISMATCH=4 EMPTY=4）。失配点全在 rhi/AI-compute 侧：context.h 252/299/313/327、buffer_pool.h 32/43/47/141、dx12_device.h 399、device.h:29 语义、compute_context.h 93/141/181。根因为并行 T10.2 于 20:09:02–20:10:45 改了 device.h/buffer_pool.h(20:09:26)/dx12_device.h(20:09:20)/context.h(20:10:32)/compute_context.h(20:10:45)，晚于修复轮检查点 20:09:29：buffer_pool 已去 AI 依赖（acquire/release 改 buffer_handle，include 删 AI/network/gpu/gpu_backend.h）、dx12_device device_name 已取真 adapter 名（:445/:464）、C9 已改为 select_with_report 逐候选回退（vk_no_fallback throw 已不存在）、device_info 已加 T10.2 能力字段。⇒ 文档 §2/§3.1/§9.3 的「现状」整段过时。
- 语义抽查 ≥6 处全部实读：dense_shader.h:409= k_dense_forward_hlsl；dense_operator.cpp:407=ctx.backend()==directx12；conv_bn_silu_operator.cpp:338=if fp16 ⇒ failure「显式拒绝/回退」；attention_operator.cpp:108 传 /*dx12=*/false 且 hlsl 槽填 k_dense_forward_glsl（同型缺口成立）；exec_plan.cpp:167 bitmap_version_of 含 budget= 且 :183 进 canonical_json；探针 :1640 sayf SKIP + :1642 return 77、:1773-1776 汇总 SKIP；dx12_shader.h:587 就地 hlsl.replace(pos,……,numthreads) 并删尾随 in;；gpu_operator.h:63 入口失效、:119 warm_prologue_params、:226 gpu_output_cache_。
- 一致性：方案与 manual 阈值（1e-4/256/|ref|≥5e-2/5e-3）、fp16 覆盖矩阵（native 仅 conv2d+dense、conv_bn_silu 拒绝）、显存三路（+32.9 MB≈4×、两帧 77.4、池驻留 46 MB，child_vram.log 实测 16.46/49.34/77.40 与池 16.78/41.94/46.14）、dense 六行数据（2.38e-7/8.34e-7、1.10e-3/2.01e-3、9.62e-4/2.13e-3）互相一致，未见矛盾；frontend_json.md git diff 仅 2 行（nofuse 行 + 文末注意段），未越界。

## 验证方式与结果
只读执行：未改文件、未构建、未改 git。check_anchors.ps1（Root=E:\文档\work_space\C++\My_lib）三份：方案 SCALE=160 OK=146 MISMATCH=7 EMPTY=7 VERDICT=FAIL；gpu_backend.md SCALE=57 OK=49 MISMATCH=4 EMPTY=4 VERDICT=FAIL；frontend_json.md SCALE=24 OK=24 MISMATCH=0 VERDICT=PASS。日志复核：t10_probe_logs/t10_gpu_probe.log [THRESH]/[SUM]/[AGG] 与文档数值逐项一致（samples 33/30/6、8.34465e-07、92、6017893、2.35534e-3、OK=69/SKIP=3/N/A=1/hard_failures=0、rows=73）；run_stdout.txt 旧批 samples=31/4.76837e-07/66/OK=63/GPU-FAIL=6 与「修复前」标注一致。源码实读：dense_shader.h 9 个 HLSL 行号、dense_operator.cpp 四调用点、conv_bn_silu:338、attention:108、compute_context.h:60-96、context.h:303-334/476-503、exec_plan.cpp:167/183、dx12_shader.h:583-592、gpu_operator.h:63/119/226、probe:1638-1643/1770-1777。git：HEAD=d9425474，frontend_json.md diff 仅 2 行；rhi/compute 侧多个文件 mtime 20:09:02–20:10:45 晚于修复轮检查点（20:09:29），佐证锚点失配由并行 T10.2 引起。

## 未完成项
- 待补项 A（用户 2026-11-20 20:00 后新裁定，未落地）：无 DX12 机器上「对拍/bench 硬失败、单测 skip(77)」需写入方案 §1 G8/§10-2 与 manual §9/§10-2，替换当前「未裁定；暂按 skip」表述。
- 待补项 B（同批新裁定，未落地）：验收机型固定为本机 RTX 5060 Laptop 并写明取证方式（[BENCH-ENV] adapter/driver + powercfg），替换方案 §10-1「未定」与 manual §10-3「未裁定」。
- 待补项 C：T10.2 落地后重述方案 §2/§4 R1-R2/§9.3 与 manual §2/§3.1 的 rhi「现状」段并按新行号回核（context.h select_backend:278、build_candidates:476/:495、create_with_fallback:352、create_with_fallback_or_throw:366；buffer_pool.h acquire:64/release:68/stats_summary:162；compute_context.h get_device_info:137、buffer_pool():185、query_vram:225；dx12_device.h device_name:445/:464），使 check_anchors 回到 MISMATCH=0。
- 待补项 D（低优先）：在方案 §7 批次抬头或 §5 R4 写明「t10_gpu_probe.log 已于 20:06 被同值复跑覆盖」，避免「19:48 批」与文件时间戳对不上。
- 沿用上一轮未完成项：T10.0b 门 3 的 ctest -R ^test_gpu_dense 与门 5 的定向构建日志仍待 T10.3 开工前补跑。

## 遗留风险
（无）

## 下一步建议
父会话裁定：dense 口径两项必须修与六条建议的正文均已闭环，但锚点门因并行 T10.2（20:09–20:11 改 rhi/context.h、buffer_pool.h、dx12_device.h、device.h、compute_context.h）失配，建议把「rhi 现状重述 + 锚点回核」并入 T10.2 收尾，同时补写 20:00 后两条用户裁定（无 DX12 机器硬失败/skip 分工、机型固定 RTX 5060 Laptop + 取证）。
