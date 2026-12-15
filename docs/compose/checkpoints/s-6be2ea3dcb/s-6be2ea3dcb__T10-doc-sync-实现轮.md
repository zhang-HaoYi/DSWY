# T10-doc-sync-实现轮

生成时间：2026-11-20T13:26:02.644Z
> 会话：s-6be2ea3dcb

## 本轮目标
文档同步轮：按 T10.2（rhi 通用能力 + C9 回退）之后的真实实现重述方案 §2/§4/§9.3，勾掉 T10.2 门并写证据，写入用户 2026-11-20 五条补充裁定并据此改门措辞，修正 19:48/20:06 批次标签矛盾，收敛 §10 开放项，补齐 T10.0b 证据边界；三份文档锚点 MISMATCH=0 + 语义抽查 ≥8 处。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — 抬头：加「日志 mtime 20:06:48 = 同值复跑覆盖、数值与 19:48 批逐字一致」+ 行号基线增列 T10.2 改动的 5 个 rhi/compute 头；§0 边界表 GL 行改「不扩能力/行为（除 G3 必需签名适配，裁定 a）」、VK 行补「通用 auto 保留 vk 位（裁定 b），AI 侧 excluded 排除」
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §1 门措辞：G1 补「9/9 Passed、其余 21 由 T10.4 补齐」；G3 改 --untracked AI/ 零匹配 + buffer_handle 句柄 + test_rhi 豁免；G4 补 vk 位/排除/fallback_no_vk_throw 已过；G5 改「不含 GL 能力/行为改动（除 buffer_pool 签名适配）+ 理由」；G8 改已落地 4/4 + [CAP] 实测行 + 裁定 d 分级
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — 新增 §1.1「用户 2026-11-20 补充裁定（5 条：a G5 措辞 / b auto 的 vk 位 / c 既有失败豁免 / d 无 DX12 机器分级 / e 验收机型固定，含落点列）」与 §1.2「既有失败豁免证据表」：test_rhi_dx12 2 例（11-15 15:44 LastTest.log :309/:326 X3000 + dx12 README:697）、test_gl_command_batch batch_release_reacquire（10-09 22:42 _p1_cmb_base.log :89-103 逐字相同），并注明与 dense (3,33) 同根因（dx12_shader.h:587）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §2 现状行重述：设备能力（device_info 8 字段 + supports_capability 9 键 + probe_backend(s) + 本机 [CAP] 真值 + 选择日志）、VK（C9 已修逐候选回退 / auto {dx12,vulkan,gl} / preferred {dx12,opengl} / excluded={vulkan} + 选择期 try/catch）、GL（仅签名适配）、rhi 分层（buffer_handle + AI/ 零匹配）、显存计划（query_vram:232 / buffer_pool():192 / stats_summary:162）、探针行加批次时间戳说明
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §4 决策：新增「rhi 回退语义单一实现（select_with_report :421/excluded :437、create_with_fallback :392 保 nullptr 契约、_or_throw :406、auto 顺序 :523、日志 :565/:589）」；显存三路 bullet 由 :181/:141 改 :232/:214/:192 与 buffer_pool.h:162
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §5：R1/R2 改为「已解除/已修（T10.2）」并回写现状锚点与残留（GL 签名适配、test_gl_command_batch:440 适配、vk_buffer_pool 签名保持）；R4 遗留①补既有失败豁免交叉引用；R11 改引 §1.1-d
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §6：T10.0b「证据边界」改为 T10.2 已补跑（ctest 代表 9/9 含 test_gpu_dense 2/2 + 8 定向 target/3 库构建绿），其余约 21 个 test_gpu_* 明列留 T10.4；T10.2 整节改「已完成」：涉及范围换当前行号、9 条门全部勾选并附实跑证据（4/4 CAP、ALL PASSED、AI/ 零匹配、三池 3/3-7/7-9/9、GPU 代表 9/9、memcmp_fail=0 elems=1312416、构建门、GL 不扩、既有失败豁免）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §7 抬头新增「批次标签 vs 文件时间戳」注（mtime 20:06:48、[THRESH]/[SUM] 与 19:48 批逐字一致、不改批次口径）；探针第 1 行补「T10.2 后 device_name/ssbo/vram 已为真值」
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §9 抬头行号基线更新；§9.3 全量重写为 T10.2 之后实现（select_backend :278/:282、build_candidates :516/:523/:538、三工厂 :392/:406/:421/:437/:546、日志 :565/:589、probe :303/:360/:212/:225、C9 来源更正、device.h 8 字段 :50/:53/:55/:61-63/:65/:232/:215、dx12_device :437/:445/:459/:472/:493/:496/:497/:501/:512、buffer_pool :45/:64/:68/:162、compute_context :78/:83/:105/:118/:192/:214/:232、用例与 CMake :50/102/133/171、:121/181/209/242/278、CMakeLists :60/:66/:67）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §10 收敛为 6 项真正未决（T10.3/T10.4 待实施、翻译器是否单开轮、GL 能力补齐路线、性能两干净窗协议、驱动版本登记方式、无 DX12 分级已定但缺真机验证）+ 「已关闭项」5 条清单
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §2.3 skip 段改引裁定 d 分级；§4.2 后加批次标签/文件时间戳注；§8.1③ 补既有失败豁免（test_rhi_dx12 2 例同根因，裁定 c）；§10 第 2 行改「已裁定 d：对拍/bench 硬失败、普通单测 skip(77)」、第 3 行改「已裁定 e：机型+驱动固定、每轮 [BENCH-ENV]、换机重测」；§3.1 表头改「锚点/来源（HEAD=提交基线）」、C9 行改「仅未提交工作树开发态、git log -S 零提交」；§9 skip 段引用改 §10 第 2 行
- docs/开发手册/rhi/device.md — 过期快照最小修补：device_info 表补 max_storage_buffer_size/dedicated_video_memory + T10.2 追加 8 字段（含默认值语义）+ 变更说明；API 表 supports_feature 说明改图形表并新增 supports_capability 行（9 键、非纯虚、未知键 false）

## 关键决策
- 裁定 a（G5 措辞）落点：§1 G5 门改「不含 GL 能力/行为改动（除 buffer_pool 签名适配这一必需项）」并写理由（G3 去 AI 依赖的唯一可行接口适配、GL 能力不纳入 T10）；§0 边界 GL 行、§2 GL/rhi 行、§5 R1 残留、§10 已关闭项同步，§10 原「GL 池 vs G5 字面门」不再作为开放项
- 裁定 b（auto 的 vk 位）落点：§1 G4 门、§2 VK 行、§4 rhi 回退决策、§9.3 三处统一写「通用 RHI auto 保留 C8 会话的 {dx12,vulkan,opengl}（context.h:523）；AI compute 恒 excluded={vulkan}（compute_context.h:78），不受通用 auto 顺序影响」
- 裁定 c（既有失败豁免）落点：新增 §1.2 证据表（11-15 LastTest.log :309/:326 与 10-09 _p1_cmb_base.log :89-103 逐字相同），并在 §1 G3 门、§6 T10.2 勾门、§5 R1/R2/R4、§10 交叉引用；同时锁定「与 dense (3,33) 同根因 = dx12_shader.h:587 就地替换缺陷」并写明「是否单开一轮修翻译器仍是开放项」（§10-2）
- 裁定 d（无 DX12 机器分级）写成可判定门：§1.1-d + §10-6「对拍/bench 类硬失败（非 0 退出）、普通单测 skip(77) 并打印原因」，gpu_backend.md §2.3/§10 第 2 行同口径，替换原「需裁定/暂按 skip」
- 裁定 e（验收机型固定）写成可判定门：§1.1-e + §8 + §10-5「本机 RTX 5060 Laptop + 当前驱动、每轮 [BENCH-ENV] 取证、换机旧数据作废重测」，gpu_backend.md §10 第 3 行同口径
- 批次标签矛盾按「不改批次口径、补说明」处理：文档仍标 19:48 批，但在方案抬头/§7 抬头/§2 探针行与 gpu_backend §4.2 写明文件 mtime 20:06:48 = dense 质量轮同值复跑覆盖、[THRESH]/[SUM] 与 19:48 批逐字一致
- 证据边界按实情措辞：T10.0b 门 3 写「代表用例 ctest 9/9（含 test_gpu_dense 2/2）」而非「ctest -R ^test_gpu_ 9/9」，因质量轮实测为 9 Passed/21 Not Run；其余 21 个 test_gpu_* 明列由 T10.4 补
- 发现并更正一处史实：vk_no_fallback 从未提交（git log -S 零提交），只在并行 C8 会话的未提交工作树存在；gpu_backend §3.1 与方案 §9.3 已改为「仅未提交开发态」，避免把开发态写成 HEAD 基线

## 验证方式与结果
锚点（pwsh docs/compose/tools/check_anchors.ps1 -Root E:\文档\work_space\C++\My_lib）：方案 SCALE=273 OK=273 MISMATCH=0 EMPTY=0 VERDICT=PASS（改前 SCALE=160 MISMATCH=12 EMPTY=2）；gpu_backend.md SCALE=74 OK=74 MISMATCH=0 PASS（改前 75/0）；context.md SCALE=4 PASS；buffer_pool.md SCALE=16 PASS；device.md SCALE=0 PASS（另两项 rhi 文档为顺带复核，未改动）。
语义抽查 17 处（锚点脚本只验 token，均已打开源码逐行确认内容与文档描述相符）：①context.h:278/:282 select_backend 与 priority={dx12,vulkan,opengl}；②context.h:392/:406 两工厂声明；③context.h:421 select_with_report + :437 is_excluded 分支，且实跑 test_rhi_fallback_matrix → ALL PASSED（日志候选链 DirectX12,Vulkan,OpenGL、逐候选原因、or_throw 文案）；④context.h:516/523/538 build_candidates 三种候选链，与实跑日志「preferred chain=directx12,opengl」「auto 不排除时选中 vulkan」一致；⑤context.h:565 log_selection / :589 capability_summary，且实跑打出与文档逐字同形的「设备选择: backend=DirectX12 candidates=[DirectX12,OpenGL] failures=[] caps=adapter=…」；⑥buffer_pool.h:45 buffer_handle/:64 acquire/:68 release/:162 stats_summary；⑦device.h:35/50/53/55/61/62/63/65/215/232，实跑 [CAP] 行「backend=3 name=RTX 5060 feature_level=122 fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248」逐字复现；⑧dx12_device.h:437/445/459/472/493/496/497/501/512 真值实现；⑨compute_context.h:78 excluded={vulkan}、:83 选择期 try、:105/:118 选择日志、:192 buffer_pool()、:214 device_limits()、:232 query_vram；⑩tests/rhi/test_device_caps.cpp:50/102/133/171 四用例名（实跑 4/4 PASSED）；⑪test_rhi_fallback_matrix.cpp:121/181/209/242/278 五段（实跑 ALL PASSED）；⑫CMakeLists.txt:60/:66/:67 注册与 SKIP_RETURN_CODE 77；⑬probe:1640/:1773 skip 串与 exit 77；⑭dx12_shader.h:587 就地 replace + README:697 既有记录；⑮2026-11-15 LastTest.log:309/:326 X3000（3,34）/(3,37) 与 2026-10-09 _p1_cmb_base.log:89-103 actual=0.000000 expected=0.313153；⑯2026-11-20 20:56 LastTest.log 各测试计数（gl_command_batch 8 跑 7 过/GL 池 3/3/dx12 池 7/7/vk 池 9/9/device_caps 4/4/gpu_dense 2/2）；⑰t10_gpu_probe.log mtime=2026-11-20 20:06:48 且 [THRESH] 8.34465e-07/92/6017893、fp16-A 2.32124e-3/176924、fp16-B 2.35534e-3/235888、[SUM] rows=73 OK=69 SKIP=3 N/A=1 hard_failures=0 与 19:48 口径逐字一致。
额外实跑取证：test_device_caps 4/4 PASSED；test_rhi_fallback_matrix ALL PASSED；test_interpreter_vs_v1 → memcmp_fail=0 elems=1312416 EXIT=0；git grep --untracked "AI/" 三个 rhi 树零匹配 exit 1；git show d9425474:include/rhi/context.h 核对 HEAD 基线（Win priority={dx12,opengl}、auto candidates={dx12,opengl}、无 vk_no_fallback），git log -S vk_no_fallback 零提交。
卫生：include/ src/ tests/ 无任何 21:15 之后的写操作（上次修改时间均早于本轮开工），git 工作树仅三份文档被本轮改动（21:23–21:24）。

## 未完成项
- T10.3（V3 GPU 执行器）/ T10.4（13 键对拍 + GPU bench + 其余 21 个 test_gpu_* 构建）未开工
- GLSL→HLSL 翻译器缺陷（dx12_shader.h:587）是否单开一轮修复待用户裁定；修好可解除既有失败豁免并顺带覆盖 attention 4 个调用点
- GL 能力补齐路线（set_frame_count/三队列/多帧在途）未定排期
- 性能两干净窗的具体协议（时长/帧数/黑名单）待 T10.4 前定稿，数据待下次会话取
- 验收驱动版本写进哪份台账未定
- 无 DX12 机器分级已定但 skip 分支仍缺真机验证

## 遗留风险
- 工作树仍有大量并行改动（96+ 行，含未跟踪 vk 目录）；本轮只写 docs，未越界，但若并行会话继续改 rhi/compute 头，§9.3 锚点需再次复核（本轮已把复核基线写进抬头）
- T10.2 的构建/9 个 GPU 代表用例证据来自实现轮/质量轮检查点与 20:56 的 ctest 日志，其中「9/9 代表用例」原始日志已被后续 ctest 覆盖，只剩检查点记录；test_device_caps/test_rhi_fallback_matrix/interpreter_vs_v1/三池计数已由本轮实跑或日志复核
- device.md 为自动生成快照，本轮只补 device_info 新字段与 supports_capability 行（SCALE=0 无锚点），其余 API 表说明仍是生成的泛化文案，未整体重写

## 下一步建议
回父会话（lead）：三份文档（方案 + gpu_backend.md + device.md）已同步到 T10.2 之后口径，锚点全 PASS、语义抽查 17 处、实跑 4 项取证完成；请把「既有失败豁免」「翻译器是否单开轮」与 T10.3 开工排期纳入下一轮裁定。
