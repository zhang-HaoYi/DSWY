# T5-cpu-wiring-质量轮

生成时间：2026-12-10T12:34:39.677Z
> 会话：s-05f718fc32

## 本轮目标
T5 CPU 侧接线质量轮独立验收：C2 输出级闭环、方案质量门逐条、回归与规范、以及新增「真场景有效像素塌缩」bug 调查；只读不改生产代码/测试源码/手册/方案。

## 变更文件
- 无生产代码/测试源码/手册/方案改动（只读轮）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_00_status_current.log — 本轮开工 git status 快照（550 条）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_01_head_stereo_camera_cpp.log — git show HEAD 原版 stereo_camera.cpp（1240 行）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_02_head_shader_h.log — git show HEAD 原版 shader.h（509 行）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_03_shader_diff_stat.log / 04_shader_diff_hunks.log / 05_shader_bodies_equivalence.log / 06_sad_body_diff.log — SAD/combine/EMA GLSL HEAD↔工作树等价性取证
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_10_c2_debug_run.log / 11_c2_release_run.log — Debug/Release C2 exe 独立实跑原始输出
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_20_ctest_cv_debug.log — Debug 全量 ctest ^test_cv_ 原始输出（13 Passed/3 Disabled/0 failed）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_30_manual_diff.log / 31_source_comment_tokens.log / 32_source_forbidden_precise.log — 手册 diff 与 §3.2 注释 token 扫描
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_33_status_baseline_diff.log — 与 T4 基线快照逐条比对
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_34_census_dispatch_evidence.log — census 合成场实跑读数与场景差异说明
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_40_realscene_collapse_investigation.log / 41_realscene_collapse_addendum.log — 真场景塌缩 bug 首轮与补充实证分析
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\run7_t5q_50_final_verdict.log — 逐项裁定表与最终结论
- 2026-12-10 更正：上述证据日志原误写于 examples/Robot Control/logs/（未经用户授权），经用户裁定「移到别处」已全部迁至 %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\（27 个文件，源目录零残留）；今后证据一律写 %TEMP%，不碰工作区路径。

## 关键决策
- 最终裁定：T5【不放行】。A1-A4、B5-B14 全部形式项通过；唯一决定性阻断项为新增硬项『真实场景有效像素塌缩』（用户两轮实证 bug），属输出级功能回归，推翻 census_enabled 默认 true 可用前提。
- C2 闭环判定：SAD off 路径真正闭环（49152 点容差 0、exit 0、HEAD 复刻语义一致、census 冒烟实跑）；Census on 路径不闭环，C2 不能为 on 背书。
- 方案与实现口径偏差登记：方案 §6 T5 写 5 个 binding（正向 {0,1,2,3,4}），T4 定型着色器实际 4 个 binding（0=left/1=right/2=right_census/3=disp），以实现为准，方案文本需更正（本轮不改方案）。
- A2 边界：测试复刻用的是当前 GLSL 常量而非 HEAD 字符串；独立比对证实 combine/EMA 逐字节相同、SAD 仅 4 行注释差异（GLSL 语句零改动），故容差 0 成立，属『输出级+GLSL 语句级』双重取证。
- A3 _Exit 裁定：可接受（不登记为放行条件）。它只跳过 atexit 链、保留真实 rc 且真空跑强制置 2，未掩盖测试失败；shader_loader 静态析构二次 print 属白名单外 RHI 库缺陷，登记遗留风险。
- 真场景塌缩根因排序：①低纹理区描述子全0→代价面并列→margin=2 剔除 + speckle/LR 二次清空（源码确认+实证）；②唯一性判据方向回读正确、未写反（排除）；③dispatch 漏做/纹理全0（由『s=0 lr=0 全屏噪点』形态与合成场 44275/49152 有效排除）。u0 比 u5 更惨源于 demo 热键只改 SAD 字段、census margin 恒 20 的 UI 脱钩 + 帧间混杂。
- 最小修复集（建议）：hotkey/OSD 联动 census_uniqueness_ratio；margin 默认值真机重扫{0,5,10,20}；修复轮加 census 纹理回读+并列率/有效率日志并核验右目锚点；speckle/LR 联动复测；可选并列时代价保守策略。

## 验证方式与结果
独立复跑：cmake --build build --config Debug/Release --target mylib_CV test_cv_stereo_c2_fallback（零编译错误）；Debug/Release C2 exe 实跑均 2/2 PASSED、49152 点不一致 0、exit 0；Debug 全量 ctest 13 Passed/3 Disabled/0 failed、orb 24.11s、exit 0。源码回读：HEAD 原版/着色器复用 git show 落盘后逐段对照；SAD/combine/EMA GLSL HEAD↔工作树比对（combine/EMA 逐字节相同，SAD 仅注释）；bindings/纹理/LDS/timing/shutdown/默认值逐条核对；手册 diff 62 行逐节读；4 个 C++ 文件注释禁用 token 精确扫描零命中。基线：539→550 条，T5 新增脏改全在白名单/证据目录，对焦专项文件与 R12 禁区零触碰。塌缩 bug：源码确认 UI 脱钩与判据方向正确，用户两轮实证为定性真值；真机数值分布无回读开关，标注『需修复轮实证』。全部证据落 run7_t5q_*.log。

## 未完成项
- 真场景有效像素塌缩 bug 未修复（阻断项）：需修复轮实证 census 描述子/代价分布并定默认值，修复审查后重开质量门。
- 方案 §6 T5 binding 5→4 文本更正（本轮只读未改方案）。
- 5×5/SSBO LDS 降级着色器（T8 前待办）。
- 方案 §7 偏差台账未登记 3×3 块累加、census 5 binding→4 binding 口径（T8/父会话待办）。
- 真机 A/B、端到端 ≤25ms（T7）——本轮按 C11 未取性能基线。
- 运行期 census_enabled 切换无单独用例（C2 两用例分别用独立实例覆盖 off/on）。

## 遗留风险
- 真场景塌缩 bug 未修复：默认 census_uniqueness_ratio=20 在真实低纹理场景致大面积深度无效，阻断 T5 放行。
- UI/参数脱钩：demo 热键 '1' 与 OSD 只显示/切换 SAD 的 uniqueness_ratio，census 路径 margin 恒 20，用户无法关闭剔除。
- LDS 21536 B 超 GL 4.3 规范下限 16384 B，只满足下限的设备走 CPU 回退；5×5/SSBO 降级着色器未实现（T8 前待办），当前不阻塞。
- census_uniqueness_ratio 与 T6 min_cost_margin 的迁移口径需 T6 明确（T5 已在检查点/手册登记待办）。
- off 模式也创建两张 rg32ui census 纹理，显存较 HEAD 多约 8*w*h 字节，T7 需纳入评估。
- 右目瓦片锚点真实遮挡/重复纹理场景未覆盖（T4 R2 遗留），可能加剧代价面并列。
- shader_loader 单例静态析构期二次 print 崩溃（白名单外 RHI 库缺陷），测试用 _Exit 规避。
- 方案 §6 T5 binding 文本与实际不符未更正（本轮只读）。

## 下一步建议
父会话裁定不放行后转修复轮：优先处理真场景塌缩（UI/OSD 联动 census_uniqueness_ratio + margin 默认值真机重扫 + census 纹理回读/并列率日志 + speckle/LR 联动）；修复审查通过后重跑 T5 质量门。顺带在 T8 前完成方案 binding 文本更正与 §7 偏差台账。交接前核对 git status 确认本质量轮除 run7_t5q_* 与检查点外零写入。
