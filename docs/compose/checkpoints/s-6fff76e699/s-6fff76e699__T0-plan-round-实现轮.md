# T0-plan-round-实现轮

生成时间：2026-12-04T14:50:19.666Z
> 会话：s-6fff76e699

## 本轮目标
examples-灵枢 --search/--run/--show 增强与模型运行底座：完成方案探讨阶段，方案已定稿落盘，用户选择移交出口

## 变更文件
- 完成只读调研三路子代理并核对 STANDARDS §8 选型义务（用户纠正后补做）
- 与用户逐项拍板定性：--search 缓存+--force+大小展示；--run 全新（后端 LlamaServer 拉起、前端直连 SSE 仿 ollama 循环）；--show 默认参数；统一资源闸门+/api/resource/* 旁路；OpenAI/TTL 只留接缝
- 方案定稿落盘 docs/compose/plans/2026-12-04-examples-灵枢-search-run-show-增强与模型运行底座.md（C1–C8 硬约束、T1–T8 拆解、路线裁定）
- 出口选择：用户裁决走移交（出口 A）

## 关键决策
（无）

## 验证方式与结果
方案文件存在且含硬约束/基线/拆解（已回读核对 1-80 行）；库选型结论已在调研块 b2 存档

## 未完成项
- T1–T8 全部未实现
- 无检查点载体（首次 handoff 因无检查点被拒，本检查点补位后重试）

## 遗留风险
（无）

## 下一步建议
接续会话 adopt 方案文件后派发 T1（comm::llama 流式 HttpTransport）、T2（runtime::device 显存/内存探测）并行，随后 B 段 T3/T4，C 段 T5→T6→T7，D 段 T8 收口
