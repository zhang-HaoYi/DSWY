# examples-model-接班yolov8-demo

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-11T08:48:38.498Z
> 会话：s-571e693ce8（session-fed54275-a49a-44d5-a5e9-a51fed127581）
> 路线裁定：路线裁定：四个子任务共享 examples/model 源码、examples/CMakeLists.txt、res 与引用改指面 → 全部按路线 1（共享最终质量轮），无 B 段。执行顺序 T1 → T2 → T3 → T4 严格串行（读写集重叠、互为前提：T2 依赖 T1 的 main/ui，T3 依赖 T1 的 model 就位才能改指，T4 依赖 T3 的路径定型），全部完成后统一进入最终质量轮（全量编译 + 验收实测 + 跨任务对比）。任一任务实现轮 → 只读质量轮 →（未过）修复轮 → 修复审查轮。

---

## 0. 目标与范围

在 examples/ 下新建交付物 model（单 exe，目标名 model），将 examples/yolov8_demo 的 train_yolov8.cpp(996行) 与 run_yolov8.cpp(4330行) 按模块拆分整合为多文件工程：复刻与 yolov8_demo 完全相同的终端 TUI 与训练/推理两种模式，顶层主菜单改为「1 训练 / 2 推理 / 命令行 / 0 退出」；修复控制台直出与全屏差异渲染互相覆盖的 bug——TUI 活跃期间一切提示文本与错误信息（含 LOG、库侧 printf、stderr）由终端 UI 承接；暴露双通道链式命令接口（argv 一次性执行 + TUI 内主菜单「命令行」项执行后回菜单），命令集为 --help、--train、--run/--infer、--list-models、--list-datasets、--config（可链式接 --train/--run 按超参执行），无 --quit；将 res(385MiB) 复制到 examples/model/res（old 侧不留 res），随后从 CMake 摘除全部 yolov8_demo 目标（examples 侧 yolov8_train/run_yolov8/run_yolov8_e2e 与子目录 + tests/ai/demo 的同名腐化目标及其源码目录一并移入 old/），并把 78 个测试文件 147 处 examples/yolov8_demo 引用改指新路径；同步新建 docs/开发手册/examples/model/ 手册与根文档。全程按 STANDARDS.md 执行。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 单 exe 交付：CMake 目标名必须是 model，输出落 build/bin/<Release|Debug>/model/（STANDARDS §5），且 examples 聚合目标能自动收集到它** |  | cmake --build build --config Release --target model 成功，产物在 build/bin/Release/model/model.exe；grep examples/model/CMakeLists.txt 存在 add_executable(model ...)，examples/CMakeLists.txt 无新增硬编码目标清单 |
| **C2 分文件编写，不写单文件巨石（STANDARDS §5）；命名遵循 §1（文件蛇形、类大驼峰、成员尾下划线、常量 k 前缀），注释遵循 §3（禁止 **、反引号、围栏、emoji）** |  | examples/model/ 下源码按 ui/train/run/log_sink/cli/app 等职责拆分为多个 .h/.cpp，最大单文件不超过 1600 行；STANDARDS §7 自查清单逐项过 |
| **C3 终端 UI 与训练/运行模式与 yolov8_demo 相同：训练侧 18 项配置菜单+确认菜单+新建项目，推理侧 9 项配置菜单+V1/V2/V3 引擎分发，控件仍用 interactive_menu/text_input/canvas** |  | 菜单项逐项对照表（原行号 → 新位置）比对，项数、默认值、交互键位一致；质量轮走查两套菜单 |
| **C4 bug 规避：TUI 活跃期间不得有任何文本绕过 UI 直写终端（LOG 走 print()→std::cout、库侧 dag_trainer 的 printf/fprintf、stderr、第三方输出），所有提示与错误信息由终端 UI 承接** |  | grep examples/model 源码无裸 std::cout/cerr/printf 直出（承接层除外）；实测训练期间 Epoch/val/test 行进入 UI 日志窗（terminal_console_output），画布无撕裂/覆盖；一次性 argv 模式（无 TUI 活跃）允许直写控制台 |
| **C5 链式命令接口双通道、同一套解析器：argv 一次性执行后退出（退出码 0，参数错误 2）；TUI 主菜单「命令行」项经输入框执行后回菜单；命令集 = --help/-h、--train <模型名称或模型配置路径> <数据集名称或数据集路径> <次数> ......、--run/--infer、--list-models、--list-datasets、--config <路径>（可链式接 --train/--run 按超参执行）；不设 --quit/--status** |  | argv 与 TUI 内各实测全部命令；--help 文本完整列出全部命令与示例；非法参数报错经 UI 承接且退出码为 2 |
| **C6 res 复制到 examples/model/res，old 侧不留 res；模型/数据集定位仍走 exe 同级 res（保持 get_resource_path / ModelManager 契约）** |  | examples/model/res/{datasets,models} 存在且文件数与原 res 一致（3875 文件）；old/yolov8_demo/ 无 res；--list-models/--list-datasets 与训练实跑能读到资产 |
| **C7 CMake 摘除全部 yolov8_demo 目标：examples/CMakeLists.txt 的 add_subdirectory(yolov8_demo)、examples/yolov8_demo/CMakeLists.txt（yolov8_train/run_yolov8/run_yolov8_e2e 三目标）、tests/ai/CMakeLists.txt 的 add_subdirectory(demo) 与 tests/ai/demo/CMakeLists.txt（同名腐化目标），源码目录移入 old/** |  | grep -r 'add_subdirectory(yolov8_demo)|add_subdirectory(demo)' 与三目标名在 CMake 树中零命中；cmake 配置通过；--target yolov8_demo/yolov8_train/run_yolov8 均不存在；examples/yolov8_demo 与 tests/ai/demo 目录不再存在，old/yolov8_demo、old/ai-demo（或等价名）就位 |
| **C8 受影响引用全部改指：78 个测试文件 147 处 examples/yolov8_demo/... 改指实际存在的新路径（res 资产 → examples/model/res/...；源码锚点 → old/yolov8_demo/...），不留死链** |  | grep -r 'examples/yolov8_demo' tests/ 与 src/ include/ 零命中（历史叙述性文档除外，须逐条判定）；受影响测试构建通过，资产缺失按 SKIP 口径不新增失败 |
| **C9 手册与根文档同轮同步：新建 docs/开发手册/examples/model/（README 总册含最小开始与分册索引 + 分册，engine 样式）；修正既有手册/README/CONTEXT 中指向 examples/yolov8_demo 的死链；CHANGELOG 增条目、CONTEXT 更新进行中、README 增示例入口** |  | 手册存在且含最小开始与索引表、页首引言标模块文件路径、表格化、路径自仓库根书写；STANDARDS §9.2 引用有效性核查无死链；三文档版本指针一致 |
| **C10 工作区基线隔离：开工时 git status 548 条改动（含 run_yolov8.cpp +1738/-446 等用户并行改动）是既有基线，本任务只处理自己的路径，收尾提交只暂存基线之外的本次变更** |  | 任务开始与各轮结束各记一次 git status 快照对比；提交清单逐路径核对归属 |
| **C11 探针图片禁令（用户裁定）：model 训练不得产出 val_epoch_N_s<idx>.png 类逐样本探针图片（已有 val_epoch_N.png 拼图即可）；机制为库侧加开关——dag_trainer 逐样本落盘处加可视化配置开关，默认值保持现状（开启，既有测试不破），model 训练配置置为关闭** | 源头 dag_trainer.cpp:3554-3576 无条件硬编码 | model 短训后 vis 目录只含 val_epoch_N.png 拼图与曲线，grep 无 _s<idx>.png；开关默认值不变 → 依赖该文件名的既有测试（test_yolov8_train_side_probe 等）仍绿；按 STANDARDS §4.1 为新开关补测试钉住两种取值行为 |
| **C12 性能统计保留（用户裁定）：V1/V2/V3 结束期间的性能统计（print_exit_observability 等收尾汇总）允许且必须保留** |  | 推理退出时性能统计行完整输出（TUI 活跃期经日志承接进 UI，一次性模式直写控制台）；grep 收尾统计函数未被删减 |
| **C13 视频输入模式（用户裁定）：run 新增视频输入源，与相机互斥（选了视频不能选相机，反向同样）；cv 窗口实时刷新、帧按比例缩放显示、每帧绘制检测框** | 与图片/相机输入并列的第三种输入源 | 配置菜单与命令均可选视频源；选视频后相机项被互斥锁定并给出 UI 提示，反向同样；实测视频文件推理时 cv 窗实时刷新且每帧有检测框，帧缩放不畸形 |
| **C14 调试层全关（用户裁定）：model 程序内 v3 调试层与 rhi 调试层一个都不允许开启，范围为四层全关——V3 profile 层（MYLIB_V3_PROFILE）、RHI 调试层（RHI_DEBUG_ENABLE）、DX12 原生调试层、Vulkan validation** | 两层是编译期联动宏（MYLIB_V3_PROFILE → MYLIB_DEBUG_PROFILE → RHI_DEBUG_ENABLE，Debug 构型缺省开）；口径 = Release 构型验收（缺省即关）+ model 入口不声明 MYLIB_V3_PROFILE_DECLARE_LAYER 静态实例、不调用 rhi::debug::enable_debug_layer()、不设任何强制开宏；**不在单个目标上改 MYLIB_V3_PROFILE 宏**（与库 TU 冲突会 ODR 违规，头文件明文警告） | grep examples/model 无 MYLIB_V3_PROFILE_DECLARE_LAYER、enable_debug_layer、MYLIB_DEBUG_PROFILE_FORCE=1、MYLIB_RHI_VK_VALIDATION；Release 构型实跑 model，启动日志与退出无「RHI 调试层退出报告」「[V3-PROFILE]」类层输出，DX12 探测行显示调试层非 ON |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| model 交付物 | 不存在；examples/yolov8_demo 仅 2 个巨石源文件 + 3 个 CMake 目标 | examples/model/ 多文件工程 + 单目标 model，exe 落 build/bin/<cfg>/model/ |
| 终端 UI 承接 | 287 处 LOG 直写 std::cout + 库侧 dag_trainer 4 处 printf/fprintf + 无任何 rdbuf/callback 承接 → 与差异渲染互相覆盖 | TUI 活跃期间 0 处直出，全部提示/错误进 terminal_console_output 日志窗，画布不撕裂 |
| 命令接口 | train 侧无 argv；run 侧单通道 1 套 CLI（--engine/--model/--image/--frames/--conf/--task/--npy-input/--help），无 --train | 双通道 6 类命令（--help/--train/--run/--list-models/--list-datasets/--config 链式），argv 与 TUI 内同源 |
| yolov8_demo CMake 目标数 | 4 个（examples 侧 yolov8_train/run_yolov8/run_yolov8_e2e + tests 侧同名腐化目标）+ 2 处 add_subdirectory | 0；两处源码目录移入 old/ |
| tests/ 中 examples/yolov8_demo 引用 | 78 个文件 147 处 | 0 处死链（res 改指 model，源码锚点改指 old） |
| 开发手册 | model 无手册；run_yolov8 寄居 docs/开发手册/ai/neural_network/v3/demo.md | docs/开发手册/examples/model/ README + 分册（训练/推理/终端UI与日志承接/命令接口） |

## 3. 明确不做

- 不保留 run_yolov8_e2e 等价的 MYLIB_V3_E2E_PROFILE 性能探针目标（验收档未选含 e2e 探针）
- 不修改库侧实现来消除直出：src/message/print.cpp、include/UI/Terminal/* 一律不动，日志承接与 stdout/stderr 重定向全部在 model 侧完成；**唯一库侧例外是 C11 的逐样本落盘开关**（用户裁定的外科手术式改动，默认值保持现状），其余确需反哺库时先停下向用户说明
- 不改 UI 控件外观与交互键位（interactive_menu/text_input/canvas 的视觉与操作保持原样，仅新增顶层菜单项与命令入口）
- 不新增 --quit/--status/--entry/--threads/--out/--multitask 等命令
- 不迁移或改写 examples/灵枢、云杼等其他 examples；不动 res 内容本身（只复制，不清理、不重命名数据集/模型）
- 不做 Linux 侧适配验证（保持既有平台守卫即可，验收以 Windows 为准）
- 不清理用户并行的 548 条既有改动，不碰 build/ 产物目录结构

## 4. 关键决策

- 用户裁定（m003 问答）：cmake 摘除「都摘」——tests/ai/demo 的同名 yolov8_demo 目标属废弃分支腐化测试，源与目标一并摘除并移入 old/
- 用户裁定：res 复制到 model 后 old 侧不留 res（省 385MiB）
- 用户裁定：78 个测试文件的引用全部改指新路径，不接受测试退化为 SKIP
- 用户裁定：单 exe UI 采用顶层三选一菜单（训练/推理/退出）
- 用户裁定：命令接口为 TUI 内 + argv 双通道、同一解析器；命令集为一次性程序语义，argv 执行完退出、TUI 内执行完回菜单，不设 --quit
- 用户裁定：命令集含 --run/--infer、--list-models、--list-datasets、--config（可链式接 --train/--run 按超参执行）
- 用户裁定：验收档为 编译+菜单+命令+短训+推理（不做 e2e 探针）
- 用户裁定：新建 docs/开发手册/examples/model/ 手册，与代码同轮交付
- 实现要点：日志承接在 model 侧完成（null rdbuf + set_output_callback + C stdout/stderr 级泵入），不动库代码；机制选择须先核验 console_writer.h 的句柄持有方式，防止重定向劫持 TUI 出帧通道
- 用户裁定（17:46 消息）：原 yolov8_demo 含部分探针属违规——「产生val集的时候，已经有了val_epoch_40.png，但又生成了val_epoch_40_S50.png等探针图片」，model 不得产出此类逐样本探针图
- 用户裁定（17:46 消息）：「v1/2/3结束期间的性能统计是允许的」——收尾性能统计保留
- 用户裁定（17:46 消息）：「run添加一个模式，在视频上跑（与相机互斥，选了视频不能选相机），都是实时刷新cv窗口（记得缩放），每帧绘制检测框」
- 用户裁定（问答 q12）：探针图片消除机制取「库侧加开关，model 关闭」（默认值保持现状，既有测试不破）
- 用户裁定（问答 q13）：视频模式并入 T1 实现轮，不另设 T5
- 用户裁定（17:46 消息）：「model程序内，v3调试层与rhi调试层一个都不允许开启」
- 用户裁定（22:21 消息）：新增需求「终端ui增强：文本输入框与剪贴板功能 中文 utf-8 输入兼容修复」，记为 T5
- 用户裁定（问答 q15 scope 自定义答复）：「不需要扩大接触面，这是人工验收暴露的bug面，根据编写手册的反哺约束，该要求符合反哺要求与规则」——按 STANDARDS §8 反哺放行库侧改动，接触面最小化
- 用户裁定（问答 q15 clipboard）：剪贴板功能仅粘贴进输入框（不做复制）
- 用户裁定（问答 q15 placement）：记为方案新增 T5；并随后裁定（22:31 消息）「根据skill，在符合要求的情况下，允许并行加速任务」——满足 routes.md 四条判据即可与在跑任务并行

## 5. 风险

- run_yolov8.cpp 存在 +1738/-446 未提交并行改动：整合必须以当前工作区版本为准，不得基于 HEAD 版本，且收尾提交须与用户改动区分（C10）
- C stdout/stderr（printf）与 Win32 出帧句柄的重定向相互作用未经验证，可能需要换机制（如 fd 泵前置复制句柄）；若必须改库才能实现承接，停下向用户说明
- V3 分支占 run 侧 51% 行数且含宏门控（DEMO_TRACE、MYLIB_V3_E2E_PROFILE）与文件级静态全局，拆分易引入行为回归
- 147 处引用含注释、双路径候选（SOURCE_DIR + build/bin/Release/yolov8_demo/res）与叙述性文字，盲替换会误伤
- res 复制 385MiB 耗时且磁盘占用翻倍窗口期；res 被 .gitignore 忽略，复制产物不入库
- 既有手册以 examples/yolov8_demo/run_yolov8.cpp 行号为锚点（v3 系列手册 30+ 处），文件拆分后行号锚点失效，需逐条判定改指新文件或 old 归档
- 老测试可能链接或包含被摘目标的源码（非仅路径字符串），T3 须先审计再动手

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · model-骨架与源码整合

**路线：** 路线 1
**改动意图：** 把两个巨石文件按职责拆分整合进 examples/model：公共块（GpuBackendType、device_to_string、配置结构）去重合并；训练块、推理块（V1/V2 与 V3 分支分开）、UI 菜单块、日志承接块各自成文件。顶层主菜单按裁定改为「1 训练 / 2 推理 / 命令行 / 0 退出」，进入训练/推理后菜单与 yolov8_demo 逐项一致。同步实现日志承接层（model 侧）：null_streambuf 换 std::cout.rdbuf + MES::set_output_callback 收集 LOG，库侧 printf/fprintf 走的 C stdout/stderr 在 TUI 活跃期用 fd 级重定向泵入 UI（机制须先核验 console_writer 的句柄持有方式，保证不劫持出帧通道）；TUI 未激活的一次性 argv 模式不承接、直写控制台。
**涉及范围：** examples/model/CMakeLists.txt（新建）、examples/model/{main.cpp, app 配置与公共块, ui/*, train/*, run/*(含 V1V2 与 V3), log_sink/*}（新建，源自 examples/yolov8_demo/train_yolov8.cpp 与 run_yolov8.cpp 的拆分整合）、examples/model/res/（从 yolov8_demo/res 复制）、examples/CMakeLists.txt（加 add_subdirectory(model)）、src/AI/neural_network/training/dag_trainer.cpp（仅 C11 逐样本落盘开关一处）及其可视化配置头（开关字段与默认值）

**质量门：**

- [ ] cmake --build build --config Release --target model 通过，产物在 build/bin/Release/model/model.exe
- [ ] examples/model/ 分文件成形，最大单文件 ≤1600 行，命名/注释过 STANDARDS §7 自查
- [ ] 菜单对照表逐项一致（训练 18 项+确认+新建项目、推理 9 项+引擎分发、主菜单含命令行入口）
- [ ] TUI 活跃期间实测：启动训练后 Epoch/val/test 进度行出现在 UI 日志窗，画布无覆盖/撕裂（C4 达标）
- [ ] examples/model/res 文件数与原 res 一致，训练与推理能按 exe 同级 res 定位到模型与数据集
- [ ] C11：model 短训后 vis 目录无 _s&lt;idx&gt;.png 逐样本探针图；开关默认值保持现状，依赖该文件名的既有测试仍绿；新开关有测试钉住
- [ ] C12：V1/V2/V3 收尾性能统计完整保留
- [ ] C13：视频输入源可用，与相机互斥（双向），cv 窗实时刷新、帧缩放、每帧绘框实测通过
- [ ] C14：model 进程内 v3 调试层与 rhi 调试层均未开启（按裁定口径逐项核验）

### T2 · model-链式命令接口

**路线：** 路线 1
**改动意图：** 实现单一命令解析器供双通道复用：argv 通道一次性执行后退出（成功 0、参数错误 2，错误文本直写控制台）；TUI 通道从主菜单「命令行」项经 text_input 输入，执行后回菜单，一切提示/报错经 UI 承接。命令集：--help/-h 全量帮助、--train <模型名称或模型配置路径> <数据集名称或数据集路径> <次数> ......、--run/--infer、--list-models、--list-datasets、--config <路径> 后可链式接 --train/--run 按配置超参执行；不设 --quit。
**涉及范围：** examples/model/cli/*（新建命令解析器）、examples/model/main.cpp（argv 分流）、examples/model/ui/*（主菜单「命令行」项 + 输入框执行回菜单）

**质量门：**

- [ ] argv 与 TUI 内各实测 6 类命令全部通过，含 --config 链式 --train 的超参生效验证
- [ ] --help 文本完整（每命令的参数、位置参数含义、示例），TUI 内执行 --help 由 UI 呈现
- [ ] 非法参数/缺参报错：argv 通道退出码 2 且文本完整；TUI 通道报错进 UI 日志窗不破坏画布
- [ ] --list-models/--list-datasets 输出与 res 实际内容一致

### T3 · yolov8-demo-摘除迁移与引用改指

**路线：** 路线 1
**改动意图：** 摘除全部 yolov8_demo 目标与子目录（examples 侧三目标 + tests/ai/demo 同名腐化目标，按用户裁定源与目标一并摘）；examples/yolov8_demo 源码与 CMakeLists 移入 old/yolov8_demo/（res 不随行，已复制到 model），tests/ai/demo 整目录移入 old/；随后把 tests 中 147 处 examples/yolov8_demo/... 改指实际存在路径（res → examples/model/res/...，源码锚点 → old/yolov8_demo/...），逐条判定而非盲替换。
**涉及范围：** examples/CMakeLists.txt、tests/ai/CMakeLists.txt、examples/yolov8_demo/**（移出）、tests/ai/demo/**（移出）、old/**（移入）、tests/ 下 78 个含引用的测试文件、受影响的探针/脚本路径字符串

**质量门：**

- [ ] cmake 配置通过；--target yolov8_demo/yolov8_train/run_yolov8 全部不存在；examples 聚合目标构建通过
- [ ] grep 'add_subdirectory(yolov8_demo)|add_subdirectory(demo)' 与三目标名在 CMake 树零命中
- [ ] examples/yolov8_demo、tests/ai/demo 目录已不存在；old/ 下按既有惯例就位且无 res
- [ ] grep 'examples/yolov8_demo' 在 tests/ src/ include/ 零命中（叙述性历史文档逐条判定后归 T4 或保留说明）
- [ ] 受影响测试构建通过，资产口径下不新增失败（SKIP 不算失败）

### T4 · model-手册与根文档同步

**路线：** 路线 1
**改动意图：** 按 STANDARDS §6 与灵枢范式建 model 手册（README 总册含最小开始与分册索引；分册：训练、推理、终端UI与日志承接、命令接口），页首引言标模块文件路径；修正既有手册/根文档中 examples/yolov8_demo 死链；根三文档按 §9 职责分工更新（CHANGELOG 详载、CONTEXT 进行时、README 入口摘要），版本指针三处一致。
**涉及范围：** docs/开发手册/examples/model/**（新建 README+分册）、docs/开发手册/ai/neural_network/v3/demo.md 等含旧路径的手册页、README.md、CHANGELOG.md、CONTEXT.md

**质量门：**

- [ ] 手册 README 含最小开始与分册索引表，分册表格化、路径自仓库根书写、engine 样式
- [ ] 全仓指向 examples/yolov8_demo 的文档链接零死链（§9.2 引用有效性）
- [ ] CHANGELOG 新增条目（Added/Fixed/验证/挂账）、CONTEXT 里程碑与进行中更新、README 增 model 示例入口
- [ ] 根三文档版本指针一致，README 不另写规范表述

### T5 · term-input-输入框剪贴板与UTF-8输入兼容（2026-12-11 22:21 用户新增）

**路线：** 路线 1（并入本方案谱系，与 T1–T4 共享最终质量轮）
**执行方式：** 允许并行加速——用户裁定（22:31 消息）「根据 skill，在符合要求的情况下，允许并行加速任务」。并行判据按 routes.md 执行方式四条：本任务写集 = include/UI/Terminal/*、src/UI/Terminal/*、tests/UI 下新增测试，与 T1 写集（examples/model/**、dag_trainer.cpp、tests 下 C11 测试）文件级不相交；互不构成前提；检查点任务号 T5 独立；构建产物争用已声明——**每次构建前必须检测活跃 cmake/ninja/cl 进程，有则等其结束，不得并发第二个构建**。model 侧 input_text 接线若涉及 T1 正在写的 examples/model/ui/* 文件，待 T1 落盘后再补，不与 T1 抢写。
**改动意图：** 人工验收暴露的 bug 面（用户裁定 22:21 消息）：「终端ui增强：文本输入框与剪贴板功能 中文 utf-8 输入兼容修复」。范围裁定（问答）：仅粘贴进输入框（不做复制）；层级裁定：「不需要扩大接触面，这是人工验收暴露的bug面，根据编写手册的反哺约束，该要求符合反哺要求与规则」——即按 STANDARDS §8 反哺条款放行库侧改动，但**接触面最小化**：只改输入链路与粘贴必需处，不改控件外观与既有键位。方案原非目标「不动 include/UI/Terminal/*」对本任务放开（C11 之外的第二处库侧例外，由本条裁定授权）。
**涉及范围：** include/UI/Terminal/*（text_input 按键读取、UTF-8/宽字符转换、Ctrl+V 粘贴）、src/UI/Terminal/*（如存在对应实现）、tests/UI 下新增 test_*（§4.1，debug::test 注册 CTest）、（T1 落盘后）examples/model/ui/ui_session.cpp 的 input_text 接线核对

**质量门：**

- [ ] 输入框 Ctrl+V 粘贴剪贴板文本可用，中文/多字节文本粘贴不乱码不截断
- [ ] 中文 UTF-8 键入实测正确（候选、上屏、渲染均正常），原 bug 面修复
- [ ] diff 接触面核对：仅输入/粘贴必需处，无控件外观与既有键位改动
- [ ] 新测试按 §4.1 覆盖粘贴与中文输入两种行为并注册 CTest；受影响既有测试回归绿
- [ ] 库变更后受影响 test_<主分支> 与 examples 聚合目标构建通过

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-571e693ce8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-571e693ce8（本次 1 个文件，载体共 1 个）
- [s-6b2f9669a0] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-571e693ce8（本次 2 个文件，载体共 3 个）
- [s-89623bebf9] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-571e693ce8（本次 9 个文件，载体共 12 个）
