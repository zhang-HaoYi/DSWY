# engine-next-steps

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-17T11:28:27.764Z ｜ 修订时间：2026-11-17T19:40:00+08:00（按审阅意见回改 P0×5、P1×7、P2×5）
> 会话：s-8238e68056（session-2b753a35-7e21-4fb2-96e4-9d360564051d）｜ 检查点目录标识统一取 **s-8238e68056**
> 路线裁定：B 段串行（全部路线 1）：T1 摸底基线 → T2 PMX 入库（内含 P-T1…P-T6 子轮）→ T3 结构治理 → T4 dae → T5 ECS → T6 文档收口 → **T7 最终质量轮**。
> 路线 1 定义（括注，供审阅对照）：各任务实现轮串行、每任务各设只读质量轮，全部任务共享一个最终质量轮（全量编译 + ctest + 文档一致性核对）作为整体验收关口；判定依据见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 0. 目标与范围

engine 模块下一步动作全量方案：先摸底（构建 + ctest 拿到 tests/engine 7 目标真实基线），再按既定优先级串行推进四个方向——落地已定稿的 2026-10-27 PMX 增强方案（engine 侧数据入库 + rhi 多贴图 + example 描边/平移/光照，rhi 作为 engine 核心依赖经用户确认纳入）、结构治理（5 TU 重复辅助收敛、stb 双实现处置、partial-UI 构型 test_ecs 链接面修复）、功能扩展（新增 dae 解析器，fbx 继续占位；ECS 落地 exclude/any 查询与 system read/write 声明，不做并行调度）、文档一致性收口（README/CHANGELOG/开发手册过期口径与措辞回填）。全部任务共享 engine 模块与开发手册，按路线 1 串行执行并共享最终质量轮（T7）；验收标准为 tests/engine ctest 全绿 + 文档与代码实况一致。当前仅完成方案落盘，尚未进入实施阶段。

**术语约定（消解三套 T1–T6 重载）**：本方案任务一律称 **T1…T7**；`docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md` 的子任务一律加前缀 **P-T1…P-T6**（引用时只写 P-Tn）；C6/T2/T7 中所有指向外部方案的编号均已改用 P-Tn。

## 1. 硬约束（全程遵守）

| 编号 | 约束含义 | 落地检查 |
|------|----------|----------|
| **C1 构建完整性** | build 等编译/输出/运行目录不得降低完整性级别；构建类命令被沙箱/权限拒绝时第一反应是申请提权（带 sandbox_permissions 重试或向用户请求批准），严禁 icacls 改 ACL、换构建目录、关安全策略等自行解决 | 全程无 icacls/ACL 修改记录；出现拒绝时检查点记录提权请求与结果 |
| **C2 验收口径** | tests/engine 全部 **7 个固定目标**构建并通过 ctest；现有用例计数 12/5/9/3/9/8/17 是 **DEBUG_TEST 静态计数（源码/文档宣称值），不是 ctest 实测**，仅作 T1 核对锚点；**新增用例一律进入现有 7 个目标，本轮不新增测试目标**（若实施中确需新增，先修订本约束与 §2 再动工）；任何预存失败按 C11 处置 | T1 产出「目标名 → 计数 → 构建结果 → ctest 结果」四列表并写入检查点，作为后续所有数字的唯一锚点；每轮检查点附 ctest 实测输出；T7 复跑全量 ctest 为全绿 |
| **C3 文档与代码一致** | engine 手册 README §9/§2.2、根 README 模块表与目录树、根 CHANGELOG、手册各册时点措辞，全部与代码实况一致 | grep 无「6/6」过期口径、无「ECS 预留占位」、无「本轮不建测试（归 T6）」过期措辞；README/CHANGELOG 含模型层与 dae 条目；T7 抽查见其质量门 |
| **C4 fbx 保持占位** | .fbx 的 acquire 继续返回 unsupported，本轮不实现 fbx 解析 | test_model_dispatcher 路由用例断言 fbx=unsupported 仍通过 |
| **C5 ECS 外部串行契约不破坏** | world/storage/system 不加锁，不引入并行 system 调度，系统金标序 {a,c,d,b} 不变 | test_ecs 金标序用例通过；代码审查无新增 world/loop 内锁 |
| **C6 PMX 落地以 2026-10-27 方案为权威范围** | 数据入库（骨骼/IK/morph/显示帧/刚体/关节/软体 + deform/追加 UV、byte_size 同步、手册 §5.2 支持清单）= **P-T1**；rhi 多贴图 = **P-T2**；example 描边/平移/光照 = **P-T3…P-T6**，逐条对照验收 | 逐条对照该方案 P-T1…P-T6 验收项打勾；pmxDocument 出现已入库容器；byte_size 金标更新 |
| **C7 每轮写检查点并同步开发手册** | 实现轮/质量轮/修复轮各自落检查点到 `%TEMP%\dsh-checkpoints\s-8238e68056\`（会话标识 = s-8238e68056，不用 session-2b753a35-…）；模块在 docs/开发手册/engine/ 有对应文件的必须同步更新 | 该目录下轮次文件齐全；质量轮核对手册与代码同步 |
| **C8 基线快照** | **已于方案落盘后（2026-11-17 本轮会话）执行**：git status 86 项未提交改动已记录于本会话上下文；T1 **只做核对与 diff 归属**，不再重跑充当基线（避免 T1 期间用户并行编辑污染） | 检查点引用该基线快照；每轮质量轮对比基线判断改动归属 |
| **C9 只读调研不落改动** | 调研子代理结论已返回，工作区核对以 C8 基线为准；实现阶段仅暂存基线之外的本次变更 | 最终提交清单与基线 diff 逐一对应 |
| **C10 runtime 接入（用户已允许，现行方案）** | engine 继续通过既有 DEPENDS runtime 获取线程池（thread_pool/task_token）、注册表（type_registry）、内存池/内存令牌（MemoryToken/engineAllocateToken）三项功能，按现行接入方式实现，不另造轮子、不改接口形态 | 代码审查：engine 对三者的使用仍经 runtime 既有 API；无绕过 runtime 的自建线程池/注册表/内存记账 |
| **C11 预存失败处置** | T1 发现的预存失败：与本轮改动无关 → 记录后继续；若失败目标属于 C2 的 7/7 且本轮无法消解 → **暂停并升级用户决策**，不静默绕过、不降低验收口径 | 检查点含预存失败定性条目；升级时有用户裁决记录 |
| **C12 并行编辑冲突** | 本次变更与用户并行编辑落在同一文件同一行时：**暂停并请示用户，不自动覆盖**；git 暂存仅针对基线 diff 中可明确归属本次的 hunk | 提交清单逐 hunk 可归属；冲突处置有请示记录 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| tests/engine ctest 实测通过情况 | 未验证（只读调研阶段未运行构建/测试；12/5/9/3/9/8/17 为 DEBUG_TEST 静态计数非实测） | 7/7 目标全绿，含新增用例；锚点为 T1 四列表 |
| PMX 数据入库（2026-10-27 方案 P-T1） | 骨骼/IK/morph/显示帧/刚体/关节/软体整体跳过只计数，pmxVertex 36 字节，无 bones 容器 | 数据入库 + deform/追加 UV + byte_size 同步 + 手册 §5.2 支持清单改写 |
| dae 格式支持 | .dae 识别扩展名但 acquire 恒返回 unsupported | parse_dae 可解析最小 Collada 样本并有测试断言；fbx 仍 unsupported |
| ECS exclude/any 查询与 read/write 声明 | exclude/any 仅前向声明（传入即编译失败），querySpec 结构位不被消费，systemInfo read/write 仅注释占位 | exclude/any 查询可用且有测试；read/write 声明可查询；金标序不变 |
| engine 手册 README §9 验收口径 | 写 6/6、测试表 6 行、缺 test_model_dispatcher | 与实际 add_test 数及 ctest 实测一致（≥7 目标） |
| 根 README 模块表/目录树 | 写「r1–r4 已落地」「ECS 预留占位」，目录树缺 ecs/、asset/model/、新测试 | 反映 r5 ECS、模型层、dae 与全部测试目标 |
| 根 README/CHANGELOG 模型层条目 | 完全无模型层（gltf/PMX/model_dispatcher）条目 | 两处均有模型层与本轮新增内容条目 |
| 模型层重复辅助代码 | to_fs_path/err_t/fail/路径归一在 5 个 TU 各自独立实现 | 收敛为单一共享实现（或在 `docs/开发手册/engine/README.md` 新增「backlog 与保留理由登记」节登记保留理由） |
| partial-UI 构型 test_ecs 链接 | 该构型下 test_ecs 链接失败（README §5.3 披露） | 修复或明确收敛的构型门禁，不再静默失败 |
| stb_image 实现重复 | pmx_texture 内嵌实现 + UI 层 + src/CV/io 三处并存 | 收敛为可维护的单一/隔离格局并在手册登记理由（落点同上节），无 LNK2005 |

## 3. 明确不做

- fbx 二进制/ASCII 解析器实现（占位保持，延后独立方案）
- ECS 并行 system 调度、依赖分析、金标序重定
- ECS 存储层治理：空 chunk/桶回收、generation uint32 回绕防护
- Vulkan clip_space 枚举与 coordinate.h 的 rhi transform_node yaw 偏差修正
- rhi/asset 三头 deprecated 注释对应的代码退役删除（登记落点：`docs/开发手册/engine/README.md` 新增「backlog 与保留理由登记」节，本轮只登记不删码）
- contextHost 多适配器/多组物理池改造（key 化扩展点不动）
- AI/neural_network 的 v3 推理引擎（2026-11-13-v3-engine-ir-multitask 方案，名字含 engine 但与本模块无关）
- DX12_已知缺损问题.md 的 P1/P2（面向 ui/window_ui_demo，与 engine 模块无引用关系）
- test_ui_canvas_bridge 驻留时长调整（91 帧 × 60ms 为用户要求）
- 新增测试目标（新增用例一律进现有 7 目标，见 C2）
- 生成交接提示词/移交会话（未点名不进入交接出口）

## 4. 关键决策

- 路线裁定：六个实现任务全部共享 engine 模块与 docs/开发手册/engine，按最严格者归路线 1（定义见文头括注），串行执行并共享 T7 最终质量轮
- 顺序依据：先摸底拿真实基线 → 已定稿方案优先（用户推荐方向）→ 结构治理先于新格式以免 dae 复用将被重构的辅助 → ECS 扩展点 → 文档最后收口以吸收前五轮的全部文档变更 → T7 整体验收
- fbx 本轮不实现，仅保持占位断言；ECS 只做 exclude/any + read/write 声明，不做并行调度与存储治理
- rhi/example 侧纳入范围：用户确认「rhi 为 engine 依赖核心，可以包含（rhi 已打下基础）」
- 验收标准：ctest 全绿 + 文档与代码一致（用户选定方案 1）；当前阶段为方案落盘，尚未进入实施
- stb 与链接面治理允许「收敛」或「登记保留理由」二选一，以无 LNK2005 且构型不静默失败为硬线；登记落点统一为 `docs/开发手册/engine/README.md`「backlog 与保留理由登记」节
- T2 按外部方案 P-T1…P-T6 分三个子轮顺序执行（见 T2 任务卡），避免单子代理体量过大
- 新增测试用例全部进入现有 7 个目标；T5 read/write 查询接口形态由实施子代理决定但须在检查点登记（约束见 T5 质量门）

## 5. 风险

- 工作区有 **86 项未提交改动**（来源：2026-11-17 方案落盘后本轮实测 git status；此前风险条目所称「42」为 `ahead 42` 提交数，与未提交改动无关，已更正），任何一轮都可能与外部变更交叠——严格以 C8 基线快照区分归属，同文件同行冲突按 C12 暂停请示
- T2 改变 pmxVertex 布局会波及 example 与 rhi mesh_converter 消费方，金标 byte_size 需手算重定
- T3 收敛 stb 可能触发 LNK2005 回归；链接面修复可能牵动 CMake 依赖面波及其他目标
- T4 无现成 dae 样本，自造最小 XML 样本覆盖面有限，真实文件兼容性未验证（须在手册如实标注，见 T4 质量门）
- partial-UI 构型定义需先从 T1 摸底确认（已列入 T1 质量门交付物），否则 T3 验收口径落空
- 构建命令可能被沙箱拒绝，须按 AGENTS.md 提权处理，严禁自行降完整性/换目录
- 2026-10-27 方案的 P-T2…P-T6 细节以该方案文件为权威，本方案不复述，落地时逐条对照

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 摸底基线：构建与 ctest 实测

**路线：** 路线 1
**改动意图：** 用既有构建系统构建 tests/engine 全部 7 个目标并运行 ctest，拿到当前真实通过/失败/跳过清单（含 partial-UI 构型 test_ecs 链接失败面的实证），作为后续所有任务的对比基线；核对 C8 基线快照（2026-11-17 已采，本任务只 diff 归属不重采）。本任务不改任何源码。

**静态计数锚点（DEBUG_TEST 宣称值，待 T1 实测核对）：** test_coordinate=12、test_context_spike=5、test_context_host=9、test_ui_canvas_bridge=3、test_engine_runtime=9、test_ecs=8、test_model_dispatcher=17。

**质量门：**

- [ ] 产出「目标名 → DEBUG_TEST 计数 → 构建结果 → ctest 结果」**四列表**写入检查点，作为后续所有数字的唯一锚点（C2）
- [ ] 7 个目标的构建结果逐目标列出（成功/失败/跳过及原因）
- [ ] **partial-UI 构型的 CMake 选项/复现命令 + test_ecs 链接失败实证（日志片段）写入检查点**（T3 验收基准）
- [ ] 与 C8 基线快照 diff：确认无基线外意外改动；`tests/engine/test_context_host.cpp` 已在基线中（用户并行编辑），归属标注清楚
- [ ] 任何预存失败按 C11 定性：无关则记录继续；属 7/7 且本轮无法消解则暂停升级用户

### T2 · PMX 数据入库与预览增强（2026-10-27 方案落地）

**路线：** 路线 1
**改动意图：** 按已定稿方案 docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md 逐条落地。**体量控制：内部分三个子轮顺序执行，每子轮一个质量门**（回应「一任务一子代理」体量匹配）：

- **T2a（=P-T1）engine 数据入库**：骨骼/IK/morph/显示帧/刚体/关节/软体 + 顶点 deform/追加 UV 入库、byte_size 同步、pmx_model.md §5.2 支持清单由「跳过计数」改为支持清单。子代理 A。
- **T2b（=P-T2）rhi 多贴图**：按该方案 P-T2 指定文件落地。子代理 B（依赖 T2a 的数据）。
- **T2c（=P-T3…P-T6）example 描边/平移/光照**：按该方案 P-T3…P-T6 落地。子代理 C（依赖 T2b）。

改动意图：当前 PMX 解析对骨骼等整体跳过只计数，预览增强依赖这些数据；rhi/example 侧经用户确认纳入。

**质量门（三子轮各自跑，全部通过才过 T2）：**

- [ ] T2a：P-T1 验收项逐条通过；pmxDocument 出现已入库容器，跳过计数口径同步更新；byte_size 手算金标更新且测试通过；手册 §5.2 与代码一致；ctest 全绿
- [ ] T2b：P-T2 验收项逐条通过；相关 rhi 手册同步；ctest 全绿
- [ ] T2c：P-T3…P-T6 验收项逐条通过；example 侧文档同步；ctest 全绿
- [ ] 三个子轮检查点齐全，新用例均在现有 7 目标内（C2）

### T3 · 结构治理：重复辅助、stb、链接面

**路线：** 路线 1
**改动意图：** 治理调研发现的三处结构性问题：① to_fs_path/err_t/fail/路径归一在 gltf/obj/pmx/dispatcher/pmx_texture 五个 TU 各自独立实现 → 收敛为单一共享辅助；② stb_image 三处实现并存 → 收敛或在 `docs/开发手册/engine/README.md`「backlog 与保留理由登记」节登记隔离理由（保持无 LNK2005）；③ 桥接源链接面错位导致 partial-UI 构型 test_ecs 链接失败（README §5.3 披露）→ 以 **T1 记录的构型命令与日志实证**为基准修复或收敛构型门禁。改动意图：降低维护面并消除静默失败。

**质量门：**

- [ ] 重复辅助全仓仅一份实现（或每处保留均有手册登记理由，落点指名）
- [ ] partial-UI 构型下 test_ecs 构建链接不再失败，或门禁显式跳过且手册同步（以 T1 实证为基准复测）
- [ ] 无 LNK2005/重复符号回归
- [ ] ctest 全绿

### T4 · 功能扩展：dae 解析器

**路线：** 路线 1
**改动意图：** 新增 Collada（.dae，开放 XML 标准）解析：实现 parse_dae 覆盖网格/材质/贴图/节点层级子集，接入 modelDispatcher 路由与 model_format 既有枚举；fbx 保持 unsupported 占位不动。用户确认本轮只做 dae，补上格式扩展点的第一个真实实现。仓库无现成 dae 样本，在测试内构造最小 XML 样本（新用例进 test_model_dispatcher 现有目标）。

**质量门：**

- [ ] .dae 最小样本解析断言测试通过（网格/材质/节点）
- [ ] dispatcher 路由用例：.dae→解析成功、.fbx→unsupported（C4）
- [ ] 手册新增 dae_model.md 且 README §2.2 文件清单同步
- [ ] **dae_model.md 含局限声明：「仅覆盖最小 Collada 子集、真实文件兼容性未验证」**
- [ ] ctest 全绿

### T5 · ECS 查询与声明增强

**路线：** 路线 1
**改动意图：** 落地 ECS 已预留的结构位：① view 的 exclude/any_groups 查询从「仅前向声明」实现为可用查询并被 querySpec 消费；② systemInfo 的 read/write 从注释占位实现为可查询声明（仅声明与记录，不引入并行调度）。完成 r5 遗留扩展点，保持外部串行契约与金标序。

**接口约定：** 具体接口形态（如 `read_components()` 返回 span 等）**由实施子代理决定，但必须满足「可从 systemInfo 查询某系统声明的 read/write 组件集合并断言」这一语义**，且最终形态须在检查点登记（避免各写各的、便于 T7 复核）。

**质量门：**

- [ ] exclude 过滤与 any 分组查询用例通过
- [ ] system read/write 声明可查询且有断言；**接口形态已登记在检查点**
- [ ] 金标序 {a,c,d,b} 不变，world/storage/system 无新增锁（C5）
- [ ] ctest 全绿

### T6 · 文档一致性收口

**路线：** 路线 1
**改动意图：** 集中回填调研 E1–E5 的全部文档偏差：engine 手册 README §9 验收 6/6→实际数、§2.2 补 test_model_dispatcher 行；根 README 模块表 r5+模型层+dae、目录树注释补齐 ecs/asset/model/与全部测试；根 README+CHANGELOG 补模型层与本轮条目；手册 asset 各册「本轮不建测试（归 T6）」等时点措辞**改写为实际状态（测试已建/未建的事实陈述），纯措辞回填，不新增任何测试代码**；验收数字链统一为 T1 四列表 + 各轮 ctest 实测值。文档与代码一致是本方案验收标准的一半。

**质量门：**

- [ ] grep 无「6/6」过期口径、无「ECS 预留占位」、无「本轮不建测试（归 T6）」过期措辞
- [ ] README/CHANGELOG 含模型层与 dae 条目
- [ ] 全部验收数字与 T1 四列表及历轮 ctest 实测一致（指向同一锚点）
- [ ] 手册与代码逐条比对无新偏差；**本任务 diff 中无新增测试文件**

### T7 · 最终质量轮（整体验收关口，独立于 T6）

**路线：** 路线 1
**改动意图：** 只读验收轮（不改代码，发现问题回退对应任务修复轮）。覆盖 T1–T6 全部产出，作为 C2/C3 最终验收的执行者。

**质量门：**

- [ ] **全量构建**：使用 T1 确立并记录的构建命令（同一构型、同一目录）重新全量编译，零错误
- [ ] **ctest 全绿**：7/7 目标全部通过，新增用例均在既有目标内；实测数字与 T1 四列表逐行对照
- [ ] **文档一致性核对**：grep 清单（「6/6」「ECS 预留占位」「本轮不建测试」「unsupported 占位口径」过期项）全部命中为零 + **人工抽查：docs/开发手册/engine/ 下每个册子抽 3 处声明与代码比对**，README/CHANGELOG/CONTEXT 各抽 3 处
- [ ] **C4/C5/C10 定向复核**：fbx=unsupported 断言、金标序、runtime 三件套（线程池/注册表/内存池）均经既有 API
- [ ] **不通过回退规则**：按问题归属回退到对应任务（T1–T6）的修复轮 → 修复审查轮 → 重跑 T7；不通过不得收尾
- [ ] C8/C9 复核：提交清单逐 hunk 归属本次，无基线外改动混入

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

- 2026-11-17：方案文件按审阅意见整体重写回改（P0×5/P1×7/P2×5），属方案迭代而非实现偏离；同文件此前补记 C10。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-8238e68056] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8238e68056（本次 2 个文件，载体共 2 个）
- [s-8238e68056] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8238e68056（本次 2 个文件，载体共 2 个）
- [s-29ec7a708f] T2a 质量轮结论：未通过（5 个问题）
- [s-29ec7a708f] T2a 质量轮结论：通过（8 个问题）
- [s-29ec7a708f] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8238e68056（本次 5 个文件，载体共 8 个）
- [s-cd9f731e2c] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8238e68056（本次 6 个文件，载体共 14 个）
