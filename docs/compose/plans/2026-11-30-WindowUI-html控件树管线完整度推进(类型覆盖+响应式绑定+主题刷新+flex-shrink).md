# WindowUI html控件树管线完整度推进（类型覆盖+响应式绑定+主题刷新+flex-shrink）

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-30T02:08:33.562Z
> 会话：s-0d0c415cf8（session-ad4787d3-d53f-4f90-acb6-473cc8ea566b）
> 路线裁定：串行：T1 → T4 → T2 → T3 →（可选）T5 最终质量轮。T4 提前到 T2 之前，因其只触碰 layout_solver 且 T1 的新控件测试依赖布局正确性；T2/T3 共享 view/compiler 回填通道故紧邻串行。A 段（T1–T4）一旦开始必须全部跑完，再进入 T5 决策点。

---

## 0. 目标与范围

把 WindowUI「HTML 语义声明→IR→编译→布局→挂载→绑定」管线从「5/27 控件覆盖、静态一次性求值、无 shrink、主题不刷新」推进到完整可用：①IR/编译器/HTML 标签覆盖 factory_registry 已注册的全部常规控件；②新增轻量响应式数据绑定（set_state→dirty→局部重算→回投主线程回填控件，方案 §4.4 原设计，不加观察者框架）；③主题切换经 add_theme_listener 触发声明式树 ${pal} 颜色重算回填；④box_solver 补 flex-shrink 收缩语义。每轮同步补对应 declarative 模块开发手册。验证覆盖 SDL2 原生与 RHI 双路径；rhi-dx12 UI 分支无法绘制（dx12 直绘正常，ui 分支自身 bug）作为可选修复项仅在核心任务全部通过后视情况执行。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 不改控件库与后端实现** | 声明式重构「控件库零改动」原则延续；所有改动落在声明式层与测试/文档 | git diff 路径核对：仅 include/UI/declarative/**、src/ui_core/declarative/**、tests/ui/**、docs/开发手册/ui/Window/declarative/**、docs/window_ui_dev_log.md |
| **C2 既有 83 用例回归全绿、公开 API 不破坏** | S0–S4.5/T1–T3 已验收资产不回退 | 实现轮与最终质量轮：test_theme_tokens/test_declarative_basic/test_declarative_layout/test_declarative_async/test_window_ui_declarative/test_html_semantic/test_frameless_window 全部编译通过且用例全绿；旧签名（build/mount/mount_async/compile）不变 |
| **C3 双后端验证（SDL2 原生 + RHI 路径）** | 用户明确要求验证覆盖 sdl 原生与 rhi 路径 | demo 或新增测试在 SDL2 与 RHI（OpenGL）路径各跑一遍；涉及 dx12 可选修复时 DX12 路径另行验证 |
| **C4 每轮结束写检查点 + 同步对应模块手册** | 质量轮可完整索引；文档同步为每轮职责 | 检查点文件存在于 %TEMP%/dsh-checkpoints/<会话标识>/，对应手册文件存在于 declarative/ 子树 |
| **C5 响应式绑定为增量能力** | 不破坏 mount_async 既有契约（异步不做绑定），响应式作为显式新增接口 | 新增响应式接口以独立方法/新类型提供，不修改既有函数签名；mount_async 既有契约注释与行为一致 |
| **C6 构建目录完整性与提权规则** | 遵守全局硬性约束 | 构建/测试命令在会话工作目录运行，输出目录为项目内既有 build 目录；被沙箱拒绝即停下向用户提权，不自行绕过 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| node_type IR 类型数 | 5 种（label/button/container/panel/text_input），控件库 27+ 种 | 覆盖 factory_registry 已注册的全部常规控件（~26 种），复杂控件（dock/canvas/custom 等按属性映射可行性裁剪并登记非目标） |
| 数据绑定形态 | @{state} 编译期一次性求值，无 dirty/重算链路 | view 层 set_state → dirty 收集 → 受影响属性局部重算回填，单测覆盖 |
| 主题切换刷新 | add_theme_listener 零消费者 | 声明式树 ${pal} 属性在主题切换后重算回填，单测覆盖 |
| flex-shrink | free<=0 时 flex 子项分配 0，不收缩 | 主轴空间不足按比例收缩，layout_solver 单测覆盖 |
| 既有回归 | 83 用例（7 个 CTest 文件）全绿 | 全部保持通过，无 API 破坏 |
| declarative 手册 | docs/开发手册/ui/Window/ 无 declarative 目录 | 本轮触及的每个 declarative 模块有对应手册（declarative/ 子树） |

## 3. 明确不做

- 不改控件库 27+ 控件的内部实现与渲染行为
- 不引入观察者/信号框架级响应式系统（只做轻量 dirty）
- 不做 DSL 语义化 builder（缺口5，留二期）
- 不做 post_to_ui 按窗口分桶改造（async.cpp:82-85 维持现状）
- 不做 DX12 UI 渲染收尾三项（SDF 三角化/scissor 下发/每批次 submit_and_wait）——T5 只针对用户指出的 ui 分支无法绘制 bug，且为可选
- 不补 11 册 declarative 手册全集——只补本轮触及模块
- 不动 backend(sdl2/rhi) 抽象与实现（dx12 可选修复除外）

## 4. 关键决策

- 响应式绑定采用轻量 dirty 标记 + 局部重算（用户选定），不加观察者框架
- 手册按每轮同步补齐，不设独立子任务（用户选定）
- 路线 1 串行 + 共享最终质量轮（用户选定），因 t1–t4 共享 compiler/ui_node 模块
- IR 类型扩展范围以 factory_registry 已注册集合为准，dock/canvas/custom 等不适合纯属性声明的类型登记为非目标
- rhi-dx12 UI 分支绘制失败为 ui 分支自身 bug（用户提供的现场信息：dx12 直绘正常），列为可选修复项 T5，仅在 T1–T4 全部通过后视情况执行
- 测试补齐策略：每类扩展控件至少 1 条编译+属性映射断言；T2/T3/T4 各补专项单测；最终质量轮跑全量回归 + demo 双后端

## 5. 风险

- 复杂控件（tree_view/property_grid/sidebar 等）属性面大，映射设计可能膨胀——以常用属性子集为准，未尽属性走通用 attr 兜底并登记
- 主题失效重算需从控件读回当前值比对，model 包装层只暴露 set_xxx 时可能触发多余 invalidate——必要时经 node_control_list 直接操作 control_base
- flex-shrink 改动会改变现有 20 条布局测试中空间不足用例的期望值——按新语义更新期望并在检查点登记
- 响应式重算在 UI 线程执行，状态高频更新可能卡顿——本期不做节流/合并，登记为已知限制
- dx12 可选修复依赖用户现场观察（ui 分支 vs 直绘差异），排查可能触及 rhi_ui_renderer 深水区，时间不可控——故列为可选且独立收尾
- 工作区存在 160 处其他模块未提交改动——本次提交只暂存声明式/测试/文档路径，绝不混入

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · IR 控件类型全覆盖（node_type 扩展 + HTML 标签 + compiler 属性映射）

**路线：** 路线 1
**改动意图：** ui_node.h node_type 枚举从 5 种扩展到 factory_registry 已注册的常规控件（checkbox/slider/progress_bar/dropdown/text_display/text_editor/scroll_list/image/image_popup/popup/toolbar/context_menu/sidebar/markdown_renderer/code_renderer/console_output/tree_view/color_picker/property_grid/i18n_label/i18n_button/status_bar/split_panel/canvas 等，按属性映射可行性裁剪）；html_semantic.cpp 标签/别名映射同步；compiler.cpp 按 control::model 实际 setter 逐类型补属性映射（text/checked/value/min/max/items/src 等），识别失败兜底行为不变；不识别类型仍落 undefined+nullptr。dock_system/dock_layout/custom 等不适合纯属性声明的类型明确登记非目标。
**涉及范围：** include/UI/declarative/ui_node.h、src/ui_core/declarative/html_semantic.cpp、src/ui_core/declarative/compiler.cpp、tests/ui/test_html_semantic.cpp、tests/ui/test_declarative_basic.cpp、docs/开发手册/ui/Window/declarative/{ui_node,compiler,html_semantic}.md

**质量门：**

- [ ] node_type 枚举与 node_type_from_name 覆盖全部选定控件，别名合理（如 <progress>、<check> 等）
- [ ] html_semantic 新标签解析为正确 node_type，单测覆盖
- [ ] compiler 对新控件的属性映射有编译+属性断言（每类至少 1 条）
- [ ] 既有 83 用例全绿
- [ ] 新增/更新手册：declarative/ui_node.md、compiler.md、html_semantic.md

### T4 · box_solver 补 flex-shrink 收缩语义

**路线：** 路线 1
**改动意图：** layout_solver.cpp layout 趟：free<0 时按 flex 因子比例收缩可收缩子项（固定/声明尺寸子项优先保持，flex 子项按比例让出），对齐 CSS flex-shrink 加权收缩语义（shrink 因子×基准尺寸加权）；更新 layout_solver.h 已知限制注释；overflow 最小值（min 约束）参与收缩下限。
**涉及范围：** include/UI/declarative/layout_solver.h、src/ui_core/declarative/layout_solver.cpp、tests/ui/test_declarative_layout.cpp、docs/开发手册/ui/Window/declarative/layout_solver.md

**质量门：**

- [ ] 空间不足用例：flex 子项按 shrink 比例收缩，固定子项让出空间，单测断言像素级 bounds
- [ ] 空间充足行为与现状完全一致（既有 20 条布局测试全绿）
- [ ] 新增/更新手册：declarative/layout_solver.md（含已知限制清单更新）

### T2 · 轻量响应式数据绑定（dirty 标记 + 局部重算 + 回填）

**路线：** 路线 1
**改动意图：** view 层新增 set_state(key,value)：更新内部 state_env 副本→扫描 node_control_list 中 attrs 含 @{key} 的节点标 dirty→重算这些节点的绑定属性值→比对旧值有变化才经控件 setter 回填（text 等字符串属性；颜色属性走既有 resolve 路径）。UI 线程同步执行（重算量小），不引入观察者框架；data_binding.h 增 binding 注册表类型（属性←状态 反向索引，编译期构建）。异步契约不变：mount_async 行为与文档保持，响应式接口为显式新增。
**涉及范围：** include/UI/declarative/data_binding.h、include/UI/declarative/view.h、src/ui_core/declarative/view.cpp、src/ui_core/declarative/compiler.cpp（快照期构建反向索引，可选）、tests/ui/test_window_ui_declarative.cpp（+响应式用例）、docs/开发手册/ui/Window/declarative/{data_binding,view}.md

**质量门：**

- [ ] dirty 标记正确收集受影响节点，重算只触碰绑定该状态的节点（单测断言未受影响控件 bounds/text 不被重写）
- [ ] 状态未注册时 set_state 无副作用
- [ ] 既有 mount/build 同步求值行为不变（83 用例全绿）
- [ ] 新增/更新手册：declarative/data_binding.md、view.md（响应式章节）

### T3 · 主题切换失效刷新（${pal} 令牌重算回填）

**路线：** 路线 1
**改动意图：** 消费 theme_resolver 的 add_theme_listener：编译/挂载期对含 ${pal.*} 属性的节点登记失效监听→主题切换回调→dirty 标记这些节点→重算令牌→经控件颜色 setter 回填并触发重绘。与 T2 共用 dirty→重算→回填通道。SDL2 与 RHI 双路径各验证一次。
**涉及范围：** include/UI/declarative/view.h、src/ui_core/declarative/view.cpp、src/ui_core/declarative/theme_resolver.cpp（监听分发确认）、include/UI/declarative/theme_tokens.h、tests/ui/test_theme_tokens.cpp 或 test_window_ui_declarative.cpp、docs/开发手册/ui/Window/declarative/theme_tokens.md

**质量门：**

- [ ] 主题切换后声明式树 ${pal} 控件颜色实际变化（单测或 demo 断言）
- [ ] 非令牌硬编码颜色不受影响
- [ ] 既有 test_theme_tokens 7 用例全绿
- [ ] 新增/更新手册：declarative/theme_tokens.md（失效刷新章节）

### T5 · 最终质量轮：全量回归 + 双后端 demo 验证（可选含 dx12-ui 分支修复）

**路线：** 路线 1
**改动意图：** 全量编译全部实现轮产出 + 全部测试 + window_ui_demo 在 SDL2 与 RHI(OpenGL) 双后端跑通端到端；核对 T1 类型覆盖表与 factory_registry 注册表一致性。dx12 可选修复独立判定：仅在 T1–T4 全部通过后，若时间允许则排查 rhi_ui_renderer/ui 分支 dx12 分发无法绘制问题（用户现场：dx12 直绘正常、ui 分支失败，为 ui 分支自身 bug）；不作为本轮验收门槛。
**涉及范围：** tests/ui/ 全部、tests/ui/window_ui_demo.cpp、src/ui_core/declarative/ 全部（只读复核）、可选：src/ui_core/ rhi_ui_renderer 相关

**质量门：**

- [ ] SDL2 后端 demo 全流程通过；RHI(OpenGL) 后端 demo 干净退出
- [ ] 全量回归：7 个 CTest 测试文件全部通过
- [ ] 跨模块对比：t1 类型覆盖表 vs factory_registry 注册表核对无遗漏
- [ ] dx12 可选修复若执行：ui 分支出图正常且 dx12 直绘回归无破坏；若不执行：登记遗留并说明原因

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-0d0c415cf8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-0d0c415cf8（本次 8 个文件，载体共 8 个）
- [s-246d586b33] T2-reactive-binding-tail-修复轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-246d586b33\T2-reactive-binding-tail-修复轮.md
- [s-246d586b33] T3-theme-refresh-修复审查轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-246d586b33\T3-theme-refresh-修复审查轮.md
- [s-246d586b33] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-0d0c415cf8（本次 5 个文件，载体共 13 个）
- [s-246d586b33] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-0d0c415cf8（本次 5 个文件，载体共 13 个）
