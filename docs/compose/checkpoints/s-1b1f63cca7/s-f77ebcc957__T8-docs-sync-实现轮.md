# T8-docs-sync-实现轮

生成时间：2026-12-09T13:32:56.894Z
> 会话：s-f77ebcc957

## 本轮目标
把 V3 执行器性能专项谱系积压 5 轮的手册欠账按 R1 清点清单落笔修完：14 份 .md（13 份 v3/子目录手册 + 根 README 索引），只改 docs/ 与根 README，不碰源码/测试/CMake，且严格回避 T9 将整批重录的 rule_set_version / plan_hash / bitmap 台账值。

## 变更文件
- docs/开发手册/ai/neural_network/compute/compute_context.md — initialize 流程补第 8 步 ++generation_（失败路径不虚增）；shutdown 顺序补 context_.reset()/initialized_=false/++generation_；状态查询表加 generation() 行并补「一次 shutdown→initialize 跨两个世代（增量=2）」整段；新增 §4.10 世代推进钩子（advance_generation_for_test 生产零调用，全仓仅定义处 1 处、调用者 0，已 grep 实证）。依据 compute_context.h:149-154/158-169/216-231。
- docs/开发手册/ai/neural_network/operators/conv_bn_silu_operator.md — §4.4 新增「推理态折权缓存（T6）」API 块（invalidate_fold_cache/fold_cache_valid/hits/misses + MYLIB_CBS_FOLD_CACHE=0）；补「折权缓存键（含上下文世代）」段：世代最先混入、世代变⇒键必变⇒必 miss⇒重折+新上传、同世代 memcmp==0 命中语义未变、invalidate 保留为世代外显式入口；§5.2 对照表补 fp16 精度轴行；§7 补「shutdown 再 initialize 后第一次前向必慢一次」问答。依据 conv_bn_silu_operator.cpp:418-458/510-517、.h:72-88。
- docs/开发手册/ai/neural_network/gpu/shaders/cbs_shader.md — §3 常量表补 fp16 GLSL/HLSL 两行 + pick_shader 四常量按输入 dtype 选择与 _fp16 后缀说明；§4.1 内核流程补第 5 步 fp16 变体（packed half 存取、fp32 累加、13 个 uint 槽位一致）；§4.2 fp16 行后补「计入 fp16_nodes、不计 native、不记 fp16_unsupported_nodes，期望空集」。依据 cbs_shader.h:154-159/241-244、conv_bn_silu_operator.cpp:530-541。
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md — §5.1 T4 注【事实冲突必改】：删去「只是去掉了单元数被行数低估这一潜在截断」（单向放松）的错述，改为「并非单向放松：144 组合中 83 更松 / 49 更紧，方向依形状而变」，并明写不得引用为「并行度只增不减」。依据 parity.md:155、conv2d_operator.cpp:163-174/421-438。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md — ①「可以恢复」改为「位级障碍已移除但缺省不翻是用户 2026-11-22 裁定」；②决策器接线表下补「方向性提醒：83 更松 / 49 更紧、封顶可能双向变化」；③memcmp==0 段末补位级门锚点（inline_intraop 开/关两态 memcmp==0 + 三次连跑 SHA256 相同）。依据 parity.md:149/155/242/249/324、executor.md:97。
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md — §5.7 性能表 office@640 行补换代值：2309.5 ms（T5 历史基线）→ 276.224/274.262 ms（BN 修复后）→ 中位 202.8 ms（AB2 §2，inline_intraop=true 臂），并登记融合 arm 的 CPU 比值中位 ≈1.03（old/t6_fusion_arm/REPORT.md §4）⇒ 融合对 CPU 无已确认收益。
- docs/开发手册/ai/neural_network/v3/executor.md — ①§10.1 timeline 条改写为「T1 后仍恒空：抽象已就绪（DX12 resolver 已注册）、缺 v3 profile 侧 sink 适配，attach_rhi_timeline/set_timeline_sink 全仓 0 调用者」，根因=缺 sink 适配非缺抽象；②§10.2 DX12 195.688 ms 标「T5 历史值、已换代」并补当前口径 GPU ≈150 ms（融合 arm 148.544 / 未融合同批 188.420），明写不得相减或重算 0.085×；③§10.3⑤ 基线表新增「当前口径」行；④§10.3⑥① 改为「整网数值口径已登记但阈值未裁定：max_abs ≈3.81e-5，挂账+单次豁免，不是整网门」。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — 落笔前按指令重新 grep 定位（并发写者已使行号漂移，旧锚点失效）。①§9.3 表新增「当前口径」行（融合 arm 148.544、未融合 188.420，195.688 为 T5 历史值不得相减）；②0.085× 段补第⑤点「两端分子分母都是历史值，本页不再用它做结论」；③§11.6 硬承诺下补 T7 折权世代硬约束（世代最先入键、重建后首帧多一次折权上传属预期行为）；④§6 fp16 矩阵表下补「存储路线 A 非 native 路线 B、fp16_here 已对 13 键同口径、fp16_unsupported_nodes 恒 0」。跳过 plan_hash/bitmap/rule_set 行。
- docs/开发手册/ai/neural_network/v3/parity.md — §9.4 整网 max_abs 行下新增「数值豁免登记（挂账 + 单次豁免）」：依据（7 组 CBS + c2f/sppf/det 复合、折叠误差跨组累积、单组门不可加性）、适用范围（仅 office 37→23 一张图、解释器对解释器一次对拍、budget=2/4 两档，不外推）、边界（不构成放宽 C2 单组门、不构成整网门；豁免只适用整网档，逐算子档仍要求位级）。跳过台账值行。
- docs/开发手册/ai/neural_network/v3/acceptance.md — ①§7 第 7 条改写为「融合 arm 缺省关闭 + 整网数值豁免（挂账 + 单次豁免）」并附依据/适用范围/边界；②§0 结论下新增「批次说明（T5/T6/T7 之后）」：T12 批次读数一律为历史值，CPU 2309.5→276→中位 202.8（融合 CPU 无已确认收益）、GPU 195.7→≈150（148.544/188.420）。跳过 :240 台账行。
- docs/开发手册/ai/neural_network/v3/compile.md — ①§2.1 编译选项表补 enable_fusion 行（compile.h:66，缺省 false ⇒ 不跑 P3、未融合 plan 形态与 plan_hash 逐字节不变；true ⇒ 按 FusionRule 折叠 CBS 37→23 并记 plan.fusions）；②§2.x pass_fusion 行补「仅在 enable_fusion=true 时执行」与 has_weight_fold 导致融合计划 hash 不可与未融合互换；③§8 融合数值边界补整网 3.81e-5 豁免结论。**未写「缺省已改 true」**（缺省值由 T9 改）。
- docs/开发手册/ai/neural_network/v3/registry.md — ①FusionRule 行补 weight_fold 字段（registry.h:165，可空，三源权重合成入口，含空/非空语义）；②§4 快照规则第 3 条补 has_weight_fold（0/1，registry.cpp:280，未登记规则恒 0 ⇒ T1–T8 快照不变）；③用途行补「plan_hash 随之变」（canonical_json 含 rule_set_version，exec_plan.cpp:189-193/320-327）。
- docs/开发手册/ai/neural_network/v3/demo.md — ①:523【事实冲突必改】改写为「T6 起零回退：gpu_nodes=37/37 cpu_nodes=0 fallback_total=0，detect_head 不再回退」，旧 #36 回退与 max_abs=3.708e-01 标为 cbs 无 fp16 存储核时读数已作废，并明写该断言只在「有回退」分支生效；②:146 混合精度行补 fp16_unsupported 恒 0 与 fp16_unsupported(cbs) 属历史标签；③:128 CPU 实时臂行补配置不可横比说明。
- docs/开发手册/ai/neural_network/README.md — ①表 1 补 v3 行（41 / 39 / 17，物理清点 include/AI/neural_network/v3 41 个 .h、src/.../v3 39 个 .cpp、v3/ 手册 17 页），合计 106/68/103 → 147/107/120，并加口径注；②表 2 补 5 行 v3 导航（compile/exec_plan/executor/gpu_backend/postprocess）+ 其余 12 页索引；③§10 变更说明追加 2026-12 T8 条目。

## 关键决策
- CPU 190–205 ms 的归属按实测改为「AB2 §2 的 inline_intraop=true 臂、中位 202.8」，不写成「融合 arm 收益」；融合 arm 的 CPU 结论如实登记为「比值中位 ≈1.03、无已确认收益」（出处 old/t6_fusion_arm/REPORT.md §4）。
- compile.md 的 enable_fusion 行删除清单建议的 plan_hash 字面值，改为定性表述，满足硬性排除；缺省值一律写 false，不写「已改 true」（留给 T9）。
- 凡条目必须同时改到 rule_set/plan_hash/bitmap 值才能成文的（batch_norm 条目 2、parity 条目 1、acceptance 条目 3/4、gpu_backend 条目 4），整条跳过并登记留待 T9，不编造新值。
- README 表 1 的 v3 行采用物理清点值 41/39/17（开工早期 shell 可用时实跑所得），而非清单建议的占位「—/—/17」。
- gpu_backend.md 因并发写者导致行号漂移，全部锚点重新 grep 后定位再落笔，不复用 R1 清单旧行号。

## 验证方式与结果
【零改动证明】开工 git status --porcelain = 521 行（与指令给的基线一致，含用户并行改动）。收尾复跑**失败**：沙箱运行器报 `sandbox mode "workspace-write" is requested but no sandbox backend is usable on this host ... windows-acl-run: --temp is not an existing directory: C:\Users\QQ302\AppData\Local\Temp\dsh-fQfrR8`，连试 3 次同错 ⇒ 收尾行数**未能取得**。按「本轮实际改的 .md 文件数 = 14」推算应为 521 + 14 = 535 行（前提：期间无并发写者新增/删除其他文件；R1 检查点已记录本仓存在并发写者，故该推算值仅供参照，不作为实测值）。本轮全部写操作仅限上述 14 份 .md（均已在开工时存在于工作区、均为用户已修改文件），未新增、未删除、未重命名任何文件，未执行 git add/checkout/clean/format。\n\n【硬性排除自查（grep 工具全 docs/*.md）】14 个排除值（680b0be2f26cef6b / aaf06e9a7a6677b5 / dc1972e3b1876bbb / 3438dcde6ccf0240 / 041c8bda42cf7007 / bb0067336ec62d80 / 5952f002b21f1ab6 / 9e329b572655bcbb / 49e728e2a748c095 / 87772fbffb433b0b / 1d023c569bc19417 / 00d2fec441a14819 / 263c9ee4b641ebf6 / 35fc1a0fc5b372a8）合计 44 处命中，逐条比对**全部为改动前既有行**（registry.md:107；compile.md:65；acceptance.md:63/98/102/118/169/184/240；parity.md:151/165/196/246/325/418/481；gpu_backend.md:442-445/487/515/520/594/642；frontend_onnx.md:190/208；frontend_json.md:98/100；executor.md:110/201/319；demo.md:119/143/175/176/388/397/398/510/513/519/520；batch_norm_operator.md:310）。本轮新增文字**零新增**排除值：compile.md 的 enable_fusion 行按指令删去了清单里建议的 `dc1972e3b1876bbb` 字面，改写为「未融合 plan 形态与 plan_hash 口径逐字节不变」。\n\n【源码事实逐条核对（均在落笔前 read/grep 过，非引用清单）】compute_context.h:149-154/158-169/216-231；conv_bn_silu_operator.cpp:418-458/510-517 与 .h:72-88；cbs_shader.h:154-159/241-244 + fp16_select.h:48-90（pick_shader 签名）；conv2d_operator.cpp:163-174/415-441；registry.h:157-167 + registry.cpp:270-284；compile.h:50-67（:66 enable_fusion=false）；advance_generation_for_test 全仓 grep = 2 命中（1 处定义 + 本轮文档自身 1 处），生产调用者 0；test_gpu_dx12_cbs_silu.cpp:305-423（世代失效用例，gen0→gen2 增量=2、misses0+2、重建后零命中）实证文档表述。\n\n【数字出处补正（重要）】清单给的「CPU 190–205 ms（融合 arm）」与「GPU ≈150 ms（融合 arm 148.5）」经查 old/t6_fusion_arm/REPORT.md 与 runs/gpu_f1_1/console.log：148.544 确为融合 arm 的 GPU frame_p50（同批未融合 gpu_f0_2 = 188.420）；但 CPU 侧 190–205 ms 并非融合 arm 读数——融合 arm 的 CPU 比值中位 ≈1.03（cpu_f0_*/cpu_f1_* 各行 p50 302–562 ms），190–205/202.8 实为 AB2 的 `inline_intraop=true` 臂（185.0–238.4、中位 202.8）。故 executor.md / batch_norm_operator.md / acceptance.md / demo.md 四处一律写成「中位 202.8 ms（AB2 §2，inline_intraop=true 臂）」+「融合 arm CPU 比值中位 ≈1.03 ⇒ 融合对 CPU 无已确认收益」，不把 190–205 冒充融合收益，避免编造。\n\n【事实冲突项处置】intraop_scheduler.md:104-107（单向放松 → 83/49 双向）与 demo.md:523（detect_head 回退 → T6 起零回退）两处必改项均已按实测改写，并各自补了「该断言只在有回退分支生效」的限定。\n\n【未构建、未运行任何程序】纯文档任务，无构建/无测试执行；gpu_backend.md 落笔前已按要求重新 grep 定位（旧行号确已漂移：390/396/543 仍在，但清单里的 :484/:512/:517 台账行内容与 R1 记录不一致，故整条跳过）。

## 未完成项
- batch_norm_operator.md 条目 2（:310 plan_hash 两档注）— 留待 T9：必须同时改 5952f002b21f1ab6 / bb0067336ec62d80 才能成文，按硬性排除跳过。
- parity.md 条目 1（§9.4 结构行补融合/非融合/GPU 三组台账值）— 留待 T9：整行由 rule_set/plan_hash/bitmap 值构成。
- acceptance.md 条目 3（:63 台账注）与条目 4（:240 pose ledger 的 rule_set_version=680b0be2f26cef6b）— 留待 T9：均须改台账值；且 R1 遗留风险 1（aaf06e9a7a6677b5 与 5952f002b21f1ab6 矛盾）未核实，不得先改。
- gpu_backend.md 条目 4（:442/:487/:515/:520/:594 三处 plan_hash 台账口径限定）— 留待 T9：需写 49e728e2a748c095 / 263c9ee4b641ebf6 / 5952f002b21f1ab6 / 1d023c569bc19417 / 87772fbffb433b0b / 35fc1a0fc5b372a8 全部排除值。
- tests/ai/neural_network/CMakeLists.txt:2960 的 unsupported⊇{conv_bn_silu} 与 examples/yolov8_demo/run_yolov8.cpp:2158 的 fp16_unsupported(cbs) 标签 — 属源码/测试文件，本轮禁区（只改 docs 与根 README），未处理。
- 顶层 CMakeLists.txt:2960 旧注释的归属更正（实为 tests/ai/neural_network/CMakeLists.txt:2958-2961）— 同上，非文档文件。
- docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md §8.1「T4 恰 4 文件」欠账 — 指令明确不改方案文件。
- 收尾 git status 行数实测 — 沙箱 shell 不可用，未能取得。

## 遗留风险
- 收尾 git status 行数未能取得：沙箱运行器中途失效（windows-acl-run --temp 目录不存在），连试 3 次同错。若父会话需要严格的「增量 == 14」实测证明，需在 shell 恢复后补跑一次 git status --porcelain | Measure-Object -Line，预期 535（= 521 + 14），但存在并发写者干扰的可能。
- R1 遗留风险 1 未解决且本轮按指令回避：rule_set_version 新值 aaf06e9a7a6677b5 与既有未融合台账 5952f002b21f1ab6 在 plan_hash 依赖 rule_set_version 的机制下自相矛盾，T9 重录台账前必须先跑 test_plan_repro / test_pose_e2e 对齐，否则 acceptance.md:240 与 gpu_backend.md:442 仍是错值。
- 本轮只改文档未改源码/测试；cbs-fp16「5 处表述同批进出」中的 2 处代码侧（tests/ai/neural_network/CMakeLists.txt:2960 的 unsupported⊇{conv_bn_silu}、examples/yolov8_demo/run_yolov8.cpp:2158 的 fp16_unsupported(cbs) 标签）仍在旧态，与已翻转的 gpu_executor.cpp / test_gpu_parity_fp16 不一致；本轮文档已注明「历史标签、以字段值为准」缓解，但代码侧不一致仍存。
- README 表 1 合计按 v3 物理清点改为 147/107/120；若既有 15 行统计本身含未收录文件口径差异，合计会随之偏移（原表已有 operators 行 17 vs 物理 18 的既知差异）。

## 下一步建议
T9（融合缺省开）接手时：①先跑 test_plan_repro / test_pose_e2e 取当前 rule_set_version 与未融合 plan_hash，对齐后再整批重录本检查点 unfinished 列出的 5 处台账（batch_norm:310、parity §9.4 结构行、acceptance:63/:240、gpu_backend :442/:487/:515/:520/:594）；②把 CompileOptions::enable_fusion 缺省改 true 后，compile.md:48 与 :94 的「缺省 false」表述须同步翻转；③同批处理代码侧 cbs-fp16 的两处旧表述（tests CMakeLists:2960、run_yolov8.cpp:2158），避免与已翻转的 gpu_executor.cpp / test_gpu_parity_fp16 不一致；④shell 恢复后补跑一次 git status --porcelain 行数，核验本轮增量 == 14。
