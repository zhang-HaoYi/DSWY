# T2-chain-cli-修复轮

生成时间：2026-12-12T06:02:50.121Z
> 会话：s-89623bebf9

## 本轮目标
新类型命名过 §1.1 大驼峰（修复质量轮问题 #1）

## 变更文件
- cli/command_writer.h:23 enum class command_channel→CommandChannel、:29 class command_writer→CommandWriter（含构造/拷贝删除/内部 channel_ 比较处同步）；文件名与 @file 注释保持蛇形（§1.1）
- cli/command_parser.h:30 默认参数 command_channel→CommandChannel（:23 include 路径 cli/command_writer.h 不动）
- cli/command_parser.cpp:124 enum class command_kind→CommandKind、:133 struct command_plan→CommandPlan，及全部 40+ 使用点（apply_*/finalize_*/parse_command/execute/present_in_log_screen/run_command 等）
- cli/command_parser.cpp CommandPlan 成员补尾下划线（§1.1）：kind→kind_、train→train_、run→run_、config_path→config_path_、config_summary→config_summary_、train_model_arg→train_model_arg_、train_dataset_arg→train_dataset_arg_、train_model_set→train_model_set_、train_dataset_set→train_dataset_set_、train_epochs_set→train_epochs_set_，全部 plan.xxx 访问点同步
- ui/main_menu.cpp:45 command_channel::ui→CommandChannel::ui
- 同批其他标识符过 §1 核对（只读确认未改）：函数全蛇形（parse_*/apply_*/finalize_*/resolve_* 等）、常量 kMutexMessage=k+大驼峰、枚举值蛇形（help/train/run/list_models/list_datasets/config）、CommandWriter::channel_ 已带尾下划线——均合规，无改动
- 台账更正：实现轮检查点 §7 段称「类大驼峰（command_writer/command_plan）」与源码原文不符——源码实为蛇形（记录失实，非代码缺陷），本轮已改为大驼峰，此条为记录更正

## 关键决策
（无）

## 验证方式与结果
构建锁协议全程持锁：查锁空→New-Item 创建 %TEMP%\dsh-qbuild2-s89623bebf9.lock→Get-Process cmake,ninja,cl,link,MSBuild 检出并行构建（cmake 52148/link 35600/MSBuild 52456，13:49–13:52 起）→等待 195s 清空→build 工具 cmake --build %TEMP%\dsh-qbuild2-s89623bebf9 --config Release --target model 通过（重编 command_parser.cpp/main.cpp/main_menu.cpp，产物 model.exe 5,867,520B/14:01:02，零错误；MSB8029 临时目录告警为既有环境噪声）→finally 释锁（Test-Path=False）。全程未写仓库 build/。复跑冒烟（新产物）：'0'|model.exe exit 0、--help exit 0、反例 --no-such-flag exit 2、--list-models exit 0。grep 全仓旧蛇形类型名零残留（仅 3 处为文件名/路径：command_writer.h @file、#include "cli/command_writer.h"、注释 cli/command_writer.h，§1.1 文件蛇形允许）。STANDARDS §1/§7 复查改动行：类型大驼峰✓ 成员尾下划线✓ 函数蛇形✓ k 前缀✓ 枚举值蛇形✓ 文件名蛇形未动✓ 注释未引入 **/反引号/emoji✓

## 未完成项
- TUI raw 全屏态取证仍不可得（沿承质量轮已知限制）
- 0xC0000409 归因待父会话 diag-exit 结论（本轮未涉）
- tests/ 未新增：纯改名行为不变（§4.1 纯重构无须新用例），解析语义由既有双通道动态覆盖

## 遗留风险
- 并行构建 195s 后才获建，构建期持锁但其他代理若无视锁仍可能撞树（沿承共享临时树风险）
- 仓库 build/ 下旧 model.exe 未重建（并行方产物），git 收尾需逐路径核对归属（C10）
- 质量轮遗留风险中「fallback 主菜单 4.退出/键0」等非本轮范围项仍在，见质量轮检查点

## 下一步建议
回复父会话：修复完成映射表+测试证据；建议父会话裁定是否再开独立复核轮，或并入最终质量轮复验命名

---

# T2-chain-cli-修复轮

生成时间：2026-12-12T06:12:15.106Z
> 会话：s-89623bebf9

## 本轮目标
训练退出0xC0000409归因诊断（只读+临时树实验）

## 变更文件
- 无（只读诊断）：仓库源码/CMake/文档/测试零写入；实验产物全部在 %TEMP%\dsh-exitdiag\{run,modelrun,modelrun2}（各含 exe+res 拷贝与 out/argv/menu 日志）

## 关键决策
（无）

## 验证方式与结果
【手册回读】docs/开发手册/rhi/debug/debug_exit_report.md:22（C6「退出期 message 模块静态析构竞态导致 0xC0000409/0xC00005」，文件 mtime 2026-12-01、提交 84c7ec5d 2026-12-02）；debug_layer.md:194 同约束；灵枢手册 README.md:109/server.md:79「退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避）」（提交 77c086c5/69a84936 = 2026-12-04/12-06）；CONTEXT.md:189「测试退出阶段 0xC0000409：线程池/日志析构顺序问题（既有），确认无害」（提交 38191a73 = 2026-09-12）；test_gpu_backward.cpp:346-356 记录实测崩溃帧 compatible_gpu_manager atexit dtor→~dx12_command_pool→print→_Xbad_function_call 及测试侧预热修法（T10.4，2026-11-21）——全部早于本任务（方案定稿 2026-12-11T08:48Z），同族但均非「训练后 model.exe」本例、无栈帧可比对。【决定性实验（%TEMP%\\dsh-exitdiag，原始 yolov8_demo 目标仍在 CMake 树）】原始 yolov8_train.exe（train_yolov8.cpp mtime 2026-10-18 零任务改动，exe 11:05:52 构建）管道驱动原生菜单同款短训：epochs=1 ×4（cmd 文件 stdin ×1、PowerShell 管道 ×1、重复 ×2）+ epochs=3 ×1，训练/导出/汇总全完成，退出码全部 0；数据集 4.ndjson/训练轮数 1 经确认菜单摘要行逐次核验。【辅助实验】model.exe（qbuild2 13:34 构建）argv --train 短训 ×7（默认 DX12 ×4、--device cpu 超参对齐实现轮 ×3）退出码全 0；TUI 原生菜单路径（1训练→2配置→4轮数1→6设备CPU→3数据集2→0→1开始→14确认→0→0）cmd 文件 ×1 + PowerShell 管道 ×1 全 0；仓库 build/bin model@13:21:50 ×2 全 0；交错重复 orig×3+model×3 全 0；连同 q-t2 质量轮 4 次（其检查点 13:47 记录）→ 当前构建状态合计 18+ 次训练退出全 0，不可复现。【实现轮证据核查】T2-chain-cli-实现轮检查点（13:20:46）称「训练后必现、两次复现」+菜单路径同现，但崩溃退出码未落盘任何日志（menu_train_control.log 尾部与我的正常退出日志逐字同形：末行 <ShaderLoader> 已关闭→进程结束），崩溃二进制 model@13:02:21 已被 13:34:12/14:01:02 两次重建覆盖不可重放，T1修复轮检查点 13:54 另记「一次 0xC0000409」（video 复现途中，同样无落盘）；grep 确认实现轮零缓解改动。【环境差异排除】qbuild2\\bin\\Release\\model 目录仅 model.exe 无任何 DLL（与我的临时拷贝同构，DLL 集差异排除）；路径全 exe 相对（train_yolov8.cpp:112 get_resource_path）；stdin 文件/管道、stdout 文件/管道、CPU/DX12、argv/TUI 两通道、epochs 1/3 均已交叉覆盖且全 0。【取证手段】cdb/WinDbg 全盘不存在；WER LocalDumps 未配置、CrashDumps 无 model 条目、Application 日志 12:00 后无 1000/1001 事件（fail-fast 本不产生事件，中性）→ 无栈帧，仅能以日志时序佐证：崩溃发生在最后一条日志（ShaderLoader 已关闭）之后=静态析构/退出期，与手册同族形态一致。【13:02→13:34 差分】qbuild2 obj 时间戳证明两构建间仅 23 个 obj 重建（batch_norm_operator 等 core 头涟漪 13:32 + model 推理 TU + v3 weight/compile），源头为并行 trainer 谱系 13:21-13:22 编辑（其检查点=sample 口径重构，batch_norm 仅加只读计数器，与退出机制无功能关联）→ 「被并行改动修复」机理不成立，指向 flaky 竞态（观测率约 3 次崩溃/24 次训练运行≈12%，原始程序 6 次、当前 model 18 次全 0）。

## 未完成项
- 崩溃栈帧取证：cdb 不可用、WER LocalDumps 需系统配置（超出只读授权，需用户/父会话裁定）
- 原始 yolov8_demo 大样本复跑（n=6 全 0，不足以排除同族低频 flaky；如需按『原始代码同条件也 flaky』口径钉死需 ≥20 次）
- 实现轮 model@13:02 二进制已覆盖，其两次崩溃不可复核；argv 通道崩溃与 log_sink fd 机制已确认无关（main.cpp:25-28 argv 不安装承接），但该两次观测无落盘证据
- cv 窗+训练同进程组合未测（实现轮崩溃 run 亦未开 cv；T1修复轮的 0xC0000409 发生在 video 复现路径，机制可能不同）

## 遗留风险
- 根因（库侧 message 静态析构竞态，手册 C6 挂账自 2026-12-01/CONTEXT 自 2026-09-12 从未根修）仍在，任何后续构建的静态布局/时序变化都可能重新触发，18 次全 0 不等于已修复
- model TUI 的 log_sink 使用 _dup/_dup2 操纵 fd1/fd2 与 PEB 句柄（log_sink.cpp:156-195），与 examples/网关/README.md:593 已踩过的『CRT 退出二次关闭 fd → __fastfail 0xC0000409』同机制风险面——若 TUI 路径崩溃复发应优先核查此处（本轮只评估未实施）
- C5『argv 成功退出码 0』门按单次复跑会被 ~12% 观测率的 flaky 随机击穿，质量轮判定需改 N 次复跑口径
- 并行 trainer 谱系与 T2 修复轮（14:01 重建）仍在改 model 链接面，二进制状态继续漂移，后续轮次复现条件可能再变

## 下一步建议
归因结论交父会话：非纯基线必现、非稳定回归，= 手册同族基线库竞态（未根修）在本任务 model.exe 上的条件/flaky 复现（实现轮 2 次+T1修复轮 1 次，全部文字证据；当前 18+ 次全 0）；原始 yolov8_demo 同条件 6 次全 0。路线选项与推荐（C 挂账+N 次复跑口径 + B model 侧预热/收尾规避 + A 库侧根修按方案§3 先向用户说明）随最终回复交付

---

# T2-chain-cli-修复轮

生成时间：2026-12-12T06:48:31.400Z
> 会话：s-89623bebf9

## 本轮目标
0xC0000409 C+B 路线 model 侧规避（B①预热+B②fd核对）

## 变更文件
- examples/model/main.cpp:12 增 #include "message/print.hpp"；:17-29 main 第一条语句加 B① 预热 LOG_INFO("消息子系统预热（静态析构顺序保护）: {}", 1)，注释按 STANDARDS §3 写明机制（首条带 {} 的 LOG 构造 MES::fmt 函数局部静态：format_engine.cpp 的 get_resolver_map/get_mutex/ensure_initialized，先于 main 内一切函数局部静态单例构造 ⇒ 退出期最晚析构）与如实定性（已知覆盖+未知兜底、非根修、根修在库侧按用户裁定挂账）
- examples/model/log_sink.cpp 零改动：B② _dup/_dup2 与 PEB 收尾复位序列核对无缺口（证据见验证段），按任务口径记录不改
- 库侧 src/message 等一律未动（用户裁定 A 路线不立项）；未引入 quick_exit/_exit/abort/ExitProcess/set_terminate/signal 任何兜底

## 关键决策
（无）

## 验证方式与结果
构建锁协议全程：查锁被 fix-rclick 持有（14:35:34）→ 轮询等锁、14:43:23 原子 New-Item 获锁（内容 fix-exit）→ Get-Process 检出 cmake/cl/MSBuild 在途（14:43:06–14:43:22，前手持锁方尾部构建）→ 等至 14:43:42 清空 → build 工具 cmake --build C:\Users\QQ302\AppData\Local\Temp\dsh-qbuild2-s89623bebf9 --config Release --target model 成功（仅既有 onnx/STL C4244 告警，零 error，产物 model.exe 5,868,032B 14:45:38）→ finally 自持自释锁（holder=fix-exit，Test-Path=False）；全程未写仓库 build\。注：首轮 %TEMP% 相对路径被构建工具按仓库根解析报 not a directory，改绝对路径即过，非在途文件错误。【C5（5 次口径）】argv --train yolov8n 4 1 连续 5 次 $LASTEXITCODE = 0,0,0,0,0（日志 %TEMP%\dsh-t2-fixexit-s89623bebf9\train_1..5.log，尾部正常收尾 <ShaderLoader> 已关闭）；冒烟 '0' | model.exe exit 0；反例 --no-such-flag exit 2。【B① 生效证据】7 份日志（5 训练+冒烟+反例）首行均为 [PID] |INF|消息子系统预热（静态析构顺序保护）: 1，即预热先于网络库/线程池/训练全部执行。【B② 结论：核对无缺口，不改】(1) argv 路径 main.cpp:40-42 直接 return run_command，不 install、零 fd 操纵；(2) TUI 路径 run_tui_session 唯一 return 前必经 ui_session_end→uninstall→end_capture 兜底（ui/main_menu.cpp:81、ui_session.cpp:33-36、log_sink.cpp:130-139）；(3) 全部 begin/end 成对（run_menu/input_text/run_with_log_screen×2），depth_ 为嵌套计数（log_sink.cpp:143-147、184-185），会话结束 depth_=0；(4) log_sink 从不 _close(1)/_close(2)——网关 README:593 的 CRT 退出双关 __fastfail 0xC0000409 机制不适用：全部 _close 只作用于管道 fd 与 saved dup，fd1/fd2 恒先 _dup2(saved,1/2) 复位再 _close(saved)（log_sink.cpp:188-198），CRT 退出对每个 fd 恰好单次关闭，capture 若滞留则 fd 指向管道写端句柄同样是单次关闭（非双关）；(5) PEB 每次 _dup2 后 SetStdHandle 复位回 keep_handle_（:168、:190），install 的保活句柄故意不关、进程收尾单次释放（:135-137）。【grep 自查】examples/model 无 quick_exit/_exit/abort/TerminateProcess/ExitProcess/set_terminate/raise（零兜底引入）。【STANDARDS §3】新增注释无加粗标记、无反引号、无围栏、无 emoji；§1 命名未触碰。

## 未完成项
- 库侧根修 A 路线按用户裁定挂账不立项（src/message 等库侧零触碰，根因仍在）

## 遗留风险
- 预热只改变 main 内创建单例与解析器表的析构顺序；pre-main 静态与 message 内部其他静态的相对顺序未变，库侧竞态根因仍在，后续构建静态布局/时序变化仍可能复发
- 本轮 5 次全 0 低于此前 18+ 次全 0 的观测量级，不足以统计性排除约 12% 的 flaky（C5 建议仍按 N 次复跑口径验收）
- model 崩溃无栈帧，B① 属已知覆盖+未知兜底，5 次全 0 不构成根修证据
- 并行代理仍在（fix-video 改 cli/command_parser.cpp 与 run/*、fix-rclick 同临时树构建），源码与二进制状态继续漂移
- 预热行成为 argv/TUI 输出首行（可观测输出 +1 行），下游若做文案对拍需知悉

## 下一步建议
回复父会话：B① 改动+注释定性、B② 无缺口证据链、5 次退出码 0/0/0/0/0 + 冒烟 0 + 反例 2、检查点路径；建议质量轮按 N 次复跑口径复验 C5

---

# T2-chain-cli-修复轮

生成时间：2026-12-12T07:26:50.916Z
> 会话：s-89623bebf9

## 本轮目标
argv 入口 UTF-8 接线（与②成对，T2/C5）

## 变更文件
- cli/command_parser.cpp run_command: 对 console（shell argv）通道的每个 argv 元素调用既有 run_common.cpp demo_ansi_to_utf8 转成 UTF-8（该函数此前为未接线死代码）；TUI（ui 通道）传入的已是 UTF-8，按通道门控不转——否则 ACP→UTF8 会把 TUI 中文二次转坏（main_menu.cpp:40-45 自建 argv 喂 run_command(ui)，input_text 管道 fallback 为 stdin 原样字节）
- cli/command_parser.cpp parse_command: 签名由 (int argc, char** argv, ...) 改收 const std::vector<std::string>&（拆参与转码上移到 run_command 单点）
- cli/command_parser.cpp: 新增 #include "run/run_common.h"（demo_ansi_to_utf8 / v3_path_from_utf8 声明来源）

## 关键决策
（无）

## 验证方式与结果
改前核验：demo_ansi_to_utf8 实现=CP_ACP→宽→UTF-8（MultiByteToWideChar(CP_ACP,-1)+WideCharToMultiByte(CP_UTF8,wlen-1)，注释与实现语义一致）；探针证实本机 CRT 窄 argv=GBK 字节（probe2 dump：中文路径 D6 D0 CE C4...）。列表编码核验（停报条件判据）：--list-models/--list-datasets 目录名枚举经 path_to_utf8(p.u8string())（command_parser.cpp:101-104/871/897/901）产 UTF-8 → argv 转 UTF-8 后与列表输出同编码，名称匹配口径一致（列表产 UTF-8，非别的编码，未触发停下申报）。运行取证：改后 shell 中文 --video 三跑全过（矩阵详见 T1-model-skeleton-修复轮检查点）；'0'|model exit 0、--help exit 0、--no-such-flag exit 2、--list-models/--list-datasets 输出与改前逐行一致（差异仅 PID 行与并行方产物）；中文模型名 argv经①后验证层通过（CLI 推理开始 + 正确中文 onnx 路径解析）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
交父会话：①已与②成对落地，shell argv 与 TUI 双通道中文路径均实测开窗 exit 0；--config/--train 下游口径待裁定（见 T1 检查点 risks）

---

# T2-chain-cli-修复轮

生成时间：2026-12-12T08:10:48.890Z
> 会话：s-89623bebf9

## 本轮目标
中文路径收口（config ifstream + train 链诊断）：事项 A 落地 --config 窄 ifstream 宽打开；事项 B 只读诊断 --train 中文模型配置/数据集/模型名三链，按消费点分界判定是否触库

## 变更文件
- examples/model/cli/command_parser.cpp:385-388 apply_config_file：窄 std::ifstream ifs(path, std::ios::binary) 改为 std::ifstream ifs(v3_path_from_utf8(path), std::ios::binary)，用既有 UTF-8→宽机制（run/run_common.h:52 声明，#include "run/run_common.h" 已在 :18）包住 config 文件打开，配 2 行行注释写明边界口径（内部统一 UTF-8、打开前转宽、不依赖窄 ifstream 编码解释）；fs::is_regular_file 校验行未动（探针实证其按 UTF-8 解释，可过）
- 事项 B 零改动：src/ 与 include/ 全程零触碰（消费点实测全部「能开」，不满足停手申报条件，也无需修）；examples/model/train/*、cli 其余部分未动
- 仅此一处源码变更；%TEMP% 夹具与 exe res 缓存（res/datasets/中文数据集副本/）均在临时树，仓库 build/ 未写

## 关键决策
（无）

## 验证方式与结果
构建锁协议全程：查锁空 → New-Item 原子获锁（holder=fix-path2）→ Get-Process 检出并行 cmake/link/MSBuild 在途 → 轮询至 16:05:00 清空 → build 工具 cmake --build %TEMP%\dsh-qbuild2-s89623bebf9 --config Release --target model 成功（重编 command_parser.cpp，model.exe 5,871,104B @16:06:45，零 error；MSB8029 临时目录告警与 export_ir.cpp C4244 为既有噪声）→ finally 释锁（Test-Path=False）。全程未写仓库 build\。【A 验证抽样（全部对 16:06:45 新产物）】T1 中文 --config standalone 读取成功（打印 配置文件: ...测试配置.json + [train] epochs=1）exit 0；T2 中文 --config 链式 --train yolov8n 4 → 次数=1（TrainAppConfig 默认 epochs=100，故 1 必来自中文 config = 链式读取生效）训练完成 exit 0；T3/T4 ASCII config standalone/链式 exit 0/0（回归不破）；T5 ASCII --train yolov8n 4 1 exit 0；T6 '0'|model.exe exit 0；T7 --help exit 0；T8 --no-such-flag exit 2。【A 改前取证与申报差异】当前产物（command_parser.obj 15:13:56 > 源 15:04:06，已含 fix-video ① argv UTF-8 接线）改前实测中文 --config 即 exit 0——fix-video 申报的「无法打开」不可复现；编码判据探针：在 %TEMP% 同时放「ACP 误读名」文件 娴嬭瘯缂哄け.json（UTF-8 字节按 CP936 解码出的宽名，实存 22B），--config 中文路径报「配置文件不存在」而非打开该误读名文件 → fs::path 窄构造按 UTF-8 解释；叠加改前中文 --config 成功 → 窄 ifstream 亦接受 UTF-8 字节（申报机理「按 ACP 打开 UTF-8」与本机实测不符，推断其观测产物为 ① 接线前/间状态）。仍按授权落地显式宽打开，机制确定性不依赖窄接口编码解释。【B 只读诊断（全部 %TEMP% 实测，仓库零写入）】模型配置链：resolve_model_arg（command_parser.cpp:167 fs::is_regular_file / :172 stem().string()，examples）→ 库首个窄打开 src/AI/neural_network/config/config_parser.cpp:161 std::ifstream file(config_path)；实测 B1 --train <中文配置路径> 4 1 --checkpoint-dir %TEMP% 全链 exit 0（日志「从文件加载网络配置: ...网络配置副本.json」→ 训练完成 3.4s，ckpt_b1 产出 网络配置副本_config.json/_best.onnx/_final.onnx 中文名写出、roundtrip 无错）→ 能开。数据集链：resolve_dataset_arg（command_parser.cpp:189/195/202/207 fs 校验，examples）→ 库 dataset_registry.cpp:122 std::filesystem::path(config.path) 构造 → include/AI/neural_network/data/ndjson_converter.h:173 exists、:317 std::ifstream file(ndjson_path)（fs::path 宽打开）；实测 B2 全新中文名缓存未命中（%TEMP%\...\中文数据集副本.ndjson）：转换 + 4 张图下载（签名过期 403 属数据源问题非路径）+ 写出中文缓存目录 exe res/datasets/中文数据集副本/annotations/instances.json（宽名正确落盘）→ exit 0 → 能开。下游图像读取：库 detect_dataset.cpp:393 exists(ip) + :395 cv::imread(ip.string())（窄接口）；实测 B2b 向中文 images 目录放入 4 张真实图重跑：全程零「使用占位图像」警告（generate_placeholder 必打警告 detect_dataset.cpp:432）、avg_loss=29.497463 与同参 ASCII 数据集的 29.497398 同量级（纯占位噪声口径为 B2 的 28.465778）→ 真实图像经中文路径读出 → 能开。模型名：B3a --list-models 输出 UTF-8 中文名 yolov8n-pose-关键点-框选 exit 0；B3b 同名 --train（--checkpoint-dir 重定向 %TEMP%）exit 0 且中文产物名写出 → 编码已一致，验证通过。三链判定全部「能开」，无干净报错、无 fs abort → 按分界不修、不触库。【STANDARDS】新增注释过 §3.2（无 **、无反引号、无围栏、无 emoji）；无新增标识符（v3_path_from_utf8 既有蛇形）；§7 清单逐项过，§4.1 examples 动态行为由既有双通道解析覆盖、未新增测试（与既往轮次口径一致）

## 未完成项
- fix-video 申报「无法打开」与本机实测不符的根因未深挖（推断为观测产物处于 ① 接线前/间状态，或机理归因错位）；当前产物不可复现，按如实记录处置，未改他人结论
- B 侧库窄打开的机制确定性（config_parser.cpp:161 窄 ifstream、detect_dataset.cpp:395 cv::imread/ip.string() 未做②式边界转码）本轮按分界未动；本机本构建实测能开，跨机器/跨构建稳健性如需钉死走 §8 反哺报用户裁定
- TUI（ui 通道）中文 --config/--train 未单独复跑：与 argv 共用同一 parse/apply/execute 代码路径，仅转码入口不同（TUI 原生 UTF-8）

## 遗留风险
- 并行环境干扰：15:42-16:00 间 %TEMP% 夹具 中文数据集*（目录与副本 ndjson）被外部清理（非本代理操作），B2b 首跑因此报「数据集不存在」exit 2，重建夹具后复跑通过——夹具存续依赖临时树不被并行方清理
- examples/model/cli/command_parser.cpp 在 git 中为未跟踪文件（?? 状态），diff 无输出属正常；提交归属与 C10 收尾由父会话逐路径核对
- fix-video 申报与实测的差异若被下游当真，可能出现重复修复；以本检查点实测口径为准
- B2 下载 403（ul.run 签名过期）使 B2 首跑走占位图路径；B2b 已用本地真实图补足图像读取取证，但「网络下载 + 中文目录」组合未覆盖（下载目标目录为中文 exe res 路径，写入侧 write/fs 实测正常）
- 构建期并行方曾有 cmake/link/MSBuild 在途，获锁后等待清空再构建；其他代理若无视锁仍可能撞树（沿承共享临时树风险）

## 下一步建议
回复父会话：事项 A 修复映射（1 处源码 + 注释）与 8 项验证证据、改前申报差异说明；事项 B 三链消费点清单（examples/库侧 file:line）与「全链能开、零触库」判定；测试数据路径；检查点路径。若父会话认为库侧窄打开需按②口径显式转码求机制确定性，按 §8 反哺流程报用户裁定（本轮未动库）
