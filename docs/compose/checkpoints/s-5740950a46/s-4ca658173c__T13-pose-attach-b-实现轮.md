# T13-pose-attach-b-实现轮

生成时间：2026-12-05T12:22:19.978Z
> 会话：s-4ca658173c

## 本轮目标
T13-B / A2：由 T13-A 暴露的 IR pose 事实（plan.pose_facts: kpt_channels=9、kpt_shape=[3,3]、head=n37）构造「无 --task 时的通用 kpt head spec」，使 pose 模型不带 --task 也能正常出框 + 3 个关键点、不再逐帧 V3P1001；不改 decode/算子数值、不改 plan_hash、不改文档（T13-D）、不做 T13-C 的 det 子集兜底。

【一、变更文件 + 行号 + 理由】
1) include/AI/neural_network/v3/ir/multitask.h:73-90（只加）：新增 head_spec_from_pose 声明 + 口径注释（通用兜底非草种表；与 --task 差异=--task 把 3*K 通道按物种切成单类单点槽，通用 spec 让每类看到全部 K 个点；错误前缀 V3T1001；不 include compile/exec_plan.h）。
   签名：mylib::result<HeadSpec> head_spec_from_pose(std::int64_t num_classes, std::int64_t kpt_channels, const std::vector<std::int64_t>& kpt_shape, const std::string& head_node);
2) src/AI/neural_network/v3/ir/multitask.cpp:295-353（只加）：实现。6 个确定性校验（num_classes>0、kpt_channels>0、kpt_shape 非空、kpt_shape[0]>0、kpt_channels==3*kpt_shape[0]、head_node 非空，全部 invalid_argument + "V3T1001 pose 事实构造 head spec: …"）；产物 kind="kpt"、branch_node=head_node、num_classes=nc、reg_max=16、branch_depth=1、strides={8,16,32}、embed_dim=0、单结构占位物种 name="pose_facts_all_classes"、keypoints=kpt_shape[0]、crop=false、class_species=vector(nc,0)。不派生草种表、不动既有数值逻辑。
3) examples/yolov8_demo/run_yolov8.cpp:2642-2688（插入）：v3_build_outcome 内、merge_det_kpt 之后（merged.nc 权威可知）构造通用 spec；static 缓存首帧一次；derive_head_layout 自检 lay.kpt_channels == plan.pose_facts.kpt_channels；失败 LOG_ERROR + out.error 返回 false（fail-fast，不静默退回 det-only）。
   :2689 分支判断 `if (shape.multitask && kpt_spec && store)` → `if (shape.multitask && spec && store)`；:2691 传 *spec。
   :3560 附近 take_outcome 调用点 `run_multitask ? &*kpt_spec : nullptr` → `kpt_spec ? &*kpt_spec : nullptr`（防空 optional 解引用）。
4) examples/yolov8_demo/run_yolov8.cpp:3264-3285（改写日志/布尔）：新增 `const bool pose_generic = !kpt_spec.has_value() && plan.pose_facts.present;` 与 `run_multitask = shape.multitask && (kpt_spec.has_value() || pose_generic);`；命中 pose 事实 + 通用 spec 时把原 WARN（含「无 --task 的 pose 通用 spec 属后续任务」）改为 LOG_INFO「spec 来源=通用（由 IR pose 事实构造，nc 取自运行时 det 输出），按多任务七步管线执行」；present=false 的 WARN 原文未动 ⇒ office 路径零日志变化。
5) tests/ai/neural_network/v3/test_multitask_head_spec.cpp:326-375（只加）：DEBUG_TEST(multitask, pose_facts_generic_spec) 覆盖正面构造 + derive 布局（kpt_channels=9、每类 offset=0/channels=9）+ 6 例非法参数报文含 V3T1001。
   未触碰：decode.cpp/算子数值、exec_plan.h/compile.cpp/canonical_json/plan_hash、demo.md 及所有文档、T11 挂账项（raw_merge.h L6/L421、lower.cpp:275-293）。未 commit / 未 git add / 未清理他人改动。

【二、关键决策 + 理由】
D1 构造点选在 v3_build_outcome（merge 之后）而非启动期：唯一权威 nc 是 merge_det_kpt 的 merged.nc（启动期只有 class_names.size()=4，属禁止来源；硬编码 4 亦禁止）。代价是启动期只能登记「将走多任务」，故 D4 单独修 log 口径。
D2 库侧用裸参数而非 PoseFacts 结构：避免 ir 层 include compile/exec_plan.h 造成反向依赖（C3 只加不改）。
D3 通用 spec 用「单物种 keypoints=K + 全类别引用它」表达：直接复用 derive_head_layout 既有口径（每类 class_kpt_offset=0、class_kpt_channels=3K、kpt_channels=3K），不新增数值分支；占位名 pose_facts_all_classes 自证非草种表。
D4 启动期 log 必须与事实一致：命中 pose 事实且有通用 spec 时不得再打「按单任务 det-only」的 WARN；改为 INFO 显式写明 spec 来源=通用、nc 取自运行时 det 输出。
D5 fail-fast 而非静默 det-only（C4）：通用 spec 构造/自检失败即 LOG_ERROR + 返回 false。
D6 用 static 缓存（首帧一次）：demo 进程单模型单 plan；避免逐帧构造/分配（C5）。构造失败也缓存错误串，之后每帧直接 fail-fast，不重复构造。
D7 未新增探针 target：class2 第 2 点的逐位核对改用「同一 raw 校验和 + 布局单测断言」推出结构等价，避免为取证临时改 tests CMakeLists 与新增交付外产物。

【三、验证方式与结果（全部实跑，逐字证据在 build/t14_pose_evidence/t13/t13b_*.log）】
构建：cmake --build build --config Release --target run_yolov8 test_multitask_head_spec t10_pose_prof test_pose_e2e test_v3_acceptance test_parallel_inference --parallel 1（build 工具，未 clean，未传 sandbox_permissions；因 600s 上限分三批完成；无新错误，仅既有 C4244 告警）。产物 run_yolov8.exe=5065216 B。
V1 单测：test_multitask_head_spec 5 tests PASSED（含新用例）。
V2 无 --task（PNG，3 帧）：EXIT=0；`后处理形态推导: 结论=多任务七步管线 依据=命中 IR pose 事实（kpt_channels=9、kpt_shape=[3,3]、head=n37）`；`形态推导命中 IR pose 事实…：spec 来源=通用（由 IR pose 事实构造，nc 取自运行时 det 输出），按多任务七步管线执行`；`通用 pose spec: … merged.nc=4、head=n37、kpt_channels=9、kpt_shape=[3,3]、每类关键点数=3`；2 条记录/帧、裁剪链 trace 4 步、`[V3 multitask] 汇总: 帧=3 n_records 累计=6 n_vetoed 累计=4`；无 V3P1001、无旧 WARN；`入口口径: multitask（plan 推导）`。
V3 带 --task 逐值不变（C2，确定性 npy 输入对齐基线）：grass_a conf=0.969490924 kp=[1166.444825394,742.223959985] kp_conf=0.999986529；grass_b conf=0.854950878 kp=[381.249660764,524.307405828] kp_conf=0.999907613 —— 与 T12/T13-A 基线逐位一致；trace 4 步、帧级计数（targets=0/1/1、vetoed=2/1/1）、n_vetoed 累计=2 均不变。
V4 通用 spec 与 --task 逐位对照：确定性 npy 下两轮 `校验和汇总 最近=0x13011407581550764724` 完全相同（raw 张量逐位相同）；无 --task 的 class1 kp=[1166.444825394,742.223959985] 与带 --task class1 kp **实测逐位相等**（class1↔槽0，窗口 0-2）；class2 在通用 spec 下 s=0 读窗口 0-2（[416.265152633,566.227548213]、vis 2.79e-5）、带 --task 读窗口 3-5（[381.249660764,524.307405828]）⇒ 通用 s=1 与 --task class2 同窗口同逆映射，属结构等价（未单独打印，已在证据里明确区分「实测」与「结构等价」）。
V5 office 无 --task 不变：plan_hash=3438dcde6ccf0240、依据行逐字相同、`[V3 det-only] 汇总 总检出=0`、EXIT=0；归一化 diff 仅剩我的头部两行与线程池亲和性环境抖动 ⇒ 无新增 [V3] 日志。
V6 四门（逐字不变，全部 EXIT=0）：t10_pose_prof plan_hash=105b9b343de0834a、#0 [571200] fnv1a64=ae21d4cf168e96a1 sum=598631.374、#1 [1,9,8400] fnv1a64=fc9c06627d04c0bb sum=15944529.7、failures=0；test_pose_e2e 4 PASSED、5 plan_hash 3438dcde6ccf0240/041c8bda42cf7007/bb0067336ec62d80/9e329b572655bcbb/dc1972e3b1876bbb 全对、T7-POSE 数值逐位一致；test_v3_acceptance plan_identity=041c8bda42cf7007、frame0/1/2 校验和=15335827622202720576、ALL PASSED failures=0；test_parallel_inference 15 PASSED、逐条 memcmp_fail=0（T9 204800/T10 204800/T11 1572864/T12 2097152/T13 27216）。
V7 C5 零损耗：run_yolov8.vcxproj 各配置 PreprocessorDefinitions 不含 MYLIB_V3_E2E_PROFILE；exe 内 merge_raw/post_total/det_decode/decode_nms/pose_crop/MYLIB_V3_E2E_PROFILE 全部 False；UTF8 检索确认新代码在交付 exe 内（'通用 pose spec'/'spec 来源=通用'/'fail-fast，不退回单任务 det-only'/'pose_facts_all_classes' 均 True）；lib 内 head_spec_from_pose 命中 4 处；新增代码只在启动与首帧各执行一次，无逐帧字符串拼接/分配。

【四、未完成项】
U1 class2 第 2 个点（s=1）未用独立探针打印实测值（仅由「同 raw 校验和 + 布局断言」推出结构等价）；若要「逐点实测打印」需临时探针 target，属可选项。
U2 build/t14_pose_evidence/t13/_probe_write.txt（内容 "probe"）删除失败：该目录 ACL 含 Everyone 的 DELETE 拒绝，pwsh 子进程为 Low 完整性，无法删除；需有权限方清理（不影响任何验收）。
U3 证据文件由 write 工具（宿主层）落盘，未用 Copy-Item（pwsh 对 build/ 无写权限）；已确认 7 个 t13b_* 文件存在且 mtime 为写盘时刻。

【五、遗留风险】
R1 语义差异（非数值）：无 --task 时 demo 的 Record 只暴露单点 kp（decode.h gather_keypoint 取本类 slot 第一个点），通用 spec 下该点恒为 s=0（窗口 0-2）。对本模型意味着 grass_b(class2) 取到的是槽 0 通道 ⇒ vis 极低（2.79e-5）⇒ veto low_kp_conf，导致 n_vetoed 累计 4（--task 为 2）。这是「通用 spec 让每类看到全部点、但交付记录只带单点」的口径后果；是否需要在 T13-C/D 引入多点记录或多点选择策略，需用户/后续任务裁决。
R2 通用 spec 的 nc 依赖运行时 det 输出的 merged.nc：若某模型 det 输出与 IR nc 不一致，通用 spec 会按 merged.nc 构造（随后 check_raw_prediction 仍会校验 nc 一致性），行为为 fail-fast 而非静默。
R3 static 缓存假设「进程内单模型单 plan」；demo 现状成立，但若未来同进程切换模型需改为 per-plan 键控（已在注释写明）。
R4 t10_pose_prof 证据是用 --profile-dir 指向 TEMP 跑出的（默认目录对低完整性进程不可写）；四个判定值与 T13-A 逐字相同、golden=(none)，不影响 C1，但严格意义上「命令行参数」与 T13-A 有一处偏差。

【六、下一步建议】
N1 进入 T13-B 质量轮（独立复核）：重点验证 R1 口径取舍（grass_b 单点 s=0 的 veto 后果是否可接受）、V4 的「实测 vs 结构等价」表述是否满足质量门第 2 条。
N2 若用户要求多点逐位实测：T13-C 或质量轮里加临时探针 target（取证后还原 CMakeLists）。
N3 T13-C 做 det 子集兜底时，注意通用 spec 已覆盖「无 --task 的 pose 解码」，不要再重复该路径。
N4 T13-D 同步 demo.md：写明「无 --task 的 pose 走通用 spec（nc 取运行时 det 输出 merged.nc）、Record 仍单点」。

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
（未填写）
