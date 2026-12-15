# T8-docs-sync-修复轮

生成时间：2026-12-10T10:57:10.684Z
> 会话：s-6e661c47ed

## 本轮目标
修质量轮指出的 T8 两处必改（compile.md:197 整网口径矛盾、compute_context.md 的 initialize 流程与错误表错述）+ 建议项 1（世代钩子举例），不扩面、不碰源码/构建。

## 变更文件
- docs/开发手册/ai/neural_network/v3/compile.md:197：把「整网口径的现行结论 max_abs≈3.81e-5」改写为「当前批=1.90735e-05（T9 批实测，≤2e-5）+ 历史批曾≈3.81e-5（60558 口径，T6 BN 循环重写之前）+ 两批跨批不可相减」，并补「豁免只适用整网档、逐算子档仍要求位级（执行器对解释器仍 memcmp==0）」，保留 parity.md §9.4 / acceptance.md §7 交叉链接与「不构成整网门、不放宽 C2 单组门」
- docs/开发手册/ai/neural_network/compute/compute_context.md:88-90：initialize 流程第 2/3 步按源码重写为 select_with_report(preferred, excluded={vulkan}) + 设备选择异常(what/未知异常) + selection.ctx 空时「指定后端不可用（含回退）」/「自动后端均不可用（含回退）」+ 逐候选 reason，并显式标注无 select_best_backend()、无 context_factory::create(bt) / context_->initialize()；第 4 步补成功路径 backend_ = get_backend_type() 与 GL 入选不打 gl=deferred 的原因
- docs/开发手册/ai/neural_network/compute/compute_context.md:245-248：错误表三条旧文案（没有可用的 GPU 后端 / 创建上下文失败 / 上下文初始化失败）替换为 选择期异常、全部候选失败(指定后端)、全部候选失败(自动选择)、设备创建失败，并写入逐候选 reason 口径
- docs/开发手册/ai/neural_network/compute/compute_context.md:237：世代钩子举例改准——test_gpu_dx12_cbs_silu.cpp:388-404 走真实 shutdown()→initialize()、断言 gen2==gen0+2，不调用 advance_generation_for_test；明写该钩子无现成用例（1 定义 + 0 调用者）

## 关键决策
- 保持 initialize 流程仍为 8 步编号（第 8 步 ++generation_ 与「失败路径不虚增」原样保留），把新增事实压进第 2/3/4 步而非新增步骤，避免与 T8 已验为真的部分冲突
- 不新增第三份文件改动：executor.md / gpu_backend.md 由并行子代理改动中，按指令本轮只登记不改
- compile.md 保留「整网口径 §7.3」与 §9.4/§7 交叉链接原文，只替换数值与边界表述

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- executor.md:265 与 gpu_backend.md:401 的「set_timeline_sink 全仓 0 调用者」仍不准确（profile_layer.cpp:639 有 1 处内部调用），留给 T10 之后文档轮
- intraop_scheduler.md:108 与 :103-104 重复 work_units 口径、cbs_shader.md:51/:95「13 个 uint」与 HLSL cbuffer 16 槽不符，均不在本轮白名单，未处理

## 下一步建议
回报 lead：两处必改闭环 + 建议项 1 已做、建议项 2/3 登记留后；git status 行数仍 533。
