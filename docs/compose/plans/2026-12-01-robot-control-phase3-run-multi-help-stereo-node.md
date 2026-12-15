# robot-control-phase3-run-multi-help-stereo-node

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-01T14:04:42.840Z
> 会话：s-41a5e0cb8b（session-43b3ca14-4cfa-4b6d-b530-9e1b2d249755）
> 路线裁定：路线 1 严格串行：T1（--run 多包+--cmd）→ T2（--help 转发）→ T3（双目 + RealSense 两个深度相机官方包）→ T4 最终质量轮（全量验收，覆盖 T1–T3）
> 范围增补（2026-12-03 用户指令）：① CV::StereoCamera 有一次工作区更新，T3 必须按新 API（库内标定/米制直发）实施；② 官方包再并列新增 realsense_camera_node（内置包 4→5）。四项拍板：真机先按真机做届时看情况 / init 失败非零退出整链中止 / 不加 --mock / realsense 同构三路 image=彩色。

---

## 0. 目标与范围

Robot Control 专项 3 期：(A) `--run` 多包链式启动——`--run <包1> <包2> …` 多根展开、跨根共享依赖去重（首见启动一次）、`--run <包> --cmd <命令>` 及交错格式把命令按空白拆词追加为该根包 entry 的 argv（仅绑根包，重复根包首见生效）；(B) `--help` 打印 rocore 自身用法全表、`--help <包>` 以管道捕获并转发包入口自身 `--help` 输出（官方包=仓内内置包，全部必须实现）；(C) 新增双目深度相机官方包 `stereo_camera_node`——本仓 CV 模块 CV::StereoCamera（HBVCAM-W2280U3-2，2560×720@30 左右并排、单目 1280×720）单进程起 3 个 node_handle：米制深度 depth_msg（按 2026-12-03 更新后的 CV::StereoCamera 口径：库内置标定默认有效即由库直出米制、节点不再换算，--cmd 组装 stereo_calibration 经 set_calibration 覆盖 fx/fy/cx/cy/baseline，见 D12）、点云 cloud_msg（米制深度经 engine backproject_depth 反投影）、主摄 RGB image_msg（左目图，示例侧新载荷 byte_writer::raw）；(D) 2026-12-03 用户增补：官方包再并列新增深度相机 `realsense_camera_node`（基于本仓已有 CV::RealSenseCamera，PIMPL 零 SDK 泄漏，内置包 4→5），并按 CV::StereoCamera 本次工作区更新后的新 API 修订 T3 口径（见 D12–D16）。全部改动收敛在 examples/Robot Control/**，D2 request.json schema 七字段定稿不动，库零改动。路线 1 串行 T1→T2→T3 + T4 最终质量轮，全程实跑取证入 logs/ 并遵守 STANDARDS.md §1–§7。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 request.json D2 schema 七字段（name/type/entry/python/requirements/models/packages）定稿不动，不新增 help/args/env/official 字段** |  | package_manager.h load_package 读取键集合与基线一致（diff 为零）；README D2 字段表无变化 |
| **C2 库代码零改动：include/**、src/**、docs/开发手册/ 库页在基线外无本次改动；byte_writer::raw 已具备故不触发库增补** |  | git diff 白名单比对：基线外改动仅限 examples/Robot Control/**、README.md、CHANGELOG.md、docs/compose/** |
| **C3 遵守 STANDARDS.md §1–§7（命名/编排/注释/测试/examples 规则/手册样式/提交前自查）** |  | §7 自查清单逐项勾；新文件命名与注释抽样比对 §1/§3；若触碰库页则同轮同步手册 §6.3 |
| **C4 1/2 期启动语义不回归：依赖去重、环即中止、任一步失败整体中止不进 GUI、Job Object 回收、--list 优先、独立控制台、ready 判定、venv 四段探测、模型跟随根包** |  | 既有验收命令逐条复跑 + 新增多包失败用例（非零退出、进程清单无残留） |
| **C5 全部验收实跑取证：每条含命令+退出码+日志，落 examples/Robot Control/logs/，README §8 证据索引同步** |  | 质量轮逐条核对证据文件存在且可复跑 |
| **C6 每轮结束前写 longrun checkpoint（任务名 ASCII），质量轮只读不改码** |  | %TEMP%/dsh-checkpoints/<会话标识>/ 下 T1–T4 各轮文件齐全 |
| **C7 官方包 help 齐备：5 个内置包（sim_robot_node/ext_node_demo/python_sidecar/stereo_camera_node/realsense_camera_node）经 `--help <包>` 全部 exit 0 且输出用法；rocore 自身 `--help` exit 0 不进 GUI** |  | 分段执行：T2 覆盖当时既有 3 包；T3 两新包实现时自带 --help；T4 逐包全量实跑日志（退出码+输出摘录） |
| **C8 --cmd 语义：按空白拆词追加到根包 entry argv（exe 与 python 同构），仅绑显式根包，依赖包不绑** |  | 交错格式实跑用例：两包分别收到各自参数；依赖包无参数注入证据 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| --run 根包数 | 仅 1（main.cpp:262-267 单 string，第 2 个包名被未知参数分支静默丢弃） | ≥2 多根展开，共享依赖跨根去重只启动一次 |
| --cmd 传参 | 不存在（全仓 grep 0 命中），launch_one 只拼 entry 无追加参数插槽 | 单包与交错格式均支持，拆词追加 argv，包内可消费 |
| --help 能力 | rocore 与 sim/ext 均无（grep help 0 命中）；仅 python 包 argparse 自带 | rocore 自身用法全表 + 5 内置包逐包转发全绿 |
| 官方包数 | 3（sim_robot_node/ext_node_demo/python_sidecar） | 5（新增 stereo_camera_node、realsense_camera_node），全部 help 齐备 |
| 深度相机节点 | 不存在：CV::StereoCamera/RealSenseCamera 仅库类，无节点/包/话题发布 | 两个官方包各一 exe、各起进程内 3 node_handle，发 cloud/depth(米制)/image 三话题真机数据流 |
| 库改动 | 0（1/2 期先例） | 0（byte_writer::raw 已具备，图像载荷纯示例侧实现） |
| 聚焦 ctest 回归 | -R "(ui|message|engine|runtime)" -E comprehensive --timeout 240 既有全绿口径 | 不回退（同口径全绿） |

## 3. 明确不做

- 不给 request.json 增加任何字段（help/args/env/official 均不做，D2 定稿不动）
- 不做相机标定流程：内参/基线用规格书默认值（库已内置为默认标定）+ 外部 --cmd 经 set_calibration 覆盖，精度不作质量门
- 不改 CV 模块（StereoCamera 接口）与 message 库接口（byte_writer::raw/byte_reader 已够用）
- 不做依赖包的 --cmd 绑定（只绑显式根包）、不做 official schema 标记字段
- 不做 GUI 端 RGB 图像的显示/回填（仅发布侧；depth/cloud 沿既有数据桥回填）
- 不做 Linux 实机路径（沿用 package_manager 既有非 Windows 占位）
- 不动工作区基线上的用户并行改动（227 条）
- 不加 --mock/合成数据子命令：无真机时对应证据记「未验证」并停下问用户（2026-12-03 裁定）
- 不改 CV 库与 SDK 侧：StereoCamera/RealSenseCamera 头与实现、src/CV/CMakeLists.txt、realsense2 SDK 一律不动（含本次工作区更新内容）
- realsense_camera_node 不发红外两路，只发 depth/cloud/彩色 image 同构三路；init 失败不降级常驻（非零退出走 failfast，D14）

## 4. 关键决策

- D1 「依赖库 cv 分支」= 本仓 CV 模块 include/CV 下的 CV::StereoCamera（用户确认，本仓无 cv git 分支）
- D2 三节点载体 = 新建一个官方包（一个 exe），进程内 3 个 node_handle 共享同一台双目相机（避免三进程争抢设备；message 库支持同进程多节点）
- D3 深度语义 = 视差按内参/基线换算成米制后发既有 depth_msg；点云节点用米制深度经 engine::core::backproject_depth 出 cloud_msg（用户裁定）；**已被 D12 取代**（2026-12-03 库更新后节点不再换算，深度由库直出米制）
- D4 主摄 RGB = 双目左目彩色图（get_left_image），新增示例侧 image_msg 载荷（byte_writer::raw 原始字节）
- D5 help 机制 = 转发包自身 --help：rocore --help <包> 管道捕获 entry --help 输出并回传；sim/ext 两 exe 需补 --help 实现，python 包 argparse 已有（用户裁定）
- D6 --cmd 传递 = 按空白拆词追加为包 entry 的命令行参数（exe/python 同构）（用户裁定）
- D7 官方包 = 仓内源码内置包（现 3 包 + stereo_camera_node + realsense_camera_node（共 5 包）），不加 schema 字段，help 齐备由质量门强制
- D8 设备参数 = HBVCAM-W2280U3-2 V22：2560×720@30 YUY2/MJPEG USB3.0 → left_right 拼接、单目 1280×720、fps30；默认内参 fx=fy=3.0mm/3µm=1000px、cx=640、cy=360；基线默认 60mm（按 80mm 模组估，README 标注需标定修正）；全部可经 --cmd 覆盖（用户裁定：默认参数=规格书值，允许外部传参构建）
- D9 规格书 FOV 100° 与 EFL 推算（对角≈72.6°）矛盾，以内参推算值为默认并在 README 记录该疑点
- D10 路线 = 路线 1 严格串行 T1→T2→T3 + T4 最终质量轮（三任务共享 main.cpp/package_manager.h/CMakeLists/README 等模块，交叉依赖取最严格）
- D11 带宽防线 = depth/cloud 默认 stride 降采样 + 10Hz 节流、rgb 默认 JPEG 或降采样 5Hz（实现轮按实测丢弃率定档），防 UDP 分片洪泛丢片
- D12 stereo 深度口径随库更新改写 = get_depth_image 默认直出米（库内置标定 fx=fy=1000、cx=640、cy=360、1280×720、baseline=0.06 有效，无效 0.0f，判据 z>0）；节点零换算、启动断言 depth_unit()==meters；--fx/--fy/--cx/--cy/--baseline 组装 stereo_calibration{CameraIntrinsics{fx,fy,cx,cy,实际单目宽,实际单目高}, baseline_m} 后 set_calibration 覆盖（width/height 必填，否则 valid()==false 静默退回视差）（2026-12-03，依据 stereo_camera.h:78-86/170/185、camera_base.h:50-95）
- D13 realsense 路线 = A：example 侧 include CV/camera/realsense_camera.h（PIMPL 零 SDK 泄漏）+ 链 mylib_CV（仿 examples/yolov8_demo/CMakeLists.txt:51）；降级已由库 stub 实现，example 侧不写 LoadLibrary、不做占位实现
- D14 realsense init 失败语义 = 非零退出、整条 --run 链 failfast 中止（与 C4 存活探测一致），不降级常驻
- D15 真机口径 = 先按真机做，届时看情况（2026-12-03 用户裁定）；实施时设备不在则停下问用户，该批证据记「未验证」；不加 --mock
- D16 realsense 话题 = 同构三路 depth_msg(米制)/cloud_msg/image_msg(彩色，取 get_color_image)；不发 IR；depth/cloud 沿既有数据桥话题，image 话题常量新增入 src/app_config.h 并同步 config/robot_control.json，与 stereo 的 image 话题分别命名避免同名冲突

## 5. 风险

- R1 单进程 3 个 node_handle 的组播发现/端口分配在本示例无先例（库手册明确支持但未实跑），可能需调端口策略
- R2 UDP 分片带宽：全分辨率 depth(≈3.7MB/帧)/cloud(≈11MB/帧)/rgb(≈2.8MB/帧) 30Hz 远超回环承载，丢片=整帧丢弃，需默认降采样/降频并实测丢弃率
- R3 内参/基线为规格书推算+估值，深度绝对值有系统性误差（FOV 矛盾未解）——标注需标定，不作精度验收门
- R4 --help 转发需临时管道捕获子进程输出，与 1 期 D6「不接管管道」原则不同，仅 help 路径例外需文档写明
- R5 真机相机在质量轮环境的可用性（设备占用/驱动/权限）
- R6 工作区并行脏改（227 条），C1/C2 白名单比对须精确到路径，防误归因
- R7 多包 --run 与既有 --ready-ms/模型跟随根包（2期 D3）的交互需定义：多根时模型跟随首个根包 models[0]
- R8 realsense 真机 D435i 当前未接入（PnP present 为空，历史上接过 435i）；实施取证须插上，否则该批证据记未验证（D15）
- R9 Debug 产物目录 realsense2.dll 部署无先例（现有部署痕迹仅 Release 两处），Debug 运行可能缺 dll，需实跑验证，缺失则显式 copy_if_different
- R10 CMake 主门禁（examples/Robot Control/CMakeLists.txt:34-44 缺依赖整体 return()）不可把 mylib_CV/OpenCV 加入，新 target 须单独小门禁，否则连累 rocore 构建
- R11 stereo 双单位口径（米/视差二选一）易出双重换算或静默退回视差 bug（D12），验收必须断言 depth_unit()==meters 并核对 calibration 快照
- R12 本次 CV 更新（stereo_camera/camera_base/depth_colormap/depth_backproject_cv 及其手册与测试）全部是未提交工作区改动，与用户并行改动混布；C2 按路径比对时须把 include/CV、src/CV、tests/cv、docs/开发手册/cv 归为用户侧既有改动，不得算成本次越界，也不得回滚

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · run-multi-cmd

**路线：** 路线 1
**改动意图：** --run 多包链式启动与 --cmd 传参：main.cpp 解析循环改为 --run 后吃包名序列（遇已知全局 flag 结束子句），--cmd 子句绑定最近追加的根包；package_manager.h 扩成多根展开——共享一个 done 集跨根去重（首见启动、重复根包 WARN）、launch_one 增 extra_args 参数把拆词后的 token 追加到 entry argv（exe 与 python 同构）；任一失败沿用 D4 整体中止；2期 D3 模型跟随改为多根时取首根 models[0]；README §2.1 同步新语法与示例。
**涉及范围：** examples/Robot Control/main.cpp；examples/Robot Control/src/package_manager.h；examples/Robot Control/README.md；examples/Robot Control/logs/

**质量门：**

- [ ] `--run sim_robot_node ext_node_demo` 两包均拉起，共享依赖去重只启动一次（启动顺序日志证据）
- [ ] `--run sim_robot_node --cmd "--duration 5"`：sim 进程 argv 收到并消费 --duration 5（日志回显证据）
- [ ] 交错格式 `--run <包1> --cmd <值1> <包2> --cmd <值2>` 两包各自收到自己的参数
- [ ] --cmd 只绑根包不绑依赖包；重复根包首见生效并记 WARN
- [ ] 任一包失败 → 整体中止、非零退出、不进 GUI、无残留子进程（前后进程清单证据）
- [ ] 既有回归：--list 优先、单包 --run、--ready-ms、venv 四段探测、独立控制台、关窗 Job 回收全部复跑通过
- [ ] 本轮检查点已写（模板全字段）

### T2 · help-forward

**路线：** 路线 1
**改动意图：** --help 双形态：rocore `--help` 打印自身用法全表（全部 flag + --run 多包/--cmd 新语法 + 示例）后早退（优先级定义为高于 --list）；`--help <包>` 定位包后以管道捕获 entry --help 输出回传打印后早退（C5 例外路径，README 写明）；sim_robot_node.cpp 与 tools/ext_node_demo.cpp 各补 --help（打印参数表 exit 0，未知参数行为保持）；README CLI 参数总表与 §2.1 更新。（官方包集合口径随 T3 增补为 5 包，T2 时点仍为 3 既有包 + 2 个待建包，C7 分段执行）
**涉及范围：** examples/Robot Control/main.cpp；examples/Robot Control/sim_robot_node.cpp；examples/Robot Control/tools/ext_node_demo.cpp；examples/Robot Control/README.md；examples/Robot Control/logs/

**质量门：**

- [ ] `--help` 输出含全部 flag 与新语法示例，exit 0，不建窗不进 GUI
- [ ] `--help sim_robot_node` / `--help ext_node_demo` / `--help python_sidecar` 全部 exit 0 且输出为各自用法（转发输出证据；stereo/realsense 两包由 T3 实现时自带 --help，5 包全量复核归 T4，C7 分段）
- [ ] 包名不存在/无效 → 明确报错且非零退出
- [ ] --help 与 --list/--run 同传时的优先级行为有定义且有实跑证据
- [ ] 本轮检查点已写（模板全字段）

### T3 · stereo-camera-package

**路线：** 路线 1
**检查点任务名：** camera-packages（本任务覆盖 stereo + realsense 两个包；checkpoint 用 task=T3、name=camera-packages）
**改动意图（2026-12-03 范围增补：并列新增 realsense_camera_node，按 D12–D16 实施）：**

- stereo_camera_node（按更新后 API 修订）：新增 examples/Robot Control/stereo_camera_node.cpp——单进程 3 个 node_handle（depth/cloud/rgb 三节点），StereoCamera 显式 init(0, stereo_layout::left_right, cv::Size(1280,720), 30, false) 采集一次共享三路（勿用短路重载，其默认 640×480）；深度不再由节点换算（D12）：库默认标定有效即 get_depth_image 直出米制（无效 0.0f，判据 z>0），启动后断言 depth_unit()==CV::DepthUnit::meters，depth_unit()==disparity 时拒发并报错；--fx/--fy/--cx/--cy/--baseline/--device/--fps/--stride/--rate 等 --cmd 参数组装 stereo_calibration（width/height 必填实际单目尺寸）后 set_calibration() 覆盖；米制深度经 engine::core::backproject_depth 出 cloud_msg（K.width/height 必须等于深度图尺寸）；左目 BGR 图出新 image_msg（payload_traits 用 byte_writer::raw）；话题常量入 src/app_config.h 并同步 config/robot_control.json；默认 stride 降采样+节流防丢片（D11）；CMake 新 target 输出到 package/stereo_camera_node/ 并 POST_BUILD 复制 request.json（沿 D1 模式）；request.json 仅 D2 七字段。
- realsense_camera_node（新增）：新增 examples/Robot Control/realsense_camera_node.cpp——同样单进程 3 node_handle；直接 #include "CV/camera/realsense_camera.h"（PIMPL 零 SDK 泄漏）并链 mylib_CV（仿 examples/yolov8_demo/CMakeLists.txt:51）；新 target 单独小门禁，不得把 mylib_CV/OpenCV 加进主门禁（R10）；init(索引或序列号, fps) 失败（无设备/SDK 缺失/stub 降级）→ 非零退出走既有 failfast 整链中止（D14）；depth 直出米制（align_to_color 默认开，深度尺寸=彩色分辨率，无效 0.0f）；彩色图 get_color_image 出 image_msg；内参取 get_color_intrinsics()/get_depth_intrinsics() 供 backproject_depth；红外两路不发布（D16）；stride/节流同 D11；CMake target 落 package/realsense_camera_node/ + POST_BUILD 复制 request.json；Debug 产物目录 realsense2.dll 部署需实跑验证，缺失则显式 copy_if_different（R9）；README 同步。

**涉及范围：** examples/Robot Control/stereo_camera_node.cpp（新增）；examples/Robot Control/realsense_camera_node.cpp（新增）；examples/Robot Control/package/stereo_camera_node/request.json（新增）；examples/Robot Control/package/realsense_camera_node/request.json（新增）；examples/Robot Control/CMakeLists.txt；examples/Robot Control/src/net/topic_msgs.h；examples/Robot Control/src/app_config.h；examples/Robot Control/config/robot_control.json；examples/Robot Control/README.md；examples/Robot Control/logs/

**质量门：**

- [ ] 构建产物落 build/bin/<cfg>/Robot Control/package/{stereo_camera_node,realsense_camera_node}/，`--list` 输出 5 包
- [ ] `--run stereo_camera_node` 真机起 3 节点，三话题 RX 计数持续增长（三份数据流证据）
- [ ] stereo depth_msg 单位米：depth_unit()==meters 断言 + calibration() 快照/库内标定日志留证 + 抽样 z 与 d 反解 d=fx*B/z 一致；节点侧不得再做视差换算（双重换算即判失败）
- [ ] cloud_msg xyz 与同帧 depth+内参反投影一致（K.width/height=深度图尺寸，抽样比对证据）
- [ ] image_msg 为左目图：分辨率/编码/抽样像素与 get_left_image 原帧一致
- [ ] `--run stereo_camera_node --cmd "--baseline 65 --rate 5"` 参数生效（set_calibration 组装覆盖日志回显 + 行为差异证据）
- [ ] `--help stereo_camera_node` exit 0 输出完整参数表
- [ ] `--run realsense_camera_node` 真机起 3 节点，depth/cloud/彩色 image 三话题 RX 计数持续增长（实施时设备不在 → 停下问用户，该条记「未验证」，D15，不加 mock）
- [ ] realsense depth_msg 单位米、无效 0.0f（z>0 判据），与 get_depth_image 原帧一致；image_msg 为彩色图（get_color_image），分辨率/抽样像素一致；红外两路不发布
- [ ] realsense cloud_msg 与同帧 depth+get_color_intrinsics 反投影一致
- [ ] `--run realsense_camera_node --cmd "--rate 5"`（或 --device/--serial）生效（回显 + 行为差异证据）
- [ ] init 失败路径：拔设备/无 SDK 时非零退出、整条 --run 链中止、无残留进程（D14 failfast 证据）
- [ ] `--help realsense_camera_node` exit 0 输出完整参数表
- [ ] Debug 产物目录 realsense2.dll 在位可加载（R9）
- [ ] 关 rocore 后两包三节点进程与控制台窗口无残留（Job 回收证据）
- [ ] 本轮检查点已写（模板全字段）

### T4 · final-quality

**路线：** 路线 1
**改动意图：** 最终质量轮（只读）：Debug+Release 双口径构建；T1–T3 全部验收条目复跑取证（含 stereo/realsense 两包与 --help 自身 + 5 内置包全量复核，C7）；C1/C2 白名单逐路径比对（基线外零越界）；聚焦 ctest 回归；README/CHANGELOG/CONTEXT 一致性核对；STANDARDS §7 提交前自查清单逐项；输出通过/未通过及具体问题。
**涉及范围：** 全量（examples/Robot Control/**、README.md、CHANGELOG.md、docs/compose/**）

**质量门：**

- [ ] Debug 与 Release 双配置构建通过
- [ ] T1–T3 全部验收条目复跑通过且证据齐
- [ ] --help 自身 + 5 个内置包逐包 exit 0 全绿（C7 全量口径）
- [ ] 白名单外零改动（C1/C2 比对 0 无法归因）
- [ ] 聚焦 ctest 同口径不回退
- [ ] README/CHANGELOG 与实现一致，STANDARDS §7 全勾
- [ ] 本轮检查点已写（模板全字段）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- 2026-12-03：用户增补范围（stereo API 更新 + realsense_camera_node 并列、四项拍板）；父会话直接改方案触发连续写预算被拦，改由子代理 plan-amend 落盘本批增补（D12–D16、R8–R12、T3 双包范围与质量门、C7/§2 五包口径、T2/T4 分段）。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-41a5e0cb8b] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-41a5e0cb8b（本次 1 个文件，载体共 1 个）
- [s-697abcc5bd] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-41a5e0cb8b（本次 3 个文件，载体共 4 个）
- [s-d4fab9bfec] T3-camera-packages-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-d4fab9bfec\T3-camera-packages-实现轮.md
- [s-d4fab9bfec] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-41a5e0cb8b（本次 1 个文件，载体共 5 个）
- [s-96bbeca8a1] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-41a5e0cb8b（本次 1 个文件，载体共 6 个）
