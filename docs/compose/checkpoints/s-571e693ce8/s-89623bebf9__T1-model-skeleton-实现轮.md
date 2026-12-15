# T1-model-skeleton-实现轮

生成时间：2026-12-12T03:42:03.636Z
> 会话：s-89623bebf9

## 本轮目标
V3 视频输入接线补完（C13 的 V3 半边）：解除拒绝启动、三处取帧点接入视频源、对齐 V1/V2 播放语义（INTER_AREA 等比缩放/帧率节拍/读到尾回卷/逐帧绘框/cv 窗刷新）

## 变更文件
- examples/model/run/start_inference.cpp：删除 V3 视频模式拒绝启动块（原 158-163 的 LOG_ERROR + return）及其注释，V3 分支直接进入 run_v3_demo——用户裁定 V3 为开发中心、投产主力引擎，视频模式不再提示改用 V1/V2
- examples/model/run/inference_v3_stage.cpp：v3_options_from_config 的 video_path 透传注释由「V3 播放未接入、start_inference 拒绝启动」改为「非空 ⇒ V3 走视频播放臂，与相机互斥，见 run_v3_demo」
- examples/model/run/inference_v3_run.cpp：V3 视频播放接线主体。(1) 输入源段（原 773-827）新增 cv::VideoCapture 打开分支：video_path 非空时打开视频、video_mode/live_display 置位、相机 init 整体跳过（互斥运行期落地），打开失败 LOG_ERROR 返回 false；(2) 输入源日志块与 namedWindow 启动日志按 video_mode 区分文案；(3) 新增三个函数级辅助——fetch_frame（视频 cv::VideoCapture::read，读到尾 set(CAP_PROP_POS_FRAMES,0) 回卷后重读，回卷仍空返回 false；相机走原 camera->get_color_image 加空指针防御）、show_frame（视频帧 min(1,1280/宽,720/高) 等比 cv::INTER_AREA 缩放后 imshow，检测框在原图坐标绘制随帧整体缩放；相机路径原样 imshow）、key_delay（视频 1000/fps+0.5（fps≤1 时 40ms）与 V1/V2 同一公式，相机 1）；(4) 三处取帧点全部改 fetch_frame 且视频读帧失败 LOG_ERROR+break——CPU 实时臂原 1070、CPU 有限帧臂原 1148、GPU 臂原 1258，逐处核对不漏；(5) 三处显示点 cv::imshow 改 show_frame、三处 cv::waitKey(1) 改 cv::waitKey(key_delay)

## 关键决策
（无）

## 验证方式与结果
构建：每次构建前 Get-Process cmake,ninja,cl,link,msbuild 检测均为空，经 build 工具执行 cmake --build %TEMP%\dsh-qbuild2-s89623bebf9 --config Release --target model 通过（生成器/工具链与 build/CMakeCache.txt 同源：VS 18 2026 x64 + vcpkg），产物 %TEMP%\dsh-qbuild2-s89623bebf9\bin\Release\model\model.exe（5,795,840B，2026-12-12 11:29:45），POST_BUILD 复制 res 正常；仅剩库头 onnx_proto.h C4244 既有警告。未写 build/：build\bin\Release\model\model.exe 保持 10:43:20 / 5,917,696B 未动。实测一（CPU 臂=取帧点1，真实管道 stdin 驱动菜单：推理→配置→第10项选视频→第9项选 V3→开始推理；测试视频为 ffmpeg 生成的 1920x1080/25fps/5s MJPG，落 %TEMP%\dsh-impbuild-v3video\test_video.avi，res 与仓库零新增资产）：日志逐项在案——无拒绝启动（无「暂不支持」行）、「[V3] 输入源: 视频文件 …（帧率 25.00，循环回卷播放，实时显示，ESC 退出）」、「实时显示已启动：采集/显示由视频帧率节拍（读到尾回卷）驱动」、「[V3 stats] CPU 实时异步泵: 相机帧(显示循环)=122 实际执行提交=3 完成=3」（8 秒 125 帧视频=帧率节拍生效）、「[V3 det-only] 汇总: 交付帧=3 有检出帧=2 总检出=4」（逐帧绘框数据源）、「V3 分支运行结束」后菜单回环，ESC 注入后进程 exit 0；cv 窗截图 %TEMP%\dsh-impbuild-v3video\cv_window_cpu.png：1920x1080 帧等比缩放到 1280x720（窗口客户区吻合、苹果无畸变）+ 绿色检测框 + 标签 orange 0.87。实测二（GPU 臂=取帧点3，设备选 RHI-DX12 复跑）：「设备自证 backend=directx12 RTX 5060 feature_level 122」、「GPU 臂 队列: submitted=66 completed=47 dropped=19」（66 次取帧提交）、、「det-only 汇总: 交付帧=44 有检出帧=44 总检出=88」、「回退汇总 0」，截图 cv_window.png 同样见缩放+检测框，exit 0。取帧点2（CPU 有限帧臂 live_display 分支）为原文件既有不可达分支（live_display 恒真走实时泵分支），按「3 处不漏」同改 fetch_frame，接线一致。管道冒烟：'0' | model.exe → fallback 4 项菜单、exit 0。C12：两次实测收尾统计（CPU/GPU pipeline stats、Session::stats、det-only 汇总、退出汇总）完整输出未删减。C14：grep 两次运行日志无「RHI 调试层退出报告」「[V3-PROFILE]」、无调试层 ON。静态无回归：本轮仅改上述 3 文件，inference_v1v2.cpp（V1/V2 播放链路）、ui/*、CMake、库侧零改动；V3 相机/图片/合成路径在 video_mode=false 时逐行为等价（fetch_frame=原相机语义仅加空指针防御、show_frame=原 imshow、key_delay=1、相机 init 与输入源/窗口日志原文未动）。STANDARDS §7：命名全蛇形（fetch_frame/show_frame/key_delay/video_mode/video_fps）、新增注释无 **/反引号/围栏/emoji、无新文件、inference_v3_run.cpp 1483 行 ≤1600。C10：git status 562 条基线，本轮改动全部落在既有未跟踪 examples/model/ 内，基线外零新增路径，未提交（归父会话）。

## 未完成项
- 帧率节拍体感、回卷肉眼观感、cv 窗观感属交用户实测项（我方以日志计数+截图+exit code 取证）
- V3 相机路径实机回归需真实相机，本轮仅静态核对（改动等价性逐点列在验证节）
- 方案 C13 验收的「命令行可选视频源」属 T2 命令接口范围，本轮未做（T1 只有命令行桩）
- git 未提交，C10 收尾由父会话处理；%TEMP% 测试产物与截图未清理（留作质量轮证据，清理归父会话）

## 遗留风险
- 构建树复用偏差：任务书写明可复用 %TEMP%\dsh-qbuild-s89623bebf9（该树仅配置无库），实际复用了同谱系已全量构建的 %TEMP%\dsh-qbuild2-s89623bebf9（38 库+model+res 已就位，避免 385MiB 重复复制与全量重编）；构建前每次均检测无活跃构建进程，未写 build/
- CPU 臂帧耗时 p50≈3.2s（V3 CPU 既有特性，非本轮引入）：视频显示不受阻（显示循环 122）但检测框滞后约 1 帧推理，与相机实时同款既定局限（代码注释已如实说明）
- ESC 自动退出依赖 OpenCV 4.12 window_w32 消息泵消费 WM_KEYDOWN/WM_CHAR（本轮实证 exit 0）；若日后升级 OpenCV 需复验注入链
- CPU 有限帧臂取帧点2为不可达分支，本轮按清单接线但无法动态覆盖（静态接线与另两处同源）

## 下一步建议
质量轮独立复验（建议重点：两条视频实测证据与截图复跑、C13 双向互斥菜单走查、V3 相机/图片路径回归裁量）；随后 C14 运行期三行与 C4 截图取证补全、%TEMP% 与 build/tmp_* 临时产物清理归父会话
