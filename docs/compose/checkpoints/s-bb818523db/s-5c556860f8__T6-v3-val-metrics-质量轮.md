# T6-v3-val-metrics-质量轮

生成时间：2026-12-20T02:10:58.214Z
> 会话：s-5c556860f8

## 本轮目标
独立核验 T6「v3 检测评估指标表」实现轮：算法口径、边界、测试、输出纪律、不改训练数值语义、手册、范围与 diff；确认通过后进 T7

## 变更文件
- 父会话代录：结论来自两个只读质量子代理（t6-qa-algo、t6-qa-integration），二者均未写检查点；未改任何源码/文档/测试/证据
- 算法质量门 PASS：按图按类贪心 IoU 匹配、101 点插值 AP、IoU 0.5:0.05:0.95 十阈值、最大 F1 取 P/R、conf≥0.001、all=逐类均值，6/6 与方案一致（validation_metrics.cpp:20-23,61-131,133-147,163-183,219,222-250）
- 边界 PASS：空集/无检测/无 GT 确定返回 0 无 NaN（:48,159,168,238）；错类/重复框按设计处理
- 测试 PASS：7 用例真实断言（debug::test 宏非 no-op），数值可复算；独立复跑 test_validation_metrics.exe 7/7、ctest -R validation_metrics 1/1
- 集成/输出纪律 PASS：表头 [trainer] Class Images Instances Box(P R mAP50 mAP50-95) 逐字一致（artifacts.cpp:343-349），走 print(MES::_inf/_war)，无裸 stdout；仅 val_due 验证轮输出；val_loss 同轮显示（trainer.cpp:1296-1302）
- 数值语义 PASS：validation_metrics.cpp 纯计算 TU，验证图 0.25 口径、best 判定、可视化口径未改；0.001 仅评估解码局部
- 手册 PASS：§13.22 存在且与代码一致（train.md:2179-2232），§13.20(:2033)/§13.21(:2085) 锚点保留；§13.22 末尾纯追加
- 范围 PASS：T6 路径齐全、无 v1、无 C5 越界、并行 128+ 行改动按归属排除
- 独立复跑 PASS：ctest -R 'v3_save_artifacts|v3_trainer' 2/2；git diff --check 全仓告警全在并行 test_rhi_dx12.cpp，T6 路径内 CRLF 假阳性（core.autocrlf=true）非真实空格

## 关键决策
（无）

## 验证方式与结果
两个独立只读质量子代理按 file:line 证据核验，核心门全部 PASS。父会话裁定：artifacts.h 的私有方法声明 print_validation_metrics（:86-89）为实现必需的最小声明，接受为 T6 隐含必要改动（成员函数必须在该类声明；无 v1/数值/数据集/读图影响，非 C5 越界）。未重跑 C1/C2（T6 纯显示诊断，bench 口径不受影响；留 T7 独立复跑）。

## 未完成项
- T7 最终质量轮与优化机会汇总未做
- 收尾未做

## 遗留风险
（无）

## 下一步建议
T6 质量门 PASS，派 T7 独立只读最终质量轮：复跑 C1/C2（Turbo 稳定窗 batch8 3 次中位 ≤125、batch10 ≤196.062）、v3 训练回归、新增测试、model 侧 zhizhiworkroom 真实 CLI（验证间隔/val_loss/输出格式真实可见）、diff/C5/手册；只读汇总剩余优化位置，明确 Py 侧 8 batch 前向+反向 0.4s（CUDA、用户实测、py 还多训练关键点）与本库完整训练步口径差异，不直接等同。全部通过后停问用户。
