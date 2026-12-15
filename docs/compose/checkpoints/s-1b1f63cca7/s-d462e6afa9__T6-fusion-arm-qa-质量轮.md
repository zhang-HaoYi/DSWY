# T6-fusion-arm-qa-质量轮

生成时间：2026-11-22T14:42:29.741Z
> 会话：s-d462e6afa9

## 本轮目标
只读复核 T6 融合实验 arm（bench-only env 门控）+ CBS 折权缓存的实现轮产出：逐条自证 12 项硬门，独立重跑两个数值门，重算全部 CPU/GPU 数字，判断「融合缺省开」是否具备前置条件。

## 变更文件
- （只读轮：无源码改动）未修改任何源码/头文件/CMake/测试/文档/脚本，未 git add/commit/stash/checkout/clean，未改动 old/t6_fusion_arm/ 既有日志
- 自建临时目录 %TEMP%/t6qa_d1607acbab204d869f321dbfd3dbf6b0 存放本轮复跑日志（qa_parity_fusion.log / qa_cbs_silu.log / qa_bench_f0.log / qa_bench_f1.log / now_status.txt），未写入仓库
- 复跑后 git status --porcelain 仍为 147 行、SHA256=27135189CB59740CA3A5369AFEBF1F674D4974DAB36B11025D75E3C9A87D68C6，与 18 跑快照逐字相同

## 关键决策
- 硬门 1/2/3/5/6/7/9/10/11/12 PASS；硬门 4（CPU 无收益）判 FAIL（数字可复算但两处 * 离群归因有一处错，且 ≈1.03 结论证据不足）；硬门 8 判 PASS-with-阻塞风险（缺 context 世代键 + 零失效钩子）
- 融合 arm 自证成立：13 个融合 run 全部 nodes=23 fusions=7 rule_set=aaf06e9a7a6677b5、两臂 equal=1；非融合 5 个 run 全部 nodes=37 plan_hash=5952f002b21f1ab6 bitmap=1d023c569bc19417（实现轮检查点写「8 次融合运行」为少计，实际 13 次）
- plan_hash 口径：rule_set_version=fnv1a64(snapshot())，snapshot() 无条件写 root["fusion_rules"]（registry.cpp:280/:366）⇒ 登记融合规则确实会改本进程所有 plan_hash（源码级成立）。但 bitmap 263c9ee4b641ebf6 与 1d023c569bc19417 的差异**不是**同一原因：bitmap_version_of() 只哈希 budget+entries(node/space/blocks/width/cost)（exec_plan.cpp:167-175），不含规则集，差异纯由节点集合 37→23 造成
- env 缺省零变化成立：自跑非融合短跑 [BENCH-V3-KIND] 行数=0，plan_hash/bitmap 与 T5/T4 改前日志逐字相同；归一化结构行与 old/t5_logs/runs/off_cpu_1 比对 22 vs 22 零差异；weight_bind.h 默认实参在 HEAD 已是 nullptr（git diff 为空），非融合臂 plan.fusions 为空 ⇒ reg 全程不解引用，传 nullptr 与改前逐字等价
- GPU 结构性计数硬证据成立且四组配对差全部可由表内数字复算（-43.3%/-63.1%/+0.9%/-22.3%）；但 gpu_f0_1 p95=1279.8/2410.6 ms、gpu_f0_2 及多跑 p95 500~3161 ms ⇒ pair1 的大幅领先是在被停顿污染的基线上测得的，只能作方向证据
- download_bytes 自洽：4,838,400 × 10 = 48,384,000；单帧 4,838,400 B = 1,209,600 float × 4B = office@640 终值输出张量；惰性轨每帧只下 1 个终值（downloads=10/frames=10）⇒ 节点减少不改变下载量（输出张量形状与节点数无关）。T6 惰性轮 69,145,600→4,838,400 B/帧同源可对
- 折权缓存用例是真断言（DEBUG_EXPECT_TRUE 于 hits/misses/memcmp，非只打印），三项覆盖 (a)(b)(c) 齐备；但 (c) 只断言「输出已变」，未断言「失效后数值 == 关缓存重折的正确值」⇒ 失效路径的正确性未被独立验证
- CPU 数据反向迹象：若改用同 run 内较早的 V1 读数归一，融合臂比值中位数从 1.030 变为 1.451（f1={1.691,0.983,1.451}），非融合臂 0.950 ⇒ 现有 3+3 样本无法区分「≈1.03」与「≈1.4 变慢」，且 f1_1/f1_3 两跑的三臂同时抬升更像融合臂自身开销
- cpu_f1_1 的 * 归因错误：该轮 V1(v3cmp)=324.127 是六次 V1 中最快的一次（非异常），异常的是融合臂 manual=515.398/p95=648；真正参照异常的是 cpu_f0_3（V1(v3cmp)=644.338，同 run 早段 V1=390.309，intra-run 差 65%）

## 验证方式与结果
独立重跑（cwd=仓库根，无并发构建，宿主 load=22%）：test_op_parity_fusion.exe exit=0（7 tests PASSED；office ir_nodes=37→fused_nodes=23 fusions=7 conv_bn_silu=7 batch_norm=0 chains_ok=YES；executor_fused_vs_interp_fused bit_equal=YES diff=0；well-conditioned max_abs=1.52588e-05 ULP=7；net_fused_vs_unfused max_abs=3.8147e-05 ULP=180224 且源码 :763 只有 DEBUG_EXPECT_LE(max_abs,1e-3) 健全性界、verdict 写「记录」⇒ 只记录不作门属实）；test_gpu_dx12_cbs_silu.exe exit=0（2 PASSED；OpenGL/DX12 CBS max_diff 均 7.15256e-07；折权缓存 memcmp=0 size=2048 hits=1 misses=1 / 关缓存 memcmp=0 / 统计变更 misses=2 输出已变）。
硬门 1：13 个融合 run 逐 tag 提取原行一致（cpu_f1_1..3、gpu_f1_1..2、gpu_c0_1..4、gpu_c1_1..4），非融合 5 run（cpu_f0_1..3、gpu_f0_1..2）全部 37 节点/5952f002b21f1ab6/1d023c569bc19417。
硬门 2：registry.cpp:366-368 rule_set_version()=fnv1a64_hex(snapshot())；:280 root["fusion_rules"]=fusions 无条件写入；compile.cpp:778 plan.rule_set_version=reg.rule_set_version()；exec_plan.cpp:182-183 canonical_json 含 rule_set_version+bitmap_version；bitmap_version_of() :167-175 只含 budget+entries ⇒ bitmap 差异非规则集所致（更正任务假设）。
硬门 3：自跑 MYLIB_V3_FUSION 未设 ⇒ KIND=0 行、5952f002b21f1ab6/1d023c569bc19417；与 old/t5_logs/runs/off_cpu_1 归一化结构行 Compare-Object 零差异；weight_bind.cpp:80-87 仅 plan.fusions 非空时才拒 reg==nullptr，:126 reg->find_fusion 只在 if(pf) 分支 ⇒ 非融合臂不解引用；git diff weight_bind.h/.cpp 为空且 HEAD 默认实参即 nullptr。bench diff 删除行为 5 行（2 行 bind→bind_arm_weights 等价替换属 T6、2 行 device_tag 属 T3、1 行签名），无断言/阈值/行格式删除。
硬门 4：6 跑表逐项复算成立（0.972/1.590/1.049/1.030/0.574/1.031）；但 cpu_f1_1 参照非异常（见 decisions），且改用同 run 早段 V1 归一后融合中位数 1.451 ⇒ 「≈1.03 无加速」证据不足（方向「无加速」可站，数值不站）。
硬门 5：gpu_nodes 370→230、single_device_calls 320→180、multi_device_calls=50 恒定、deferred 360→220 与 4 个 GPU run 原行逐字一致；四组配对差 -43.26%/-63.12%/+0.86%/-22.37% 可复算。
硬门 6：48,384,000 = 4,838,400×10 = 1,209,600 float×4B（office@640 终值）；downloads=10 恒定；与 old/t6_gpu_lazy eager 691,456,000(370 下载)/lazy 48,384,000(10 下载) 口径同源 ⇒ 「节点减少⇒下载减少」不成立的原因确认是输出张量形状不变。
硬门 7：用例源码 :266-297 断言齐全（hits==1/misses==1、两次 forward memcmp==0、关缓存 memcmp==0、统计变更 misses==2 且 memcmp!=0）。
硬门 8：缓存缺省启用（fold_cache_enabled() 仅 MYLIB_CBS_FOLD_CACHE=0 关闭），位于共享算子 ⇒ 对非融合 CBS（v1 operator_fusion=true/demo/CBS 单算子测试）同样生效；数值上按构造与每次重折逐位一致（memcmp 已证）；键含 in_dtype/layout/ctx.backend()（:439-441、:448-451）⇒ fp16/fp32 不串。生命周期：~ConvBnSiLUOperator()=default，fold_cache_ 是 GpuTensor（share_buffer 持 shared_ptr<rhi::buffer>+池删除器），随算子析构自然释放、不泄漏；但全仓 grep invalidate_fold_cache 仅命中声明与注释、**零调用点**，且键不含 compute_context 世代（compute_context.h 只有 initialized_/backend_/context_/device_/dispatcher_，无 generation）⇒ 同后端 shutdown→initialize 后同一算子可命中旧缓冲（陈旧/跨设备绑定风险），cache_test 日志 L66-68 显示缓冲池在上下文关闭后才销毁，正是该窗口存在。
硬门 10：18 跑目录齐备（12+6），console.log/meta.txt/status_before.txt/status_after.txt 无缺失，18/18 status_before==status_after（SHA256 全等且与 meta 记录一致），全部 exit_code=0；附带 cache_test/、test_parity/ 两个非计数目录。
硬门 11：git status 147 行、diff --stat 77 文件（绝大部分为他轮并行改动）；本 arm 申报的 4 文件均在列；compile.h 的 enable_fusion 仍为 false 且该文件无 diff；builtin_rules.cpp / registry.cpp 未出现在改动列表（未动）。他轮改动仅记录：20:04:03-20:04:06 有 parity.md、gpu_backend.md、test_gpu_parity_fallback.cpp 三处非本轮申报改动，conv_bn_silu_operator.cpp 的 fp16 存储变体 hunk 亦非 T6 产出（cbs_shader.h fp16 变体 mtime 18:50 早于本轮）。
硬门 12：在仓库根复跑 MYLIB_V3_FUSION=1 短跑（2 帧）⇒ nodes=23 fusions=7 rule_set=aaf06e9a7a6677b5 plan_hash=49e728e2a748c095 bitmap=263c9ee4b641ebf6 equal=1，结构性可复现。

## 未完成项
- CPU 侧「无收益/可能变慢」需空载机 6+6 样本复测定论（本轮无干净窗）
- GPU 整网融合 vs 未融合输出对拍用例仍缺（现有只有 CPU 整网 + GPU 单算子）
- 折权缓存的 context 世代失效钩子未实现（invalidate_fold_cache 零调用点）
- 折权缓存失效后数值正确性（而非仅「输出已变」）未被独立断言
- 开发手册同步未做（等用户裁定）

## 遗留风险
- 【阻塞·数值】整网 fused vs unfused max_abs=3.8147e-05 > 既有单组 2e-5 门；且 GPU 整网融合数值等价完全未测 ⇒ 融合缺省开等于把一条未经 GPU 端对拍的数值路径放进生产
- 【阻塞·生命周期】折权缓存缺省启用、位于共享算子、键不含 compute_context 世代、全仓无任何 invalidate_fold_cache() 调用点 ⇒ 同后端 shutdown→initialize 后同一算子可复用上一世代的驻留 buffer（陈旧或跨设备绑定）。该风险与本 arm 是否开融合无关，已随工作区落地
- 【阻塞·证据】CPU 侧 3+3 样本、±40% 噪声下无法支撑「≈1.03 无收益」；改用同 run 早段 V1 归一后融合中位数 1.451（可能变慢 1.4x）⇒ 缺省开启的收益论证不成立
- 【波及面】登记融合规则改 rule_set_version ⇒ 该进程全部 plan_hash 换值（源码级成立），任何 plan_hash 台账/回归基线必须按 arm 标注，否则下游（test_plan_repro、t9 回归脚本）会读到「无解释的 hash 漂移」
- 【判读陷阱】bitmap 差异不含规则集（只含 budget+entries），若把 bitmap 变化也归因于规则集，会把节点变化与规则集变化混为一谈，影响后续定位
- 【可挂账】折权缓存 hits/misses 计数器非原子（跨会话共享同一算子实例时有数据竞争）；缓存用例未验证失效后数值等于关缓存重折值；bench 对 T6 而言非纯追加（2 行 bind 等价替换）

## 下一步建议
父会话汇总本轮结论提交用户裁定：(1) 整网融合阈值（3.8147e-05 口径）与是否接受「GPU 整网对拍另立用例」作为前置；(2) 折权缓存 context 世代失效钩子是否必须先补再谈缺省开；(3) CPU 侧须在空载机复测 6+6 后方可引用收益数字。裁定后再决定第 3 步（缺省切换 + demo 装配 + 规则全局入口 + 手册同步）。
