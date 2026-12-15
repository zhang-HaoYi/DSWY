# T1-model-skeleton-修复轮

生成时间：2026-12-12T05:54:49.174Z
> 会话：s-89623bebf9

## 本轮目标
C13 视频打开失败归因（中文路径 vs mkv 后端）

## 变更文件
- 无（只读+临时树探针）：仓库零写入；唯一写入=%TEMP%\dsh-vprobe-s89623bebf9\（probe.cpp/probe.exe/ascii_test.avi/model_*_out.txt）、%TEMP%\视频测试\测试.avi、E:\视频\OBS\probe_ascii_20261212.mkv 硬链接（已验证删除）

## 关键决策
（无）

## 验证方式与结果
四组对照数据：A ASCII avi UTF-8=开(MSMF,25fps,1920x1080)；B 中文 avi UTF-8=败 / B2 同路径 GBK=开；C 中文目录+ASCII名 mkv 硬链接 UTF-8=败 / C2 同路径 GBK=开(48.0001fps,69904帧,1920x1200首帧)；D 目标 mkv 中文路径 UTF-8=败 / D2 GBK=开(同上)。构建面：buildtrees rel cache WITH_FFMPEG=OFF、无 avformat 库/dll、opencv_videoio4.dll 导入 MFPlat/MF/MFReadWrite；probe getBuildInformation=DirectShow:YES / Media Foundation:YES / 无 FFMPEG 行；cap.cpp 警告 DSHOW can't capture by name ⇒ 文件后端仅 MSMF。OpenCV 源码 cap_msmf.cpp:1271/2626 MultiByteToWideChar(CP_ACP)。

## 未完成项
- model 侧端到端复现未到 video open 步（模型缺 mylib_config、%TEMP% 临时子目录 Access denied、一次 0xC0000409 退出）——结论建立在 OpenCV 同 DLL 同调用形态的探针上
- 未确认用户实际调用通道（TUI 输入框 / shell argv / config JSON）；证据（[V3] 引擎、日志中文按 UTF-8 正常渲染、CLI 缺省引擎=V1）倾向 TUI/config=UTF-8 通道
- DSHOW 对该 mkv 的 GBK 字节能力未单独测（本 build DSHOW 无按名捕获，实际不参与）
- 修复代码未落地（探针禁改仓库，路线已交父会话裁定）

## 遗留风险
- 归因=单因路径编码（UTF-8 vs CP_ACP），非 mkv 后端；若修复只做边界 UTF-8→ACP 而不统一入口，shell argv 通道（当前 GBK 恰好匹配）会被二次转码弄坏——必须成对改
- 动 vcpkg.json 启 ffmpeg 已被 lead 裁定排除（mkv 已证可开），任何重装 opencv4 都会动用户构建基线
- 用户并行在途构建（cl/link/MSBuild 活跃），探针编译选了 cl 空窗执行

## 下一步建议
父会话裁定修复路线后落地：入口统一 UTF-8（run_command 调已有 demo_ansi_to_utf8，run_common.cpp:346 现为未接线死代码）+ open 边界 UTF-8→ACP（inference_v3_run.cpp:782、inference_v1v2.cpp:1068），接触面仅 examples/model

---

# T1-model-skeleton-修复轮

生成时间：2026-12-12T07:26:27.322Z
> 会话：s-89623bebf9

## 本轮目标
中文路径边界转换（①②成对）+ V3/V1/V2 视频真循环（V1/V2 按用户裁定扩展）

## 变更文件
- run/run_common.{h,cpp}: 新增 path_utf8_to_acp（UTF-8→ACP，机制取自原 win_title_to_ansi 主体）；win_title_to_ansi 改为委托同一实现（转换逐位一致，窗口标题行为不变）；@file/@brief 同步
- run/inference_v3_run.cpp:783: VideoCapture::open 前加 path_utf8_to_acp（② open 边界——MSMF cap_msmf.cpp 按 CP_ACP 解窄路径）
- run/inference_v3_run.cpp fetch_frame: 读到尾且回卷失败（set(POS_FRAMES,0)=1 但 reread=0）时重新打开视频文件实现真循环，重开成功打 LOG_INFO「[V3] 视频回卷（重开文件）」；重开也失败保留原「读帧失败退出」分支；ESC/退出与 C12 收尾统计不动
- run/inference_v1v2.cpp:1071: 同② open 边界转换
- run/inference_v1v2.cpp 播放循环: 同款重开真循环（lead 转达用户裁定原话「V1/V2 一并改真循环（推荐）」），带「视频回卷（重开文件）」日志；回卷失败退出分支保留
- cli/command_parser.cpp: ① argv 入口 UTF-8 接线（成对项，详见 T2-chain-cli-修复轮检查点）

## 关键决策
（无）

## 验证方式与结果
根因取证（探针 %TEMP%\dsh-fixprobe-s89623bebf9\，cl 编译）修正了归因的一半：改前 shell argv 中文路径实际行为=0xC0000409 崩溃而非「GBK 恰好能开」——src/message/console.cpp:47 setlocale(LC_ALL,"zh_CN.UTF-8") 成功后进程 locale=UTF-8，fs 窄构造按 UTF-8 解释，GBK argv 字节为非法 UTF-8 → path 构造抛 filesystem_error("No mapping for the Unicode character exists...") 未捕获 → terminate→abort→0xC0000409（probe3：throw/abort 退出码均 -1073740791；probe5：setlocale 后 fs(GBK) 抛同异常、ASCII 正常；probe6：locale 下 path::string()=UTF-8 字节、fs(UTF-8 字节)=正确结果；probe2/6 无 locale 时同 API 不崩）——同时闭环前轮遗留的「一次 0xC0000409」挂账。改前缺陷复现：shell 中文 V3=0xC0000409（bisect1/4/5/6/7/9 触 fs 中文全崩，bisect2/3/A 不触 fs 中文不崩）；TUI 中文 V3=「[V3] 视频打开失败」（before_tui_cn 日志，UTF-8 直传 MSMF CP_ACP）。改后矩阵（%TEMP%\dsh-fixverify-s89623bebf9\，新产物 model.exe 5,871,104B/15:15:54）：shell 中文×V3（E:\\视频\\OBS\\2026-07-11_14-26-58.mkv，13GB 只读，48fps）开窗播放→ESC→exit 0；shell 中文×V1 同 exit 0；TUI 中文×V3（管道菜单序列 2,2,6,1,10,1,路径,9,3,0,1）同 exit 0；TUI ASCII×V3 exit 0；shell ASCII×V3 改前改后均 exit 0（before_shell_ascii_v3 / after_loop_v3）；中文模型名 shell argv 验证层通过（CLI 推理开始打出 yolov8n-pose-关键点-框选 且解析到正确中文 onnx 全路径，其后失败为该模型 ONNX 缺 mylib_config 元数据的既有问题，非编码）。真循环实测（%TEMP%\\dsh-qvideo-s89623bebf9\\test_video.avi 100帧/4s，sleep 18s≈4.5×时长）：V3=重开日志×2、收尾「显示循环=212」>100、零「读帧失败」行、det-only/Session/帧/块收尾统计全、exit 0；V1=重开×2（共 3 遍）、intraop 汇总+Network cleanup 收尾全、exit 0；V2=重开×2、「性能汇总 [V2]: 交付 83 帧」、exit 0。冒烟：--list-models/--list-datasets/--help exit 0、--no-such-flag exit 2、'0'|model.exe exit 0，输出与改前逐行一致（diff 差异仅 PID 行+并行方产物）。构建锁协议全程持锁：查锁空→New-Item %TEMP%\\dsh-qbuild2-s89623bebf9.lock→Get-Process 检出并行 cmake/MSBuild（15:02-15:11）等清空→cmake --build qbuild2 --target model 通过（仅既有 C4244 库头警告）→finally 释锁（Test-Path=False）；未写仓库 build/。取证产物清理：HKCU WER LocalDumps 已删除

## 未完成项
- DX12/GPU 臂视频路径本轮未动态复跑（CPU 臂已验；三臂取帧同源 fetch_frame，改动为同一处）
- TUI raw 全屏态（非管道 fallback）的中文路径输入未取证——输入框提示「请勿开启中文输入法」的 raw 态行为属交互实测
- 中文 --config / --train 路径链未入验证矩阵（见 risks）
- git 未提交（examples/model 在 git 中为未跟踪目录 ??，改动以文件+mtime 为证），C10 收尾归父会话

## 遗留风险
- V1/V2 同款不循环：已按用户裁定修复并实测（本条替代原「未修待裁定」挂账）
- 若 setlocale(LC_ALL,"zh_CN.UTF-8") 在其他环境失败（非 UTF-8 locale），①后的 UTF-8 路径在 fs 窄接口按 ACP 解释 → 中文路径校验误报不存在（ASCII 不受影响、不再崩溃）；本机 locale 实测成功
- 中文 --config 路径：fs 校验经①可通过，但 apply_config_file 的窄 ifstream 按 ACP 打开 → 预期报「配置文件无法打开」（改前为 0xC0000409 崩溃，属改善未闭环）；闭环=ifstream 换 v3_path_from_utf8 包一层（1 行，范围内但未受命，待裁定）
- --train 中文数据集/配置路径：parser 校验经①可过（UTF-8 locale），train 下游窄 fs/流口径未动（范围外文件）未实测
- 列表/冒烟 diff 的非本改动来源：并行方在输出 res/models 训出 yolov8n（4 vs 3 个）、message 库新增「消息子系统预热」日志行——git 收尾须逐路径核对归属（C10）

## 下一步建议
回父会话：①②成对+三引擎真循环全落地，中英文×双通道矩阵全绿；根因修正申报（shell 通道改前实为 0xC0000409 崩溃，归因中「GBK 恰好能开」仅对 OpenCV 探针成立、对 model.exe 端到端不成立）；建议裁定 --config 1 行闭环与 --train 下游口径；交用户实测 raw TUI 中文输入、DX12 视频臂、13GB 长播观感
