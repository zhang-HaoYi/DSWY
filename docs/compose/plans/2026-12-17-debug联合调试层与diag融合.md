# debug联合调试层与diag融合

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-17T07:37:42.664Z
> 会话：s-191055e0d5（session-eb984812-78f9-40ab-885e-a0c3e7e97782）
> 路线裁定：A 段（路线 1）整体串行，一旦开始必须全部完成：T1 包袱清理 → T2 开关聚合 → T3 输出原语统一 → T4 证据复用+不变量测试 → T5 diag 融合 → T6 ASAN 管道 → 最终质量轮（全量编译+全量 CTest+跨模块对比，覆盖全部子任务）

---

## 0. 目标与范围

以库内 debug 模块主分支为联合调试层，对 rhi 与 neural-network 两个重型分支的调试层做四层联合改造（开关聚合、输出原语统一、栈/符号证据复用、两层同开不变量测试），同步完成三件事：把 include/debug/diag后期增强参考/（git 零跟踪，243.6MB）的崩溃语境诊断能力吸收进 debug 模块后删除该文件夹并回收 .gitignore 两行；按 STANDARDS.md §0/§1 清除 debug 层机械违规历史包袱（蛇形类名按 §1.4 容忍）；debug 测试分支支持 ASAN 自拉起管道链路——MYLIB_ENABLE_ASAN 启用时测试框架经命令行收到 ASAN-TEST-<测试项目> 指令（走框架既有 argv 通道，全部既有 main 零适配），子实例跑真测试、父实例管道拉起自身并解析子进程 stderr 的 AddressSanitizer 报告判定结果，未启用时零行为变化。全部 6 个子任务共享 debug 模块与 cmake 文件，按路线 1 串行执行，最终质量轮统一验收。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 基线隔离：用户并行改动（examples/数据集标注 等工作区 55 条基线）原样保留，收尾只暂存本任务改动路径** |  | git diff --staged 清单不含基线路径；examples/数据集标注 无本任务改动 |
| **C2 联动不变量：封死 RHI_DEBUG_ENABLE 的 -D 覆盖口，RHI_DEBUG_ENABLE == MYLIB_DEBUG_PROFILE == MYLIB_V3_PROFILE 派生链严格成立且有断言测试钉住** |  | rhi_debug_config.h 无 #ifndef RHI_DEBUG_ENABLE 覆盖口；新增 CTest 用例断言三宏相等且通过 |
| **C3 ODR 纪律：禁止目标级 COMPILE_DEFS 传播 MYLIB_V3_PROFILE/MYLIB_DEBUG_PROFILE，调试开关只经唯一 cmake 入口全局传播** |  | grep tests/**/CMakeLists.txt 无 target_compile_definitions.*MYLIB_V3_PROFILE；统一入口在 cmake/Variables.cmake 登记 |
| **C4 STANDARDS 合规：新增/变更代码逐条过 §7 自查（蛇形命名、成员尾下划线、全局 g_、宏全大写、注释禁 ** /反引号 / emoji、头源分离、新测试用 debug::test 注册 CTest、手册同轮同步）** |  | 质量轮按 §7 逐项核对；grep 注释禁令零命中 |
| **C5 diag 融合次序：先完成能力吸收与结论沉淀，后删除文件夹；删除后回收 .gitignore:11-12 两行** |  | include/debug/diag后期增强参考/ 不存在；git check-ignore 不再命中该路径；结论已入 CHANGELOG/手册 |
| **C6 ASAN 两态：启用态（MYLIB_ENABLE_ASAN=ON）自拉起+管道+stderr 解析全链路可验证；未启用态测试行为与现状完全一致、零额外开销** |  | 两态分别构建并跑测试；关闭态下测试输出与现状回归一致；开启态注入故障可检出 ASAN 报告 |
| **C7 框架兼容：ASAN-TEST-<测试项目> 走 init()/run_all_tests() 既有 argv 通道，全仓既有测试 main（init+run_all_tests 骨架）零修改即可工作** |  | 既有测试源码无为 ASAN 而改的 main；新增指令解析有单元测试 |
| **C8 回归门：每轮受影响的 test_debug/test_rhi/test_ai 聚合目标与 examples 聚合目标构建通过，相关既有测试回归绿** |  | 构建日志与 CTest 结果入检查点 |
| **C9 手册同步：debug/rhi/neural-network 手册页与代码同轮变更，修正已过期证据（executor.md:265、gpu_backend.md:401,423、debug_hook.h:18、examples/model/main.cpp:6 的错误 API 名）** |  | 手册页与代码 diff 同轮提交；死链 grep 零命中 |
| **C10 ipc 分离（用户 m00116/m00118 裁定）：T6 拉起自身必须用库的 ipc 通讯分支（communication/comm，如 comm::ProcessPipe 三管道），不用裸 CreateProcessW 拼装；debug 因此依赖 comm，ASAN 调试功能必须用独立 cmake 目标与 debug 核心分离，只服务 test 分支的 asan 功能。目标命名规则：先看 debug::test 的框架目标名——是 mylib_debug_test 则 asan 功能编译为 mylib_debug_test_asan，否则编译为 mylib_debug_asan（现状已确认框架目标=mylib_debug_test ⇒ 目标名=mylib_debug_test_asan）** | 用户原话：「debug-asan-pipeline 拉起自身使用库的ipc通讯分支，注意：由于为debug拉取了comm分支，所以，需要使用cmake目标分离asan调试，为test分支的asan功能」「看看debug::test的目标是mylib_debug_test还是mylib_debug，asan功能以mylib_debug（_test）_asan编译」 | 框架目标名经 src/debug/test/CMakeLists.txt 核实；ASAN 目标名 = mylib_debug_test_asan（或按规则为 mylib_debug_asan）；mylib_debug 核心目标不新增 comm 依赖；T6 实现走 comm::ProcessPipe；关闭态 mylib_debug 链接集与现状一致 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| AI+rhi 调试总开关层数 | 7 层（_DEBUG/FORCE/(-D)V3_PROFILE/派生 DEBUG_PROFILE/RHI_DEBUG_ENABLE(-D可覆盖)/目标级COMPILE_DEFS/运行期set_debug_level），且目标级定义造成 ODR 混态 | ≤2 层（cmake 唯一入口 + 运行期级别），-D 覆盖口封死，ODR 混态清零 |
| rhi debug_layer::enable() 生产调用点 | 0（调试层死状态） | ≥1 接线点且有两层同开不变量测试 |
| 两层同开不变量测试 | 0（仅探针打印三宏无断言） | ≥1 个 CTest 断言用例 |
| diag后期增强参考 文件夹 | 109 文件 / 243.6MB，位于 include/，git 零跟踪 | 删除；能力吸收进 debug 模块；.gitignore 回收两行；日志结论沉淀文档 |
| debug 层机械违规条目 | 9 类（m_frames、9 个大驼峰自由函数、s_ 全局、_debug_* 小写宏、README 死链/过宽表述、测试层级/聚合/覆盖缺口） | 0（蛇形类名按 §1.4 容忍不动） |
| 退出期安全写实现份数 | 3 份（rhi debug_exit_report / NN profile_layer / train_profile 各自 fopen+幂等，同一风险论证复述三遍） | 1 个 debug 主分支共享原语，三处改用 |
| env 解析器份数 | 6 份平行实现（真值表与求值时机不一致） | 1 个 mylib::debug::env_on，统一真值表 |
| MYLIB_ENABLE_ASAN 可用性 | 仅 MSVC+CMAKE_BUILD_TYPE=Debug 单分支消费；VS 多配置下 CMAKE_BUILD_TYPE 为空永不生效；与测试零传导 | 多配置生成器下可用；传导到测试；启用时自拉起管道检测链路验证通过 |
| GL/VK 与 DX12 调试插桩差 | DX12 98 处 RHI_TRACE，GL/VK 0 处（另有无前缀 RHI_GL_* 旁路） | 本轮不补齐（挂账），旁路开关至少纳入统一映射表 |

## 3. 明确不做

- 不改 13 个蛇形类名（test_case、stack_trace、runner_config 等，STANDARDS §1.4 明文容忍；改名波及 250+ 测试文件留下期）
- 不把联合层扩到 rhi/neural-network 以外的模块（用户确认：本期只做这两个的联合层；UI、CV、parser 等只在被触碰处顺手靠拢。注：T6 为 ASAN 拉起引入 comm 依赖属构建依赖，不算联合层扩面）
- 不补齐 GL/VK 后端的 RHI_TRACE 插桩（P4 挂账，DX12 为当前主取证路径）
- 不重写 MES::print 日志子系统本体（只做级别映射与 env 接入）
- 不提交用户并行改动；不动 examples/数据集标注 等基线外路径
- 不建 git 分支、不做历史重写（diag 文件夹本就未被跟踪）
- 不吸收 dbgmon.exe 外部调试器工具形态进库 API（能力以进程内 VEH 形态吸收，工具源码结论沉淀文档）

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · debug-baggage-cleanup

**路线：** 路线 1
**改动意图：** 清除 debug 层机械违规历史包袱：stacktrace.hpp/cpp 的 m_frames 成员改蛇形尾下划线；test_runner.cpp 9 个大驼峰自由函数改蛇形；assert.cpp/test_macros.cpp/test_runner.cpp 的 s_ 全局改 g_（thread_local 命名空间级同口径）；test_assertions.h 的 _debug_* 小写内部宏改全大写；include/debug/README.md 修复 docs/debug/ 死链与「Release 自动为空」过宽表述；补 tests/debug/ 目录层级（迁移 test_debug_test_sample）与 test_debug 聚合目标；补 assert/stacktrace/symbol 行为测试。蛇形类名按 §1.4 不动。
**涉及范围：** include/debug/**、src/debug/**、tests/misc/test_debug_test_sample.cpp、tests/CMakeLists.txt、tests/debug/（新建）、docs/开发手册/debug/**

**质量门：**

- [ ] grep include/src debug 无 m_frames、无 s_handler/s_current_result/s_crash_buffer、无 _debug_ 小写宏、test_runner.cpp 无大驼峰自由函数
- [ ] README.md 死链修复、过宽表述与手册口径一致
- [ ] tests/debug/test_*.cpp 存在并注册 CTest，test_debug 聚合目标构建通过
- [ ] assert/stacktrace/symbol 新测试绿
- [ ] §7 自查清单逐项过，手册页同轮同步

### T2 · debug-switch-aggregation

**路线：** 路线 1
**改动意图：** 开关聚合：封死 include/rhi/debug/rhi_debug_config.h 的 #ifndef RHI_DEBUG_ENABLE 覆盖口（保派生严格，外部 -D 改为报错提示走统一入口）；在 cmake/Variables.cmake 新增唯一入口 option（MYLIB_DEBUG_LAYER）全局转 -DMYLIB_V3_PROFILE=1，移除 tests/ai/neural_network/CMakeLists.txt:3370、v3/probe/CMakeLists.txt:100,251 三处目标级 COMPILE_DEFS（ODR 混态清零，探针改走统一入口）；DEBUG_BUILD_TESTING 定义点上移 Variables.cmake；MYLIB_PERF_FENCE_STATS（缺省1）/MYLIB_V3_E2E_PROFILE（缺省0）缺省口径归一并登记；enable_debug_log 恒 false 与 RHI_GL_* 无前缀旁路纳入统一映射表。
**涉及范围：** cmake/Variables.cmake、CMakeLists.txt、include/rhi/debug/rhi_debug_config.h、include/mylib/debug_profile.h、include/rhi/types.h、include/rhi/compute_shader.h、include/rhi/opengl/gl_command.h、tests/ai/neural_network/CMakeLists.txt、tests/ai/neural_network/v3/probe/CMakeLists.txt、docs/开发手册/debug/**、docs/开发手册/rhi/debug/**

**质量门：**

- [ ] rhi_debug_config.h 无 #ifndef 覆盖口，外部 -D 有明确报错
- [ ] grep tests CMakeLists 无 target_compile_definitions.*MYLIB_V3_PROFILE
- [ ] MYLIB_DEBUG_LAYER 入口在 Variables.cmake 登记并消费
- [ ] 旁路开关映射表入手册
- [ ] 两态（入口开/关）构建通过，既有 rhi/nn 测试回归绿

### T3 · debug-output-primitives

**路线：** 路线 1
**改动意图：** 输出原语统一：debug 主分支新增共享原语——安全写文件（文件句柄+幂等一次，基于 crash_safe_print 扩展，退出期零堆零锁）与统一 env 解析 mylib::debug::env_on(name)（统一真值表 1/on/enable/true/yes 与求值时机）；收编 3 份退出期安全写（rhi/debug/debug_exit_report.h、src/AI/.../v3/run/profile_layer.cpp、src/AI/.../v3/train/train_profile.cpp 改用共享原语，保留「退出期不走 message」铁律）；合并 6 份 env 解析器（rhi_env_on/rhi_dx12_env_on/gl_env_on/fp16_env_on/vk_env_get/normalized_env）到 env_on；新增 MYLIB_DEBUG_LOG_LEVEL env 补运行期日志级别缺口；rhi::debug::debug_level 与 MES::print_type 建立映射（RHI_TRACE 出口不再把级别压平成 _log）。
**涉及范围：** include/debug/**、src/debug/**、include/rhi/debug/debug_exit_report.h、include/rhi/debug/rhi_debug_config.h、include/rhi/compute_shader.h、include/rhi/directx12/dx12_command.h、include/rhi/opengl/gl_command.h、include/rhi/fp16_env.h、include/rhi/vulkan/vk_utils.h、src/runtime/thread_pool.cpp、src/AI/neural_network/v3/run/profile_layer.cpp、src/AI/neural_network/v3/train/train_profile.cpp、docs/开发手册/debug/**

**质量门：**

- [ ] 6 份解析器收敛为 1 个 env_on，grep 旧解析器定义零命中
- [ ] 3 处退出期写改走共享原语，文件头风险论证不再各自复述
- [ ] 级别映射表入手册，RHI_TRACE 出口携带级别
- [ ] MYLIB_DEBUG_LOG_LEVEL 生效有测试
- [ ] 退出期产物 schema 不变（v3_profile.json 等冻结字段零变化），profile 层既有测试回归绿

### T4 · debug-joint-invariant

**路线：** 路线 1
**改动意图：** 证据复用+联动验收：rhi resource_tracker 泄漏报告补分配点栈（复用 debug/stacktrace）；NN gpu_path_telemetry 回退台账补发生点栈；新增「两层同开」不变量测试（断言 RHI_DEBUG_ENABLE==MYLIB_DEBUG_PROFILE==MYLIB_V3_PROFILE，开态下 rhi 追踪与 NN profile 同时产出，关闭态零输出反证）并注册 CTest；修正过期/错误证据：docs/开发手册/ai/neural_network/v3/executor.md:265、gpu_backend.md:401,423（attach_rhi_timeline 惰性挂接已存在）、include/rhi/debug/debug_hook.h:18 与 examples/model/main.cpp:6 的不存在 API 名（enable_debug_layer → debug_layer::enable）。
**涉及范围：** include/rhi/debug/debug_resource.h、include/AI/neural_network/compute/gpu_path_telemetry.h/.cpp、tests/rhi/test_rhi_debug_layer.cpp 或新增 tests/debug/test_joint_debug_layer.cpp、docs/开发手册/ai/neural_network/v3/*.md、include/rhi/debug/debug_hook.h、examples/model/main.cpp

**质量门：**

- [ ] 泄漏/回退记录含栈帧，有测试断言
- [ ] 两层同开不变量测试注册 CTest 且绿（开态双产出+关态零输出）
- [ ] 手册与注释中不存在 enable_debug_layer 与「0 调用者」过期表述
- [ ] test_v3_profile_layer 与 test_rhi_debug_layer 回归绿

### T5 · debug-diag-fusion

**路线：** 路线 1
**改动意图：** diag 融合：把 include/debug/diag后期增强参考/ 的崩溃语境诊断能力吸收进 debug 模块——VEH 进程内现场报告（AV 读/写/DEP 类型、故障地址页状态 VirtualQueryEx、faulting module+RVA、Rip/Rsp/Rbp、带行号 StackWalk64 栈、EXCEPTION_CONTINUE_SEARCH 不吞异常）、符号服务器接入（srv*msdl，SymRefreshModuleList）、栈内存启发式兜底扫描、补全 POSIX 两处留白（__assert_fail 拦截、信号崩溃拦截）；13 份日志结论沉淀（根因=退出期静态析构 compute_context→compute_shader_dispatcher::shutdown 悬垂、显式 shutdown 修复验证有效、V2 推理本身不崩）入 CHANGELOG 与手册；然后删除整个文件夹（109 文件 243.6MB，git 零跟踪）并回收 .gitignore:11-12 两行。
**涉及范围：** include/debug/**（新增崩溃语境头与实现）、src/debug/**、include/debug/diag后期增强参考/（删除）、.gitignore、CHANGELOG.md、docs/开发手册/debug/**

**质量门：**

- [ ] 崩溃语境报告 API 存在且有测试（Windows 侧 AV 现场字段断言；POSIX 侧留白补全有测试或提交说明理由）
- [ ] 符号服务器为可选项不阻断无网环境
- [ ] include/debug/diag后期增强参考/ 不存在，git check-ignore 不再命中
- [ ] .gitignore 两行回收且无其它忽略缺口
- [ ] 13 份日志结论入 CHANGELOG/手册，不含产物本体
- [ ] §4.7 运行产物不入库，include/ 下无非头文件

### T6 · debug-asan-pipeline

**路线：** 路线 1
**改动意图：** ASAN 自拉起管道（C10 ipc 分离裁定）：修复 cmake/Variables.cmake:35 的 MYLIB_ENABLE_ASAN 消费链（根 CMakeLists.txt:74 改多配置感知判定，补 GCC/Clang -fsanitize=address，保留 MSVC /fsanitize=address+/RTC1 摘除）并把启用态传导给测试（编译定义 MYLIB_ASAN_ACTIVE）；test 框架 init()/run_all_tests() 新增 ASAN-TEST-<测试项目> 命令行指令解析（runner_config 新字段）：收到指令的实例走原逻辑跑真测试；未收到但处于 ASAN 启用态的实例作为父实例——**经库的 ipc 通讯分支（communication/comm，comm::ProcessPipe 三管道，run_capture 时序：等退出留 flush 窗口再循环读）拉起自身**传入 ASAN-TEST-<自身测试项目>，读子进程 stderr 解析 ERROR: AddressSanitizer 判定，检出即测试失败、未检出按子实例退出码；**cmake 目标分离：拉起/解析逻辑落在独立 cmake 目标 mylib_debug_test_asan（按 C10 规则：debug::test 框架目标=mylib_debug_test ⇒ 后缀 _asan 挂在框架目标名上；仅 MYLIB_ENABLE_ASAN=ON 时构建并链接 comm），mylib_debug 核心目标不新增 comm 依赖**；未启用态完全走现状路径零变化。
**涉及范围：** cmake/Variables.cmake、CMakeLists.txt:74、src/debug/CMakeLists.txt、src/debug/test/CMakeLists.txt、新建独立 ASAN 目标源（src/debug/test/asan/ 或同级独立 TU）、tests/CMakeLists.txt、include/debug/test/test_runner.h、src/debug/test/test_runner.cpp、include/communication/process_pipe.hpp（复用不改）、新增 tests/debug/test_asan_pipeline.cpp、docs/开发手册/debug/test/test_runner.md

**质量门：**

- [ ] VS 多配置与 Ninja 单配置下 MYLIB_ENABLE_ASAN=ON 均生效
- [ ] ASAN-TEST-<测试项目> 指令解析有单元测试；既有测试 main 零修改兼容
- [ ] 父实例经 comm::ProcessPipe 拉起自身（非裸 CreateProcessW）+stderr 解析注入故障可检出（开态测试）
- [ ] mylib_debug 核心目标链接集不新增 comm 依赖；ASAN 逻辑在独立 cmake 目标 mylib_debug_test_asan（按 C10 规则核对框架目标名后定名）且仅 MYLIB_ENABLE_ASAN=ON 时构建
- [ ] 关闭态构建与测试输出与现状回归一致
- [ ] GCC/Clang 分支有编译验证或提交说明理由
- [ ] 手册 test_runner.md 同轮更新

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-12-17T14:45:03.487Z] T2 质量轮唯一未完成项 E（两态 ctest 独立复跑）在质量轮子代理 qa-t2 会话内三条通道全部实测阻断（pwsh 沙箱拒写 build/、danger-full-access 提权被拒、build 工具不收 ctest），而父会话为 danger-full-access 可写 build/。ctest 属机械执行命令、判定权仍在 qa-t2（父会话只回传原始输出、不自下结论），故由父会话代跑两态 ctest。

- [2026-12-21T23:05:45+08:00] 看门狗更正（用户原话）：先说「定一个20分支后的看门狗，到点后要求子代理立刻返回，移交会话。」，随即纠正「卧槽，打错了，20分钟，就是11：25pm」。以更正为准：时间看门狗 = 2026-12-21 23:25 Asia/Shanghai（约 20 分钟后），不是 20 轮。落地：create_goal 已 edit 为时间口径（goal-44b9d7a9，rev2；max_goal_rounds 调到 1000 仅作兜底、不再作触发），并起后台定时器在 23:25 触发。到点动作：interrupt_agent/send_message 要求当前子代理立刻返回（带完成项/未完成项/检查点路径/遗留风险），父会话 longrun handoff 一次固化全谱系并直出接续提示词 txt，不自动 finalize。看门狗优先于继续等待任务完成。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-feec21ec2f] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-feec21ec2f（本次 3 个文件，载体共 3 个）
- [s-a71eec9005] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-feec21ec2f（本次 1 个文件，载体共 4 个）
- [s-bd2bb1ba8e] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-feec21ec2f（本次 9 个文件，载体共 13 个）
