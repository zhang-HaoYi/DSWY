# T8-docs-sync-quality-round-质量轮

生成时间：2026-12-10T10:33:43.172Z
> 会话：s-6e661c47ed

## 本轮目标
对 T8-docs-sync（仅文档改动，14 份 .md）做独立只读验收：逐项回读源码原文，核对 compute_context generation API、cbs fold_cache、cbs_shader fp16 常量名、intraop_scheduler §5.1 83/49/144 出处、demo.md:523 零回退断言、parity/acceptance 3.81e-5 挂账口径、README 表 1 物理清点 41/39/17 与 147/107/120、T8 挂账项是否被 T9 补齐、14 个硬性排除值是否存在无出处/自相矛盾数值、以及是否残留改动前错述与新述并存（尤其 195.688 ms / 0.085×）。

## 变更文件
- 检查点：T8-docs-sync 质量轮开始，只读验收 14 份文档 + 回读源码基准
- 将逐一核对必查项 1-10，每项回读源码原文而非文档互证

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- T9 已改动同一批文档台账数字，需区分 T8 结构性表述与 T9 台账换代
- 只读约束：不得构建/运行/修改文件

## 下一步建议
（未填写）

---

# T8-docs-sync-quality-round-质量轮

生成时间：2026-12-10T10:53:52.294Z
> 会话：s-6e661c47ed

## 本轮目标
只读验收 T8-docs-sync 的 14 份 .md：逐项回读源码原文核对结构性表述（generation API / fold_cache 世代入键 / cbs fp16 常量名与流程 / 83·49·144 方向性 / demo 零回退 / 3.81e-5 挂账口径 / README 表 1 物理清点 / T8 挂账项由 T9 补齐情况 / 14 个排除值冲突面），只判 T8 落笔的结构性表述，不判 T9 换掉的台账数字。

## 变更文件
- 结论：未通过（2 处必改 + 3 处建议）
- 必改 1：compile.md:197 把 ≈3.81e-5 写成「整网口径的现行结论」，与 parity.md:311/313、acceptance.md:181、executor.md:351 的「T9 批实测 1.90735e-05；3.81e-5 为历史批、跨批不可相减」直接冲突，且缺「只适用整网档、逐算子档仍要求位级」边界
- 必改 2：compute_context.md:88-89 与错误表 :245-247 仍写 select_best_backend()/context_factory::create(bt)/「没有可用的 GPU 后端」/「创建上下文失败」/「上下文初始化失败」，源码（compute_context.h:74-155）实为 select_with_report + 捕获异常 + 「指定/自动后端均不可用（含回退）」，与同段头「与实现一致」自相矛盾（既有错述，T8 在该段落笔时未纠正）
- 建议 1：compute_context.md:237 把 advance_generation_for_test 的举例指向 test_gpu_dx12_cbs_silu.cpp 世代失效用例，但该用例实际走真实 shutdown→initialize（全仓 0 调用该钩子）
- 建议 2：executor.md:265 / gpu_backend.md:401 称 set_timeline_sink() 全仓 0 调用者，实际 profile_layer.cpp:639 有 1 处内部调用（真正 0 外部调用的是 attach_rhi_timeline）
- 建议 3：intraop_scheduler.md:108 与 :103-104 重复「work_units 逐字不变」；cbs_shader.md:51/95 的「13 个 uint」沿用源码注释口径，而 HLSL cbuffer 实际声明 0..15 共 16 槽

## 关键决策
- 以源码为唯一事实源逐项回读（compute_context.h/.cpp、conv_bn_silu_operator.h/.cpp、cbs_shader.h、fp16_select.h、gpu_executor.cpp、conv2d_operator.cpp、test_gpu_dx12_cbs_silu.cpp、test_gpu_parity_fallback.cpp、test_gpu_parity_fp16.cpp、test_pose_e2e.cpp、test_frontend_json.cpp、compile.h、run_yolov8.cpp、bench_inference_v1v2.cpp）
- 144 组合 83 更松/49 更紧独立复算成立：Hout,Wout∈{4,5,7,8,10,12,13,20,40,64,80,160} 取 new=floor(S/16)+S%16 与 old=Hout 比较 ⇒ 83/49/12(持平)=144，与 T4 QA 检查点 B7 枚举一致
- README 表 1 物理清点实测 41 个 .h / 39 个 .cpp（39 个全部在 src/AI/neural_network/CMakeLists.txt 收录，缺 0）/ 17 页 .md；三列合计与原 15 行相加得 147/107/120，且旧合计 106/68/103 自洽
- 台账值换代（994217e5d4df800d / f8efbc7059e7284a / a2065fe544f6ef8f / 8a4c6bbd819af8ed / 35fc1a0fc5b372a8）经 test_pose_e2e.cpp:99-104 常量与 T9 检查点 S3/S4 实跑记录核实，属授权换代，不计入 T8 缺陷
- aaf06e9a7a6677b5 已从手册全文消失（0 命中），R1 遗留风险 1 的「与 5952f002b21f1ab6 矛盾」在文档面已消解（bench 侧仅 MYLIB_V3_FUSION=1 才注册融合规则，bench 两档与融合 arm 属不同注册表，本就不矛盾）

## 验证方式与结果
只读复核：git status --porcelain 收尾 533 行 = 开工 533 行（零写入）；未运行任何程序、未构建、未 add/checkout/clean/format；所有判断均由 read/grep/glob + git show/diff 得出。

## 未完成项
（无）

## 遗留风险
- compile.md:197 的 3.81e-5「现行结论」是 T8 落笔、T9 未同步的跨页数值冲突，若不修，读者会以为整网当前仍在 3.8e-5 档
- compute_context.md 的 initialize 流程 2/3 步与错误消息表属既有错述（不在 T8 diff 内），但 T8 在同段落加了第 8 步并保留「（与实现一致）」的段头声明，等于为错述背书
- cbs_shader.md 的「13 个 uint」沿用源码注释，源码注释与 HLSL 实际 16 槽声明本身不一致，属源码头注释的既有不精确，T8 忠实转写未放大
- 本次只读验收未构建、未运行任何程序，故「代码实跑值」一律以上游 T4/T6/T9 检查点与仓内日志为据，未独立复跑

## 下一步建议
修复轮：①改 compile.md:197 为 T9 批 1.90735e-05（≤2e-5）+ 历史批 3.81e-5 + 只适用整网档/逐算子档仍位级；②改 compute_context.md:88-89 与 :245-247 为 select_with_report 实际流程与实际错误文案；③三处建议项按可选修。
