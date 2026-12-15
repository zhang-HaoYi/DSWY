# cqglw-taa-v2-rev-draft

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-10-31T14:53:16.082Z
> 会话：session-cea24a6b-4933-4b4c-a0d3-e9d1b75ff5d1
> 路线裁定：T1→T2→T3 严格串行（路线1：T2 金标依赖 T1 编译产物，T3 记录 T1/T2 定稿值），三任务共享最终质量轮

---

## 0. 目标与范围

把 cqglw_taa 分配器 behavior_rev 的 V2 从"与 V1 逐值相同的占位"改为小框体制候选草案：kRevV2Entries 仅两键不同——beta 6.0→4.0、top_boost_gtmin 0.5→0.4，size_select_gamma 明确定案 0（与 V1 同值），其余 22 键逐值同 V1；成员内建默认一字不动（缺省=V1 位级保旧）。金标体系新增显式 V2 臂基线（参数值断言 + FNV/hex 行为金标两遍取值回填），V1 臂与全部 V1 金标原样保留不删不改。手册 §5.9（V2 清单分叉/E3 行改写）、§8.4、§8.x 金标表、h/cpp 注释全量同步，并补写"阶段A=初筛"语义更正（用户点名）。V2 值为草案：训练实测（q_ema 分布、pgrh<1 箱占比、negMax 曲线）后若需在 4.0/5.0、0.4/0.35 间改档，走表值+金标+手册三处同步流程。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 V1/缺省臂位级不变** | 缺省=V1 是位级保旧契约，任何 V1 金标漂移都破坏历史模型可复现性 | 全部既有 V1 金标（test_batch_grad_scale FNV 0xf14b8c5450fc0b08 缺省+显式V1臂、test_yolov8_loss 四 hex 缺省+显式V1臂、test_assigner 缺省≡显式V1 位级）原值通过；成员内建默认初始化器（beta_=6.0f、top_boost_gtmin_=0.5f 等）git diff 零改动 |
| **C2 V2 表差异恰好两键** | V2 与 V1 的行为差异必须可审计、可归因到讨论定的两键，不夹带 | kRevV2Entries 与 kRevV1Entries 的值 diff 仅 {"beta",4.0} 与 {"top_boost_gtmin",0.4} 两行（注释除外）；configure 后 gtmin()==0.4f 且 beta()==4.0f 且 size_select_gamma()==0.0f |
| **C3 版本回环不丢** | V2 模型存盘丢版本=读回退 V1，是最隐蔽的倒退 | 显式 behavior_rev="V2" 的 config serialize→parse→setup→serialize 逐字节回环，读回仍 beta()==4.0f、gtmin()==0.4f、behavior_rev()=="V2" |
| **C4 金标 V2 臂新增、V1 臂不删不改** | V1 是历史基线入口，必须可继续复现；V2 需要自己的独立金标钉住草案行为 | 测试中存在显式 V2 臂新 FNV/hex 金标断言且绿；git diff 中无任何 V1 金标数值删除或改值行 |
| **C5 文档与注释同步** | 手册与源注释是键值事实源，漂移会让下次实验读错 rev 语义 | §5.9 V2 清单含 beta 4.0/top_boost_gtmin 0.4 并标注草案态、E3 行改为「缺省≡V1 钉死 + V2 独立金标」、§8.4 适配口径补 V1 显式行、soft 节含「阶段A=初筛」语义段；h/cpp 中「V2 与 V1 逐值相同/占位」注释全部清除；§8.5 键计数 25/30 复核不变 |
| **C6 task_aligned 不受扰** | behavior_rev 只属 cqglw_taa（E7），task_aligned 键表无此键应继续静默忽略 | task_aligned 相关测试不受影响仍绿；其 4 键表无改动 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| V2 表状态 | 占位≡V1，两表逐值相同（cpp:92-117） | 差异两键：beta 4.0、top_boost_gtmin 0.4（草案） |
| 位级断言现状 | test_assigner 三臂位级 缺省≡显式V1≡V2（~:1400） | 缺省≡V1 位级保留；V2 臂改独立金标（值断言+FNV/hex） |
| 金标现状 | FNV 0xf14b8c5450fc0b08（缺省+显式V1）、test_yolov8_loss 四 hex（缺省+显式V1） | 全部原值保留 + 新增 V2 臂新金标并绿 |
| 测试基线 | 手册 §8.6 记录 248/248 绿 | 受影响套件全绿，用例数只增不减 |
| 手册 | §5.9 记 V2=占位与 V1 逐值相同 | V2 清单分叉 + E3 行改写 + §8.4/§8.x 补 V2 + 阶段A=初筛 段落 |

## 3. 明确不做

- 不执行训练实测（用户侧跑；实测只决定 V2 是否改档，不阻塞本次代码落地）
- 不改分配算法与公式——双向尺寸因子（反向惩罚偏小框）另立实现轮
- 不动其余 22 键与成员内建默认（缺省臂=V1 语义是硬契约）
- 不处理推理侧边缘高置信框（预测侧问题，另案）
- 不删 V1 金标/V1 臂，不提交 git（提交由收尾决定）

## 4. 关键决策

- V2 草案值：beta=4.0（非保守 5.0——negMax→0.1 实证门常开，β 作用于几乎全训练的选样键与 w 折损，需足够降档）；gtmin=0.4（非 0.35——negMax 塌落背书下仍留共享特征抬升余量）
- size_select_gamma=0 定案：单侧因子 min(1,(gt/pred)^γ) 在 pred≤GT 时恒 1，偏小体制下惰性且对偶发大框有边界反偏
- top_boost_negmax/top_boost_ema 不动：negMax→0.1 实证门开早，阶段A 初筛工作正常
- E3 语义演进：由「V1≡V2 逐位相同」改为「缺省≡V1 位级钉死 + V2 独立金标钉死」
- 阶段A=初筛 语义写入手册（用户点名更正）：按 cls 选 topk 废框进得来，soft 相对分层压沉废框梯度→cls 塌落→negMax 降→门开；分层除以 best 是相对的、对偏小体制自适应；阶段A 是筛子不是成长引擎
- 改档流程固定为：kRevV2Entries 表值 + V2 金标 + 手册清单三处同步，缺一不可

## 5. 风险

- 构建/测试遇沙箱或权限拒绝：须按 AGENTS.md 提权重试同一命令，严禁换构建目录/改 ACL/降完整性级别绕行
- 可能遗漏其他 V1≡V2 引用点：需 grep behavior_rev 与 V2 全 tests/docs 核对后逐一适配
- 新金标两遍取值期间测试短暂红，必须同轮闭环回填
- MSVC 构建时长：只构建受影响目标，但质量轮需全量复跑受影响套件
- §8.5 键计数（25/30）不应变化但需复核，防文档漂移

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · cpp/h V2 表改值与注释改写

**路线：** 路线 1
**改动意图：** V2 从占位改草案：仅改 kRevV2Entries 中 beta→4.0、top_boost_gtmin→0.4 两行值，注释改写为「与 V1 差异两键 + 草案态 + 改档三处同步流程」；严禁动成员内建默认初始化器（缺省=V1 位级保旧契约）
**涉及范围：** src/AI/neural_network/training/cqglw_taa_assigner.cpp（kRevV2Entries ~:92-117 + 上方注释 ~:54-57、:91）；include/AI/neural_network/training/cqglw_taa_assigner.h（「V2 与 V1 逐值相同/占位未测试」类注释 ~:251-258、:482-487，grep 定位全量）

**质量门：**

- [ ] 两表值 diff 恰好两键（C2）
- [ ] configure("V2") 后 gtmin()==0.4f、beta()==4.0f、size_select_gamma()==0.0f
- [ ] 成员初始化器与 V1 表零改动（C1）
- [ ] 「逐值相同/占位」注释全部清除

### T2 · 测试金标补 V2 臂（V1 保留）

**路线：** 路线 1
**改动意图：** V1 臂与 V1 金标一律保留不删不改值；新增显式 V2 臂：参数值断言 + FNV/hex 行为金标（两遍取值：占位→构建运行捕获→回填硬编码→重跑绿）；test_assigner 三臂位级拆为 缺省≡V1 位级保留 + V2 独立金标
**涉及范围：** tests/ai/neural_network/ 下 grep behavior_rev 命中的全部测试（已知至少 test_assigner.cpp ~:1400 三臂位级、test_batch_grad_scale（缺省+显式V1 FNV）、test_yolov8_loss.cpp（缺省+显式V1 四 hex），以实际 grep 为准）

**质量门：**

- [ ] V1 金标数值零漂移（C1/C4）
- [ ] V2 臂值断言与新金标断言存在且绿（C4）
- [ ] 版本回环断言：V2 serialize→parse→setup→serialize 逐字节回环（C3）
- [ ] 受影响套件全绿

### T3 · 手册与文档同步

**路线：** 路线 1
**改动意图：** §5.9：V2 现状行改写（不再占位=草案值，实测定型后冻结）+ V2 差异清单（beta 4.0、top_boost_gtmin 0.4 标注）+ E3 行改为「缺省≡V1 钉死 + V2 独立金标」；§8.4 适配口径补显式 V1 行；§8.x 补 V2 金标记录；soft 节补「阶段A=初筛」语义段（按 cls 选 topk 废框进得来→soft 相对分层压沉→cls 塌落→negMax 降→门开；相对分层对偏小体制自适应；筛子非成长引擎）
**涉及范围：** docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md（§5.9 :288-321、§8.4 :470-481、§8.5/§8.6、soft 与权重节）

**质量门：**

- [ ] §5.9 V2 清单含两差异键并标草案态（C5）
- [ ] E3 行改写到位
- [ ] 阶段A=初筛 段落存在且语义准确
- [ ] §8.5 键计数 25/30 复核不变
- [ ] 与 cpp/h 实际值逐项一致

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
