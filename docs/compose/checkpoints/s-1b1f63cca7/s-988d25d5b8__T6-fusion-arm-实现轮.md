# T6-fusion-arm-实现轮

生成时间：2026-11-22T12:22:18.399Z
> 会话：s-988d25d5b8

## 本轮目标
第 2 步（用户裁定顺序 1→2→3）：bench-only 融合实验 arm（env 门控，不改缺省）+ conv_bn_silu 推理态折权版本缓存 + CPU/GPU 取证。

## 变更文件
- tests/ai/neural_network/bench_inference_v1v2.cpp:1306-1360 新增 v3_fusion_arm()/ensure_builtin_fusion_rules/opts.enable_fusion/bind 传 &reg/[BENCH-V3-KIND]（仅 MYLIB_V3_FUSION=1）
- include/AI/neural_network/operators/conv_bn_silu_operator.h:72-109 折权缓存声明（invalidate_fold_cache/fold_cache_hits/misses/FoldCacheEntry）
- src/AI/neural_network/operators/conv_bn_silu_operator.cpp:63-87 键混合/内容哈希/MYLIB_CBS_FOLD_CACHE 开关；:418-511 命中复用驻留 W'/b'，未命中原公式折叠+原上传路径；:563 绑定 w_gpu/b_gpu
- tests/ai/neural_network/test_gpu_dx12_cbs_silu.cpp:193-300 新增 cbs_fold_cache_reuse（命中/memcmp/关缓存重折/统计变更失效）
- old/t6_fusion_arm/：run_arm.ps1（12 跑）+ run_extra.ps1（6 跑）+ REPORT.md + runs/<tag>/（每跑独立 cwd、status_before/after + meta.txt + console.log）

## 关键决策
- 融合只经 bench env 门控装配，enable_fusion 缺省/ demo / 规则全局入口保持不动
- 融合规则仅在本 arm 登记：rule_set_version=aaf06e9a7a6677b5（会改该进程所有 plan_hash，故 plan_hash 台账须标注 arm）
- 缓存键=Parameter::version（conv W/b、bn γ/β）+ running mean/var 内容哈希 + eps 位模式 + IC/OC/K/S/P + dtype/layout/backend；命中 share_buffer 复用驻留 W'/b'，数值与每次重折逐位一致（memcmp=0）
- 缓存缺省开启，MYLIB_CBS_FOLD_CACHE=0 仅供 A/B 关闭；绕过 dec_inplace 改权重须 invalidate_fold_cache()
- 不默认开启融合：整网 fused vs unfused max_abs=3.8147e-05 > 2e-5，需用户裁定阈值

## 验证方式与结果
"构建串行 Release 四目标全通过；bench 融合 arm：office nodes=23 fusions=7 rule_set=aaf06e9a7a6677b5 plan_hash=49e728e2a748c095，manual/ONNX [BENCH-V3-PLAN-EQ] equal=1（8 次融合运行一致）；env 不设 5 次运行 plan_hash=5952f002b21f1ab6 且无 [BENCH-V3-KIND] 行；CPU：融合 vs 非融合同轮归一后 manual/V1 ≈1.03（无收益，一次 1.59 离群）；GPU：gpu_nodes 370→230、single_device_calls 320→180、lazy deferred 360→220，download_bytes 恒 48,384,000（懒下载只下终值，未随节点下降）；GPU 融合 p50 ONNX 对 -63.1%/-22.3%，manual -43.3%/+0.9%；缓存 on/off：ONNX 4/4 对 -8.6%~-19.1%，manual 3/4 对 -13.1%~-29.0%（1 对 2s 级停顿污染）；数值门 test_op_parity_fusion exit 0（7 PASS，整网 max_abs=3.8147e-05 仅记录）；test_gpu_dx12_cbs_silu exit 0（缓存用例 memcmp=0 hits=1 misses=1）；每跑 status_before==after=True；git status 144→147 行，仅 4 本应改文件 + old/t6_fusion_arm/。"

## 未完成项
- 开发手册同步（等用户裁定默认开启与否后统一做，本轮按指令不动）
- GPU 整网 fused vs unfused 输出对拍用例
- context 重建/算子销毁时的折权缓存显式失效钩子
- 若用户裁定放宽整网阈值：enable_fusion 缺省切换 + demo 装配 + 规则全局注册入口（下一轮）

## 遗留风险
- 整网阈值未裁定 ⇒ 默认开启仍被阻塞（本轮只做 arm）
- 融合规则注册改 rule_set_version，跨进程 plan_hash 不可与缺省臂直接比较
- 缓存失效依赖 Parameter::version；同后端 compute_context 重建时缓存 buffer 可能陈旧（键含 backend/dtype/layout 但不含上下文世代），后续需会话销毁统一失效
- 宿主噪声大（GPU 单帧 p95 偶发 2s，CPU 1.6x 离群）⇒ 计时数字仅方向性；结构性计数（nodes/calls/deferred）为硬证据，正式裁定建议空载机复测
- GPU 整网融合数值等价未测（仅 CPU 整网 + GPU 单算子 CBS 对拍）

## 下一步建议
父会话（第 3 棒）汇总本轮报告与检查点，提交用户裁定：默认开启融合所需的整网容差（3.8147e-05 口径）与 rule_set_version 变更台账口径；裁定后再决定是否进入第 3 步（缺省切换 + 手册同步）。
