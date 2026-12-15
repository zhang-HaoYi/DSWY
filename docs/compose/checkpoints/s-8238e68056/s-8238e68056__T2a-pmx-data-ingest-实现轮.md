# T2a-pmx-data-ingest-实现轮

生成时间：2026-11-17T14:25:13.495Z
> 会话：s-8238e68056

## 本轮目标
按 2026-10-27 方案 P-T1（= T2a）把 PMX 解析从「尾部块/顶点扩展整体跳过只计数」改为「全部读字段入库」：顶点追加 UV 与 5 类蒙皮 deform 入库（pmxVertex 保持 36 字节、走平行数组），骨骼/IK、morph（11 类）、显示帧、刚体、关节、软体入库 pmxDocument 新增容器，*_count 口径改为「条目数==容器 size()」，byte_size() 补新容器并重定手算金标，手册 §5.2 由「跳过清单」改「支持清单」，测试金标更新且 ctest 全绿。

## 变更文件
- include/engine/asset/model/pmx_model.h — 新增 P-T1 入库结构（pmxVertexDeform 72B 平行数组元素、pmxBoneIkLink/pmxBoneIk/pmxBone、6 类 pmxMorph*Offset、pmxMorph、pmxDisplayElement/pmxDisplayFrame、pmxRigidBody、pmxJoint、pmxSoftBodyAnchor、pmxSoftBody）；pmxDocument 追加 add_uv_count/add_uv/vertex_deforms/bones/morphs/display_frames/rigid_bodies/joints/soft_bodies；七个 *_count 语义改「条目数（恒==size()）」；头注由 D13 r1 子集改写为 r2/P-T1 口径；pmxVertex 一字未动（D2）
- src/engine/asset/model/pmx_model.cpp — parse_core 顶点段：addUV 改为每组 4 float 读入扁平 add_uv、5 类 deform 改读字段入 vertex_deforms（各分支步进字节数与原 skip 完全一致，min_stride 预检公式与 static_assert(sizeof(pmxVertex)==36) 未动，未知 deform 仍 parse_error）；skip_trailing 改名 parse_tail_blocks 并六块全字段入库（块顺序、骨骼标志/IK 链/morph 类型偏移表/软体 version>=2.05f 门控、_war 停走失败语义逐字不变；morph 偏移数=0 时未知类型仍静默通过与 r1 一致）；软体按「规范 24 字节字段 + 1 字节 reserved」保持现行 25 字节步进（差额登记见结构注）；byte_size() 补 8 个新容器（R1 纯值结构整块 sizeof、R2 含 string 结构按 pmxMaterial 先例逐成员）；+10 条 POD static_assert 钉死布局数值
- tests/engine/test_model_dispatcher.cpp — ⑭ pmx.single_model_load 更新金标 2946163→8672109 并写入手算式注释，新增入库不变量断言（*_count==size、deform 等长、add_uv 长度、deform 分型 16811/19278/21748/1090、morph 26838 偏移、IK 链 6、显示帧元素 419）；⑮ pmx.group_directory_load 金标 3313037→9641659（=Σ5 成员新值）；新增 ⑱ pmx.tail_blocks_ingest（硬红线 5 fixture + 全目录 20 个 .pmx 全量解析、*_count==size、message 回调捕获 _war 断言无「文件尾多余/尾部块不完整」⇒ EOF delta=0 可观测实证 + 对照截断样本证明捕获生效）与 ⑲ pmx.error_semantics_unchanged（未知 deform→parse_error；尾部块截断与未知 morph 类型→_war 停走保核心；oc==0 静默通过）；k_case_total 17→19；新增 war_capture_guard_t RAII 守卫防 DEBUG_ASSERT 抛 fatal_exception 时回调悬挂
- docs/开发手册/engine/asset/model/pmx_model.md — §5.2 「r1 支持子集与跳过清单」改「支持清单（P-T1 入库后）」并登记 *_count 新口径与软体 25/24 步进差额风险；§5.1 步骤⑤⑨、§1 边界 3、§3 类结构（新结构 + P-T1 落地段）、§5.3 恢复表补「未知 morph + 0 偏移」行、§5.5 byte_size 公式补 8 容器 R1/R2 计法与新金标 8672109/9641659 + 量级警示（方案风险 #5）、§6 对照行、§7 FAQ（*_count/byte_size 两条）全部同步
- %TEMP%/dsh-checkpoints/s-8238e68056/T1-baseline-ctest-实现轮.md — 仅更正指定笔误：partial-UI 日志摘录 LNK2001 ×56 → ×57（原始日志 565–621 行共 57 条，与 LNK1120: 57 相等），其余未动

## 关键决策
（无）

## 验证方式与结果
构建：cmake --build build --config Release --target 7 个测试目标 exit 0（期间 2 次 LNK1104 外部并发占用，稍候重试同命令成功，未换目录/未改 ACL，符合 C1）；example model_preview 亦构建成功（零改动，pmxVertex 未变故下游无破损）。ctest：100% tests passed, 0 failed out of 7（Total 75.18s），其中 test_model_dispatcher 19/19（基线 17，+2 新用例，全部在现有目标内，C2）。P-T1 六项质量门逐条：① 5 fixture 全量 parse 成功且 EOF delta=0——测试⑱用 _war 捕获断言 20 个 .pmx 均无「文件尾多余」「尾部块…不完整」，另有独立 Python 探针 %TEMP%\\pmx_probe.py 逐字节复算全部 20 样本 eof=0，并复现旧金标 2946163/3313037 与新金标 8672109/9641659（C++ 实测值与探针值逐一相等，双向互证）；② 各 *_count==容器 size()、vertex_deforms.size()==vertices.size()（⑭⑱ 断言）；③ static_assert(sizeof(pmxVertex)==36) 保持 + min_stride=38+adduv*16 公式未动；④ byte_size 新金标手算式写入测试注释与手册 §5.5，逐项对齐；⑤ 尾部块失败语义不变（⑲：截断/未知 morph → _war 停走、核心内容照常返回成功）；⑥ 未知 deform 类型仍 parse_error（⑲ 断言 message 含「未知变形类型 5」）。手册 §5.2 与代码一致（支持清单、容器名、计法）。git status 91 项 = 基线 87 + 本次 4 文件，无基线外改动；fixture 只读未动；tests/engine/test_context_host.cpp（用户并行编辑）未碰。

## 未完成项
- 软体物理头 25 vs 24 字节差额未裁决：felixjones 规范与独立实现 mmd-rs 均为 24 字节，现行代码固定 25（疑为既有 off-by-one）；按 P-T1/D1「把 c.skip(n) 换成读同样 n 字节」保持 25（读规范 24 字段 + 1 字节 reserved），已登记在 pmxSoftBody 结构注与手册 §5.2——需 2.1 真样本后单独决策（属行为变更，本轮不做，不做顺手修复）
- 软体与 QDEF 字段无真样本验证（全部 fixture 均为 PMX 2.0，方案风险 #6 口径如实标注）
- 未知 morph 类型 + 偏移数=0 的条目会以 type 原样入库（与 r1 静默通过语义一致），消费方需自行判 type<=10；手册 §5.3 已注
- 构建期间 2 次 LNK1104（外部工作流并发占用 build 输出）：均为环境性冲突，稍候重试同命令成功，非代码问题
- 临时探针 %TEMP%\pmx_probe.py 与 %TEMP%\pmx_probe_out.json 保留在系统临时目录供质量轮复算（不在仓库内，未入提交）

## 遗留风险
（无）

## 下一步建议
交 T2a 质量轮只读验收（P-T1 六项质量门 + T2a 质量门逐条：验收项打勾、pmxDocument 容器、跳过计数口径、byte_size 手算金标、手册 §5.2、ctest 全绿、新用例在现有目标内）；通过后进入 T2b（=P-T2 rhi 多贴图绑定）。建议质量轮复跑 %TEMP%\\pmx_probe.py 与 ctest 作独立复核。
