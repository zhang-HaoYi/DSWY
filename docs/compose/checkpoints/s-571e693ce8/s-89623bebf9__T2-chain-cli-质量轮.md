# T2-chain-cli-质量轮

生成时间：2026-12-12T05:47:14.997Z
> 会话：s-89623bebf9

## 本轮目标
双通道命令接口验收（只读）：diff 接触面、菜单零回归、C5 命令集逐条、独立复跑实测、C4 直出面、0xC0000409 证据链、STANDARDS §7、C13 命令侧互斥

## 变更文件
- 无（只读；唯一写入为本检查点，测试产物全部落 %TEMP%\dsh-t2q-s89623bebf9）

## 关键决策
（无）

## 验证方式与结果
【1 diff 接触面】mtime 全仓扫描（12:40 后）：T2 写入窗口 12:55:02–13:00:18 恰为 cli/command_writer.h(1742B)、cli/command_parser.{h,cpp}、main.cpp、ui/main_menu.cpp、ui/ui_session.{h,cpp}、train/start_training.{h,cpp} 九文件=申报清单，零越界；examples/model 其余文件 mtime 全部 ≤2026-12-11（CMakeLists 12-11 18:16 零改动）；12:40 后仓库其他写入均为并行方（terminal_ui.h 12:41=T5修复审查轮、13:18 后 loss_bridge/trainer/train_session/batch_norm/test_train_loss_bridge/test_v3_trainer/t17_lr_sweep/probe-CMakeLists/train.md=并行 trainer 谱系），tests/ 与库侧在 T2 窗口零触碰；git status 565→568 全为并行方，T2 全部落在既有未跟踪 examples/model/ 内、基线外新增顶层路径=0；本会话构建只写 %TEMP% 谱系树，仓库 build/ 未写（仓库 model.exe 13:21:50 被并行方重建 5,976,064B）。范围外申报核对：start_training.h 仅增 run_training_body 声明(2行注释+1行)、start_training.cpp:322-326 仅增薄转发（签名+training_body(app_cfg) 调用），training_body 单定义于 :50、菜单路径 :376 run_with_log_screen(...training_body) 原样、确认菜单 :347-366 标题/副题/1开始训练2返回配置0取消/set_selected_index 与 T1 记录一致（+6 行位移=插入块），run_training_body 全仓唯一调用方=command_parser.cpp:987。【2 菜单零回归】主菜单 ui/main_menu.cpp:63-67 四项 1训练/2推理/3命令行/0退出，键位与 T1 对照表一致（命令行项仅接线+描述变化，输入框缺省值为空、空行直接回菜单）；训练配置 18 项 train_config_menu.cpp:47-103（add_item 1..18+0返回）；训练确认/新建项目/训练子菜单/推理 9 项+第10视频源/推理子菜单/引擎分发所在文件 mtime 全部 2026-12-11（T2 零触碰）→ 逐项零回归。【3 C5 逐条（原文回读 command_parser.cpp 1052 行）】6 类命令 command_kind{help,train,run,list_models,list_datasets,config} 齐全；--infer 走 run 解析器(:764)；--config 值随取(:721-730) 可链式 --train/--run（parse_train_args:487 / parse_run_args:607 先加载配置、命令行位置参数与选项覆盖 :583-600）；无 --quit/--status/--entry/--threads/--out/--multitask 分支（仅 help 文案 :855 说明性清单）；--help/-h 任意位置优先(:699-704)；单命令约束(:716)；help_lines():769-858 每命令含参数、3 个位置参数含义、超参表、示例(8 处)、退出码与不设清单；解析唯一实现：run_command 仅 main.cpp:27(argv) 与 main_menu.cpp:44(TUI) 两处调用，两通道同源无重复解析。【4 独立复跑（锁协议：查锁空→New-Item→Get-Process cmake,ninja,cl,link,MSBuild 检出并行构建→等待其 13:31:34 结束→构建→finally 释锁）】cmake --build %TEMP%\dsh-qbuild2-s89623bebf9 --config Release --target model 通过，产物 5,867,520B/13:34:12（仅既有 onnx_proto.h C4244 警告）。argv 正例：--help/-h exit0（5299B，6 命令/8 示例/不设清单齐）、--list-models exit0 与 res/models 3 目录逐名一致、--list-datasets exit0 覆盖 res/datasets 8 标注+7 图像目录（car 标注无图像目录=缺少，逐项一致）、--config 单独 exit0 打印 train 节 8 键、--config→--train exit0 且超参生效（汇总行 次数=1 批大小=2 学习率=0.0042 优化器=sgd 设备=CPU + 训练日志「开始训练: 1 轮, 批大小=2」「训练配置: lr=0.004200, optimizer=sgd, device=CPU」、训练完成 7.0s、ckpt_q 13 文件、repo res 零污染）、--config→--run exit0（引擎=V3 置信度=0.4 IoU=0.5 输入源=视频全来自配置）、--run/--infer --video exit0（输入源: 视频文件…帧率25.00、回卷失败退出、V3 分支运行结束、stderr 0B）。argv 反例 10 例全 exit=2 且 stderr 文案精确（缺位置参数1/2、--run 缺 --model、list 带参、配置未知键、未知命令、--video/--camera 互斥 C13、config+list 链接非法、双命令同现、--train 未知选项）。TUI 管道通道三批：A=报错命令回执2+--list-models 回执0+空行回菜单（重绘4次、含未知参数文案）、B=--help 全量呈现回执0、C=--list-datasets/--config/--run/--train 四条回执0（重绘5次=每次回菜单），三批进程最终均 exit0；'0' | model.exe 冒烟 exit0（重绘1次）。【5 C4】grep examples/model 裸 cout/cerr/printf/fprintf/puts：唯一实际直出=command_writer.h:39/48（console 分支），头注 :8-10 写明 C4 例外唯一集中地；command_parser.cpp 零裸输出（全走 writer）；main.cpp 分流无直出；log_sink.h/ui_session.h 命中为注释；ui 通道全走 LOG_INFO/LOG_ERROR。【6 0xC0000409】证据链回读：实现轮声明 argv/TUI --train 训练后必现、菜单路径零 T2 代码对照同现（menu_train_control.log 存在，尾部与正常退出同为 cleanup 行、日志内未落盘崩溃退出码）；lead 裁定原话回读（「不在 T2 内做任何退出路径缓解（quick_exit/_exit 类一律不许动）」「归因由父会话另派诊断」）；grep examples/model 无 quick_exit/_exit/ExitProcess/set_terminate/signal/abort/terminate 类缓解改动（仅 inference_v3_run.cpp:1455 既有 atexit 注释）⇒ 未做任何缓解/掩盖。本轮 3 次训练（b03 链式、b04 CLI 超参、b05 管道）+TUI 批 C 内 --train 共 4 次训练退出码全部 0，崩溃未复现（mylib_message.lib 源 src/message 自 12/09 未变）。【7 STANDARDS §7】command_parser.cpp 恰 1052 行 ≤1600；函数/变量全蛇形（to_lower_copy/parse_int_str/resolve_dataset_arg/…）、常量 kMutexMessage 合规；注释扫描无 **（4 处 /** 为 §3.1 Doxygen 允许）、无反引号/围栏/emoji；偏差见问题清单（新增类型蛇形）。【8 C13 命令侧】互斥在解析层三处收口：parse_run_args --camera 检查已置 video_path(:678-681)、finalize_run 双侧同时生效拒绝(:440-443)、finalize_config_standalone 对 config 来源同拒(:470-473)，kMutexMessage 文案与菜单「二选一」口径一致；实测 n07 --video+--camera → exit2 文案正确；config.run.camera 置 camera_chosen=true(:363) 使配置侧同样进互斥面。

## 未完成项
- TUI raw 全屏态（日志窗内呈现 --help/报错、按任意键停留、画布无撕裂）本只读环境无法取证，仅管道 fallback 态动态核验（同实现轮/T1 质量轮已知限制）
- 实现轮声明的 0xC0000409 训练后退出崩溃本轮 4 次训练均未复现（退出码全 0）：阻塞项状态需按本轮更新，最终判定待父会话 diag-exit 归因结论
- 实现轮日志文件本身未落盘崩溃退出码（menu_train_control.log 尾部与正常退出无差异），该证据仅存在于检查点文字记录
- tests/ 未新增：按 §4.1 强制面为库侧新行为，T2 零库改动，解析语义由 20+ 例双通道动态覆盖（与实现轮口径一致，如最终质量轮要求可后补纯解析单测）

## 遗留风险
- STANDARDS §1.1/§7 偏差（低）：新增类型 command_writer/command_channel/command_plan/command_kind 为蛇形，规范要求类/结构体/枚举大驼峰（§1.4「新类一律大驼峰」）；command_plan 成员无尾下划线（§1.1，与 T1 TrainAppConfig 同形态）。且实现轮检查点记「类大驼峰（command_writer/command_plan）」与源码原文不符（记录失实，非代码缺陷）
- fallback 主菜单按位置序号渲染为「4. 退出」而键位 id=0（interactive_menu.h:368 既有行为，T1 期即如此，非 T2 接触面）：help 文案写「0 退出」，fallback 下键 4 无效、键 0 退出，供父会话知悉
- 仓库 build/bin/Release/model/model.exe 在本轮窗口被并行方 13:21:50 重建（5,921,280→5,976,064B），非本会话、非 T2 实现轮；git 收尾提交需逐路径核对归属（C10）
- argv 中文参数受 Windows 窄 argv（ACP）编码局限（实现轮既有风险，本轮参数全 ASCII）
- 共享临时树 %TEMP%\dsh-qbuild2-s89623bebf9 与锁文件后续轮次须沿用同一锁协议；本轮测试产物 %TEMP%\dsh-t2q-s89623bebf9 待父会话清理

## 下一步建议
结论交父会话：T2 质量轮 PASS（4 项质量门全绿：双通道 6 类命令实测、--help 完整、非法参数 exit2+文案完整、list 与 res 一致），带 1 项低危 §1.1 命名偏差与 1 条 0xC0000409 状态更新（本轮未复现、无缓解改动）；建议父会话：① 裁定类型命名偏差是否在 T2 修复轮整改或并入最终质量轮统一处理；② 将 diag-exit 归因结论回填 --train 退出码验收项；③ 清理 %TEMP%\dsh-t2q-s89623bebf9 与锁文件；④ git 收尾提交归父会话（C10）。
