# CQGLW_TAA `behavior_rev` V2 草案接续提示词（小框体制改值 + V2 金标基线）

> 交出方：DSH 父会话（2026-10-31 23:15，CQGLW_TAA 小框体制整改线）
> 基线提交：`db5271aa`（智能体预设框架 T1–T9 收口）
> 方案文件：`docs/compose/plans/2026-10-31-cqglw-taa-v2-rev-draft.md`（已定稿，含约束/基线/任务分解）
> 相关手册：`docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md`（§5.9 rev / §8.4 适配 / §8.5 键计数 / §8.6 基线）
> **接手前必读**：本文件 + 方案文件 + 上述手册。**方案已裁决，不要重新做方案探讨，直接实现。**
> 长程模式：接续会话先 `longrun {"action":"adopt","file":"docs/compose/plans/2026-10-31-cqglw-taa-v2-rev-draft.md"}` 认领方案，**不要重新 plan**（重复 plan 会分叉出第二份文件）。

---

## 0. 一句话现状

用户实测推翻了 R1 的体制假设：**模型预测的框普遍偏小**（样片 val_epoch_40：红框明显小于绿框 GT 且基本居中），且训练侧废框 cls negMax 很快跌到 0.1（阶段A 初筛工作正常）。上一轮讨论已把 V2 从"占位"裁决为**小框体制候选草案**，本轮要做的：

> ① `kRevV2Entries` 写入草案值（两键与 V1 不同）→ ② 金标体系新增显式 V2 臂基线（**V1 臂与 V1 金标一条不删**）→ ③ 手册全量同步 + 阶段A=初筛 语义更正。

V2 是**草案**：用户后续训练实测（q_ema 分布 / pgrh<1 箱 / negMax 曲线）后可能在 4.0↔5.0、0.4↔0.35 间改档，改档流程 = 表值 + V2 金标 + 手册清单三处同步。

---

## 1. 已裁决（父会话与用户确认，**不得改判**）

| # | 裁决 |
|---|---|
| D1 | **V2 草案值**：`beta` 6.0→**4.0**、`top_boost_gtmin` 0.5→**0.4**，其余 23 键逐值同 V1（含 `size_select_gamma` 保持 0.0） |
| D2 | **成员内建默认一字不动**（`beta_=6.0f`、`top_boost_gtmin_=0.5f` 等初始化器零改动）——缺省臂=V1 位级保旧是硬契约，只改 rev 表不改内建 |
| D3 | **金标策略**：V1 臂（缺省 + 显式 V1）与全部 V1 金标原样保留不删不改值；新增显式 V2 臂：参数值断言 + FNV/hex 行为金标（两遍取值：占位→构建运行捕获→回填硬编码→重跑绿） |
| D4 | **E3 语义演进**：由「V1≡V2 逐位相同（测试钉死）」改为「**缺省≡V1 位级钉死 + V2 独立金标钉死**」；test_assigner 三臂位级断言（缺省≡显式V1≡V2）据此拆分 |
| D5 | **先测再定**：V2=草案不冻结；实测判据 = q_ema 分布（是否常年 0.3-0.5 徘徊）、pgrh `<1` 箱占比、negMax 曲线；改档只动 D1 两键，走三处同步 |
| D6 | **size_select_gamma=0 定案**：实现是单侧因子 `f=min(1,(gt_area/pred_area)^γ)`，pred≤GT 时 f≡1 提前返回——偏小体制下正 γ 惰性（乘一排 1）且有边界反偏（偶发大框被压到小框之下，固化偏小）。R1 立项前提（apple 密集图 pred 过大 4×/12×）与当前体制相反，**那把刀只切"过大"**。想反向惩罚偏小框 = 公式改动（单侧→双向），**另立任务，不进 V2** |
| D7 | `top_boost_negmax`/`top_boost_ema` 不动：negMax→0.1 实证门开得早，阶段A 初筛在用户体制下工作正常 |
| D8 | **阶段A=初筛 语义写入手册**（用户点名更正，措辞见 §4 T3）：阶段A 按 cls score 选 topk（废框进得来），soft 用**相对分层 IoU** `(iou/best)^γ×best` 压沉废框梯度 → 废框 cls 很快跌落 → negMax EMA 降 → 门开进阶段B；分层除以 best 是**相对的**，对全体偏小/偏大体制自适应；**阶段A 是筛子，不是成长引擎**。此前父会话把"best 锚 soft=自身 IoU ⇒ 小框 t 小"当作小框长不大的机制，是误解，本次一并纠正 |
| D9 | 边缘高置信框（样片右上 87-98% 打在白边/背景）是**推理/预测侧**问题（NMS/padding 之类），不在本轮范围 |
| D10 | 机制定位（写进讨论记录，不改代码）：box/DFL 回归损失权重 = **w_geo**（居中框 ≈0.9-1.0，V1 本就满额），soft 只调 cls 目标 t=soft×w；偏小体制的增长瓶颈在"中等 IoU 的好框进不了顶升通道"——β 降档让它进得来（阶段B 门常开 ⇒ 选样键 q_align ∝ iou^β 与 w 折损作用于几乎全训练，β 是主杠杆），gtmin 降档让它进来后拿到不稀释的路径1 权重 |

---

## 2. 硬约束

- **V1 位级保旧**：缺省与显式 `"V1"` 两臂全部既有金标原值通过——FNV `0xf14b8c5450fc0b08`（test_batch_grad_scale 缺省+显式V1）、§8.3 四 hex（`41C81F2E` / `3C51A0B2` / `41BB3824` / `3C51A0B2`，test_yolov8_loss 缺省+显式V1）、test_assigner 缺省≡显式V1 位级
- **两表值 diff 恰好两键**：`kRevV2Entries` 与 `kRevV1Entries` 仅 `{beta, 4.0}`、`{top_boost_gtmin, 0.4}` 两行值不同（注释除外）
- **版本回环不丢**：显式 `behavior_rev="V2"` 的 config serialize→parse→setup→serialize 逐字节回环，读回仍 `beta()==4.0f`、`gtmin()==0.4f`、`behavior_rev()=="V2"`（丢版本=读回退 V1，最隐蔽的倒退）
- **分配算法、日志文本、状态机时序一字不动**：本轮只动 rev 表值、测试断言、注释、手册
- task_aligned 键表无 `behavior_rev` ⇒ 静默忽略语义不变，其测试不受影响
- 每次改动前 commit restore-point；`tests/engine/res/models/`（47 MB）不入库
- 不碰用户并行改动（见 §6 基线清单）

---

## 3. 已查证的背景事实（省下重新调研）

**事实 1：单侧因子实现**。`src/AI/neural_network/training/cqglw_taa_assigner.cpp:363-371` `size_select_factor`：`r = gt_area/pred_area`，`r >= 1.0f`（pred≤GT）**提前返回 f=1**，只有 pred>GT 才进 `pow(r, γ)`。调用点 `:995-996`（阶段A）、`:1034-1035`（阶段B）均在 `size_select_gamma_>0` 时才乘。

**事实 2：V2 占位现状**。`kRevV1Entries` cpp:63-89、`kRevV2Entries` cpp:92-117，两表逐值相同。"与 V1 逐值相同/占位未测试"注释散布：cpp:54-57、cpp:91、h:251-258（behavior_rev 成员注释）、h:482-487。改值时这些注释**全部**要改写（grep `逐值相同` + `占位` + `V2` 定位）。

**事实 3：既有测试锚点**。test_assigner.cpp ~:1400 三臂位级比较（含 `size_select_gamma()` 等逐参数相等断言）、~:1464 键名清单数组；test_batch_grad_scale 缺省+显式 V1 双臂 FNV；test_yolov8_loss 显式 V1 臂四 hex；test_yolov8_config.cpp:415 roundtrip 等价断言。凡断言"V1≡V2"的地方按 D4 拆分，凡断言 V1 自身等价的一律不动。

**事实 4：手册锚点**。§5.9 :288-321（V1 展开清单 :307-319、E3 行 :303）；§8.4 :470-481 适配口径表；§8.5 :483-491 键计数（25/30，本轮**不改键数**只改值，复核即可）；§8.6 :493+ 验证基线。

**事实 5：机制事实链**（讨论定案，供文档引用）。门开早（negMax→0.1）⇒ 阶段B 覆盖几乎全训练 ⇒ 选样键全程 q_align ∝ align ∝ iou^β；中等 IoU 增长锚在 β=6 下键与 w 折损被 ^6 压扁（0.5 vs 0.6 的 IoU 差 = 3× 键差）。box/DFL 权重=w_geo 不受 soft 影响（h:138-140 stop-gradient 节，消费点 :573/:606/:661 一带）。

**事实 6：探针存档**。`build/qa_r1r2_out/test_cqglw_taa_cand_pool_probe.out.txt`（合成 pred 三臂：γ=0.5 时 mixed 5/5、ideal 5/5、pathological 4/5；γ=1.0 时 pathological 0/5）与 `test_cqglw_taa_size_select_probe.out.txt`（9/9 绿，γ=0 FNV 双臂=HEAD 基线）是 R1 的证据链存档——**只作"R1 只切过大"的背景，不驱动 V2 取值**，探针源码不改。

---

## 4. 待实施任务（串行 T1→T2→T3，详见方案文件 tasks 字段）

### T1 · cpp/h V2 表改值与注释改写

1. `kRevV2Entries`（cpp:92-117）两行改值：`{"beta", 0, 4.0, ...}`、`{"top_boost_gtmin", 0, 0.4, ...}`。
2. cpp:91 注释改写："V2 占位记录：与 V1 逐值相同（未测试…）" → 记录差异两键、草案态、改档三处同步流程、依据（D1/D10 一句话）。
3. h:251-258、h:482-487 及其余"V2 与 V1 逐值相同/占位未测试"注释全量改写（grep 定位，别漏）。
4. **严禁**动成员初始化器、V1 表、configure 校验逻辑、算法代码。

### T2 · 测试金标补 V2 臂（V1 保留）

1. grep `behavior_rev` + `V2` 全 `tests/` 核对引用点（已知三处，见事实 3，以实际 grep 为准，别遗漏）。
2. test_assigner：三臂位级拆为「缺省≡显式V1 位级保留」+「显式V2 参数值断言（`beta()==4.0f`、`gtmin()==0.4f`、`size_select_gamma()==0.0f`）」。
3. test_batch_grad_scale / test_yolov8_loss：各加显式 V2 臂，FNV/hex **两遍取值**——先写占位断言 → 构建运行 → 从输出捕获真实值 → 回填硬编码 → 重跑绿。V1 臂一字不动。
4. 回环断言：V2 serialize→parse→setup→serialize 逐字节回环且值保持（可复用既有回环用例模式）。

### T3 · 手册同步

1. §5.9：V2 现状行（:303）改写（不再占位=草案值，实测定型后冻结）；V1 清单旁新增 **V2 差异标注**（beta 4.0、top_boost_gtmin 0.4 两行标注，其余同 V1）；E3 相关表述改「缺省≡V1 钉死 + V2 独立金标钉死」。
2. §8.4 适配口径表补一行：测 V1 旧行为用显式 `behavior_rev="V1"`（或缺省）。
3. §8.x 基线记录补 V2 臂新金标值（T2 回填后的实际值）。
4. **阶段A=初筛 语义段**（D8）：补进 soft 与权重相关小节，措辞以 D8 行为准——这是用户点名的更正，必须落。
5. §8.5 键计数 25/30 复核不变（只改值不改键）。

---

## 5. 验证口径（照抄可用）

构建（多配置 VS，Release；**先 commit restore-point**）：

```powershell
cmake --build build --config Release --target test_assigner test_cqglw_taa_targeted `
  test_assigner_multigt_dose test_cqglw_taa_churn_probe test_cqglw_taa_size_select_probe `
  test_cqglw_taa_cand_pool_probe test_yolov8_assign_state test_yolov8_loss_targeted `
  test_yolov8_loss test_batch_grad_scale test_yolov8_soft_probe test_yolov8_loss_multigt_dose `
  test_yolov8_config test_yolov8_ciou_probe test_yolov8_e2e -- /m:8 /nologo /v:m
```

跑（exe 在 `build/tests/Release/neural_network/`），基线 15 套件 **248 例**（手册 §8.6）：

| 套件 | 例数 |
|---|---|
| test_assigner | 40 |
| test_cqglw_taa_targeted | 55 |
| test_assigner_multigt_dose | 15 |
| test_cqglw_taa_churn_probe | 10 |
| test_cqglw_taa_size_select_probe | 9 |
| test_cqglw_taa_cand_pool_probe | 3 |
| test_yolov8_assign_state | 6 |
| test_yolov8_loss_targeted | 38 |
| test_yolov8_loss | 34 |
| test_batch_grad_scale | 4 |
| test_yolov8_soft_probe | 2 |
| test_yolov8_loss_multigt_dose | 11 |
| test_yolov8_config | 8 |
| test_yolov8_ciou_probe | 7 |
| test_yolov8_e2e | 6 |
| **合计** | **248**（本轮只增不减） |

金标：V1 臂 FNV `0xf14b8c5450fc0b08` + hex `41C81F2E` / `3C51A0B2` / `41BB3824` / `3C51A0B2` 原值通过；V2 臂新金标由两遍取值产生并记录进手册。

---

## 6. 环境坑（都是实测踩过的）

1. **【本轮新坑】pwsh 沙箱 workspace-write 模式整体不可用**：runner 报 `windows-acl-run: --temp is not an existing directory: C:\Users\QQ302\AppData\Local\Temp\dsh-v0H6oY`，只读命令（如 `git status`）也一样。**一切 shell 命令必须带 `sandbox_permissions: danger-full-access` + 中文 justification 重试同一条命令**。这是 host 级 runner 故障，不要尝试"自行修复"（改 Temp 路径/建目录/换工具绕），按全局约束提权即可；提权仍失败就停下向用户报告。
2. **构建类命令另受 `BUILD-EXEC-GUARD` 拦截**：命令文本含 `build`/`cmake`/可执行路径会被拦，同样用 danger-full-access 重试**同一条**命令，不要换工具绕。
3. `.git` 与部分源码目录对 pwsh 写权限被拒：`edit`/`write` 工具可写；`git add/commit` 需提权。
4. 文件是 **CRLF（无 BOM）**；`edit` 按原文精确匹配，改前先 `read` 到位。
5. `test_yolov8_e2e` 偶发**用例全绿后**退出 AV（0xC0000005 线程池×日志竞态）。**只看 `[  PASSED  ]` 计数，退出码不作判据**。
6. 构建产物在 `build/tests/<Config>/neural_network/`，不在 `build/bin`。
7. `tests/engine/res/models/`（47 MB）不入库：`git add -A -- . ':(exclude)tests/engine/res/models'`。

**开工基线（2026-10-31 23:00 git status，用户并行工作区，一律不碰）**：

```
 M docs/compose/plans/2026-10-27-t9-handoff-prompt.md   ← 用户并行改动
?? docs/compose/plans/2026-10-27-cpu-bf16-accel.md      ← 用户并行产物
?? docs/compose/plans/2026-10-27-cpu-bf16-handoff-prompt.md
?? docs/开发手册/rhi/                                    ← 用户并行产物
?? docs/compose/plans/2026-10-31-cqglw-taa-v2-rev-draft.md   ← 本任务方案
```

提交时只暂存本任务路径（cqglw_taa 源/头/测试/手册/本提示词），message 概述全部变更。

---

## 7. 沟通口径

- 用户偏好：机制 → 证据 → 代价 → 验证，再动手；**开发手册是唯一规格**；改前 commit restore-point。
- 用户已纠正过一次认知（阶段A=初筛，D8），文档必须落这条更正；不要再把阶段A soft 当成长引擎论述。
- 交付按「改了什么 / 怎么证明 V1 没动 / 手册改了哪几节 + V2 新金标值」四段说，别贴大段代码。
- V2 是草案不是冻结：提醒用户实测判据（q_ema 分布 / pgrh<1 箱 / negMax 曲线）与改档三处同步流程。
- 流程：实现轮与质量轮用 subagent 派发（父会话不自己长程实现）；每轮结束 `longrun {"action":"checkpoint",...}`；质量轮只信其结论。
