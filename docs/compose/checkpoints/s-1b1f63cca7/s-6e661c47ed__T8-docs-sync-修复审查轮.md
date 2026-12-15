# T8-docs-sync-修复审查轮

生成时间：2026-12-10T10:59:39.987Z
> 会话：s-6e661c47ed

## 本轮目标
只读复核 T8 修复轮是否真正闭环质量轮指出的两处必改：① compile.md 整网口径行与 parity.md §9.4 / acceptance.md §7 三页口径一致且边界（豁免只适用整网档、逐算子档仍位级、不构成整网门）齐备；② compute_context.md initialize 流程与 5.1 错误表与根善源码 compute_context.h 逐条一致、三条旧文案清零、第 8 步 ++generation_ 与「失败路径不虚增」原样保留、8 步齐全编号连续。

## 变更文件
- 只读复核，未改动任何文件：本轮零写入（git status --porcelain 行数复核前 533）
- 必改 1 判定闭环：compile.md:197 现文为「当前批 = 1.90735e-05（T9 批实测，恰好 ≤2e-5）+ 历史批曾 ≈3.81e-5（60558 口径，T6 BN 循环重写之前）+ 两批跨批不可相减 + 豁免只适用整网档/逐算子档仍要求位级 + 不构成整网门、也不放宽 C2 单组门」，与 parity.md:311/313/317 与 acceptance.md:181 逐项同口径（数值、元素数 60558、跨批不可相减、挂账+单次豁免、范围边界全同）
- 必改 1 交叉链接核过：compile.md:197 的 parity.md §9.4（parity.md:302 标题「### 9.4 office 37 节点端到端与融合前置」）与 acceptance.md §7（acceptance.md:173「## 7. T12 残留登记」）均存在；同句 §7.3 指向 parity.md:213「### 7.3 office-old 37 节点网端到端」也存在
- 必改 1 残留表述清零：全 neural_network 文档 grep「现行结论」「整网有门」「已达位级」零命中；「整网门」仅以「不构成整网门 / 不是整网门 / 若需要整网门应由用户裁定」等否定式出现
- 必改 2 判定闭环（回读源码 include/AI/neural_network/compute/compute_context.h:74-155 逐条比对）：:84 select_with_report(preferred, excluded)、:78 excluded={vulkan}、:85-92 std::exception→"设备选择异常: "+what / catch(...)→"设备选择异常: 未知异常"、:96-98 指定后端不可用（含回退）/自动后端均不可用（含回退）、:99-104 逐候选 "; "+a.name+"="+(reason.empty()?"ok":reason)、:105-106 backend=none vk=placeholder(excluded) gl=deferred(capability) 警告、:122 创建设备失败、:129 计算着色器调度器初始化失败、:136-137 #if 1 setup_buffer_pool、:143-147 get_device_info 异常忽略、:149 initialized_=true、:153 ++generation_ 放最后再 return true；文档 :88/:89/:90/:91/:92/:93/:94 八步与源码顺序、文案、reason 格式完全一致
- 必改 2 第 8 步独立确认未丢失：compute_context.md:87-94 为 1..8 连续编号、无缺号无重复；:94 原文「8. `++generation_`：只有设备真正可用才推进（放最后，初始化失败路径不虚增世代），随后返回 `true`。」原样保留；git diff 显示旧 :7 行「initialized_ = true，返回 true」被拆为第 7 步 + 新增第 8 步，属预期改动而非删段
- 必改 2 三条旧文案清零：select_best_backend / context_factory::create(bt) / context_->initialize() 与「没有可用的 GPU 后端」「创建上下文失败」「上下文初始化失败」在 compute_context.md 内 0 命中（后者全仓命中仅存在于 CV/rhi/其他模块，与本页无关）
- 必改 2 :604 属实：compute_context.h:604 原文「// （已删除）本地 select_best_backend：后端选择与回退已下沉 RHI」，:605 续「context_factory::create_with_fallback」
- 必改 2 :237 世代失效举例属实：test_gpu_dx12_cbs_silu.cpp:388 ctx.shutdown()、:389 ctx.initialize(preferred)、:401 gen2=ctx.generation()、:404 DEBUG_EXPECT_TRUE(gen2 == gen0 + 2)，与文档「并不调用本钩子、走真实 shutdown→initialize、断言 gen2==gen0+2」一致；advance_generation_for_test 全仓仅定义处 compute_context.h:231 一处、调用者 0，与文档「无现成用例/生产零调用」一致
- 额外核查：git diff 仅这两份文档改动（compile.md 51 行、compute_context.md 26 行），无删除必要段落；compute_context.md 章节 1-7 与 3.1-3.3/4.1-4.10/5.1-5.3 编号连续、目录 7 个锚点均有对应标题；其余 M 状态文档 mtime 均 ≤2026-12-09 22:47，本次两份为 2026-12-10 18:56，属用户并行/前序批次，非本轮越界

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- compile.md:197 缺 parity.md:311/313 与 acceptance.md:181 都写的具体读数（75600 元素 / 59347 差异 / max_ulp=131072）与「不外推至其它图、其它预算、GPU 档或训练态」，本页只给 60558 这一个历史批口径；三页无矛盾但本页边界略窄，属可选加固
- compile.cpp:800-801 注释仍写「缺省 false ⇒ 不改变既有未融合 plan 形态」，与 compile.h:69 的 enable_fusion = true 已不一致；属源码注释陈旧，不在本次两份文档白名单内，留待源码侧处理
- docs/compose/plans/*.md 与 README.md 等存在 mtime ≤ 2026-12-09 的未提交改动，无法用 mtime 完全排除同批越界；但 git diff 证明本轮两份文档之外无新增写入
- 未能跑任何校验脚本（全只读），锚点存在性为人工核对，非 check_anchors.ps1 机器复跑

## 下一步建议
向 lead 回报「闭环」结论与两处必改逐条判定、摘录原文、遗留风险（compile.md:197 未随 parity.md 记 75600 元素/59347 差异、未写「不外推至其它图/预算/GPU 档/训练态」；compile.md 他处 3.81e-05 与 executor.md:106 为另一处无关口径；compile.cpp:800-801 注释仍写「缺省 false」与 compile.h:69 已翻 true 不一致，属源码注释陈旧非文档问题）
