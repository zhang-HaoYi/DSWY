# T1-rhi-dx12-submitter-real-实现轮

生成时间：2026-11-15T13:04:37.937Z
> 会话：s-f35ec69b56

## 本轮目标
【重启后重建：源=父会话对话记录，原检查点随 %TEMP% 回收丢失】dx12_submitter 从桩修成真实实现（C13 用户确认），交付 command_type 对照表作为 T5 vk 侧基准口径。

## 变更文件
- 重建声明：本文件为重启后由父会话依对话记录重建，非原轮子代理亲笔
- include/rhi/directx12/dx12_command_queue.h — submit 五步真提交（短锁校验/容量/路由→录制真翻译→ExecuteCommandLists→串行 Signal→在飞登记）、submit_recorder 真翻译（恒 false 桩移除）、try_dequeue/wait_dequeue 真行为、clear/wait_all/callback 真实化、三队列路由（draw→DIRECT/dispatch→COMPUTE/默认队列）、submit_transfer_compute_readback 单调计数器跨队列衔接
- include/rhi/directx12/README.md — §13 command_type 对照表15行（5真翻译+10不适用带理由）+§13.1语义差异/§13.2路由/§13.5已知限制
- tests/rhi/test_command_queue_triple.cpp — 3→6用例（真翻译执行/三队列路由与在飞语义/未绑PSO守卫两分支）
- tests/engine/test_context_host.cpp — 用例⑨三处断言按新契约翻转（probe期待true、容量1024保证800批全真成功、pending在飞口径+排空归零断言）——计划外连带，依据C13+父裁决A
- docs/开发手册/rhi/directx12/dx12_command_queue.md — 整册重写指向README §13.3

## 关键决策
（无）

## 验证方式与结果
grep桩路径清零（仅:288/:313两处条件nullopt）；build/dx12fix（独立隔离树）15+目标编译通过；ctest rhi 21/22（唯一红=test_rhi_dx12两既存X3000例）；test_command_queue_triple 6/6（含队列满/未绑PSO日志实证）；test_context_host 9/9（800批全成功）；scope sha256=ceabc390…与基线完全一致；基线51项零触碰

## 未完成项
- 带 vk 配置 DX12 回归 — LNK2001 rhi::vulkan::register_backend，待 T3 补链（后由 T3 解决）
- test_rhi_dx12 vector_add/grayscale — 基线既存 X3000（README 注意事项8，2026-08-21），C6 回归口径豁免

## 遗留风险
- pending=在飞登记（≠gl 待执行 CPU 工作），dx12_submitter 不得接入 command_executor 否则二次执行
- draw/dispatch 依赖预绑定 PSO 前置条件，T5 vk 侧须沿用否则对照表基准失真
- 手册整册重写，若后续生成脚本重跑会覆盖

## 下一步建议
质量轮独立复核
