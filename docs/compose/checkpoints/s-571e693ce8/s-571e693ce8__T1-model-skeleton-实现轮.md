# T1-model-skeleton-实现轮

生成时间：2026-12-11T10:18:55.653Z
> 会话：s-571e693ce8

## 本轮目标
把 examples/yolov8_demo 的 train_yolov8.cpp(996行) 与 run_yolov8.cpp(4330行) 拆分整合为 examples/model/ 多文件工程（单目标 model），同步实现 model 侧日志承接层（C4）、res 复制（C6）、挂载 add_subdirectory(model)（C1），并落实追加裁定 C11（探针图开关）/C12（收尾统计保留）/C13（视频输入模式）/C14（调试层全关）。18:30 看门狗触发时按令停止并如实记录状态。

## 变更文件
- examples/model/CMakeLists.txt（新建）：目标 model、输出 bin/<cfg>/model/、链接面取原两 exe 并集（mylib_message/mylib_ui_terminal/mylib_ai_neural_network/mylib_runtime + WHOLE_ARCHIVE rhi_opengl（WIN32 加 rhi_dx12）+ mylib_CV + v3 四库 + /bigobj）、POST_BUILD 复制 res/datasets 与 res/models
- examples/model/app_config.h + app_config.cpp（新建）：GpuBackendType/device_to_string 两文件重复定义去重合并；TrainAppConfig/RunAppConfig/V3DemoOptions 三配置结构；kInputSize、V3 文件级常量（kDemoV3*）上移；get_resource_path、scan_datasets/scan_network_configs/scan_projects、demo_engine_name、demo_engine_to_infer_rev 等公共声明与实现；RunAppConfig/V3DemoOptions 预留 video_path（C13）与 TrainAppConfig.vis_per_sample_enabled=false（C11 的 model 侧取值）
- examples/model/train/train_presets.h（新建）：ModelPreset + MODEL_PRESETS（原 train 50-64 行）
- examples/model/train/train_common.h/.cpp（新建）：build_train_config/build_config_summary（原 205-276）、serialize_network_config/read_detect_num_classes/resolve_detect_num_classes（原 544-589），去 static 跨单元声明
- examples/model/train/start_training.h/.cpp（新建）：原 start_training(591-905) 拆为入口（校验+确认菜单，591-634）与训练主体 training_body（636-905），主体包进 run_with_log_screen 全屏日志窗执行（C4）；STB_IMAGE_IMPLEMENTATION 保留在本 TU
- examples/model/ui/train_config_menu.cpp（新建）：训练 18 项配置菜单逐行抽取（原 278-542），menu.run() 全部改走 run_menu 承接包装、ui::terminal::input_text 改走 ::app::input_text 包装；函数更名 train_config_menu
- examples/model/ui/train_menu.cpp（新建）：训练子菜单（原 train 主菜单改造，0 项 退出→[返回]）+ create_new_project（原 907-950）
- examples/model/ui/run_menu.cpp（新建）：推理子菜单（原 run 主菜单改造，0 项→[返回]）+ 推理 9 项配置菜单（原 545-756），同上包装替换；函数更名 run_config_menu
- examples/model/run/run_common.h/.cpp（新建）：相机类型串、窗口标题转码、模型扫描、后处理元数据填充、框内深度中位数、编码/路径助手（原 238-543 抽取去 static）；TempFusedOnnx 类与 current_process_id/next_temp_seq 上移头文件（inference_v1v2 需要）
- examples/model/run/inference_v1v2.h/.cpp（新建）：DemoAsyncLayer + print_exit_observability + run_inference（原 758-1865），C12 收尾性能统计原样保留；run_inference 去 static
- examples/model/run/inference_v3.h（新建）：V3 命名空间别名、上移的共享结构体（V3PoseRunState/DetOnlyScope/MultitaskScope/V3PostShape/V3PipelineCounters/V3FrameOutcome + extern 全局口径）与 16 个跨单元函数声明
- examples/model/run/inference_v3_stage.cpp（新建）：V3 前半段（原 1867-2846，去掉已上移结构体段，1053 行）
- examples/model/run/inference_v3_run.cpp（新建）：V3 后半段（原 2847-4089 + 4310-4330 编译预算，1416 行）；V3 拆两文件后最大单文件 1416 行 ≤1600
- examples/model/run/start_inference.h/.cpp（新建）：引擎单一路由分发（原 4092-4106）
- examples/model/log_sink.h/.cpp（新建）：C4 日志承接层——install 时 DuplicateHandle 保活句柄并 SetStdHandle 改写 PEB、setvbuf(_IONBF)；begin_capture 时 _dup2(fd1/fd2→管道) 后复位 PEB 回保活句柄；泵线程行级解析（行首屏幕控制转义原样转发控制台、SGR 颜色归日志文本、文本按行进环）；end_capture 恢复 fd、关写端收泵、环内日志补写控制台；drain_lines 供 UI 消费
- examples/model/ui/ui_session.h（新建，声明 ui_session_begin/end、run_menu、input_text 承接包装）
- examples/model/ui/log_screen.h（新建，声明 run_with_log_screen 全屏日志窗）
- examples/model/ui/main_menu.h（新建，声明 run_tui_session）
- examples/model/cli/command_parser.h/.cpp（新建）：T2 命令解析接缝桩——--help/-h 打印用法退出 0，其余参数打印用法退出 2
- examples/model/main.cpp（新建）：argv 分流（run_command）与无 argv 进 TUI；C14 不声明 MYLIB_V3_PROFILE_DECLARE_LAYER、不调用 enable_debug_layer
- examples/model/res/（复制）：robocopy 自 examples/yolov8_demo/res，3875 文件 / 385.27MiB / 0 失败（C6 文件数达标）
- examples/CMakeLists.txt：仅在 yolov8_demo 行后新增 add_subdirectory(model) 一行，未改未删既有内容
- build/tmp_dup2_probe/test_dup2.cpp + build/tmp_split_model{,2,3}.ps1（临时）：句柄机制实测探针与拆分脚本，验证后可删
- build/tmp_dup2_probe 实测结论（决定承接机制）：MSVC _dup2(fd1) 会关闭原 fd1 句柄且把 PEB 的 STD_OUTPUT_HANDLE 改指新句柄（实测 peb 0x1BC→0x1D0、原句柄 h0_usable 1→0、恢复后复用同值）；stdout 转管道后全缓冲（printf 无换行滞留）——故采用「保活句柄先接管 PEB + fd 重定向后复位 PEB + setvbuf(_IONBF)」协议，保证 canvas console_writer（构造期缓存 GetStdHandle）与 query_terminal_size 不被劫持

## 关键决策
（无）

## 验证方式与结果
["res 复制：robocopy 结果 Files 3875 Copied 3875 FAILED 0（= C6 的 3875 文件数要求）；examples/yolov8_demo/res 未改动", "句柄机制实测：临时探针编译运行通过（vcvars64 + cl），输出 before/after/restore 三段诊断，确认 _dup2 对 PEB 的改写与原句柄关闭行为——log_sink 协议据此设计（尚未在真实控制台下跑通端到端）", "拆分抽取：三个脚本成功生成 15 个源文件，行数 app_config.cpp 126、train_common.cpp 159、start_training.cpp 373、train_config_menu.cpp 305、train_menu.cpp 118、run_menu.cpp 417、run_common.cpp 383（已摘出 TempFusedOnnx）、inference_v1v2.cpp 1270、inference_v3_stage.cpp 1053、inference_v3_run.cpp 1416、start_inference.cpp 167、inference_v3.h 182——最大单文件 1416 ≤1600（C2 达标）", "菜单对照（静态）：训练 18 项原 train:286-341 → ui/train_config_menu.cpp；训练确认菜单原 train:608-627 → train/start_training.cpp；新建项目原 train:909-950 → ui/train_menu.cpp；训练子菜单原 train:956-977 → ui/train_menu.cpp（0 项 退出→[返回]，因顶层新增）；推理 9 项原 run:553-576 → ui/run_menu.cpp；推理子菜单原 run:4110-4132 → ui/run_menu.cpp（0 项同上改造）；顶层主菜单 1训练/2推理/命令行/0退出 为新增（原两文件无对应）", "构建/产物/grep 自查/冒烟：未执行——18:30 看门狗触发时 ui/ui_session.cpp、ui/log_screen.cpp、ui/main_menu.cpp 三个实现文件尚未落盘，目标尚不可配置构建，按令停止并记录"]

## 未完成项
- 未完成且阻塞构建的三个实现文件：ui/ui_session.cpp（承接作用域包装）、ui/log_screen.cpp（ai_cli 样式全屏日志窗：terminal_panel + terminal_console_output + 工作线程）、ui/main_menu.cpp（顶层菜单 + 会话循环 + 命令行桩 UI 提示）——骨架与声明头均已就位
- cmake --build build --config Release --target model 未执行；build/bin/Release/model/model.exe 未产出；grep 无裸 std::cout/cerr/printf 自查未跑；model.exe 管道冒烟未跑
- C11 探针图开关未做：dag_trainer.cpp:3554-3576 逐样本落盘处与可视化配置头的开关（默认开启）未加，对应 §4.1 测试未写；model 侧 TrainAppConfig.vis_per_sample_enabled=false 字段已预置但未接到 build_train_config/vis_cfg
- C13 视频输入模式未做：RunAppConfig/V3DemoOptions 的 video_path 字段已预置，但配置菜单新增项、与相机双向互斥提示、cv 窗口视频播放（缩放保持宽高比 + 每帧绘框）均未实现
- C14 未验收：代码侧已做到入口不声明 MYLIB_V3_PROFILE_DECLARE_LAYER/不调 enable_debug_layer/无强制宏，但 Release 实跑核验（启动退出无调试层输出、DX12 探测行调试层非 ON）未执行
- C12 静态确认：print_exit_observability 与 V3 收尾统计行随 inference_v1v2.cpp/inference_v3_run.cpp 原样抽取，未删减；实测输出核验待构建后
- 承接层端到端实测（C4 核心验收：训练期 Epoch/val/test 进 UI 日志窗、画布无撕裂）未执行；已有的机制级实测仅覆盖 _dup2/PEB/缓冲行为（管道环境）
- 日志承接作用域边界按设计为：菜单 run、输入框、训练日志窗开启；推理运行期（无终端画布，OpenCV 窗口显示）与 argv 一次性模式直出——该边界尚未经质量轮走查确认

## 遗留风险
- 拆分为机械行区间抽取 + 少量人工改造，尚未经过一次编译：跨单元符号（inference_v3.h 的 16 个函数签名按原文抽取，含 v3_find_value 第二参是否确为 std::string）、头文件包含顺序（V3 TU 用无别名片段 fragRv3，别名只在 inference_v3.h 声明）、namespace app 包裹后的两阶段查找（using namespace 置于全局、代码在 app 内）均可能在首轮编译暴露错误
- run_common.h 上移 TempFusedOnnx 后 run_common.cpp 已摘除对应行段（锚点校验通过），但其内联方法依赖 chrono/print 头，已补包含；若库头顺序变化可能再报错
- log_sink 的保活句柄协议在管道环境实测通过，真实控制台（VT 模式、GetConsoleScreenBufferInfo）未实测；console_writer 预构时机依赖 install() 先于任何 canvas 首帧，若某路径提前渲染则句柄可能取到旧 PEB——需在冒烟中验证
- _pipe 泵线程在 begin/end_capture 高频开关（每个菜单一次）下的线程创建开销与 EOF 收口时序未压测
- C11 改库是唯一允许的库侧例外，尚未动 dag_trainer.cpp；开关默认值必须保持开启否则破 test_yolov8_train_side_probe 等既有测试
- 工作区 545 条用户并行改动未触碰（本次仅新增 examples/model/**、examples/CMakeLists.txt 加一行、build/ 下临时探针与脚本）；未 commit

## 下一步建议
T1 续作（修复轮/继续实现轮）：1) 写 ui/ui_session.cpp、ui/log_screen.cpp、ui/main_menu.cpp 三个实现文件（骨架声明均在，日志窗按 ai_cli frontend_view_backend_logs 样式）；2) 首轮构建 cmake --build build --config Release --target model 并修到通过，产出 build/bin/Release/model/model.exe；3) 跑 grep 自查（无裸 std::cout/cerr/printf，逐处说明例外）、管道冒烟（fallback 文本菜单可退出）、菜单对照表复核；4) C11 库侧开关 + §4.1 测试 + build_train_config 接线；5) C13 菜单项/互斥/视频播放链路；6) C14 Release 实跑核验；7) C4 承接层真实控制台端到端实测（训练日志窗 + 画布无撕裂）。
