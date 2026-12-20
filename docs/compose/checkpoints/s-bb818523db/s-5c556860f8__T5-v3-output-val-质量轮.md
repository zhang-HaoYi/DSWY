# T5-v3-output-val-质量轮

生成时间：2026-12-20T02:00:27.628Z
> 会话：s-5c556860f8

## 本轮目标
闭环 T5 质量门遗留未核项：artifacts.cpp 到期门/best 回退、val_available/evaluate_val=false 边界、train.md §13.20/§13.21/demo.md、T4 四文档未改、T5 diff/C5、git diff --check；确认全部通过后才进 T6

## 变更文件
- 父会话代录：补核结论来自两个只读子代理（t5-code-review、t5-docs-review），未改任何源码/文档/测试/证据
- artifacts.cpp:76-81 val_due 门 + :87-102 best 判定：val_available&&has_val 才用 val_loss；未到期不更新；val_available=false 回退 train_loss
- 边界澄清：evaluate_val=false ⇒ trainer.cpp:757 val_indices_ 恒空 ⇒ val_available=false ⇒ best 回退 train_loss；原担忧场景不成立，注释/语义均无需改
- train.md §13.20 四项勘误全部落地、§13.20 锚点(:2033)保留、§13.21 存在且与代码一致；demo.md 一致
- T4 四文档仅含 T4 勘误无 T5 新增；T5 diff 10 文件全在允许路径无 v1/无 C5 越界
- git diff --check 全仓有 trailing whitespace 但全在 tests/rhi/test_rhi_dx12.cpp（并行既有改动），T5 允许路径专项 exit=0

## 关键决策
（无）

## 验证方式与结果
两个独立只读子代理按 file:line 证据核验，5 类补核项全部 PASS；T5 质量门遗留未核项全部闭环。边界项由「需澄清」裁定为非阻塞（前提不成立：evaluate_val=false 时 val_indices_ 恒空）。未重跑 ctest/C1/C2（已由 t5-quality-2 第二 Turbo 稳定窗完成：ctest 13/13、batch8 中位 117.264≤125、batch10 中位 122.168≤196.062）。

## 未完成项
- T6 验证指标表（P/R/mAP50/mAP50-95）未实现
- T7 最终质量轮与优化机会汇总未做
- 收尾未做

## 遗留风险
（无）

## 下一步建议
T5 质量门已闭环（PASS），派 T6 实现子代理：新增 v3 检测评估模块（P/R/mAP50/mAP50-95，按图/按类 IoU 匹配、AP 101 点、IoU 0.5:0.05:0.95、P/R 最大 F1、低 conf 0.001 解码），Artifacts 验证轮打印 [trainer] Class Images Instances Box(P R mAP50 mAP50-95) 逐类+all 并同轮显示 val_loss，补合成测试与手册，不改 v1。T6 路线 1（共享 artifacts.cpp/train.md，依赖 T5），实现→独立质量轮。
