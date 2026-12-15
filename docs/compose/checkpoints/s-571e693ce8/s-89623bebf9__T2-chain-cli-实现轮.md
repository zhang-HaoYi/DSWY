# T2-chain-cli-实现轮

生成时间：2026-12-12T05:20:46.178Z
> 会话：s-89623bebf9

## 本轮目标
双通道链式命令接口：单一解析器供 argv 一次性通道与 TUI 主菜单「命令行」项复用（C5），--run 命令侧可选视频源（C13 半边）

## 变更文件
- examples/model/cli/command_writer.h（新建，58 行）：双通道输出接缝——console 分支直写 cout/cerr（C4 例外唯一集中地，头注写明「一次性 argv 模式允许直写控制台」）、ui 分支一律 LOG_INFO/LOG_ERROR 进日志承接层
- examples/model/cli/command_parser.h（重写，32 行）：run_command(argc, argv, channel=console) 公开接口与双通道语义头注（命令集 C5 原文、退出码 0/2、不设 --quit 等六项）
- examples/model/cli/command_parser.cpp（重写，1052 行）：解析+校验+执行唯一实现——命令扫描（--help/-h 任意位置优先、单命令约束、--config 值随取）、--train 位置参数（模型=预设名或网络配置路径、数据集=res/datasets 名或标注路径、次数）与9个超参选项、--run/--infer 7个选项（--video/--camera C13 严格合并互斥：两侧同时生效一律参数错误 2，不静默清除）、--config JSON 加载（train/run 两节白名单键校验、未知键/未知节/类型/范围全报错、可单独打印或链式 --train/--run、命令行显式值覆盖配置）、--list-models/--list-datasets（v3_path 等价的 u8string UTF-8 显示）、全量帮助文案（每命令参数/位置参数含义/示例/退出码/不设命令清单）、TUI 通道呈现（非 run 命令进 run_with_log_screen 日志窗+末行提示+ui_wait_key 停留；--run 因 cv 窗口需主线程与菜单路径同款直跑）
- examples/model/main.cpp：仅注释更新（T1 桩说明改为正式语义、C4 例外口径）
- examples/model/ui/main_menu.cpp：命令行项接 command_channel::ui 通道、输入框缺省值由 --help 改为空（空行直接回菜单）、注释去桩化；菜单项/键位/其余逻辑零改动
- examples/model/ui/ui_session.h/.cpp：新增 ui_wait_key()（raw 可用才阻塞读一次按键，管道 fallback 直接返回不消费输入），原 run_menu/input_text 包装零改动
- examples/model/train/start_training.h/.cpp：各加一处薄转发 run_training_body(TrainAppConfig&) → training_body（父会话 lead 明示批准：「纯增量、不复制训练逻辑、start_training 原有确认菜单路径零改动」；argv/TUI 的 --train 跳过确认菜单直达训练主体，与菜单路径共用同一 training_body 单源）
- examples/model/CMakeLists.txt：零改动（解析器保持单 TU+头文件 writer，无需登记新目标）；tests/ 零新增（§4.1 针对库侧新行为，本任务为 examples 交付物，双通道动态实测已覆盖解析语义）

## 关键决策
（无）

## 验证方式与结果
【构建】按父会话锁协议（%TEMP%\dsh-qbuild2-s89623bebf9.lock 等锁20s复查→建锁→Get-Process cmake,ninja,cl,link,msbuild 双检→build 工具执行→finally 释锁）cmake --build --config Release --target model 通过，产物 5,867,520B 13:02:21；全程未写仓库 build/（用户 build\bin\Release\model\model.exe 保持 5,921,280B/12:11:12 未动）；仅既有 onnx_proto.h C4244 警告。【argv 通道实测（日志留 %TEMP%\dsh-t2-cli-s89623bebf9\argv_*.log）】正例：--help 与 -h 均 exit 0 且3549字节全量帮助（6命令逐条：参数、3个位置参数含义、超参选项表、示例、退出码说明、不设 --quit/--status/--entry/--threads/--out/--multitask 清单）；--list-models exit0 与 res/models 逐名比对一致（首测3项=当时树，复测4项=菜单对照实验后树，Compare-Object 零差异）；--list-datasets exit0 输出覆盖 res/datasets 全部15条目（8 标注+7 图像目录，复测 missing=[]）；--config 单独 exit0 打印 train/run 两节出现键值；--config train_chain.json --train 链式 exit0 前置完成（CLI 汇总行「次数=1 批大小=2 学习率=0.0042 优化器=sgd 设备=CPU」+训练日志「开始训练: 1 轮, 批大小=2」「训练配置: lr=0.004200, optimizer=sgd, device=CPU」= 超参全部来自配置生效，输出落 %TEMP% ckpt_chain 13 文件）；--config demo_cfg.json --run 链式 exit0（汇总行 引擎=V3 置信度=0.4 IoU=0.5 输入源=视频全来自配置，6帧播完回卷退出，V3 分支运行结束）；--run --model yolov8n-office --engine v3 --device --video t2_clip.avi exit0（C13 命令侧视频源：「输入源: 视频文件…帧率10.00」、显示循环=6、回卷失败退出、det-only/校验和/收尾统计完整）；--infer 别名走 run 解析器（缺 --model → exit2 报 run 语义错误）；--train yolov8n 4 1 --batch-size 2 --lr 0.0042 --device --checkpoint-dir 全流程成功（4样本2train2val、roundtrip 自证通过、训练完成最终损失29.707687、总耗时7.1s、导出 best/final.onnx、可视化落临时目录、res 零污染）。反例15例全部 exit 2 且报错文案精确：未知命令、--train 缺位置参数1/2/3、次数非整数、数据集不存在、位置参数过多、未知选项、选项缺值、--run 缺 --model、--video 与 --camera 互斥（C13）、配置文件不存在/JSON语法错/未知键/未知节、双命令同现、list 带参、--config 与 --list 链接非法。【TUI 通道实测（管道驱动 fallback 菜单，tui_batch_a/b.log）】批次A（help/list-models/list-datasets/config/run+2错）：7条「命令执行完毕（退出码 0/0/0/0/0/2/2）」回执、主菜单重绘8次=每次执行后回菜单、进程最终 exit0；批次B（--train 短训）：回执退出码0、训练完成、回菜单确认（菜单重绘2次）、checkpoint 落 %TEMP% ckpt_tui。管道冒烟 '0' | model.exe exit0（T1 回归）。【对照实验（既有缺陷归因，父会话已裁定不在 T2 内修）】argv/TUI 的 --train 命令执行本身全部成功，但进程退出阶段 exit=0xC0000409（训练后必现、两次复现）；零 T2 代码的 T1 原生菜单路径短训（1训练→2配置→4轮数1→6设备CPU→3数据集→0→1开始→14确认→训练完成→0退出）同样 exit=0xC0000409（menu_train_control.log）⇒ 既有缺陷与 T2 无因果；同族历史事故已有记载：docs/开发手册/rhi/debug/debug_exit_report.md:22「退出期 message 模块静态析构竞态导致 0xC0000409/0xC00005」、灵枢手册「退出路径只用 std::cout/cerr 不走 MES（0xC0000409 规避）」；help/list/config/run 各命令退出均正常0。父会话裁定原话（lead 消息）：「不在 T2 内做任何退出路径缓解（quick_exit/_exit 类一律不许动——那会跳过静态析构、掩盖根因，且属退出路径整改，需另行裁定授权）」「归因（基线既有 vs T1/T5 回归）由父会话另派诊断」。【res/资产完整性】仓库 examples/model/res 零改动（models 3 目录、datasets 15 项与开工一致）；临时树 res 仅菜单对照实验写入过 res/models/yolov8n（已清理，证据存日志与 ckpt 目录）；训练产物全部重定向 %TEMP%\dsh-t2-cli-s89623bebf9（ckpt_plain/plain2/chain/tui 各13文件）。【STANDARDS §7】最大文件 command_parser.cpp 1052 行≤1600；命名全蛇形（run_training_body/ui_wait_key/path_to_utf8/parse_int_str 等）、类大驼峰（command_writer/command_plan）；注释违规扫描0（4处 /** 为 §3.1 允许的 Doxygen 头注）；裸 cout/cerr 仅 command_writer.h 2处（C4 例外头注已注明）；examples/model/CMakeLists.txt 与库侧零改动。【C10】git status 566 条，+1 为并行 trainer 谱系 include/.../v3/train/trainer.h（13:18，非本任务）；本任务全部改动落在既有未跟踪 examples/model/ 内，基线外新增顶层路径=0；未提交（归父会话）。【T5 并行】构建时工作区含 T5 对 include/UI/Terminal/terminal_ui.h 的改动（12:41），同树锁协议下无并发写。

## 未完成项
- 「--train 进程退出码 0」受既有缺陷阻塞：训练执行成功但退出阶段 0xC0000409，菜单路径对照同现（零 T2 代码），归因诊断由父会话另派；质量轮对该项的判定需待归因结论
- raw TUI（非管道）动态取证未做：--help/报错进全屏日志窗呈现、按任意键停留、画布无撕裂属交互态，本环境仅能静态核验承接链（present_in_log_screen→run_with_log_screen→log_sink）+ fallback 管道动态；与 T1 质量轮 C4 动态项同类
- TUI 通道测试在管道 fallback 态执行（raw 不可用时日志窗退化为直出、ui_wait_key 不等待）——行为正确但「日志窗内呈现」的 raw 态待交互实测
- tests/ 未新增：§4.1 强制面为库侧新行为，本任务零库改动，解析语义由双通道20+例动态实测覆盖；如质量轮要求可后补纯解析单测（需评估 examples 源被 tests 链接的先例）

## 遗留风险
- argv 通道中文参数受 Windows 窄 argv（ACP）编码局限，TUI 输入为 UTF-8——两者对含中文的路径/名称解析可能不一致（本轮测试参数全 ASCII；T5 的 UTF-8 输入修复面不含 argv，属既有形态）
- 帮助文案与头注中出现 --quit 等字样的「说明性文字」（方案裁定的不设清单），解析器无对应命令分支；质量轮如做 grep 需区分文档字符串与命令实现
- 退出期 0xC0000409 若最终归因为 T1/T5 引入的回归，--train 双通道的退出码验收需回补；若为基线既有则按挂账处理
- 共享临时树 %TEMP%\dsh-qbuild2-s89623bebf9 与锁文件：后续轮次（含 T5 修复轮）构建须沿用同一锁协议；菜单对照实验产物已清理，树内 res 与仓库 res 一致
- 单 TU 解析器 1052 行：接近但未超 §5/方案 C2 的1600行上限，后续若继续膨胀应拆 cli/ 多文件（届时需动 examples/model/CMakeLists.txt 登记）

## 下一步建议
质量轮独立复验（建议重点：① 双通道 20+ 例实测证据复跑与退出码核对；② --config 链式超参生效的日志取证；③ C13 命令侧互斥正反例；④ 范围接触面对照——仅 cli/*、main.cpp、ui/{main_menu,ui_session}、train/start_training 包装四处越界申报项；⑤ 既有退出崩溃归因结论出来后回补 --train 退出码项）；父会话清理 %TEMP%\dsh-t2-cli-s89623bebf9 测试产物与锁文件；git 收尾提交归父会话（C10 逐路径核对，注意并行 trainer 谱系 +1 与 T5 的 terminal_ui.h）
