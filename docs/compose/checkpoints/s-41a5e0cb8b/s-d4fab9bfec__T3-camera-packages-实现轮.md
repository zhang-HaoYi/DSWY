# T3-camera-packages-实现轮

生成时间：2026-12-05T07:30:03.834Z
> 会话：s-d4fab9bfec

## 本轮目标
新增 stereo_camera_node 与 realsense_camera_node 两个官方包（单进程各 3 node_handle，depth/cloud/image 三话题），CMake 新 target、D2 request.json、话题常量与配置同步；实现轮由 s-697abcc5bd 的子代理执行，2026-12-03 23:20 被看门狗冻结在取证中途，本检查点为 2026-12-05 接续会话 s-d4fab9bfec 按移交提示词补写（原实现者未落盘）。

## 变更文件
- examples/Robot Control/stereo_camera_node.cpp（新增·完整）— 双目包节点：显式 init(0, left_right, 1280x720, 30) 单次采集共享 3 node_handle；D12 零换算（库标定直出米制，depth_unit()==meters 断言，disparity 则拒发报错）；--fx/--fy/--cx/--cy/--baseline 组装 stereo_calibration（width/height 必填）set_calibration 覆盖；backproject_depth 出 cloud；左目 BGR 出 image_msg(byte_writer::raw)。运行期零验证（一次没跑过）
- examples/Robot Control/realsense_camera_node.cpp（新增·完整）— 深度包节点：include CV/camera/realsense_camera.h（PIMPL 零 SDK 泄漏）链 mylib_CV；init 失败非零退出 failfast（D14）；depth 直出米制（align_to_color，无效 0.0f，z>0 判据）；get_color_image 出 image_msg；IR 不发（D16）。已跑失败路径
- examples/Robot Control/package/stereo_camera_node/request.json、examples/Robot Control/package/realsense_camera_node/request.json（新增）— D2 七字段，照 ext 样例
- examples/Robot Control/CMakeLists.txt — T3 块：R10 独立小门禁（不把 mylib_CV/OpenCV 加进主门禁）、两个新 target、package 输出、MSVC/config/request.json 复制、R9 realsense2.dll 显式 copy_if_different
- examples/Robot Control/src/net/topic_msgs.h — 新增 image_msg 载荷 + payload_traits（5×u32 头 + byte_writer::raw）
- examples/Robot Control/src/app_config.h — topic_image_stereo / topic_image_realsense 两常量 + 表驱动两条
- examples/Robot Control/config/robot_control.json — 两条 image 话题
- examples/Robot Control/README.md — 未开始（§2 包表/构建行/CLI 表、§2.1 目录树恰3→恰5、§5 两小节、§8 证据索引全未动）

## 关键决策
（无）

## 验证方式与结果
16 条质量门取证状态（截至冻结）：已取证 5 门——① run3_t3_01 --list 恰 5 包；⑦ run3_t3_02 --help stereo exit 0；⑬ run3_t3_03 --help realsense exit 0；⑫ run3_t3_04（直跑 exit1）+ run3_t3_05（--ready-ms 6000 → ready[失败] exit1 不建窗 无残留）init 失败非零整链中止；⑮ realsense2.dll+realsense2d.dll 到位且直跑已加载。受阻 4 门（D435i 未插，D15 不造假不 mock，记「未验证+原因」）：⑧⑨⑩⑪ realsense 真机三话题/米制深度与彩色 image/反投影/--cmd。未开始 7 门：②③④⑤⑥ stereo 真机三话题、depth 米制断言+标定快照+反解抽样、cloud 一致性、image 指纹比对、--cmd --baseline 65 --rate 5；⑪ realsense --cmd；⑮ 正常 --run 关窗回收（failfast 路径已 0 残留）；⑯ 检查点（本文件）。构建：Debug 5 target 全通过，产物落 build/bin/Debug/Robot Control/package/{stereo,realsense}_camera_node/（含 request.json、config、opencv dll applocal、realsense2 dll 显式复制生效）。关键发现：默认 --ready-ms 1500 抓不住 realsense 失败（子进程 CreateProcess→退出约 2.1s，Debug 60MB+ DLL 装载），须 --ready-ms 6000 才拿到 failfast 证据——须写入 README/检查点。基线：baseline_t3_porcelain.txt（302 条 @2026-12-03 23:0x，HEAD 502434af）+ baseline_t3_head.txt 已落 %TEMP%\dsh-checkpoints\s-697abcc5bd\（同目录另有 baseline_t2_* 294 条 @9f5c4ae2、T1/T2 四份检查点）；%TEMP% 可能被清理，必要时按路径+mtime+唯一标识符三重归因。进程：交接时无进行中构建、无残留子进程（2026-12-05 复核仍为空）。

## 未完成项
- stereo 真机取证门 ②③④⑤⑥ — 未开始（设备索引归属未验证，疑似 USB Camera 0bda:9732 2560×720@30 MJPEG，可能要 --device 1）
- realsense 真机门 ⑧⑨⑩⑪ — D435i 未插入，D15 记「未验证」，不造假不 mock（须先问用户设备是否插入）
- 两包 --cmd 差异取证门 ⑥/⑪ — 未开始
- 正常 --run 关窗回收门 ⑮ — 未开始（failfast 路径已 0 残留）
- README 全量同步（§2 包表/构建行/CLI 表、§2.1 目录树恰3→恰5、§5 两小节、§8 证据索引）— 未开始
- C1/C2 基线差集自查、C4 回归四复跑 — 未开始
- 门 ⑯ 检查点 — 即本文件，补写完成

## 遗留风险
- R1 单进程 3 node_handle 组播/端口无先例，stereo 编译过≠能跑，首跑可能撞端口/发现冲突（按需调端口策略并记检查点）
- stereo 设备索引归属未验证（疑似 USB Camera 0bda:9732 2560×720@30 MJPEG，可能要 --device 1）
- R2 UDP 分片带宽（D11 默认降采样+节流，实测丢弃率未定档）
- R3 内参/基线为规格书估值（FOV 100° 与 EFL 矛盾未解），README 须标需标定，不作精度门
- R9 Debug DLL 已复制但正常 --run 路径未实跑加载
- R12 库侧（include/CV、src/CV、tests/cv、手册）全是用户未提交改动，严禁回滚/触碰
- 默认 --ready-ms 1500 抓不住 realsense 失败，须 6000——README/门禁须写明
- T4 需裁定的 T1 质量轮观察项：C1 README D2 字段表 models 行描述文字有更新（字段集合零变化）；C5 证据索引 §8 与 §2.1 双口径（T2 已两处一致，T1 只在 §2.1）；门 2/3 子进程 stdout 不落日志只能用 [run] 命令行+行为采样+对照组口径；门 5 中途 reap 未复现（历史 run_t2_09+代码审阅佐证）；1s 采样时序漂移属预期

## 下一步建议
1) 向用户确认 D435i 是否插入（决定门 ⑧–⑪ 口径）与 stereo 设备索引/可用性；2) 派子代理完成 T3 剩余取证（stereo 门 ②–⑥、两包 --cmd、门 ⑮ 正常 --run 关窗回收）+ README 全量同步 + C1/C2 自查 + C4 回归四复跑，随后写实现轮（或取证续轮）检查点；3) 派 T3 只读质量轮（16 条门逐条，含受阻项「未验证」合理性）；4) T3 过后进 T4 最终质量轮（Debug+Release 双口径、聚焦 ctest -R "(ui|message|engine|runtime)" -E comprehensive --timeout 240、T1–T3 全证据复跑、C1/C2 白名单按 baseline_t3 比对、README/CHANGELOG/CONTEXT 一致性、STANDARDS §7 逐项）。每轮硬门：方案 C1–C8 + STANDARDS.md §1–§7 + 全局 AGENTS.md 构建约束。

---

# T3-camera-packages-实现轮

生成时间：2026-12-05T09:44:57.613Z
> 会话：s-d4fab9bfec

## 本轮目标
T3 取证续轮实现轮：完成 T3 实现轮剩余全部取证职责——realsense 真机门⑧⑨⑩⑪、门⑮正常关窗回收、门⑫复核与 --ready-ms 6000 口径、stereo 门②–⑥未验证记录（2026-12-05 用户确认双目相机未接入）、README 全量同步、C1/C2 白名单自查、C4 回归四复跑+新增多包失败用例；外加插队缺陷闭环（m00149 转达用户验收 m00055/m00057「点云方向错了，成以原点为中心向上了」）：定位坐标系根因、示例侧修复（C2 库零改动）、修正前后证据、门⑩修正后口径重做、README 坐标系约定。原目标不变：stereo_camera_node 与 realsense_camera_node 两包（单进程各 3 node_handle、depth/cloud/image 三话题）、CMake 新 target、D2 request.json、话题常量与配置同步。

## 变更文件
- examples/Robot Control/realsense_camera_node.cpp — 缺陷修复①点云轴向：发布前光学系→机体系转轴 cm.xyz=(z,-x,-y)（:535-537；根因=engine::core::backproject_depth 输出光学系，消费链三约定 data_bridge.h:281-284 无变换、sim_robot_node.cpp:494-501 机体系+X前/+Y左/+Z上、view_data.h:306-309 mock 显式 bx=p.z,by=-p.x,bz=-p.y，两相机节点原样发布→光学Z(前方)被渲染为世界+Z=向上发散）；②门⑩ [check] 改核发布值==期望机体系(z,-(u-cx)z/fx,-(v-cy)z/fy) tol x/y 1e-4 z 1e-5 并打印光学原值、抽样改上/中/下三行各取首个有效像素；③文件头注释补坐标系约定（原 T3 全部改动保留：3 node_handle 组播、D14 init failfast、米制断言、彩色 image、IR 不发）
- examples/Robot Control/stereo_camera_node.cpp — 同构缺陷修复（:566-568 转轴 + 门⑩ 同构 + 头注释）；原 T3 改动保留（D12 零换算、--fx/--fy/--cx/--cy/--baseline 组装 stereo_calibration set_calibration 覆盖）
- examples/Robot Control/logs/ — 新增证据 run3_t3_06_cloud_axis_before.log、run3_t3_07_cloud_axis_after_g9_g10.log、run3_t3_08_gate8_run_close.log、run3_t3_08_gate8_gui.png、run3_t3_09_gate9_cmd_rate5.log、run3_t3_10_gate12_device_failfast.log、run3_t3_11_stereo_unverified.log、run3_t3_12_c4_list_priority.log、run3_t3_13_c4_run_ready_close.log、run3_t3_14_c4_venv_sidecar.log（另遗留杂散 run3_t3_07_cloud_axis_after_g9_g10.log.err 未跟踪待查）
- examples/Robot Control/README.md — 本检查点提交时仍未动（全量同步进行中：§2 包表3→5/构建行加两target/CLI表、§2.1 目录树恰3→恰5、§5 两新包小节+坐标系约定、§8 证据索引；必写 --ready-ms 1500 抓不住须6000、R3 需标定不作精度门、stereo 未验证口径）
- C2 库零改动：本会话 write/edit 仅触达 examples/Robot Control/**（上述文件）与仓外 %TEMP%\t3cap\*.ps1（probe2/gate08/gate09/gate10/gate11/c4 取证脚本）；include/**、src/**、tests/**、docs/开发手册/** 全程未触碰
- C4 取证脚本 %TEMP%\t3cap\c4.ps1 — v2 全部 rocore 走 -RedirectStandardOutput/-RedirectStandardError（消除控制台滚动/晚 attach 丢失），支持 $only 参数分段复跑；case14 前置 PATH 注入 E:\Environment\cmd\UV

## 关键决策
（无）

## 验证方式与结果
16 门最终状态表+证据索引（每份含命令+退出码+输出摘录+前后进程清单）：
① --list 恰5包 exit0 → run3_t3_01（前段已有）。
②③④⑤⑥ stereo 真机五门（三话题RX增长/米制断言+标定快照+抽样d=fx*B/z/cloud一致/左目image指纹/--cmd --baseline 65 --rate 5）+门⑮-stereo关窗回收 → 未验证：双目相机未接入（2026-12-05 用户确认），D15 不mock不造假，全部顺延至设备接入后 → run3_t3_11_stereo_unverified.log（含 Get-PnpDevice 实查 stereo(HBVCAM-W2280U3-2)在位=否、影响范围、对照已取证、两包产物清单、门⑭ sha256）。
⑦ --help stereo exit0 → run3_t3_02。
⑧ --run realsense 真机3节点三话题RX持续增长 → run3_t3_08_gate8_run_close.log：child console 三读122/296/486行、[probe] RX depth 43→81→123 cloud 42→80→123 image 5→5→6（tx_match全等 skip=0 unit_reject=0）；rocore console：Job Object KILL_ON_JOB_CLOSE、存活探测窗口6000ms、CREATE_NEW_CONSOLE pid=36332、ready判定[存活]、窗口已创建1280x800、关窗 WM_CLOSE→rocore exit 0→[procs:after] none + run3_t3_08_gate8_gui.png（人工核验点云沿红+X轴贴地铺开，不再沿蓝轴上冲）。
⑨ realsense 米制/无效0(z>0)/原帧一致、彩色 get_color_image、红外两路不发布 → run3_t3_07（[unit] depth_unit()==meters 断言、TX depth unit:"m" z_min=0.415 z_max=7.930 valid=3817、TX image w640 h480 ch=3、RX tx_match全等、全程无infrared话题、正常退出 tx depth=60 cloud=60 image=30 rx=60/60/30）+ run3_t3_09（rate=5 下同样证据）。
⑩ cloud 与同帧 depth+get_color_intrinsics 反投影一致（修正后口径）→ run3_t3_07 三行采样全 OK：上行(u,v)=(0,0) 光学=(-1.9191,-1.3699,3.5290)→发布(3.5290,1.9191,1.3699)==期望机体系；中行 v=240 z≈-0.03≈0（桌面）；下行 v=472 z=-1.37（地面在下）——场景直觉成立；对照 run3_t3_06 修正前 XYZ=光学原样(z=1.478/5.175前向)=向上发散根因证据。
⑪ --run realsense_camera_node --cmd "--rate 5" 生效 → run3_t3_09_gate9_cmd_rate5.log：[run] 命令行回显 --rate 5、子进程 rate=5.0Hz、定时发布 depth/cloud=5.000000Hz、[probe] tx 每5s +25=5.0Hz（对比门⑧默认10Hz的+40/5s行为差异）、ready[存活]6000ms、关窗 exit0 无残留。
⑫ init 失败非零整链中止（D14）→ run3_t3_04/05（前段已有，--ready-ms 6000 failfast）+ run3_t3_10_gate12_device_failfast.log（设备在位复核：A 直启 --device 5 exit1 +「[ERR] 设备索引越界: --device 5（可见设备 1 台，索引范围 0..0）」；B --run --cmd "--device 5" --ready-ms 6000 → rocore 控制台「ready 判定[失败] pid 提前退出 exit_code=1」+「--run 启动失败 → rocore 退出（不建窗、不进 GUI）」exit1 + procs none）。
⑬ --help realsense exit0 → run3_t3_03。
⑭ realsense2.dll/realsense2d.dll 在位可加载 → run3_t3_11 第6节 sha256（realsense2.dll 4,946,432B SHA256=3A63A792E744102B1437AE7E6902A93C0B3254F4519EC342B6A2BE3107C8056A；realsense2d.dll 16,176,640B SHA256=76973696A7292CD1F5662F4CBAA06F247E3EE492E14E4898BC5D40FA94E9AD34）+ 07/08/09/10 枚举成功=同目录加载成功佐证。
⑮ realsense 正常 --run 关 rocore 后进程与控制台窗口无残留（Job 回收）→ run3_t3_08（WM_CLOSE→exit0→procs none）+ run3_t3_09；stereo 侧按未验证记录（run3_t3_11）。
⑯ 检查点 → 本文件。
C4 回归四复跑（run3_t3_12/13/14，v2 重定向版全过）：12=--list 恰5包 exit0 + --list 优先判定 False（main.cpp:298 --help>--list>--run）+ 新增多包失败用例 --run sim_robot_node --run no_such_pkg_q13 exit1 +「定位/校验/展开失败，中止: 包目录不存在」+ 不进GUI + procs none + 单包失败 exit1；13=ready 案例 --ready-ms 300 生效（存活探测窗口300ms）+CREATE_NEW_CONSOLE ext/sim+窗口已创建1280x800+rocore正常退出frames=100+回收2子进程+procs none exit0，cmd 案例命令行回显 --duration 3+frames=300+回收2子进程+procs none exit0；14=PATH 注入 uv 后四段探测全 PASS（探测1 uv=E:\Environment\cmd\UV\uv.exe、探测2 venv python、探测3 venv=3.12==request.python、探测4 uv pip exit0）+依赖安装幂等+启动成功+GUI+回收1子进程+procs none exit0（首跑失败教训：本 pwsh PATH 无 uv 属环境差异非 T3 改动，T1 q11 当时 PASS 用的即该路径）。
C1/C2 自查结论（基线文件 baseline_t3_porcelain.txt 302条@HEAD 502434af 已随 %TEMP%\dsh-checkpoints\s-697abcc5bd 被系统清理 → 改用三重归因：路径白名单+mtime+唯一标识符）：git HEAD=77c086c5（用户并行提交前移）、porcelain 363 条。白名单=examples/Robot Control/**、README.md（根）、CHANGELOG.md、docs/compose/**。核对：本会话 write/edit 仅触达 examples/Robot Control/logs/**、examples/Robot Control/{realsense,stereo}_camera_node.cpp、仓外 %TEMP%\t3cap\*.ps1 → 白名单外零改动。白名单内其余脏改（Robot Control 的 README/CMakeLists/main.cpp/sim_robot_node/app_config/topic_msgs/package_manager/ext_node/config、package/{stereo,realsense}/、logs/run3_t1_*、run3_t2_*、docs/compose/plans|checkpoints）均为 T1/T2 期或前段实现遗留、非本会话写入；白名单外 300+ 条全为用户侧 R12 未提交改动（include/**、src/**、tests/**、docs/开发手册/**含cv/camera/realsense_camera.md、examples/灵枢/**、examples/yolov8_demo/**、examples/CMakeLists.txt、cmake/Variables.cmake、根 CMakeLists.txt、vcpkg.json、old/**、logs/、STANDARDS.md 等）——严禁回滚/触碰、不计入本次越界。
关键发现（保留）：--ready-ms 默认1500抓不住 realsense 失败（子进程 CreateProcess→退出约2.1s，Debug 60MB+DLL 装载），须6000（run3_t3_05/10 双证）；R3 内参/基线为规格书估值需标定不作精度门；image 话题库侧组播重组超时观察（674分片 timeout=6-7，depth/cloud drop_rate=0.00%）C2禁改库只记录；取证机制=DSH KILL_ON_JOB_CLOSE 致每条 pwsh 命令结束子孙全杀→单命令内闭环、AttachConsole+CONOUT$ 读子进程控制台、-RedirectStandardOutput 读 rocore。

## 未完成项
- README 全量同步（§2 包表3→5/构建行/CLI表、§2.1 目录树恰5、§5 两小节+坐标系约定、§8 证据索引、--ready-ms 6000/R3标定/stereo未验证三口径）——看门狗 18:20 前尽力，未完成则下轮首要补
- stereo 真机门②③④⑤⑥与门⑮-stereo——客观顺延：双目相机未接入（2026-12-05 用户确认），设备接入后补取证并复核 stereo 侧同构点云修复
- logs/run3_t3_07_cloud_axis_after_g9_g10.log.err 未跟踪杂散文件清理（白名单内，来源未查）
- T4 需裁定的 T1 质量轮观察项（原文保留）：C1 README D2 字段表 models 行描述文字有更新（字段集合零变化）；C5 证据索引 §8 与 §2.1 双口径；门2/3 子进程 stdout 不落日志只能用 [run] 命令行+行为采样+对照组口径；门5 中途 reap 未复现；1s 采样时序漂移属预期

## 遗留风险
- R1 单进程3 node_handle 组播/端口无先例——realsense 已真机跑通（08/09），stereo 仍为编译过≠能跑，设备接入首跑可能撞端口/发现冲突
- R2 UDP 分片带宽：实测 realsense depth/cloud drop_rate=0.00%，但 image 674分片组播重组超时 timeout=6-7（TX 仅~1.4Hz），库侧特性 C2 禁改只记录，T4/用户裁定
- R3 内参/基线为规格书估值（FOV100°与EFL矛盾未解），README 须标需标定、不作精度门
- R9 Debug DLL 正常 --run 路径已实跑加载（08/09/10 枚举成功），Release 未验
- R12 库侧（include/CV、src/CV、tests/cv、手册）全是用户未提交改动，严禁回滚/触碰——本会话零触碰
- 点云修复仅覆盖 depth/cloud 发布侧转轴；stereo 同构修复编译过但无真机证据，门②-⑥接入后须复核
- C4-14 曾因 PATH 无 uv 误报失败——已注入 E:\Environment\cmd\UV 修复，环境差异非回归，质量轮复跑须带同 PATH
- 默认 --ready-ms 1500 抓不住 realsense 失败须 6000——README/门禁须写明
- 看门狗 18:20 截止：README 若未完成属硬项缺口，须下轮优先补并刷新本检查点

## 下一步建议
1) 立即完成 README 全量同步并刷新本检查点（若 18:20 前未完，下轮首项）；2) 派 T3 只读质量轮（16 条门逐条复核，含受阻项「未验证」合理性与本检查点证据索引可复核性）；3) stereo 设备接入后补门②–⑥+门⑮-stereo 并复核 stereo 点云修复；4) image 话题组播重组超时观察项移交 T4/用户裁定；5) T3 过后进 T4 最终质量轮（Debug+Release 双口径、ctest -R "(ui|message|engine|runtime)" -E comprehensive --timeout 240、T1–T3 全证据复跑、C1/C2 白名单比对、README/CHANGELOG/CONTEXT 一致性、STANDARDS §7 逐项）。每轮硬门：方案 C1–C8 + STANDARDS.md §1–§7 + 全局 AGENTS.md 构建约束。

---

# T3-camera-packages-实现轮

生成时间：2026-12-05T09:57:20.520Z
> 会话：s-d4fab9bfec

## 本轮目标
T3 实现轮续轮（取证+文档）：完成 realsense 真机取证（门⑧⑨⑩⑪⑮）、stereo 未验证口径落盘（门②–⑥）、C4 回归复跑、README 全量同步、C1/C2 白名单自查，并闭环用户人工验收的点云轴向缺陷（m00149/m00055「点云方向错了，成以原点为中心向上」）；之后由父会话派只读质量轮。

## 变更文件
- 代码（仅 examples/Robot Control/**，C2 库零改动）：realsense_camera_node.cpp 与 stereo_camera_node.cpp cloud 发布前加光学系→机体系转轴 xyz=(z,-x,-y)（根因=engine::core::backproject_depth 输出光学系 +X右/+Y下/+Z前，而 data_bridge.h:281-284 原样透传、sim_robot_node.cpp:494-501 机体系、view_data.h:306-309 mock 用 bx=p.z;by=-p.x;bz=-p.y；转轴与 mock 同式）；门⑩ [check] 改为核对发布值==机体系期望 (z,-(u-cx)z/fx,-(v-cy)z/fy)，tolerance x/y 1e-4 z 1e-5；两文件头补「发布前光学系→机体系转轴」注释
- 取证脚本与证据（examples/Robot Control/logs/，编号 run3_t3_06 起）：06_cloud_axis_before（修正前直启 --duration 6 exit 0，[check] 显示发布值=光学原样 z=1.478/5.175 即向上发散直接证据）、07_cloud_axis_after_g9_g10（修正后：门⑨ [unit] meters 断言+TX unit:"m" z_min=0.415 z_max=7.930 valid=3817+image ch=3 640x480+无 IR+RX tx_match 全等；门⑩ 三行采样 上行墙面 x=3.529/中行 z=-0.03/下行 z=-1.37 全 OK）、08_gate8_run_close（门⑧⑮：--run realsense_camera_node --ready-ms 6000 起 3 节点，[probe] rx depth 43→81→123 cloud 42→80→123 image 5→5→6 tx_match 全等 skip=0 unit_reject=0，ready 判定 [存活] [job]，WM_CLOSE 后 rocore exit 0、[procs:after] none；run3_t3_08_gate8_gui.png 截图人工核验点云沿+X 贴地）、09_gate9_cmd_rate5（门⑪：[run] 命令行回显 --rate 5、启动行 rate=5.0Hz、定时发布 depth/cloud=5.000000Hz、[probe] tx 每5s +25 对比默认10Hz +40/5s 行为差异成立）、10_gate12_device_failfast（门⑫复核：A 直启 --device 5 exit 1 设备索引越界；B --run --cmd "--device 5" --ready-ms 6000 rocore 全量 ready 判定 [失败] exit_code=1 不建窗不进 GUI、[procs:after] none）、11_stereo_unverified（门②–⑥+⑮-stereo 未验证：Get-PnpDevice 实查 stereo(HBVCAM-W2280U3-2) 在位否、影响范围顺延、两包产物清单、门⑭ realsense2.dll/realsense2d.dll sha256、D15 不造假不 mock）
- C4 回归复跑（12/13/14 三份全过，脚本 %TEMP%\t3cap\c4.ps1）：12_c4_list_priority（--list 恰5包 exit0 pid13212、--list 优先判定 False pid47392、多包失败 --run sim --run no_such_pkg_q13 exit 1 包目录不存在 不进GUI procs none pid46132/23992）、13_c4_run_ready_close（单包 --run sim --smoke 100 --ready-ms 300 exit0：存活探测窗口 300ms、CREATE_NEW_CONSOLE ext+sim、窗口已创建 1280x800、正常退出 frames=100、回收子进程 2 个、procs none；--cmd --duration 3 案例同全过）、14_c4_venv_sidecar（uv 不在 PATH 致 v1 失败→定位 E:\Environment\cmd\UV\uv.exe（T1 日志佐证）后 v2 全过：探测1 uv PASS/探测2 venv python PASS/探测3 venv=3.12==request PASS/探测4 uv pip list PASS、依赖安装幂等、启动成功、窗口已创建、退出回收 1 子进程、procs none）
- README 全量同步（examples/Robot Control/README.md，485→约540 行）：§1/§1.1 两相机包产物行与五个 exe；§2 构建行补 stereo_camera_node realsense_camera_node 两 target、单跑节点两行、--ready-ms 行补「1500 抓不住 realsense 失败须 6000（run3_t3_05/10）」；realsense/stereo 两参数表（--device/--serial/--fps/--stride/--rate/--image-rate/--max-range/--fx/--fy/--cx/--cy/--baseline 缺省60mm/…/--help）；§2.1 目录树两包行、已知口径「包名行恰 3」→恰5（字典序 ext/python/realsense/sim/stereo）、新增 3 期 T3 相机包口径 bullet（①--ready-ms 6000 ②stereo 未验证 D15 ③R3 规格书估值须标定不作精度门 ④image 674 分片组播超时 timeout=6-7 TX~1.4Hz depth/cloud drop 0% C2 禁改只记录）；§3 目录结构两 cpp+CMakeLists 五产物+两 request.json；§5 标题+§5.3 stereo 小节（D12 零换算、门④⑤⑥、点云坐标系约定三处消费链锚点+转轴 xyz=(z,-x,-y)+06/07 对照、未验证口径、R3 标定说明）+§5.4 realsense 小节（PIMPL 零 SDK 泄漏、D14 分支证据 04/05/10、D16 三路、门⑧⑨⑩⑪ 摘录、--ready-ms 6000、组播超时观察）；§7 配置表 image_stereo/image_realsense 两行；§8 证据索引 7 行（01-03/04+05+10/06+07/08+png/09/11/12+13+14）；§2.1/§3 残留旧口径（默认三包≈4.5s→五包≈7.5s、--list 回归五包名、§5 标题）已改
- C1/C2 三重归因核对：基线 baseline_t3_porcelain.txt 302条@502434af 已随 %TEMP%\dsh-checkpoints\s-697abcc5bd 被系统清理，改用「路径白名单+mtime+唯一标识符」：git status 快照 HEAD=77c086c5（用户并行提交前移）363 条脏改；白名单内（examples/Robot Control/**、README.md、CHANGELOG.md、docs/compose/**）改动全部可归属 T1/T2 期遗留或本会话 T3；白名单外 0 改动——include/CV、src/CV、tests/cv、tests/communication/adb、docs/开发手册（cv/camera/realsense_camera.md 等）、examples/灵枢、yolov8_demo、根 CMakeLists、vcpkg.json、cmake/Variables.cmake、old/** 全为用户侧未提交改动（R12）本会话未触碰；本会话 write/edit 仅达 examples/Robot Control/{realsense,stereo}_camera_node.cpp、examples/Robot Control/logs/**、examples/Robot Control/README.md、%TEMP%\t3cap\*.ps1（仓外）
- 构建：build 工具 cmake --build build --config Debug --target …（robot_control sim_robot_node ext_node_demo stereo_camera_node realsense_camera_node）成功，exe 重链+POST_BUILD 复制 config/request.json/realsense2.dll/realsense2d.dll；构建前均检测无活跃 cmake/ninja/make；未遇沙箱/权限拒绝

## 关键决策
（无）

## 验证方式与结果
16 门最终状态：①过=run3_t3_01（--list 恰5包 exit0）+两包产物在位（11 第5节）；②③④⑤⑥未验证=run3_t3_11（双目相机未接入 2026-12-05 用户确认，D15 不造假不 mock，顺延至设备接入后）；⑦过=run3_t3_02_help_stereo；⑧过=run3_t3_08+08_gate8_gui.png；⑨过=run3_t3_07+09（unit m/z_min/z_max/valid、image ch=3、无 IR、rx tx_match 全等）；⑩过=run3_t3_07 三行采样（转轴后发布值==机体系期望 OK）+06 修复前对照；⑪过=run3_t3_09（--rate 5 回显+5.0Hz 行为差异）；⑫过=run3_t3_04/05/10（D14 直启+--run 整链中止，--ready-ms 6000 口径）；⑬过=run3_t3_03_help_realsense；⑭过=run3_t3_01/11（realsense2.dll sha256=3A63A792…056A、realsense2d.dll sha256=76973696…AD34，加载实证=07/08/09/10 枚举成功）；⑮realsense 过=run3_t3_08/09 关窗 exit0 procs none，stereo 未验证（11 记口径）；⑯过=本检查点。C4 四复跑全过（12/13/14）。点云缺陷闭环：根因（光学系 vs 机体系三约定）→转轴修复→06/07 前后证据→GUI 截图人工核验→README §5.3 坐标系约定。--ready-ms 发现：默认 1500 抓不住 realsense 失败（子进程 CreateProcess→退出约 2.1s），须 6000（05/10）。基线丢失归因法：路径白名单+mtime+唯一标识符三重，白名单外零改动。

## 未完成项
- 门②③④⑤⑥及门⑮-stereo：未验证——双目相机 HBVCAM-W2280U3-2 未接入（2026-12-05 用户确认），须设备接入后由后续轮取证（run3_t3_11 已落口径）
- 质量轮（只读）未开始：本实现轮结束交父会话派发
- logs/run3_t3_07_cloud_axis_after_g9_g10.log.err 未跟踪杂散文件来源未明（疑早期 run stderr 重定向残留），未清理
- realsense image 话题组播重组超时（timeout=6-7、TX~1.4Hz）为库传输侧特性，C2 禁改库只记录，未修
- stereo 包内 realsense2.dll 为 12-03 部署遗留（stereo 实际不用），未清理避免触碰非本会话产物

## 遗留风险
- R12：用户并行提交使 HEAD 前移至 77c086c5、338→363 条脏改，白名单外全为用户 CV 侧未提交改动——严禁回滚/触碰；归因只能靠路径+mtime+标识符，无基线文件可 diff
- 基线文件丢失不可复现（302条@502434af 随临时目录被清），C1/C2 结论依赖 git status 快照的可重复性
- 看门狗 2026-12-05 18:20 截止：超时未上报将整轮冻结
- DSH 每条 pwsh 命令包在 KILL_ON_JOB_CLOSE Job，跨命令跑真机会全杀——所有取证必须单命令内完成（已按此执行）
- stereo 设备接入后门②–⑥需真机复跑，当前任何 stereo 真机结论均不存在
- 门⑫B 依赖 AttachDiag 跨进程持有 rocore 控制台（err203 重试+大缓冲 200x4000），机制脆弱但当轮已稳定产出

## 下一步建议
1) 父会话派 T3 只读质量轮复核 16 门证据与 README 同步；2) stereo 设备接入后补门②③④⑤⑥+⑮-stereo 真机取证；3) 清理 run3_t3_07*.err 杂散文件（须先查明来源）；4) 如需可将 image 组播重组超时作为库侧观察项移交（C2 禁改，仅记录）；5) 终报证据索引：01 list/02 help_stereo/03 help_realsense/04 init_fail/05 failfast/06 before/07 after_g9_g10/08+png gate8/09 gate9/10 gate12/11 stereo_unverified/12/13/14 C4，均在 examples/Robot Control/logs/
