# T13-pose-attach-d-实现轮

生成时间：2026-12-05T14:51:25.356Z
> 会话：s-4ca658173c

## 本轮目标
T13-D（文档与证据）：修正 docs/开发手册/ai/neural_network/v3/demo.md 中 :118/:335/:413 三处（另附 :78 指针、:479 §12 锚点）与 T13-A/B/C 实现不一致的口径；新增「§9.1 pose 模型接入」小节（适用条件 / 两种用法 / 能出什么与不能做什么 / 故障排查 / 验证命令）；整理 build/t14_pose_evidence/t13/ 证据包（README 索引 + REPORT_T13 全链路报告 + 文diff + grep 自检日志）。

## 变更文件
- docs/开发手册/ai/neural_network/v3/demo.md:78 —— §3 `--task` 表行追加「T13 起：pose 图缺省改由 IR pose 事实构造通用 spec（每类 3 点、`class_species` 全 0）而不是零框；逐物种槽位语义仍须给 `--task`（见 §9.1）」；原「缺省不给 ⇒ 不 attach」在 IR pose 事实图上已不成立，属自相矛盾必须消解
- docs/开发手册/ai/neural_network/v3/demo.md:118 —— 判据②「编译后 plan 含 `kpt` 分支节点」改为「plan 暴露的 IR pose 事实（`plan.pose_facts.present`：`kpt_channels=3K`、`kpt_shape={K,3}`、`head_node`，由 matcher 从 pose_head 节点参数读出并搬进计划；det-only 图 `present=false`）」；office 否定结论同步为「IR tasks[] 无 kpt 任务、plan 无 pose 事实、图输出 1 个」；补 ★ 说明原判据因 pose_head canonical 名为 n36/n37 而永不命中、T13-A 起改读事实
- docs/开发手册/ai/neural_network/v3/demo.md:335 —— 同上判据同步，并拆出 head spec 两条来源：带 `--task` 由 IR task 的 head_spec 重建；无 `--task` 但有 pose 事实则由 ``head_spec_from_pose`` 构造通用 spec（num_classes 取运行时 ``merged.nc``、class_species 全 0、每类看到全部 K 点）
- docs/开发手册/ai/neural_network/v3/demo.md:466（原 :413，§11 第 3 条）—— 补无 `--task` 新行为、记录层受既有单点 Record 契约限制每条只带点 0、槽位≠0 类读点 0 可能被 `low_kp_conf` veto（``n_vetoed`` 4 vs 2 是通用口径必然结果不是故障）、要逐物种/多点逐值语义必须提供 `--task`
- docs/开发手册/ai/neural_network/v3/demo.md:479（原 :428，§12 锚点索引）—— demonstrations 锚点同步：``v3_derive_post_shape`` :2299→:2424、``v3_decode_det_only`` :2232→:2309、补 ``v3_run_multitask_derived`` :2462（:336 行内锚点亦同步为 :2424/:2462）
- docs/开发手册/ai/neural_network/v3/demo.md:340-391 —— 新增 `### 9.1 pose 模型接入（T13：IR pose 事实 ⇒ 通用 spec）`：①适用条件段（IR pose_head、kpt_channels=3K>0、实测 9/[3,3]/head=n37、T13 前 V3P1001 早退=静默零框、§14.3/§14.5 计时读数条件的历史时点注记）②两种用法 3 列表③能出什么 + 启动自证日志块④四条局限（单点 Record / 槽≠0 类读点 0 不可横比含 grass_b 两口径实测值 / 必须 --task / nc 取 merged.nc）⑤故障排查 2 列表（启动期 fail-fast / det 子集兜底 WARN / V3P1001 何时还会出现 / 通用 spec 不可构造中止）⑥GATE4 波动运维提示 blockquote⑦三条验证命令（臂1 无 --task / 臂2 带 --task / 臂3 office，均 --frames 3）
- build/t14_pose_evidence/t13/README.md —— 新建 85 行证据索引：约定（探针残留不删）+ §1 T13-A 5 文件 + §2 T13-B 7 文件 + §3 qa/ 12 与 qa2/ 11 文件 + §4 T13-C 4 文件 + §5 qa_c/ 质量轮 + §6 T13-D 4 文件 + §7 最小复现命令
- build/t14_pose_evidence/t13/REPORT_T13.md —— 新建 130 行：问题陈述、A/B/C/D 各轮解决什么、位级四门四值、--task 逐值基线、office 基线、无 --task 新行为与 n_vetoed 4 vs 2 机制、兜底与 fail-fast 三路径原文、C5 零损耗、GATE4 定案（外部/间歇性 + 挂账 P2）、证据落点、遗留
- build/t14_pose_evidence/t13/t13d_doc_diff.log —— 4 处修正逐字「原文→新文」+ 附加 A（§12 锚点）+ 附加 B（§9.1 结构）+ 未改动清单（§14 全部、§14.6 注释、:36/:231/:285 旧锚点）
- build/t14_pose_evidence/t13/t13d_grep_check.log —— CHECK1 禁用词（T13-D 产物 0 命中，唯一命中为 qa/REPORT_T13B_QA.md:115 历史表述）/CHECK2 §9.1 14 关键词/CHECK3 四处落点/CHECK4 围栏 28 偶数闭合 + 表格竖线 4/4/4/4 与 3×4/CHECK5 5 文件名 + 6 关键数字全 True/CHECK6 GATE4 定案口径 4 词全 True

## 关键决策
- §14 计时小节按指令不动，只在新增 §9.1 内以「历史时点注记」说明「无 --task 即 V3P1001 早退」是 T13 采样时的读数条件，避免改写计时数据
- 除指令点名的 :118/:335/:413 三处外，追加 :78（原「缺省不给 ⇒ 不 attach」在 IR pose 事实图上已不成立，留着会与新小节自相矛盾）与 :479 §12 锚点索引（2299→2424、2232→2309、补 2462），均属同一口径链上的必要一致性修正
- D-2 新小节命名为 `### 9.1`（不属于 §9.1 语义分组，而是紧邻 §9 多任务说明之后、§10 之前），标题自带 T13 由来，便于与既有 §5.1 风格一致；目录（L8）只列 §3.1 一类子节，故未改目录
- GATE4 表述依据父代理转达的 T13-C 质量轮定案：写「四门在 T13-C 收口时 4/4 通过」+ 另起一行挂账 P2，并在 §9.1 把波动写成运维提示而非故障；不写「四门全绿」
- REPORT_T13 与 README 保留探针残留文件（_probe_write.txt、qa/_wtest2.txt、qa/_t13bqa_probe.txt、qa2/_qa2_probe.txt）不删除，只在 README 约定段说明其来历与「零命中」结论，避免证据包被当成脏目录误清

## 验证方式与结果
t13d_grep_check.log 全绿：CHECK2 §9.1 14 个要点关键词全 [OK]；CHECK3 四落点 L78/L118/L335/L466 全 [OK]；CHECK4 围栏 28（偶数闭合）、§9.1 表格列数 4/4/4/4 数据行 4/4/3 与表头 3 列一致；CHECK5 抽查 t13c_demo_arms.log、qa2_t13b_gate4_parallel.log、t13a_planhash.log、REPORT_T13B_QA.md、qa_c_run_pi_2.log 全部存在且 README+REPORT 提及，6 个关键数字（105b9b343de0834a、0x13011407581550764724、15335827622202720576、3438dcde6ccf0240、0.999907613、9e52df37f3bf0049）README/REPORT 均 True；CHECK1 全仓 grep「四门」+「全绿」T13-D 产物 0 命中，唯一命中属前序质量轮 report（未改写他人文件）；REPORT §5 现按质量轮定案写「四门 4/4 通过 + 挂账 P2」，README/REPORT 均含「4/4 通过」「外部/间歇性」「P2」「并行重型构建」。文档数字全部可回溯 t13a/t13b/t13c 日志原文。

## 未完成项
- 遗留 1（既有，非本轮）：GATE4 挂账 P2 —— test_parallel_inference 的 V1/V2 逐位断言在高负载/并行重建窗口偶发不稳，建议 T13 后单独立项加固
- 遗留 2（指���约束）：§14 端到端计时小节未改（用户要求不得改其既有数字，如确需修先报告）；§14.3 第 5 条 / §14.5 / §14.6 注释仍记「无 --task 时 V3P1001 早退」，已在 §9.1 用历史时点注记说明，未回改
- 遗留 3：demo.md §12 引用的 check_anchors.ps1 仓库内不存在（既有），本轮只能人工核锚点；§3/:231/:285 三个旧函数锚点仍为 T13 前数值，未在本轮口径修正范围内，建议后续统一锚点体检
- 遗留 4：工作区 demo.md 混有他人未提交改动（git main，禁止 add/commit/清理），无法用 git diff 隔离本轮改动，故以 t13d_doc_diff.log 逐字对照为交付证据；另工作区为全 LF 而 HEAD 为 CRLF（autocrlf 归一，未做 EOL 处理）

## 遗留风险
- 并行会话仍在向 build/t14_pose_evidence/t13/ 追加文件（勘察时 qa_c/ 新增 qa_c_arm1_notask.log 等），README 以「抽查 + 索引」而非逐文件清单维护，若质量轮又追加文件需补索引条目
- qa/REPORT_T13B_QA.md:115 存在历史「四门全绿」表述，本轮按「不改写他人报告」保留；若最终质量轮要求全仓零命中，需由父会话决定是否回改该历史文件
- 行锚点整体漂移风险：本轮 §9.1 使后续章节行号后移 52 行，:78/:118/:335/:466/:479 外的既有行内锚点（:36/:231/:285 等）已过时

## 下一步建议
交父会话做 T13-D 质量轮：按方案 §6 质量门验收（三处改对 / 小节含无 --task 行为 / 证据包与检查点齐全 / 最终质量轮通过），并可复审 README/REPORT 数字出处。
