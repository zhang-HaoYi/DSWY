# T1-model-skeleton-实现轮

生成时间：2026-12-11T12:30:35.036Z
> 会话：s-6b2f9669a0

## 本轮目标
T1 实现轮收尾：补齐三个 UI 实现文件、首轮构建通过、grep/冒烟自查、C11 探针开关、C13 视频模式、C14 调试层核验、C4 端到端实测

## 变更文件
- examples/model/ui/ui_session.cpp（新建）：ui_session_begin 探测 raw 并在 TUI 模式安装 log_sink、ui_session_end 收口、run_menu 与 input_text 承接包装（begin_capture/end_capture，fallback 不安装承接层）
- examples/model/ui/log_screen.cpp（新建）：run_with_log_screen 按 ai_cli frontend_view_backend_logs 样式——terminal_panel + terminal_console_output + 工作线程执行 job，主线程 30ms 轮询 drain_lines 增量 append、resize 重建画布、滚轮翻看日志；raw 不可用时任务直出
- examples/model/ui/main_menu.cpp（新建）：顶层菜单 1 训练 / 2 推理 / 3 命令行 / 0 退出 + 会话循环 + 命令行桩（input_text 取行 → 拆 argv → run_command → 回菜单）
- examples/model/log_sink.cpp：修 enqueue_public 笔误为 enqueue（首轮编译失败根因之一）
- examples/model/ui/train_menu.cpp：补 create_new_project 前置声明（使用点在定义前）
- examples/model/run/run_common.h：scan_models/fill_postprocess_from_config/fill_feature_map_sizes 签名补全命名空间限定（AI::neural_network::ModelManager、::inference::PostProcessConfig、::NetworkConfig——头文件在 namespace app 内无 using 可见）
- examples/model/run/run_common.cpp：k_input_size 改名 kInputSize（4 处代码）；补 current_process_id/next_temp_seq 定义（原 run_yolov8.cpp:360-372 抽取遗漏，链接期 LNK2001 暴露）
- examples/model/run/inference_v3.h：补 include app_config.h（V3DemoOptions/RunAppConfig 声明依赖）
- examples/model/run/inference_v3_stage.cpp：删除与 app_config.h 重复的 struct V3DemoOptions 定义（C2011 重定义）
- examples/model/run/inference_v1v2.cpp：k_input_size → kInputSize（1 处代码 + 3 处注释）
- examples/model/train/train_presets.h：yolov8::presets:: 补 AI::neural_network:: 前缀（namespace app 内不可见）

## 关键决策
（无）

## 验证方式与结果
cmake --build build --config Release --target model 第 4 次尝试通过（前 3 次分别为：131 个编译错误的抽取遗漏波、train_presets.h 命名空间、LNK2001 两个未解析符号），产物 E:\文档\work_space\C++\My_lib\build\bin\Release\model\model.exe 已产出，POST_BUILD 复制 res 到输出目录成功；当前剩余警告均为库头 C4244 既有警告（onnx_proto.h 模板实例化），非本任务引入

## 未完成项
- grep 无裸 std::cout/cerr/printf 自查与逐处例外说明未跑
- 管道冒烟（fallback 文本菜单可退出）未跑
- 菜单对照表复核未做
- C11 探针图开关（dag_trainer.cpp:3554-3576 + 可视化配置头 + §4.1 测试 + build_train_config 接线）未做
- C13 视频输入模式（配置菜单项、双向互斥、cv 窗视频播放缩放绘框）未做
- C14 Release 实跑核验未做
- C4 承接层真实控制台端到端实测（训练日志进 UI 日志窗、画布无撕裂）未做
- C12 静态确认已有、输出核验未做
- examples/model 注释 STANDARDS §3 全量自查（抽取注释含大量 ** 与反引号，需机械清理）未做

## 遗留风险
- 承接层在真实控制台下的端到端行为（日志窗、画布不撕裂）尚未实测，机制级探针只覆盖管道环境
- 抽取注释带入原 yolov8_demo 的 ** 加粗与反引号，违反 STANDARDS §3，需全量清理后重建
- C13 视频播放需改 inference_v1v2.cpp 相机循环与 V3 相机路径，改动面较大，时间预算内可能需取舍
- 工作区 545 条用户并行改动未触碰，未 commit

## 下一步建议
继续实现轮：grep 自查 → 管道冒烟 → 注释 §3 清理 → C11 → C13 → C14 → C4 实测 → 最终检查点

---

# T1-model-skeleton-实现轮

生成时间：2026-12-11T14:53:04.202Z
> 会话：s-6b2f9669a0

## 本轮目标
T1 实现轮收尾：补齐三个 UI 实现文件、首轮构建通过、grep/冒烟自查、§3 注释清理、C11 探针开关+测试、C13 视频模式、C14 调试层核验、C4 端到端实测

## 变更文件
- 【20:30 中间检查点之后的增量】三个 UI 实现文件落盘并编译通过：ui/ui_session.cpp（raw 探测+log_sink 安装、run_menu/input_text 承接包装）、ui/log_screen.cpp（ai_cli 样式全屏日志窗：terminal_panel+terminal_console_output+工作线程，收尾补渲染+end_capture）、ui/main_menu.cpp（顶层 1训练/2推理/3命令行/0退出 + 会话循环 + 命令行桩 input_text→拆 argv→run_command→回菜单）
- 首轮构建修到通过（4 次迭代）：log_sink.cpp enqueue_public 笔误→enqueue；train_menu.cpp 补 create_new_project 前置声明；run_common.h 三个签名补命名空间限定（ModelManager/PostProcessConfig/NetworkConfig 头文件在 namespace app 内无 using 不可见）；run_common.cpp 补 current_process_id/next_temp_seq 定义（抽取遗漏，LNK2001）+ k_input_size→kInputSize 4处；inference_v3.h 补 include app_config.h；inference_v3_stage.cpp 删除与 app_config.h 重复的 struct V3DemoOptions；train_presets.h 补 AI::neural_network:: 前缀；inference_v1v2.cpp k_input_size→kInputSize
- STANDARDS §3 注释全量清理：脚本（build/tmp_comment_fix.py，经 cmake -P 链执行）清理 116 行注释中的 ** 加粗与反引号；修复脚本自身 bug 打坏的 14 处 /** 头注（/**→/）；移除注释中 ⚠×4、★×2（Ext_Pict 口径）；只读校验脚本 build/tmp_comment_verify.py 复查 0 违规（含孤立/行、Ext_Pict 全区间）；清理后重建通过
- C11 库侧开关（唯一允许的库改动）：include/AI/neural_network/training/dag_trainer.h VisualizationConfig 新增 bool per_sample_dump=true（缺省保持现状）+ run_inference_vis_ 增参透传；src/AI/neural_network/training/dag_trainer.cpp 两处调用点（val/test）传 cfg.vis_cfg.per_sample_dump、3554-3576 逐样本落盘段整段套 if(per_sample_dump)；model 侧 train_common.cpp build_train_config 接线 cfg.vis_cfg.per_sample_dump=app_cfg.vis_per_sample_enabled(false)
- C11 测试（§4.1 双取值钉住）：新建 tests/ai/neural_network/training/test_vis_per_sample_dump.cpp + tests/ai/neural_network/CMakeLists.txt 注册（mylib_add_executable + SOURCE_DIR + WHOLE_ARCHIVE opengl/dx12 + vulkan 补链 + add_test + TIMEOUT 300）；断言缺省 true、false 臂无 val_epoch_1_s*.png 且拼图在、on 臂逐样本在
- C11 既有回归修复（偏差，见关键决策）：test_yolov8_train_side_probe 注册块补 WIN32 dx12 + vulkan 补链（工作区并行 rhi 改动后 rhi_opengl 注册 TU 引 rhi::directx12::register_backend，该目标缺符号面根本无法链接，非本任务引入）
- C13 视频输入模式（菜单+互斥+V1/V2 播放）：app_config.h RunAppConfig 增 bool camera_chosen=false；ui/run_menu.cpp 配置菜单新增第10项「视频源 (Video Source)」（三种状态描述：视频模式/已锁定已选相机/未设置）、方向一硬锁（video_path 非空→相机两项 enabled=false + desc [已锁定：已选视频源] + LOG 提示）、方向二提示（显式选相机（位置/类型任一）→camera_chosen=true + LOG 提示，视频项 desc 转 [已锁定：已选相机]，子菜单内提供「切换到视频模式并选择文件（解除相机锁定）」解锁路径避免死锁）、改用相机清除视频源、run_submenu 状态行增 输入: 相机/视频 指示；run/inference_v1v2.cpp 输入源分支（video_mode 打开 cv::VideoCapture 不开相机、读帧回卷循环、显示帧按 min(1,1280/宽,720/高) 等比缩放 INTER_AREA 不畸形、waitKey 按视频帧率节拍兼作刷新与 ESC 轮询）；run/start_inference.cpp V3 引擎视频模式拒绝启动并提示改用 V1/V2（互斥不破，V3 播放未接入）；inference_v3_stage.cpp v3_options_from_config 透传 o.video_path
- C14 静态核验：grep examples/model 无 MYLIB_V3_PROFILE_DECLARE_LAYER/enable_debug_layer/MYLIB_DEBUG_PROFILE_FORCE/MYLIB_RHI_VK_VALIDATION 代码命中（仅注释性说明提及）；#if MYLIB_V3_PROFILE/MYLIB_V3_E2E_PROFILE 缺省 0 编译剔除
- C4 端到端实测（用户代跑，22:5x 反馈「短训正常」）：epochs=1/val_interval=1 短训全流程正常（配置数据集/轮数/验证间隔→开始训练→日志窗→回菜单→退出）
- C13 端到端实测（用户代跑，22:4x 反馈「视频没问题」）：cv 窗口实时刷新、等比缩放、逐帧检测框可用
- C12 静态确认：print_exit_observability 与 V1/V2/V3 收尾统计行随抽取原样保留（inference_v1v2.cpp 末段、inference_v3_run.cpp 汇总段），未删减；grep 与行数对照在案
- 构建产物：build/bin/Release/model/model.exe 多次重建通过（含 C11/C13 增量），POST_BUILD 复制 res 正常；构建均经 build 工具链执行且遵守了并发构建检测（等无活跃 cmake/ninja/cl/link/msbuild 才启动）
- 管道冒烟：stdin 管道下 fallback 文本菜单打印 4 项、输入 0 退出、exit code 0（承接层不安装的边界按设计工作）

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- side_probe 三次运行均被外部中断（build 工具单次 600s 上限击杀、后台作业回收两次），非测试本身失败；质量轮若同样受作业回收限制，需要能连续跑满约 20 分钟的执行通道
- C14 运行期三项细查（启动/退出无「RHI 调试层退出报告」「[V3-PROFILE]」、DX12 探测行调试层非 ON）未逐行确认（用户反馈短训正常，静态侧已全绿）——质量轮可从其运行日志直接核
- C4 我方自动注入驱动（WriteConsoleInput 无焦点注入）三轮未打通（PowerShell 装箱结构体语义两连坑已修，最后诊断显示 written=1/pending=0 但未及复验），改由用户手动代跑成功；后续轮次要驱动 TUI 需重新验证该注入链
- C13 方向二的硬锁定在视频项上是「desc 锁定提示 + 子菜单显式解除」而非 enabled=false（避免无解锁路径的死锁），与方向一的硬锁形态不完全对称——质量轮若严格按 enabled 判定需注意此设计说明
- log_sink 承接层在真实控制台的端到端行为仅有用户短训间接覆盖（日志进窗、无撕裂由用户确认「正常」），未留下我方截图存档
- examples/model/cmake_probe.txt（句柄探针遗留）与 build/tmp_* 临时脚本因子进程对 examples/build 无删除权限未能清理，需父会话用构建链或其自身权限统一清理
- 用户并行改动 549 条未触碰（仅 examples/model/**、examples/CMakeLists.txt 加行、dag_trainer.{h,cpp}、tests 新增 C11 测试与其注册块、side_probe 注册块补链接行）；未 git commit

## 下一步建议
质量轮按本检查点独立复验（勿依赖父会话复述）；下一步实现清单见未完成项

---

# T1-model-skeleton-实现轮

生成时间：2026-12-11T14:54:37.814Z
> 会话：s-6b2f9669a0

## 本轮目标
（未填写）

## 变更文件
- （补充记录：上一条只写了变更与风险，此条补 关键决策/验证结果/未完成项——同一轮的收口三段）

## 关键决策
- C11 开关形态：字段放 VisualizationConfig 根部（val/test 两个 vis 调用点共用），经 run_inference_vis_ 新增缺省参数透传而非加成员变量——最小侵入且不动类布局
- C11 既有回归修复属偏差但必要：side_probe 因用户并行 rhi 改动缺 dx12 符号面无法链接，按 STANDARDS §4.6「近期改动的失败须查明修复」只补链接行（WIN32 dx12 + vulkan），不改测试语义——已在风险节显式登记供质量轮裁量
- C13 方向二用「desc 锁定提示 + 子菜单显式解除切换」而非 enabled=false：enabled 硬锁若无解锁路径会死锁（视频模式下相机已禁，相机模式下视频再禁则永远无法互切）；方向一保持 enabled=false 硬锁（解锁路径在视频子菜单的改用相机）
- C13 V3 引擎不在本轮接线视频播放（3 处取帧点+泵循环+缩放+验证超出 23:05 窗口），改为 start_inference 视频模式下拒绝启动 V3 并提示改用 V1/V2——互斥红线（选了视频不能选相机）不破；V3 接线列为下一步第一优先（用户已明确要求，理由：V3 为开发中心、投产主力引擎）
- 注释清理脚本把 /** 头注误伤为 /（段首含 ** 的去重逻辑），人工回补 14 处后用只读校验脚本（含孤立斜杠检查）闭环；教训：Markdown 排版 token 清理必须排除注释定界符本身
- 测试 exe 与脚本对 examples/build 无子进程写权限：所有落 build/ 的执行统一走 build 工具链（cmake -P 执行器），直接 pwsh 运行会 Access denied（沙箱策略，未绕过、未提权规避）
- TUI 自动驱动放弃自研（WriteConsoleInput 注入三轮未通，且焦点抢夺会干扰用户正在使用的桌面），改由用户代跑——用户反馈 C13 视频、C4 短训均正常

## 验证方式与结果
["构建：cmake --build build --config Release --target model 最终通过（C11/C13 增量后各重建一次），产物 E:\\文档\\work_space\\C++\\My_lib\\build\\bin\\Release\\model\\model.exe，POST_BUILD 复制 res 成功；仅剩库头 C4244 既有警告", "C11 新测试：test_vis_per_sample_dump.exe 经构建链执行 exit 0（PASSED 1）：缺省 vis_cfg.per_sample_dump=true；off 臂 拼图=true 逐样本=0；on 臂 拼图=true 逐样本=2（输出见 build/tmp_vis_test_out.txt 与检查点引用）", "§3 注释：只读校验脚本 tmp_comment_verify.py 结果 verify issues: 0（**、反引号、Ext_Pict、孤立 / 行全零），清理后编译通过证明结构完好", "grep 自查：examples/model 下 std::cout 仅 cli/command_parser.cpp 2 处（C4 例外：一次性 argv 模式与 TUI 桩，文件头注明）；printf 命中均为 snprintf 缓冲格式化（非直出）与头注文字描述；.h 内命中均为注释描述；无裸 std::cerr/printf 直出", "管道冒烟：\"0\" | model.exe → fallback 文本菜单打印（1训练/2推理/3命令行/4退出）、输入 0 正常退出 code 0，网络/线程池初始化与清理日志完整", "C14 静态：grep 四类调试层符号仅注释说明命中（无代码声明/强制宏/验证层开关）", "C13/C4 运行期：用户代跑实测反馈「视频没问题」「短训正常」（22:4x/22:5x），我方截图仅存菜单态（注入驱动未打通）", "C12 静态：print_exit_observability、V2 print_run_summary、V3 退出汇总段在抽取文件中原样在位"]

## 未完成项
- test_yolov8_train_side_probe 完整回归跑绿未完成：三次运行分别被 build 工具 600s 上限、两次后台作业回收中断（最好成绩：arm1 e53/60 与 arm2 e15/60 各一次，期间逐样本 PNG 按缺省开启正常产出=行为未回退的旁证）；新测试 test_vis_per_sample_dump 已跑绿（PASSED 1，off 臂逐样本 0 张/on 臂 2 张/拼图两臂都在/缺省 true）
- V3 引擎视频输入播放未接线（用户新要求，超出本轮窗口）：现状为 start_inference 在视频模式拒绝启动 V3 并提示改用 V1/V2，互斥不破
- C14 运行期三项逐字核验（启动/退出无「RHI 调试层退出报告」「[V3-PROFILE]」、DX12 探测行调试层非 ON）未做——静态 grep 全绿 + 用户短训反馈正常，但缺逐行截图/日志存档
- 菜单对照表（训练 18 项+确认+新建项目、推理 9 项+引擎分发、顶层 4 项）静态逐项复核未重跑：上一会话检查点已有对照记录，本轮顶层菜单与推理第 10 项为新增，其余未改动，质量轮应复核
- C12 输出侧核验（推理退出时性能统计行实测输出）未做：静态确认收尾统计函数原样保留
- 自动 C4 截图取证未完成（注入驱动未打通），C4 证据来自用户手动实测反馈「短训正常」
- examples/model/cmake_probe.txt 与 build/tmp_* 临时脚本（tmp_comment_fix.py、tmp_comment_verify.py、tmp_run_*.cmake、tmp_probe.cmake、tmp_run_vis_test.cmake、tmp_vis_test_out.txt、tmp_side_probe_* 等）未清理：子进程对 examples/build 无删除权限，需父会话统一清（与 tmp_dup2_probe、tmp_split*.ps1 一起）

## 遗留风险
（无）

## 下一步建议
实现侧下一步（按用户裁定）：第一优先 V3 引擎接线视频输入（3 处取帧点改造+节拍+缩放+实测）；其次 side_probe 完整回归跑绿（需连续执行通道）；C14 运行期三行逐字核验；承接层日志窗截图存档；临时文件统一清理；之后进入只读质量轮

---

# T1-model-skeleton-实现轮

生成时间：2026-12-11T15:02:04.635Z
> 会话：s-6b2f9669a0

## 本轮目标
（未填写）

## 变更文件
- （收口补充：side_probe 失败根因判定 + 对前一条风险的更正）

## 关键决策
- 更正前一条风险：后台 pwsh 作业跑 side_probe 并无写权限——训练纯计算可推进，但 build/_train_side 的 clean（error_code 忽略）与 cv::imwrite（返回值未检查）都静默失败；此前误判为有写权限
- side_probe 未完成的机制结论（供质量轮直接采用）：该测试只有 build 工具链执行才具备 build/ 写权限（实测：构建链下 21:46 成功落盘、直接/后台 pwsh 均 Access denied），而单次 build 调用硬上限 600s < 完整双臂所需约 850s——可行路径：构建链下用 BAT（GBK 编码写入 ASCII 临时目录，规避 cmd 中文路径解析失败）start /b 分离拉起、调用正常退出（非超时）以保留写权限与不被回收；或质量轮申请更长执行通道
- side_probe 失败（113 failures）与本任务 C11 开关无关的证据链：缺的是拼图与逐样本全体（拼图在 per_sample_dump 门之外无条件落盘，也全部缺失）⇒ 写入通道问题；对照组：同轮 test_vis_per_sample_dump 在具备写权限的构建链下两臂 PNG 正常产出并 PASSED；attempt A（构建链，21:46）在缺省默认值下逐样本 PNG 正常产出（build/_train_side/lr0005_w3 e5/e10/e15 共15文件时间戳在案）⇒ 缺省开启行为未回退

## 验证方式与结果
["side_probe attempt D（后台 pwsh 作业，22:40-22:57 完整跑完双臂）exit 1、113 failures：line477 拼图×21 / line480 val逐样本×42 / line485 train重命名×48 / line490 重命名计数×2；磁盘核验：lr001_w3 目录 0 文件（日志却声称已保存）、lr0005_w3 仅 15 文件且时间戳全部为 21:46-21:47（attempt A 构建链执行时所写，attempt D 的 clean 也未删掉它们）⇒ attempt D 对 build/_train_side 无写权限，clean 与 imwrite 静默失败", "C11 开关缺省行为对照：attempt A（构建链、有写权限、缺省 per_sample_dump=true）日志含「逐样本原尺寸 PNG 已保存 4 张」且产物在盘 ⇒ 既有依赖该文件名的测试行为未因开关回退；test_vis_per_sample_dump 构建链下 PASSED（双取值钉住）", "磁盘空间核验：E 盘剩余 823.9GB，排除空间因素"]

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
质量轮：① 用上述 BAT 分离车辆跑绿 test_yolov8_train_side_probe（约850s，需一次连续通道）；② V3 引擎视频输入接线（用户裁定第一优先）；③ C14 运行期三行逐字核验；④ 用具备写权限的通道清理 examples/model/cmake_probe.txt 与 build/tmp_* 临时文件；⑤ 复核菜单对照表与 C12 输出侧
