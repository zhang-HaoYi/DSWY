# CQGLW_TAA behavior_rev 缺口补齐接续提示词（V1 位级守护显式臂直建）

交出方：DSH 父会话（2026-10-25 22:30，CQGLW_TAA behavior_rev 已交付轮）
基线提交：**c2bbd5ba**（收尾 docs）← e44c3204（质量轮修复）← 4c47b445（实现）← dee3a7f1（restore-point）← c61d9f81（上一份接续提示词 `2026-10-25-cqglw-behavior-rev-handoff-prompt.md`，其 T1–T5 已全部完成）
相关手册：docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md（§5.9 版本锚 / §8.7 本轮基线）、docs/开发手册/ai/neural_network/loss/yolov8_loss.md（§3.2 键表归位口径）
接手前必读：本文件 + 上述两本手册。方案已裁决，不要重新做方案探讨，直接实现。

## 0. 一句话现状

behavior_rev + 键表归位已全量交付并通过两轮质量闭环（15 套件 **260/260 绿**，FNV `0xf14b8c5450fc0b08`、§8.3 四 hex 原值，探针零改动）。本轮只补一件事：**把「V1 位级守护」从"等价推断"升级为"直接金标臂"**——在两个金标套件里各加显式 `behavior_rev="V1"` 的对拍臂，断言 FNV 与四 hex 与缺省臂同值。

## 1. 已裁决（父会话+用户确认，不得改判）

| # | 裁决 |
|---|---|
| D1 | 显式 V1 臂走「**改两个金标文件加臂**」路线（用户 2026-10-25 裁决）：允许修改 `tests/ai/neural_network/test_batch_grad_scale.cpp` 与 `tests/ai/neural_network/test_yolov8_loss.cpp`，**仅允许新增用例**；两文件既有用例代码与金标常量一字不动（这放开了上一轮「tests/** 既有文件不改」对这两个文件的限制，范围仅限本任务） |
| D2 | 播种语义**维持现状**（用户裁决）：仅 `behavior_rev` 显式出现时播种、缺键不播种（手册 §5.9 口径为准）。不得按旧任务书字面「先播种再读 params」重做；A12 等跨 configure 存活用例与 §4.2「缺键不动原值」契约是该裁定的依据 |
| D3 | `config_keys()` 接口形状维持 `const std::vector<AssignerKeySpec>&`（map_only 标志为 serialize 所需） |
| D4 | ultralytics_model_loading.md 章节重编号维持（新 §7，旧 §7/§8 顺延 §8/§9） |
| D5 | 验证口径**只跑 Release**（用户裁决：跑 release）；不跑 Debug |
| D6 | §8.1 历史用例数表不滚动；本轮增量继续记 cqglw_taa_assigner.md §8.7 |
| D7 | V2 仍为空占位、A1/A2 不动（沿用上一轮 E3/E10，未解冻） |

## 2. 硬约束

- **既有金标位级不动**：FNV `0xf14b8c5450fc0b08`、hex `41C81F2E` / `3C51A0B2`（×2 处）/ `41BB3824` 原值；两文件的既有用例断言一字不改（新增臂是**追加**，不是改动）
- 新增臂必须与同文件既有臂**只差一个键**：`behavior_rev="V1"`（其余 params 完全一致，含 assigner_type/scale_sizes/num_classes 等），断言结果与既有臂同值
- 其余 13 个套件文件一律不改（CQGLW 探针契约继续有效：文本逐字节/打印顺序/计数器语义）
- 分配算法、日志文本、状态机时序零触碰（本轮预期**零 src 改动**——若发现必须改 src 才能通过，停下报告，不自行发挥）
- 不新增外部依赖、不新建测试目标、不动 CMake
- 改动前先 git commit 一个 restore-point；改完再提交
- tests/engine/res/models/明日方舟：终末地_祀/ 是用户并行产物，不入库

## 3. 已查证的背景事实（省下重新调研）

事实 1：上一轮的「V1 位级守护」是等价推断链——FNV/hex 金标臂本身就是缺省 rev=V1 臂（原值通过=缺省未变），另有 test_assigner 三臂位级用例（`cqglw_behavior_rev_arms_bitwise_identical` 等，缺省≡显式V1≡V2）。用户要求把推断升级为直接臂，即本轮任务。

事实 2：FNV 金标位置——`test_batch_grad_scale.cpp` 的 `bs1_golden_checksum` 用例（:524 起，断言 `h == 0xf14b8c5450fc0b08ull` 在 :588 附近）；其 mse_bs1 臂 `0x2d49d79615b0ae3d` 是哈希机器旁证。该文件用例数 4。

事实 3：hex 金标位置——`test_yolov8_loss.cpp` 两个用例：`r6_neg_w1_bitwise_unchanged`（total=41C81F2E :943 附近、gv[43]=3C51A0B2 :945 附近）与 `neg_cls_denom_three_states`（t_zero=41BB3824 :1319 附近、g_zero[1]=3C51A0B2 :1321 附近）。行号系质量轮静态核对给出，接手后以 grep 实际为准。该文件用例数 34。

事实 4：显式臂的机制可行性已证——`behavior_rev="V1"` 经 Yolov8Loss::setup → 键表透传 → configure 播种 V1 展开表（逐值 = 内建默认）→ 结果与缺省臂位级相同。上一轮 test_yolov8_config 的 `loss_preset_pins_behavior_rev_v1` 已验证「预设带 rev → 读回 V1」的全链路通。

事实 5：两文件的注册/参数构造惯例各异（loss 侧多用 mid_params/ensure_cqglw_registered 或 ensure_built_in_registered 模式；batch_grad_scale 自建 loss params），新增臂照抄同文件既有臂的构造方式，只加一个键。

事实 4′（上一轮遗留口径）：键表归位后 cqglw 透传白名单 30 键（25 分配器含 behavior_rev + 5 loss 侧），task_aligned 9 键；serialize 回环 behavior_rev 有才写。

## 4. 待实施任务

### T1 · FNV 显式 V1 臂（test_batch_grad_scale.cpp，4 → 5 例）

在 `bs1_golden_checksum` 旁新增一例（命名照文件惯例，如 `bs1_golden_checksum_explicit_v1`）：完全复刻检测臂的场景构造与 loss 参数，**唯一差异 = params 显式加 `behavior_rev` = "V1"**（std::string 型），断言 FNV 同为 `0xf14b8c5450fc0b08`。若同文件结构允许，更省事的写法是把检测臂参数构造抽成局部 lambda 两臂共用——**但不强制**；若抽取会触碰既有用例代码行，则新例独立复制构造，保证既有用例零 diff。

### T2 · hex 显式 V1 臂（test_yolov8_loss.cpp，34 → 35 或 36 例）

对 `r6_neg_w1_bitwise_unchanged` 与 `neg_cls_denom_three_states` 各加一个显式 V1 变体例（或合并为一例断言四处 hex——以文件内惯例与可读性为准，两文件作者风格不同，照抄各自风格）：params 只差 `behavior_rev="V1"`，断言四处 hex 原值（41C81F2E / 3C51A0B2 / 41BB3824 / 3C51A0B2）。

### T3 · 手册与记录同步

- cqglw_taa_assigner.md §8.7：「V1 位级守护口径」行改写——从"等价推断链"改为"直接臂已建：test_batch_grad_scale 显式 V1 臂 FNV 同值 + test_yolov8_loss 显式 V1 臂四 hex 同值 + test_assigner 三臂位级"；同步两文件新用例数与 15 套件新总数。
- CHANGELOG.md：上一段 behavior_rev 的 📊 验证节追加一行（或新开小节）记录显式臂补齐；「📌 挂账」中若有 V1 位级守护相关表述一并收敛。
- CONTEXT.md 里程碑行同步（一句话）。

### T4 · 验证（只跑 Release，D5）

构建 + 跑 15 套件（清单同下），核对：两目标用例数 5 / 36±1（按 T2 合并方式），其余 13 套件数不变（48/55/15/10/9/3/6/38/4/2/11/7/6），总计 = 260 + 新增数；FNV 与四 hex 原值；FAILED 全 0。

## 5. 验证口径（照抄可用）

构建（Release）：

```powershell
cmake --build build --config Release --target test_assigner test_cqglw_taa_targeted `
  test_assigner_multigt_dose test_cqglw_taa_churn_probe test_cqglw_taa_size_select_probe `
  test_cqglw_taa_cand_pool_probe test_yolov8_assign_state test_yolov8_loss_targeted `
  test_yolov8_loss test_batch_grad_scale test_yolov8_soft_probe test_yolov8_loss_multigt_dose `
  test_yolov8_config test_yolov8_ciou_probe test_yolov8_e2e -- /m:8 /nologo /v:m
```

跑（exe 在 build/tests/Release/neural_network/），基线（上一轮实测，本轮前 13 项不变）：

| 套件 | 例数 |
|---|---|
| test_assigner | 48 |
| test_cqglw_taa_targeted | 55 |
| test_assigner_multigt_dose | 15 |
| test_cqglw_taa_churn_probe | 10 |
| test_cqglw_taa_size_select_probe | 9 |
| test_cqglw_taa_cand_pool_probe | 3 |
| test_yolov8_assign_state | 6 |
| test_yolov8_loss_targeted | 38 |
| test_yolov8_loss | 34 → 35/36（T2） |
| test_batch_grad_scale | 4 → 5（T1） |
| test_yolov8_soft_probe | 2 |
| test_yolov8_loss_multigt_dose | 11 |
| test_yolov8_config | 12 |
| test_yolov8_ciou_probe | 7 |
| test_yolov8_e2e | 6 |
| 合计 | 260 → 262/263 |

金标：FNV `0xf14b8c5450fc0b08`；hex `41C81F2E` / `3C51A0B2` / `41BB3824` / `3C51A0B2`（test_yolov8_loss，手册 §8.3）。

## 6. 环境坑（实测踩过，沿用）

- 构建类命令被 BUILD-EXEC-GUARD 拦截：带 `sandbox_permissions`（danger-full-access）+ 中文 justification 重试同一命令，不要换工具绕。
- 文件 CRLF（无 BOM）；edit 工具按原文精确匹配，改动前先 read 到位。
- .git 与 src 目录对脚本写权限可能被拒；git add/commit 需提权。
- test_yolov8_e2e 偶发用例全绿后退出 AV（0xC0000005 竞态）：只看 [ PASSED ] 计数，退出码不作判据。
- 构建产物在 build/tests/<Config>/neural_network/，不在 build/bin。
- 上一轮同款失误警示：编辑工具替换含标题的段落时，old_string 若只含标题行会把标题吞掉——替换后 grep `^## ` 自查。

## 7. 沟通口径

- 用户偏好：先描述问题与改法（机制→证据→代价→验证）再动手；开发手册是唯一规格；改前必须 commit。
- 用 longtask-workflow：本轮范围小（两个测试文件 + 三处文档），单实现轮 + 一轮只读质量审查即可；**每轮结束前写检查点**（{TEMP}/dsh-checkpoints/CQGLW-TAA-v1-arm-gaps-实现轮.md，任务名 ASCII）。
- 交付按「改了什么 / 怎么证明没改行为 / 手册改了哪几节」三段说，别贴大段代码。
- 不引入 D1–D7 之外的任何改动；发现需要动 src 才能通过时停下报告。
