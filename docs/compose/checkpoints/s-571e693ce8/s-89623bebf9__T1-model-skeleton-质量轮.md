# T1-model-skeleton-质量轮

生成时间：2026-12-12T02:53:35.955Z
> 会话：s-89623bebf9

## 本轮目标
T1 model-骨架与源码整合的只读质量验收：独立复跑构建与 C11 门控测试/side_probe、菜单对照表逐项、C2/C3/C4/C6/C11/C12/C13/C14 静态+动态核验、side_probe 补链偏差裁量、管道冒烟

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
【C1】裁定前复跑 cmake --build build --config Release --target model 通过，产物 build/bin/Release/model/model.exe（5,917,696B）存在且新于全部源码（最新源 inference_v3_stage.cpp 2026-12-11 22:08 < exe；注意 exe 于 10:43:20 被并行方重建过一次，字节数不变）；examples/model/CMakeLists.txt 有 add_executable(model) 与 bin/<cfg>/model 输出目录、examples/CMakeLists.txt:36 add_subdirectory(model)（聚合靠既有递归收集，无硬编码目标清单）。【C11 动态】裁定后在会话临时目录（%TEMP%\dsh-vT4FtO\q-t1）用 qbuild 生成的 vcxproj 补丁（SOURCE_DIR→shim 隔离目录，剥离 CustomBuild/ProjectReference/PostBuild，库只读引 build/）独立编译链接 test_vis_per_sample_dump 并运行：exit 0、PASSED 1、19s——缺省断言 true、off 臂 拼图=true 逐样本=0、on 臂 拼图=true 逐样本=2，日志见「逐样本原尺寸 PNG 已保存 2 张」。dag_trainer.h:110/304 per_sample_dump 缺省 true 未变；dag_trainer.cpp:3558-3560 if(per_sample_dump) 门 + 2709/2921 两调用点透传；model 侧 app_config.h:106 vis_per_sample_enabled=false → train_common.cpp:73 接线，全 model 无翻转该值的菜单项。【side_probe/偏差裁量】同法补丁构建 test_yolov8_train_side_probe 并完整跑绿：exit 0、977s、PASSED 1（双臂 拼图=true、val 逐样本=2、train 重命名 24/期望24、轨迹不同=false 期望），shim 内 _train_side 落盘 120 文件；对照实验：从补丁工程剥离 dx12+vulkan 链接项后链接失败 LNK2001 恰为 rhi::directx12::register_backend 与 rhi::vulkan::register_backend（源自 mylib_rhi_opengl.lib gl_backend_register.obj）⇒ 补链偏差必要、仅链接面、不改测试语义；根因判定（写权限）独立佐证：检查点 attempt A/D 证据链 + 本会话亲历同类机制（我的 pwsh 为 Low 完整性，对构建链创建的目录 New-Item Access denied）+ 有写权限环境下同测试全绿。【C3】菜单对照表逐项核对：训练配置 18 项（原 train:286-341→ui/train_config_menu.cpp:47-103，标签/描述/处理分支逐行一致，仅 menu.run→run_menu、input_text→::app::input_text 包装）；训练确认菜单（原 608-627→train/start_training.cpp:341-360，标题/副题/1开始训练2返回配置0取消/set_selected_index 一致）；新建项目（原 909-950→ui/train_menu.cpp:73-114 一致）；训练子菜单（原 956-977→ui/train_menu.cpp:44-69，0 退出→[返回] 为顶层新增的既定改造）；推理配置 9 项（原 run:553-576→ui/run_menu.cpp:214-238 逐项一致）+ 第10项视频源为 C13 裁定新增；推理子菜单（原 4110-4132→ui/run_menu.cpp:163-201，状态行增 C13 输入源指示）；引擎分发（原 4095-4106→run/start_inference.cpp:154-173 一致，另加 C13 V3 视频拒绝）；顶层主菜单 1训练/2推理/3命令行/0退出（ui/main_menu.cpp:62-66）✓；默认值：TrainAppConfig/RunAppConfig 全字段与原结构一致（仅新增 C11 vis_per_sample_enabled=false 与 C13 video_path/camera_chosen）；键位由同一 interactive_menu/text_input 控件经 run_menu/input_text 包装，语义不变（ui_session.cpp 直通）。【C12】print_exit_observability（163行）与 print_run_summary（204行）与原 run_yolov8.cpp 函数体去行尾空白后逐字节相同；V3 侧 校验和/det-only/multitask/GPU回退 四类退出汇总行在 inference_v3_run.cpp:1345-1379 在位。【C13】配置菜单第10项在 ui/run_menu.cpp:250；方向一（已选视频→相机两项 enabled=false+desc 锁定+LOG）:213-219；方向二（显式选相机→camera_chosen=true+视频项 desc 锁定+LOG，子菜单内「切换到视频模式并选择文件（解除相机锁）」显式解除）:245-250/287-315/439-477；V3 视频拒绝启动 start_inference.cpp:158-163；播放链路 inference_v1v2.cpp:1063-1256（VideoCapture/回卷/INTER_AREA 等比缩放/逐帧 waitKey 节拍）。裁量：形态不对称可接受——方向二若用 enabled=false 会因无出口死锁（唯一回切路径就是视频项自身），desc 锁+显式解除保持「任一时刻仅一种输入源生效」不变量，符合方案 §4 与风险项预登记。【C14】grep examples/model 四类符号仅注释命中；#if MYLIB_V3_PROFILE 经 debug_profile.h 缺省 _DEBUG?1:0（Release=0）编译剔除；model CMakeLists 无强制宏；Release 管道冒烟运行期无「RHI 调试层退出报告」「[V3-PROFILE]」「Validation」类输出。【C2/C4/§7】最大单文件 inference_v3_run.cpp 1416 行≤1600；裸 std::cout 仅 cli/command_parser.cpp:20/45 两处且文件头 :7-8 有 C4 例外注释；无裸 printf/fprintf/cerr 直出（仅注释提及）；注释无 ** / 反引号 / emoji（仅字符串字面量内有 ⚠/**，§3.2 豁免）；命名抽查（kInputSize/kDemoV3*/蛇形函数/大驼峰结构）合规。【C6】examples/model/res=3875（datasets 3867+models 8）= 原 examples/yolov8_demo/res 3875；old/ 为既有归档目录、其下无 res（T3 迁移未开始，属后续任务）。【冒烟】"0" | model.exe → fallback 文本菜单 4 项、exit 0、1s，C4 例外边界按设计直出。【工作区】git status 555→559，增量为用户并行改动（v3 train_session、T5 utf8 测试等），无可归因于本会话的写入；build/_vis_per_sample 与 build/_train_side 均未产生；失败配置遗留的工作区字面量 %TEMP% 目录已当场删除。

## 未完成项
- C14 运行期三项中 DX12 探测行（调试层非 ON）未实测——需真实启动 GPU 推理，管道冒烟仅覆盖启动/退出无调试层输出；静态侧全绿
- C4 动态（TUI 活跃期 Epoch/val/test 进 UI 日志窗、画布无撕裂）本只读轮无法独立复现（需交互式 TUI，注入驱动实现轮未打通）：静态链路（log_sink/ui_session/log_screen 包装）已核，动态证据仍为实现轮用户实测「短训正常」，无截图存档
- C13 动态（cv 窗视频播放/缩放/绘框）本只读轮未实测（需显示交互），静态链路已核，动态证据为用户实测「视频没问题」
- C3 两套菜单的交互式走查（实际按键过一遍）未做，仅静态逐项对照（项数/默认值/处理分支/键位控件同一性全部一致）
- 临时产物待父会话统一清理：C:\Users\QQ302\AppData\Local\Temp\dsh-qbuild-s89623bebf9（Medium 完整性，我的 Low 进程删不掉，需 build 工具链删）、%TEMP%\dsh-vT4FtO\q-t1（本会话 Low 临时产物）、examples/model/cmake_probe.txt（实现轮遗留 1 行探针）、build/tmp_*（实现轮遗留脚本，属 build/ 基线清理范畴）
- git 未提交（沿用基线口径，C10 收尾由父会话处理）

## 遗留风险
- 并行方在 10:43:20 重建过 model.exe（字节数不变）；本会话裁定前（09:48:50）也曾写 build/ 构建 model 与 test_vis_per_sample_dump 两次——按裁定时间点执行，已如实申报
- side_probe 单次跑满 977s，若后续轮次复跑需预留约 16 分钟连续通道
- C4 承接层在真实控制台的端到端行为仍只有用户间接覆盖，无我方截图存档
- 工作区 Low 完整性进程无法写构建链创建的目录——后续任何需要写 %TEMP% 既有构建目录的操作都必须走 build 工具链
- git status 559 条基线含大量用户并行改动，收尾提交须逐路径核对归属（C10）

## 下一步建议
T1 质量轮判定：通过（PASS），带 3 项已知未复现的动态项（C14 DX12 探测行、C4 TUI 实测、C13 视频窗实测——均已有静态核验+用户实测背书）与 1 项设计性裁量（C13 方向二 desc 锁形态，判可接受）。建议：① 修复/实现轮第一优先补 V3 视频接线（当前拒绝启动为已知未完成）；② 父会话清理临时产物；③ 最终质量轮或人工验收时补 C4/C13/C14 运行期取证（TUI 短训日志窗截图、视频窗截图、DX12 探测行）

---

# T1-model-skeleton-质量轮

生成时间：2026-12-12T04:22:43.235Z
> 会话：s-89623bebf9

## 本轮目标
V3 视频接线质量验收

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
【只读轮，零源码改动；仅本检查点】1) diff 接触面：实现轮改动恰为 examples/model/run/{start_inference.cpp(11:23:47), inference_v3_stage.cpp(11:23:50), inference_v3_run.cpp(11:25:22)} 三文件（examples/model 整目录 11:43 后零触碰=0；git status 轮初 562=实现轮记录，窗口内 +3 为并行方 trainer 三件套 12:03-12:07，T1 归零新增路径；loss_bridge/train.md 等窗口内外改动均属并行 train 谱系、T1 写集外）。2) 三取帧点逐一（原文回读）：fetch_frame@1122/1205/1320、show_frame@1160/1274/1385、waitKey(key_delay)@1171/1284/1394；imshow 仅存于 show_frame 内部(1083/1087)，get_color_image 仅存于 fetch_frame 相机分支(1072)带空指针防御；对照基线 examples/yolov8_demo/run_yolov8.cpp 原三臂 3767/3845/3955+waitKey(30)@3768/3846/3956+waitKey(1)@3811/3919/4024——改前语义逐点保留。3) 播放语义 vs V1/V2(inference_v1v2.cpp:1063-1256)：回卷 set(CAP_PROP_POS_FRAMES,0)+回卷失败 LOG_ERROR+break 逐行同款(1154-1158 vs v3 1068-1070)；缩放 fit=min(1,1280/宽,720/高)+INTER_AREA 同式(1240 vs 1078-1079)；框随帧整体缩放同构；节拍 1000/fps+0.5(fps≤1→40) 逐字节同(1253-1255 vs 1091-1093)；相机 key_delay=1。4) 互斥/C13：video 非空 else-if 相机（运行期跳过相机 init，run2 日志零相机行）；菜单第10项双向互斥在 ui/run_menu.cpp:212-250/439-476（mtime 2026-12-11 22:06 本轮未触碰）；图片/合成路径不碰三辅助，video_mode=false 三辅助逐行为原样（仅空指针防御）。5) 独立复跑：构建前 Get-Process cmake,ninja,cl,link,msbuild 为空；%TEMP%\dsh-qbuild2-s89623bebf9（谱系树）先 cmake --build --target model 通过，再删三改动 TU obj 强制独立重编译——仅 inference_v3_run/stage/start_inference 三文件重编+链接成功（仅库头 onnx_proto.h C4244 既有警告），产物 5,795,840B 与实现轮同尺寸；全程未写仓库 build/。测试视频自行 ffmpeg 生成（%TEMP%\dsh-qvideo-s89623bebf9\test_video.avi，1920x1080/25fps/100帧/MJPG，apple 数据集图垫黑边，仓库 res 零新增）。管道 stdin 菜单驱动（2,2,6,1,10,1,路径,9,3,0,1）CPU 臂两跑：run1 播完100帧触发回卷分支——「[V3] 视频读帧失败（回卷后仍为空），退出」+完整收尾统计+exit 0；run2 播放6秒（显示循环=84，≈14/s，与 40ms 节拍+开销预测~85 吻合、排除 waitKey(1) 的~190）后 PostMessage WM_KEYDOWN/WM_CHAR 注入 ESC 活体退出 exit 0，CLIENT_RECT 精确 1280x720、截屏 cv_window.png 见等比缩放无畸形+绿框+标签 apple 0.39/orange 0.47。两跑均：无拒绝启动（零「暂不支持/拒绝」行）、「输入源: 视频文件…帧率 25.00」「实时显示已启动…视频帧率节拍（读到尾回卷）」、det-only 汇总（run2 交付帧=17 有检出帧=16 总检出=32）、C12 收尾统计全（异步泵/交付策略/CPU在途/plan/Session::stats/帧/块/校验和汇总/det-only/V3 分支运行结束）、C14 运行期零调试层输出且 stderr 0B。6) C14 静态：grep examples/model 四类符号仅 8 处命中全为既有注释说明（main.cpp:5-6、run_menu:142、v1v2:140、v3_run:129、stage:131、run_common:139、start_inference:130），零实际声明/调用/强制开宏，本轮未引入。7) STANDARDS §7：三文件 1483/1029/169 行全≤1600；改动区注释无 **/反引号/围栏/emoji（v3_run 唯一 ** 命中为 834 行既有字符串字面量，非注释）；命名全蛇形。8) C1：轮初核验 build/bin/Release/model/model.exe=10:43:20/5,917,696B 与裁定一致、我方未重建；轮中 12:11:12 被并行方重建为 5,921,280B（build/ 内 12:00-12:11 活动均为并行方测试构建，我方全部构建命令指向 %TEMP% 谱系树）。

## 未完成项
- GPU 臂视频路径本轮未动态复跑（实现轮已跑 DX12 臂；本轮静态逐点核对三臂接线同源同改）
- V3 相机实物路径与方向二互斥（选相机锁视频）仅静态核验（菜单文件本轮 mtime 未动，前轮已核）
- 帧率节拍体感/回卷观感属交用户实测项（本轮以日志计数+CLIENT_RECT+截屏+exit code 取证）

## 遗留风险
- 观察项(低)：OpenCV 4.12(vcpkg) 下读到尾后 set(POS_FRAMES,0) 返回1 但重读失败——独立 C++ 探针(同 4.12 库)对本轮视频与实现轮视频均 set0=1/reread=0，python cv2 5.0 同两文件均正常 ⇒ 库后端版本行为，非本轮接线缺陷；实际效果=视频只播一遍即走「回卷失败退出」（启动日志文案仍写「循环回卷播放」），V1/V2 inference_v1v2.cpp:1153-1158 同款代码同行为；C13 落地检查与用户 17:46 裁定均未要求无限循环，故不判 FAIL，是否立挂账（reopen 式回卷或换容器）归父会话/用户裁定
- 信息：仓库 build/bin/Release/model/model.exe 在本质量轮窗口被并行方 12:11:12 重建（10:43:20→12:11:12，5,917,696→5,921,280B）——非实现轮、非本质量轮；轮初核验值与裁定一致
- 信息：git status 基线 562→565，+3 全部为并行方 trainer 三件套（include/.../train/trainer.h、src/.../train/trainer.cpp、tests/.../test_v3_trainer.cpp），T1 基线外新增路径=0
- run1 因播完触发回卷失败提前退出，首轮截图/活体 ESC 未生效，已由 run2 补齐（回卷分支证据保留于 run1_stdout.log）

## 下一步建议
结论 PASS（带 1 项低危观察项）。建议：① 父会话裁定回卷观察项是否立挂账；② 最终质量轮可补 GPU 臂视频动态与 C4 TUI 实测；③ %TEMP%\dsh-qvideo-s89623bebf9（测试视频/日志/截屏/探针）与 dsh-impbuild-v3video 遗留产物清理归父会话；④ git 收尾提交归父会话（C10 逐路径核对，注意 +3 trainer 三件套属并行方）。
