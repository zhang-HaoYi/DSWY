# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.35（权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`，与 `include/version.hpp` 已统一）
**更新日期**: 2026-12-17（最新 Unreleased 条目；版本未升号）
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

最新变更请查看 [CHANGELOG.md](CHANGELOG.md)（当前版本 1.14.35）。

**开发规范（命名 / 文件编排 / 注释 / 测试 / examples 交付 / 开发手册）见 [STANDARDS.md](STANDARDS.md)——新增与变更代码必须遵守，历史存量按其 §0 渐进整改。**

## 当前要点

### neural_network v3 执行器 train 变体生产化（2026-12-17，T1–T8/T8-2/T8-3/T8-4/T8-6/T8-7/T8-5 完成，最终质量轮通过，**已交付**）
- 一句话摘要：v3 train 变体从 T7 合成链路 PoC 提升为可替代 v1 B 栈 DAGTrainer 的生产训练器——TrainSession/LossBridge/Trainer 复用 v1 Yolov8Loss/CQGLW-TAA/DetectDataset（训练效果对齐），v3 模型加载/导出 ONNX 原生（产物 ONNX-only、无 _config.json，标准域 custom_nodes=0），examples/model 训练界面 v1|v3 并排且 v3 训练接入 DX12（OpenGL 明确拒绝、GPU 强制逐样本档），训练路径接 v3 调试层；T8 轮次补齐批维栈化 A1（BN 仍逐样本统计）、DX12 GPU 常驻前向+反向与每节点物化消峰、CPU 算子热点优化、SIMD 自动分派审计（v3 88 文件直接 SIMD 0 命中、BN 归一化改复用 CPUDispatch AVX-512/AVX2/标量）、v3 训练入口 init CPUDispatch。详载见 [CHANGELOG.md](CHANGELOG.md) 2026-12-17 条目，方案见 [v3 执行器 train 变体生产化](<docs/compose/plans/2026-12-12-v3执行器train变体生产化.md>)。
- 关键验证与基线：锚定 12 目标中 2 个既有 AV flake 直跑全绿、v1 回归仅既有 test_dag_trainer 1 红、18 个 v3 测试全过；`save_onnx` 权重名不匹配确定性失败（V3TR1027/V3C1032）已用例钉住；v3cpu 训练 loss 36.2248→**36.747**（相对 v1cpu 36.0795 +1.85%）、训练 profile 指纹 13099571715898345582→**11893204974600576721**、train_loss 23.6758 不变；128 协议同窗最终质量轮 r1：v1cpu 93.79→85.34s（-9.0%）、v3cpu 185.62→121.25s（**-34.7%**；T8-7 窗口 -50.3%）、v1dx12 51.53→54.36s（+5.5% 单对，历史 51–61s 散度内待复核）、v3dx12 本窗被环境/GPU 污染不可用；3 epoch 曲线（T8-7）v3cpu 36.747→16.0947→15.0744、v3dx12 36.8122→16.1575→14.6473，nan=0；demo v3 CPU/DX12 训练产出 ONNX-only 模型可被 v3 推理加载（v3+DX12 启动期 flake 见挂账）。
- 挂账：v1dx12 与 v3dx12 需干净窗口 ≥3 对同窗复核（128 协议每臂未达 C6 ≥3 次）；demo v3+DX12 启动期 exit -1073740791 高频（质量轮 11/12）建议单独立项定位；数据集 123 单图探针与 ON 态 profile（forward_rows=15）未独立重取（全局 MYLIB_DEBUG_LAYER=ON 会污染并行构建）；GPU 反向失败回退 CPU 分支仅代码审查；test_operator_registry 历史 GLEW 链接失败；v3 推理执行器未 init CPUDispatch（C8 登记）；fp16.h F16C 快路径仅编译期门控登记；BnNormImpl 枚举命名沿用 GemmImpl 风格观察。

### DSWY 系列图片路径 basename 回退修复（2026-12-17，T7 完成）
- 一句话摘要：DSWY 系列数据集图片平铺在 images/ 下，读端 detect_dataset 改为「原样→basename 回退→占位」拼接（旧 ndjson 缓存带 train/ 前缀不再 404 占位、嵌套布局不回归）；写端数据集标注不再注入 train/ 前缀、split 写真实值；ndjson 转换链 file_name 恒 basename、落盘平铺；配套 6+3 用例与手册同步。详载见 [CHANGELOG.md](CHANGELOG.md) 2026-12-17 条目，方案见 [基名回退方案](<docs/compose/plans/2026-12-17-DSWY系列图片路径basename回退修复.md>)。

### 标注软件增量：目录补扫 + 滚动条反哺（2026-12-17，T5–T6 完成）
- 一句话摘要：数据集标注软件打开数据集后按 image_dir 增量补扫磁盘新增图片/视频进列表（浅灰不改色、去重、三格式覆盖），UI 可见文案 COCO-Pose→DSWY；并把滚动条问题反哺到库内通用 scroll_list（拖动生效、滑块与命中区统一 10px）+ tests/ui 与手册；详载见 [CHANGELOG.md](CHANGELOG.md) 2026-12-17 条目，方案见 [标注增量方案](<docs/compose/plans/2026-12-17-标注软件增量-目录补扫新增项与滚动条反哺.md>)。

### DSWY 数据 JSON 协议与两期改造（2026-12-17，T1–T4 完成，**已交付未提交**）
- 一句话摘要：新增本库专用单文件数据集协议 DSWY_data_json 及读写器/校验器，标注软件「打开即修改」原地保存、AI 加载链新增 type=dswy 直读与同名缓存判定，配套手册与测试；详载见 [CHANGELOG.md](CHANGELOG.md) 2026-12-17 条目，方案见 [DSWY 两期改造方案](<docs/compose/plans/2026-12-17-DSWY数据JSON协议与两期改造(原地保存+dswy直读).md>)。

### CV 双目核显性能基线与效果取证专项（2026-12-13，P0–P3 全完成，**已交付未提交**）
- **一句话摘要**：P0 三行自检 PASS（AMD Radeon(TM) 610M / LDS=65536 / ICD atio6axx）→ P2 基线（SAD 口径，Census 因 610M 驱动 abort 降级）匹配中位 472.46 ms、~2.1 fps，性能目标未达标（如实）、vs 12-06 历史 SAD −51.3% → P3 [depth-timing] 日志字段「匹配=」改「match=」+ 效果取证（ORB dy 中位 6.0 px 未校正原图口径、valid 中位 46.77%、伪彩图）；真机 dy<0.5 与棋盘格标定工具仍挂账。详见 [CHANGELOG.md](CHANGELOG.md) 2026-12-13 条目。

### Robot Control 相机→yolov8-pose 链路提效与日志治理 + py 侧红点追踪（2026-12-08~09，T1–T15 + 还债 + T5 全过，**已交付**）
- **交付面**：① 根因定量——分段插桩坐实 image 每帧 921600 B 切 674 片、674 次 sendto = 67 ms（占 publish 97.6%），与订阅方/缓冲/拷贝无关（T11 否证 SO_SNDBUF、T14 分段实测）；② 按用户裁定用 image JPEG q90 压缩（640×480 与 depth 逐像素对齐不变、codec 字段 0=raw/1=jpeg、payload 头 5→6 u32、MLFG 协议本体零改动），实测 **image 25–27 fps 达标**；③ 永久去掉相机内 4 个自订阅探针 + 3 个 discovery socket，RX 取证改 transport stats + 外部探针；④ depth 与 image 由 `image_rate_hz` 同频（默认 27，`--rate` 别名，cloud 独立并钳制）；⑤ `camera_fps_probe` 独立 fps 探针（request 链式拉起相机 --quiet）；⑥ 启动提速：探测④ uv pip list 输出复用比对 requirements + uv pip check + `--reinstall-deps`，ready 窗口 1500→200 ms；⑦ `--log-dir` 子进程日志落文件（默认 CREATE_NEW_CONSOLE 不回归）；⑧ py 侧红点追踪——LAB a 通道阈值 + 开运算 + 连通域（相对面积/跨度 + 填充率，跨分辨率自适应），抗过曝/抗阳光大红域，"口"字靶框绘制，帧行 `l:{p,k}` 每帧发布；⑨ 手册（09/05）+ README 同步、`set_multicast_interface` 单测 5/5。
- **关键验证**：T5 最终质量轮 7 个 exe 全量编译 exit 0、C1–C7 逐条过、回归 test_udp_mcast_transport 5/5 + fragment 127 + message_node 21 全绿、端到端 25–27 fps 用户亲自确认；红点原图复验质心 (157.8,129.7) 命中真光斑（修复前误选墙上噪点 (72.5,131.9)），11 项合成图回归全过、检测 ~2 ms/帧。**非阻断遗留**：嘈杂背景（多候选面积相近 + 边缘噪声）红点仍有误检，干净场景正常，留接续会话优化。方案 `docs/compose/plans/2026-12-08-Robot-Control-相机到yolov8-pose组播链路提效与日志治理.md`。

### Robot Control 专项 2.5：python 侧 yolov8-pose 魔改模型联动（2026-12-06~07，T1–T5 全过，**已交付**）
- **交付面**：三块收口——① `examples/python_sidecar` 5 文件迁入新建交付物集 `examples/Robot Control Python Node/python_sidecar/`，`examples/Robot Control/CMakeLists.txt` 复制块改源路径，`yolov8-pose` 用 `GLOB_RECURSE CONFIGURE_DEPENDS` 逐文件复制（滤 `__pycache__`），产物落 `build/bin/<cfg>/Robot Control/package/` 不变；② `res/bin/UV` 整目录 POST_BUILD 复制到 `bin/UV/{uv.exe,uvx.exe}`，uv 查找链（`src/communication/python/uv.cpp:40-44`、`src/AI/tool/venv.cpp:20-42`）新增 exe 旁 `bin/UV/uv.exe` 候选置于 `Get-Command` 之前，PATH 失明下仍可发现（不修环境变量尾部 LF 根因）；③ 把 `E:\文档\work_space\python\除草机-框选-关键点模型` 的本地改版 yolo 包最小集（third_party/ultralytics 350 文件 + src 7 py + infer/realtime + configs + runs/2026-11-90 权重）复制为 `examples/Robot Control Python Node/yolov8-pose/`，新增 `node_main.py`（约 560 行：MLFG 32B 大端头重组 + FNV-1a topic_hash + 500ms 超时 + depth 权威尺寸按 camera_info 比例换算的 3D 门控 + 复用 realtime 管线 + rtv2.0 经 POST /msg 发布 + cv2 双窗口）；`config/robot_control.json` 与两相机节点新增 1Hz `camera_info` 话题供 python 订阅缓存。
- **关键验证**：路线 1 全门禁通过——T1/T3 质量轮通过；T4 质量轮发现并修复致命启动崩溃（`MulticastFrameSource` 补 `__enter__`/`__exit__` 对齐 realtime.py:496-501）后修复审查通过；T5 最终质量轮：三目标 Release 构建成功、node_main.py 源==包 SHA256 一致（修复已同步）、PATH 失明探针命中 exe 旁 uv 0.7.6、`test_python.exe` EXIT=0、Python 单元 6/6（MLFG/CRC/500ms/比例换算/深度 resize/stride 不盲信）、装包后真实 torch2.9.1+cu128 CUDA 前向 PASS、`rocore --run yolov8-pose --smoke120` EXIT=0 且 node READY>1500ms（崩溃未复现）、GUI 60.4fps、进程内组播分片重组+内参换算分段证据 PASS、基线 diff 干净、STANDARDS §7 全过。方案 `docs/compose/plans/2026-12-06-Robot-Control-python侧yolov8-pose魔改模型联动.md`，检查点台账已固化于提交 `e94bbc6f`（移交载体 `s-44fa8b5bcb/` 已按收尾纪律删除）。
- **非阻塞遗留**：`test_python.cpp:41` 未固化 sidecar 断言（临时探针+e2e 已覆盖）；`examples` 聚合目标 `mylib_thread.lib` 缺失属 HEAD 69a84936 基线既存腐化（另案）；cv2 双窗口画面与 rtv2.0 POST payload 因 node 独立控制台 stdout 未捕获未直接取证（按方案 §2 分段证据降级）。

### rhi 调试层复活与日志减负（R0–R4 + 最终质量轮全过，2026-12-02，**已交付**）
- **交付面**：`include/rhi/debug/` 16 头整层复活并接线——单一开关 `RHI_DEBUG_ENABLE`（宏层 `rhi_debug_config.h`，重头整头 `#if` 包裹，关闭态零符号/零字符串/零分支）；中立主开关 `include/mylib/debug_profile.h` 联动 `MYLIB_V3_PROFILE`（改一处两层同开，rhi 零 AI 依赖）；DX12 四热路径头 88 处逐 dispatch/submit `print` 改懒求值 `RHI_TRACE`（关闭态 0 行/秒）；`context_factory::create` 收敛点接线 debug 包装 + 退出报告（直接 I/O，绕开 message）；新增 `test_rhi_debug_layer`、删除 4 个腐化纯打印测试（STANDARDS §4.2/§4.6），`test_rhi` 转为 27 目标聚合构建目标。
- **关键验证**：聚合 `test_rhi` 27 目标两态（RHI_DEBUG_ENABLE=0/1）全量构建 errors=0/warnings=0；关闭态 DX12 训练日志 0 行/秒（对照改造前 ~9k 行/s、~0.5 MB/s）；运行级联动探针 8/8（C7 动态类型解析真机成立）；日志打印开销度量 272.2 µs/次（合成负载口径，质量轮订正值，历史日志字节率交叉闭环 <8%）。方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md`。

### Robot Control 专项 2 期：STL 入库 / python 环境预检 / 包进程独立控制台 / 模型跟随根包（2026-11-30~12-01，T1–T5 全过，**已交付**）
- **交付面**：四项整改收口——① engine 模型层纳入 STL：`modelFormat` 枚举末位追加 stl（不改既有值）、from_extension/to_string/dispatcher 路由/两处枚举上限同步，`stl_model.h` 改两代同头（兼容层 `stl_model` 接口零变化 + `stlDocument`/`parse_stl`/`stlModel` 落库 TU），`test_model_dispatcher` 19→21 例全绿，手册四份同步（stl_model/model_format/model_dispatcher/engine README，1 期 header-only 免链口径改为须链 `mylib_engine`）；② python 包启动前四段只读预检（uv 可调用 / venv python 可执行 / 版本匹配 request.python / uv pip list --python 退出码），全 PASS 复用、venv 存在但任一 FAIL 判 CORRUPT 清空重建（删前校验路径在 package/.venv/ 下）、uv 不可用直接中止不创建，零库改动；③ 包进程 `CREATE_NEW_CONSOLE` 独立控制台（与 CREATE_SUSPENDED/Job Object 并存，先收 job 后 ResumeThread）+ 启动存活判定三段口径（CreateProcess + ResumeThread + WaitForSingleObject 默认 1500ms：WAIT_TIMEOUT=READY / WAIT_OBJECT_0=提前退出判失败并中止整链），新增 CLI `--ready-ms`（0=跳过）；④ 主界面模型跟随 --run 根包（request.models[0] 相对包目录解析，未声明/丢失回退 assets/robot.stl，`[model]`/`[view]` 日志三字段），示例加载改用 `engine::asset::modelDispatcher` 统一 stl/obj/gltf/glb/pmx（pmx 支持目录组）合并单色 mesh_layer，acquire/release 配对；CMake 复制五格式样本到构建输出 assets/models/ 与包内 models/（sim_robot_node 声明 models/robot.stl、python_sidecar 改声明 cup.pmx），robot_control/sim_robot_node 正式补链 `mylib_engine`。
- **关键验证**：Debug+Release 双口径构建 exit 0（干净源码树重建不再 LNK2019）；`test_model_dispatcher` 21/21；端到端 `--run` 复跑 exit 0（独立控制台窗口×2、ready 判定行、failfast 用例无残留、--ready-ms 0/3000 生效、关窗清场、--list 三包）；模型切换取证 sim=stl 72 面 / python_sidecar=pmx 391 面（中文路径样本复制 SHA256 一致）/ obj 13 面 / gltf、glb 各 1 面；C1 白名单快照锚定比对基线零消失、C3 通信库零改动。方案 `docs/compose/plans/2026-11-30-robot-control-phase2-package-env-console-model.md`，证据 `examples/Robot Control/logs/run2_t2_*.log`、`run2_t3_*.log`、`run2_t4_*.log`（含 run2_t4_2_pmx_shot.png 截图）。

### Robot Control 包管理启动器 --list/--run + 3D 视图修正（T1–T5 + T4 最终质量轮全过，2026-11-29，**已交付**）
- **交付面**：rocore.exe 新增 CLI——`--list` 扫描 exe 旁 package/ 下文件夹、按 request.json D2 schema 有效性输出包名（缺失/坏包排除、package 缺失空输出退出 0）；`--run <包名>` 按 type（exe|python）拉起包（python 型声明 py 版本→package/.venv/python-<版本> 存在即复用、不存在用 uv 创建并按 requirements 相对路径幂等装依赖），链式递归 packages[]（声明序 DFS、子先父后、环即中止、任一步失败整体中止且不进 GUI），全部成功后进 GUI；全部子进程随 rocore 退出回收（Job Object KILL_ON_JOB_CLOSE + 显式终止兜底）。sim/ext 两 exe 构建输出改位到 `bin/<cfg>/Robot Control/package/<包名>/`（config/DLL 随 TARGET_FILE_DIR 跟随），源端仅入库两份 request.json；python_sidecar 构建成包（entry=announce.py，D10 models/robot.stl 随包复制）。3D 视图默认机位改高于地面小角度俯视（俯角≈17°）、地面网格透明灰、X/Y/Z 三正半轴突出。
- **关键验证**：Debug+Release 双口径构建与 --smoke 均退出 0；--list 包名行恰 3；链式先 ext 后 sim + 心跳互通；venv 首跑创建/二跑复用（时间戳证据）；失败中止四例+环检测均非零退出、不建窗、无残留；生命周期 0.5s 连续采样子进程全回收；证据 `examples/Robot Control/logs/`（pkglist_t1、run_t2_00..11、t5_* 共 19 份）。方案 `docs/compose/plans/2026-11-29-robot-control-package-launcher.md`。

### Robot Control 机器人控制系统主程序（T1–T6 + 最终质量轮 T7 全过，2026-11-29，**已交付**）
- **交付面**：`examples/Robot Control/` 三 exe——主程序 `rocore.exe`（target `robot_control`，rhi 后端 gl 路径；仿 rviz 五区布局：顶部状态/电量条+工具栏、左侧 基本/rviz 页签、右侧 基本控制/rviz/快捷指令/终端页签、底部 Frame/返航 XYZ/状态栏；Displays 属性树、中央 3D/地图渲染视图（orbit 相机 + 网格地面 + 地图伪彩 + TF + 路径 + 激光 + STL 机器人 + costmap 图层）、视图取点交互、内嵌终端、快捷指令）、`sim_robot_node.exe`（10 话题周期发布，演示跨进程组播接入）、`ext_node_demo.exe`（第三方节点接入验收物）。跨进程全走 message::node UDP 组播；JSON+parser 常规载荷，大数据走 C++ 模板类型化二进制 + 32 B 分片头重组（kMaxFragmentBody=1368，128 KB=96 片）；配置 `config/robot_control.json`（§4.10 全字段）。
- **反哺入库（§4.6 清单 11 行六列全勾）**：ui——property-grid 属性表格控件、地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族、视图取点工具状态机、label.h 白底缺陷入库修复；engine——orbit 相机控制器、深度→点云反投影、STL 模型加载；runtime——periodic_timer（独立线程 + 绝对时刻调度不累积漂移）；message——fragment_codec 分片重组、udp_mcast_transport 组播载荷收发、typed_payload/typed_endpoint 模板双轨、node_handle advertise_typed/subscribe_typed/enable_udp_mcast；15 本反哺手册页 + 各模块 README 登记同步。
- **ui_rhi 渲染器独立任务（路线 2 全闭环）**：scissor 记录期生效（攒批 flush 根因修复，移除 3 处 T4 绕过）、SDF 覆盖率方向 GLSL/HLSL 双份修正、圆角几何重写为 5 块瓦片 + 4 个 1/4 圆盘、draw_shadow 只画外侧环带；按钮对比度 4.4:1→10.8:1（Pillow 像素定量）、工具栏深色带清除；证据持久化 `examples/Robot Control/logs/uirhi/`（SHA256 清单）。
- **关键验证**：Debug+Release 双口径三进程实跑（退出码 0、组播 peer、[TX]/[RX] 双侧日志逐条对上、取点 err=0.000e+00 ≤ 1e-3、终端/页签 verify 全中）；§4.4 预算：fps 窗口化 Release 57.8/65.8、内存峰值 206–247 MB、单帧 120016 B/88 片、scan ≈10 Hz、丢弃率**联合读**（oversize/version/crc/malformed 全 0）；手册↔源码 §4.6 全量 13 对双向核对；聚焦 ctest 29 项 22 过（7 失败全为已知基线/flaky，`-E comprehensive --timeout 240` 口径）。
- **遗留**：真人 GUI 点击复核与参考图 195332 整图目视、空闲机器 fps/丢弃率复测（高负载条件性 2 项 P2）、956/860 网格像素口径定论、P3-e dropdown 弹层 1–2px 压边、DX12 scissor 不作通过条件（选型锁定 gl）；逐项见方案 §7 台账与 T7 检查点。方案 `docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`。

### message 节点仿 ROS 订阅式收发 + 隔离增强 + Python 侧载（2026-11-26，**已交付**）
- **交付面**：同进程共享路由 `intra_router`（`include/message/node/intra_router.h`，节点 A publish → 节点 B 同 topic subscribe 直接收到，此前 transport 各自独立不通）；跨进程仿 ROS 两步——Master 新增 `/sub/register`、`/sub/list`（TTL 15s）、`/sub/unregister` 订阅注册，`http_transport` 异步扇出线程按订阅表逐个 `POST /msg/{topic}`（有界队列 1024 drop_oldest，热路径零阻塞，Master 不可达优雅降级仅本地）；隔离三修（`unsubscribe` 反注册修 UAF、`set_callback` 替换语义修重复投递、`/msg/` 路由统一 `normalize_name` 修 topic key 不一致）；additive API：`set_namespace()` 命名空间隔离、`publish_to(node_names, …)` 按节点名定向组播、UDP 公告附带 `subs` 订阅表（无 Master 模式按发现订阅者兜底扇出）。方案 `docs/compose/plans/2026-11-26-message-node-subscription-pubsub.md`。
- **关键验证**：`test_message_node` **21/21**（跨进程 Host 指令 → Slave 回 ack 双向回环 2/2、Master 关闭降级不崩、`publish_to` 定向命中且目标外节点 0 条、生命周期/命名空间/隔离断言全绿）；回归 `test_message_bus` 13/13（顺修既有并发用例挂死：容量 1000<4000 条丢消息致消费者死循环）、`test_message` ✅、`test_message_fmt` 37/37、`test_network` 25/25；`test_message_comprehensive` 压测仅验编译（补其缺失的 `thread::get_pool().init(4)`，修 "Thread pool not initialized" 刷屏的既有腐化）。
- **侧载与手册**：新增 [07 — Python 侧载接入](docs/开发手册/message/07_sidecar_python.md)（3 条接入路径：Master 查表发布 / 注册心跳订阅 / UDP 组播无 Master 双向）+ 可运行脚本 `examples/Robot Control Python Node/python_sidecar/{publish,subscribe,announce}.py`（纯标准库，py_compile 全过）；[05 手册 §7.1](docs/开发手册/message/05_api_node_subsystem.md) 订阅式收发；**修腐化链接**：根 README 与 `include/message/README.md` 中 `docs/message/*`（目录已迁走）全部改为 `docs/开发手册/message/*`。

### 网关主程序：单 exe 网关示例（T1–T6 + 网页验收全过，2026-11-26 收尾，**已提交**）
- **交付面**：`examples/网关/`（12 TU，target `gateway`，产物 `build/bin/Release/网关/网关主程序/网关主程序.exe`）——双角色启动编排（探活 /health 应答打印「网关服务正确」优雅退出；无应答拉起自身 `--server` 常驻）、静态网页托管（index 壳 + views 片段 + `path_text.hpp` 唯一路径编码入口、穿越恒 403）、sk-35 token 全量治理鉴权（PBKDF2-HMAC-SHA256 120000 迭代、JSON 台账原子写、随机会话 cookie + Bearer 双轨、限流 429、审计 JSONL 掩码、首启 admin bootstrap）、双目录 manifest 插件扫描 + `GET /api/plugins` 分层（anon 401 / user 简版 6 字段 / admin 全量）+ 接管前缀反向代理（剥离 Authorization/Cookie/Proxy-Authorization，大 chunked →502 显式失败）。README 629 行 12 节 + 59 条挂账台账。
- **关键验证**：/W3 全量构建 12 TU 0 错、网关源码 0 警告（仅 2 条库头 argparse.hpp:471/:54 C4101 遗留）；功能回归 31/31（鉴权 13 + 反代 15 + 静态 5，穿越用原始 TCP 复测）；真实浏览器 27/27（Edge headless + CDP，修复过「views 内联 script 经 innerHTML 注入不执行」缺陷 → `js/views.js` 的 `window.GatewayViews` 钩子）；手册示例试编译运行全过（7 个异常子类 + parser 静态类字段 static_assert）。
- **手册反哺**：开发手册 network 4 页按实际代码修正（07 补 chunked 限制节、08 补 `method::get` 通配 + prefix 裸前缀语义、09 重写 http_parser 静态类签名与字段、12 重写 http_exception 签名 + 补 7 子类）。
- **遗留**：59 条挂账台账见 `examples/网关/README.md` §10（重点：⑦ uid.hpp:75 回退措辞与 static_assert 冲突、⑧ admin_endpoints 含未实现的 /admin/audit、0xC0000409 根因未查实、Linux/并发压测/跨浏览器未覆盖）；库反哺线索：http_client 不支持 chunked（>4096B 截断）、http_parser.hpp 头注释过度声称、argparse 2 条 C4101。方案 `docs/compose/plans/2026-11-24-2026-11-24-网关主程序-网页托管-token鉴权与插件注册.md`。

### DX12 二期推理 GPU（T10）与 DEMO-UI 终端入口（2026-11-21 收口，**可交付**）
- **交付面**：T10.2 rhi 通用增强（设备能力查询面 + `buffer_handle` 去 AI 依赖 + C9 逐候选回退）、T10.3 V3 GPU 执行器（单帧，`gpu_device_plan` + `gpu_executor`，编译期后端字段**不入 `plan_hash`**）、T10.4 13 键逐算子对拍 + bench + 显存三路、D1-v3 demo 回归「真 demo」（配置面 9 项、V3 接真实相机 + 3 帧在途、测试职能迁至 `tests/`）。
- **关键数字**：13 键 × {GPU, 回退} 对拍 **4/4**（`test_gpu_parity_ops/_fp16/_fallback` + `test_gpu_dense_backward_dx12`，13.45 s 首跑 / 13.71 s 修复后复跑）；`ctest -C Release -R "^test_gpu_"` = **35 条 / 33 Passed / 2 Failed**（两例均 GL 侧首现、根因未定性，按方案 §1.2 豁免；DX12 臂全绿）；13 键覆盖率 100%（12 tested + 1 N/A）、回退 12 行全 `memcmp=0`、fp32 worst `max_abs=8.345e-7`、fp16-A/B worst 2.096e-3 / 2.135e-3、dense 反向 64 轮 `bit_same_as_first=64/64`。
- **plan_hash 台账**：demo `budget=32` ⇒ **`994217e5d4df800d`**（T9 融合缺省开后重录；T10 交付时为 `3438dcde6ccf0240`）；tests 侧 `--threads 4` ⇒ **`f8efbc7059e7284a`**（T9 起；T10 交付时为 `041c8bda42cf7007`）（`test_v3_acceptance` ALL PASSED）。合成图基线 `dc1972e3b1876bbb` 与 onnx-parity 臂 `bb0067336ec62d80` **逐字未变**（这两条注册表不含融合规则）。
- **性能与显存**：两干净窗 W2/W3（电源 100% Turbo、`build_procs=none`、300 s 冷却）V1/V2 的 GPU 相对 CPU 已落盘（V1 real 1.52–1.82×、V1 latency `e2e_p50` 0.519–0.625×、V2 real 0.54–0.70×）；V3 臂缺 bench 口径（挂账 §10-10）。显存三路：单帧 +32.88 MB / 两帧 77.40 MB、释放不回落，几何倍率 **4.2× / 3.9×**。
- **遗留**：挂账 9/10/11（GL 两例定性、bench 补 V3 GPU 臂、`[BENCH-ENV]` 补电源与真实 UMD）、无 DX12 机器 skip(77) 未真机验证、GLSL→HLSL 翻译器**完全挂起**；逐项见 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` §10。

### 推理并行长程任务 T5 收尾批 + T7 批（2026-11-07 接续会话收口，已提交 `3029a6d4` + `11dc0205`）
- **接续基线**：基于 `00c88734` 的两笔提交——`3029a6d4`（T5 收尾批，11 路径）+ `11dc0205`（T7 批，9 路径）。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 线程池 SMT 并行效率与尾部衰减静态归因（2026-11-07，静态定稿）
- **交付**：`docs/compose/plans/2026-11-06-线程池-SMT-并行效率与尾部衰减静态归因.md` —— T1–T5 每任务实现轮+质量轮、最终质量轮全过；§2.1 实采基线 + 附录 A–E；三量分列（SMT 效率 / p95-p99 尾部 / 臂间 −5.1%），**纯静态归因、零代码改动、不构建不跑 ctest**。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 推理 V1/V2 并行线 T4a–T4d：V2 并行引擎、算子内并行决策器与 V1 缺省接入（2026-11-02~11-05，已提交）
- **T4a V1 定锚 + V2 并行引擎（`138923de`）**：V1 按行为锚定定为语义基线，三处强制同步锚点不动（逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码）；新增 `IInferenceEngine` 抽象 + `InferRev` 工厂（rev 只经引擎初始化参数传入、缺省 V1，不入 NetworkConfig/配置文件/CMake 宏）+ **V2 `ParallelInferenceEngine`*……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### runtime 线程池全大核计算位图 + 物理核优先定向投递（2026-11-04，提交 98a5c65）
- **硬件能力查询**：新增 `runtime::device::cpu_topology`（`include/runtime/device/cpu_topology.hpp` + `src/runtime/device/cpu_topology.cpp`）——LP→物理核映射、处理器组、NUMA 节点、`EfficiencyClass`、异构判定，`logical_thread_count()` 作为全库单源头（Windows 走 `GetLogicalProce……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### ONNX 协议线 T1–T3 + T0 收尾：自描述、双形态导出与 ultralytics 标准图直读（2026-11-01~11-02，已提交）
- **T1 自描述补全与库内重建（`70174d23` + `d432617d` + `80da40bf`）**：新增 `versioning/onnx/onnx_selfdesc`（属性映射表覆盖 builtin_registry 全部可导出算子、属性采集以活算子为准、图输入输出维度逐节点传播）+ `onnx_network_config::load_network_config_from_onnx()`（demo 内联重建逻辑下沉为库内公共入口，单 onnx 不……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 智能体预设框架 AI/agent T1–T9 收口（2026-10-31，已提交）
- **模块本体**：新子模块 `AI/agent`（静态库 `mylib_ai_agent`，`include/AI/agent` 六头 + `src/AI/agent` 七源，命名空间 `AI::agent`）——自流转长跑智能体预设框架：预设装载（exe 目录 `config/character setting.md` + `rule.md` + `example.md`，缺失兜底）→ 上下文装配（渲染逐字节确定性、工具文本按名排序）→ 主 LLM 调用（失败指……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CQGLW_TAA behavior_rev 版本锚 + 配置键表归位（2026-10-25，已提交）
- **动机**：模型 config 只记「用户显式写的那几个键」（外部官方模型 `loss.params` 甚至全空），其余全靠库当下默认值——默认一改，同一模型文件的行为就**静默变了**。`behavior_rev` 给「没说的地方用哪套默认」钉版本号：缺省 `"V1"` = 2026-10-19 R-Geo 定稿默认（冻结，**不得改成缺省最新**）；`"V2"` 空占位与 V1 逐值相同（当前代码下两 rev 行为逐位相同，测试钉死）。优先级链：显式键 > ……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 游戏引擎基建 r5「ECS 组件全阶段 r5.1–r5.4」（2026-10-23，未提交）—— r1–r5 全阶段收口
- **Archetype/Chunk 数据层**（新增 `include/engine/ecs/{entity,storage,view,system,world}.h` + `src/engine/ecs/{storage,view,system,world}.cpp`，编入 `mylib_engine`，纯 CPU 无新增 DEPENDS）：实体句柄 `entity{index, generation}`（index 0 保留 + 代数防悬挂）、组件类型 ID/……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CPU 混合精度扩展 + CPU 反向/流水优化：P0→P3-B 八刀闭环（2026-10-22，未提交）
- **背景与范围**：GPU 侧 fp16/fp32 混合精度（P0–P6）闭环后，把混合精度延伸到 **CPU 残余热路径**并对 **CPU 反向段 / 批内批间流水** 做重叠优化（方案 `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md`，接续 `2026-10-21-cpu-mixed-precision-handoff-r2.md`）。八刀 **P0 重测归因 → ……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 游戏引擎基建 r4「runtime 接线与文档收尾」（2026-10-20，未提交）—— r1–r4 全阶段收口
- **引擎子系统注册表接线 `engine::core::register_engine_types()`**（新增 `include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`，编入 `mylib_engine`）：幂等权威入口（宿主 + 渲染管线 + ECS 预留三分组），把引擎条目登记进全局共享表 `runtime::registry::type_registry_inde……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### run_yolov8 推理延迟优化：letterbox 移入 worker + 运动补偿（2026-10-20）
- **R4 `submit_frame` 裸帧提交**（`async_inference_engine.{h,cpp}`）：主线程只交 BGR 像素指针（拷贝入队即返），worker 内 letterbox → Tensor → predict；画布边长从 `postprocess_config()` 推导（要求方图 >0，读画布持 `config_mutex_` 独立锁域防热更新竞争）；`submit(Tensor)` 旧语义零变化。配套 `data::compu……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 游戏引擎基建 r3「ui 画布承接通路」（2026-10-19，未提交）
- **承接桥 `engine::core::uiCanvasBridge`**：新增 `include/engine/core/ui_canvas_bridge.h` + `src/engine/ui_canvas_bridge.cpp`（编入静态库 `mylib_engine`，SDL2 门禁）——引擎绘制经 ui 库**自绘画布**（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出；**PIMPL 轻头**（SDL/GL/UI 重头……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### BN running 统计全链修复：导出推理「全 100% 废框」病根闭环（2026-10-18，未提交）
- **病根三重盲区**：① GPU(GL/DX12) 训练分支从不更新 BN running（EMA 仅 CPU 前向有，生产缺省 DX12 ⇒ running 恒 0/1 初值）；② 融合拓扑（conv_bn_silu/C2f/SPPF）下 ONNX 保存/加载不携带统计；③ 训练侧验证从不 `set_training(false)`（全吃 batch=1 统计）——只有 run_yolov8 真 eval 暴露：BN 用 0/1 → 激活失归一化 → logit……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 异步推理流水线 AsyncInferenceEngine（2026-10-18，未提交）
- **动机**：`run_yolov8` 实时推理原为采集→letterbox→predict→绘制严格串行，推理忙时画面冻结跳帧。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 游戏引擎基建 r2「RHI 上下文宿主层」（2026-10-18，未提交）
- **宿主 `engine::core::contextHost`**：新增 `include/engine/core/context_host.h` + `src/engine/context_host.cpp`（新静态库 target `mylib_engine`）——物理上下文池（GL 同适配器 share group 共享纹理/程序/缓冲；DX12 按适配器 LUID 归并单 device，判据 `GetAdapterLuid`）+ 逻辑上下文引用计数（最后……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### T7 DX12 缓冲池 LRU 驻留上限（2026-10-17，已提交）
- **背景**：n 系列模型训练显存贴边崩溃（高危立修）；旧池精确尺寸分组且 free 只进不出，高形状多样性工况 DEFAULT 驻留单调累积。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 游戏引擎基建 r1「世界坐标层」（2026-10-17，未提交）
- **权威坐标约定**：新增 `include/engine/core/coordinate.h`（`engine::core`）——全引擎世界坐标唯一口径：右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### GPU 负载与显存优化任务序列 T1–T6 闭环 + ONNX 保存格式审查（2026-10-16）
- **T1 基线**：`test_vram_pool_baseline`（`TrainConfig::on_epoch_end` 钩子 + `buffer_pool()` 访问器）双后端 31 点采样；档案 `docs/compose/plans/2026-10-15-gpu-load-vram-baseline.md`
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CV 相机探测 `enumerate_cameras` 提速（2026-10-14，真机验证）
- **根因三连**：原实现逐索引 `cv::VideoCapture(index, CAP_ANY)` 串行探测且**漏调 `ensure_msmf_fast_open()`**（每个索引都走 MSMF 21s/设备级慢路径）；读帧未接 `cv::Exception`（流死掉时 terminate 崩进程）；单索引卡死会无限阻塞整个枚举。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 推理/数据/模型管理五项补强：DAG 加载 + letterbox 公共化 + 类别标签 + 模型扫描（2026-10-14）
- **A-DAG 权重加载**：`InferenceEngine::load()` 在 `dag_state_` 存在时走 `CheckpointIO::load_into(path, dag->operators)` 加载 DAG 检查点，线性链行为不变（`save()` 仍仅线性链）。
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### ONNX 标准化收尾：BN running 持久化 + 预设官方参数化（2026-10-12）
- **CheckpointIO 标准 ONNX（`3a2321b9` + BN 补齐未提交）**：`save_onnx` 导出标准 protobuf ModelProto（完整节点图 + initializer，MYONNX 魔数协议彻底废弃，旧文件加载报「已废弃请重新导出」）；**BN running_mean/var 仅 ONNX 补齐**——作为 `op_{i}_running_mean/_var` initializer（不挂节点 input），load 端……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### RHI 后端注册机制显式化（2026-10-10，未提交）
- **唯一显式注册入口**：`rhi::force_register_all()`（`include/rhi/force_register_all.h`，签名不变）实现改为显式调用各后端注册纯函数 `opengl::register_backend()` / `directx12::register_backend()`（`src/rhi_opengl/gl_backend_register.cpp` / `src/rhi_dx12/dx12_backend_reg……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### RHI 计算热路径性能优化第二差分（2026-10-10，提交 7071816d）
- **范围与硬约束**：改 5 文件 + 1 测试——`include/rhi/command_queue.h`、`include/rhi/compute_shader.h`、`include/rhi/directx12/dx12_command.h`、`include/rhi/directx12/dx12_descriptor_set.h`、`src/CV/gpu/gpu_backend.cpp`（仅陈旧注释）、`tests/ai/test_gl_command_……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### RHI 计算热路径性能优化第一差分（2026-10-09，提交 b577afc6）
- **范围与硬约束**：仅改 `include/rhi/compute_shader.h` + `include/rhi/opengl/gl_command.h` 两文件；对外虚接口零变化、GL 行为不变优先（收窄必带回退开关）、不破坏 RHI 抽象，`push_constant_1_N`/批模式/DX12 三队列/GL 单上下文规则不动
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 双目深度相机收尾：EMA 时域平滑 + 纹理常驻 + 启动提速/深度质量（2026-10-09，提交 9dbe1287 → 84b2e1a3）
- **时域 EMA 平滑（第 4 段 dispatch，`2867b774`）**：新增着色器 `k_stereo_ema_glsl`——`final = 0.6·cur + 0.4·hist`，ping-pong 双 r32f 纹理轮换历史；cur/hist 无效（-999 阈值）取 cur 不填洞；`|Δ|>4.0` 直接采纳防运动拖影；**α=0.6 与跳变阈值 4.0 固化在着色器内，无新公有参数**；readback 源改为 EMA 输出，readback……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### DAGTrainer 模型保存「两次保存」重构 + YOLOv8 demo 模型名与预设解耦（2026-10-07）
- **DAGTrainer 模型保存重构**（`src/AI/neural_network/training/dag_trainer.cpp`）：删除训练循环内每 epoch 的无条件模型导出，改为与 `full_trainer` 命名一致的两次保存——`{model_name}_best.{ext}` 最优模型（基准 metric = 该轮 val_loss，无验证结果时回退训练 avg_loss；metric 创新低即用当前权重覆盖导出，受 `cfg.expor……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 「多图不学」定责链闭环 + denom_scope 批级共享分母（2026-10-06，提交 dd2c6699 → f578f8bd）
- **定责结论（apple 741 图 100ep 完整跑 40 观测 + 三套剂量单元测试）**：模型效果按**每图 GT 数**单调恶化（nGT=1 → IoU 0.764 / 2-4 → 0.222 / ≥5 → 0.048 全灭）；**batch 无罪**（batch16 单框照样 0.76+，原前提中 batch=1 与单框图混杂）；**分配器无罪**（`test_assigner_multigt_dose` 15 例：两臂 M_gt 剂量曲线全平、30 ……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CQGLW_TAA + Yolov8Loss 全面针对性测试 + 三修复（2026-10-05 合入，任务全周期 10-04~10-05）
- **测试三件套**（质量门全 PASS，金标独立手算 15+/12+/8+ 处）：
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### YOLOv8 训练：TAA 还原 + CQGLW_TAA 两阶段分配器（新默认，2026-09-26，R5/R6 于 2026-09-28 合入并验收）
- **R1 TAA 还原**：`task_aligned_assigner` 删「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键 → 纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t=soft×w`、box/DFL×w、分母 `num_pos……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### YOLOv8 loss 冻结项（勿再动，2026-09-22 排查教训；⚠ 2026-10-05 勘误见各条）
- **cls 单独 `÷tss`**：仅把 cls 分母改为 `max(Σsoft,1)` 后验证零框（tss≈1 时 cls 梯度放大约 8400×），已回退 `÷na`。**勘误（2026-10-05）**：现行分母口径已由 `neg_cls_denom`/`pos_cls_denom` 两键独立控制——pos 缺省÷max(num_pos,1)（91a1dcb7）、neg 缺省÷max(num_pos,1)（954c691f，0 态可回退÷na）；÷tss 禁……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### GPU 常驻训练性能（P0–N3 + R1–R6，2026-09-22 空闲机墙钟验收）
- **约束**：C1 设备一致性 + C2 最小上下载；批录制 Compute 段禁止 PCIe IO（观测 `flush/dl/wu/up/term_mid` 全 0）；落地三段式训练步、参数梯度批尾读回、批上传窗口、upsample/Detect 半 GPU、关批 drain + Epilogue multi 下载、UAV barrier 缩窄（−68%）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### D5 已修：DX12 池化反向 gather 化 + 门禁开闸（2026-09-22）
- **修法**：`pooling_shader.h` 四个反向着色器改 **gather 式（每输入一线程、无原子）**，first-max 与 CPU 逐位一致；`dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图；`pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**（函数保留，便于日后若再关只改一处）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 神经网络分支架构审查 + 下一步路线图（2026-09-15）
- **当前状态**：单任务 CNN DAG 训练框架（YOLOv8），DAG 构建/算子注册/GPU 加速/训练流水线已完善
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### 灵枢 · 本地 AI 工具示例（2026-12-02~09 全量重构 + 专项二，**已交付**）
- **交付面**：`examples/灵枢` 已由旧「AI 聊天客户端」全删重建为单 exe 多角色本地 AI 工具（target `ling_shu`，产物 `build/bin/<cfg>/灵枢/`）——前端启动器 / `--server` 后端常驻 / 6 业务命令转发 / `--stop` 停机 / `--help`，退出码 0/1/2/3；魔搭模型管理（免鉴权公开 API + 0.4 三层下载完整性）；llama 本地构建链路（`--install llama` 判定表 + GPU 开关 + 产物整批拷 exe 旁 `bin/`）；comm 反哺 `mylib_communication_git` + `mylib_communication_llama` 两独立目标。
- **专项二（2026-12-06~09，T1–T10 全过）**：`http_server::stream_route` 流式响应反哺；GPU 探测公共抽取 `runtime/device/gpu_discovery`（含 `comm::shell()` Windows 首引号剥除缺陷真机修复，显存探测 8151 MiB）；外部内存调控 + 任务 token；KV/上下文预算两键；`/lingshu/v1` 五端点 OpenAI 兼容 API（chat/completions 真流式）；`--run` 改后端 v1 客户端；`--noui` 三别名；网络超时分离反哺（`recv/send_timeout_ms` 拆分）。改动集 ctest 26/26、examples 聚合零新增失败。
- **资源闸门 bug 返工**：见 `docs/compose/plans/2026-12-10-lingshu-resource-gate-bugfix.md`（已定稿待实施）。
- 详见 [examples/灵枢/README.md](examples/灵枢/README.md) 与 [docs/开发手册/examples/灵枢/README.md](docs/开发手册/examples/灵枢/README.md)；完整变更见 CHANGELOG。

### AI Tool 模块（2026-09-19）

新增外部 Python 工具管理框架，为 LLM 提供工具调用能力：

- **工具发现**：扫描 `res/tools/` 下各工具目录，执行 `--requirements` / `--help` 自动获取元信息
- **环境就绪**：自动创建/复用 Python 虚拟环境，安装依赖，全程无需手动干预
- **工具执行**：`ToolExecutor::execute()` 解析 LLM JSON → 匹配工具 → 在对应 venv 中执行 → 返回 JSON 结果
- **uv 自动发现**：通过 `Get-Command` 查找系统 uv，无需手动配置路径
- **中文路径支持**：新增 `comm::shell_w` 宽字符执行，解决 PowerShell 引号嵌套 + 中文路径编码问题

工具编写规则见 [docs/开发手册/ai/tool/02_tool_writing_rules.md](docs/开发手册/ai/tool/02_tool_writing_rules.md)。

### CV GPU 后端强化：DX12 补全 + 大图切分 + 缓存批处理 + 金字塔光流（2026-10-02）
- **R1 DX12 补全**：`compute_optical_flow` / `motion_compensate` / `blend_frames` 补齐 DX12 实现（此前仅 upscale 有 DX12 路径），公共脚手架 `Dx12ComputeFramework`（RAII，三段式提交：上传+UAV 过渡→dispatch→归位+读回）；修复 dispatch 与上传混录同段导致读回垃圾、输入纹理 UAV/SRV 状态不匹配两个继承缺陷 ⇒ **DX……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CV 着色器拆分 + 双目相机 StereoCamera（2026-10-01）
- **GPU 着色器存放重构**：`include/CV/gpu/compute_shaders.h`（原 470 行单一着色器大文件）拆分为 `include/CV/gpu/shaders/` 每着色器一文件（lanczos_upscale / cas_sharpen / optical_flow / motion_compensate / frame_blend，各含 GLSL+HLSL 双变体，`namespace CV::gpu::shaders`）；原文件……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CV 绘图子模块 + save_image 落盘（2026-09-28）
- **`CV::plot` 绘图**：纯面向过程 4 个自由函数——`draw_line_chart`（折线图）/ `draw_confusion_matrix`（混淆矩阵蓝白渐变）/ `draw_dataset_distribution`（标签分布柱状图）/ `draw_charts`（`std::variant` 混合多图拼版，cols 自动 `ceil(sqrt(n))` 网格）；用户只传数据，轴范围/nice 刻度/调色板/图例/计数标注全部自动推导；中文标……（详见 CHANGELOG）
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

### CV ORB 封装优化重构（2026-09-15）
- `CV::algo` ORB 封装重构为可复用检测器并全面增强，支持：
- _历史里程碑，完整变更记录已迁 [CHANGELOG.md](CHANGELOG.md)（唯一详载源）。_

## 快速开始

```bash
# 克隆仓库
git clone <repository-url>
cd My_lib

# 方式一：使用 CMake Preset（推荐）
cmake --preset x64-debug
cmake --build --preset x64-debug

# 方式二：手动配置（有vcpkg时自动使用vcpkg）
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=<vcpkg_root>/scripts/buildsystems/vcpkg.cmake
# 正确写法（必须带 -DCMAKE_TOOLCHAIN_FILE=，不能把路径当位置参数）：
# cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake
# 或直接用 preset：cmake --preset x64-release
cmake --build build

# 方式三：无vcpkg，仅使用系统路径
cmake -B build -S .
cmake --build build
```

## 构建要求

- **编译器**: MSVC 14.44+ / GCC 11+ / Clang 14+
- **CMake**: 3.20 或更高版本
- **C++ 标准**: C++20
- **包管理器**: vcpkg（可选，不传入工具链文件则跳过vcpkg）
- **Python 虚拟环境（YOLOv8 pt 验证工具链）**: `../../python/.venv-12`（Python 3.12.7，uv 创建，阿里云镜像源安装 torch 2.12.0+cu132 + ultralytics 8.4.127），供 `../../python/` 下的 pt 解析/验证/推理工具使用

### Linux 系统依赖

在 Ubuntu/Debian 上构建前，需安装以下系统开发库：

```bash
# 基础构建工具
sudo apt-get install -y build-essential cmake pkg-config

# OpenGL / GLEW / GLFW 依赖
sudo apt-get install -y libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev

# X11 开发库（SDL2、GLFW、OpenCV GTK 后端需要）
sudo apt-get install -y libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev

# Wayland 开发库（SDL2/GLFW Wayland 后端需要）
sudo apt-get install -y libwayland-dev libxkbcommon-dev

# GTK3 开发库（OpenCV highgui 后端需要）
sudo apt-get install -y libgtk-3-dev

# 构建工具（vcpkg 依赖的 autotools）
sudo apt-get install -y autoconf autoconf-archive automake libtool

# Python venv（vcpkg 构建 libsystemd 需要）
sudo apt-get install -y python3-venv python3-dev
```

或使用一键安装命令：

```bash
sudo apt-get install -y build-essential cmake pkg-config \
    libgl-dev libglx-dev libegl-dev libgles-dev libglu1-mesa-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxinerama-dev libxft-dev libxtst-dev \
    libwayland-dev libxkbcommon-dev \
    libgtk-3-dev \
    autoconf autoconf-archive automake libtool \
    python3-venv python3-dev
```

### Linux 构建命令

```bash
# 设置代理（如需要）
export HTTP_PROXY="http://127.0.0.1:26561"
export HTTPS_PROXY="http://127.0.0.1:26561"

# 配置（清单模式 + 测试 + 示例）
cmake -B build-linux -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=~/git/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DVCPKG_INSTALLED_DIR=/tmp/mylib-vcpkg-installed \
    -DMYLIB_VCPKG_MANIFEST_MODE=ON \
    -DMYLIB_BUILD_TESTS=ON \
    -DMYLIB_BUILD_EXAMPLES=ON \
    -DCMAKE_BUILD_TYPE=Debug

# 编译
cmake --build build-linux -j$(nproc)
```

> **注意**：项目路径包含中文字符时，需设置 `-DVCPKG_INSTALLED_DIR` 指向纯 ASCII 路径，避免 meson (Python) 编码错误。

## CMake 构建配置

### vcpkg 集成

项目支持 vcpkg 包管理器的**全局模式**和**清单模式**自动回退：

| 模式 | 触发条件 | 行为 |
|------|----------|------|
| 全局模式 | 默认 | 在 vcpkg `installed/` 中查找已安装的包 |
| 清单模式 | 全局模式找不到依赖时自动触发 | 从 `vcpkg.json` 自动安装缺失包 |
| 无 vcpkg | 未传入 `CMAKE_TOOLCHAIN_FILE` 或 `MYLIB_VCPKG_ROOT` | 直接使用系统路径查找 |

### 依赖查找优先级

```
1. vcpkg 全局安装包 → 2. vcpkg 清单模式 → 3. 系统路径 → 4. 用户自定义变量
```

无 vcpkg 时跳过 1-2，直接使用 3-4。

### CMake Presets

```bash
# 标准构建（自动回退）
cmake --preset x64-debug

# 强制清单模式
cmake --preset x64-debug-manifest
```

| Preset | 说明 |
|--------|------|
| `x64-debug` | x64 Debug，vcpkg 自动回退 |
| `x64-release` | x64 Release，vcpkg 自动回退 |
| `x64-debug-manifest` | x64 Debug，强制 vcpkg 清单模式 |
| `x64-release-manifest` | x64 Release，强制 vcpkg 清单模式 |

### 关键 CMake 变量

| 变量 | 默认值 | 说明 |
|------|--------|------|
| `CMAKE_TOOLCHAIN_FILE` | （空） | vcpkg 工具链文件路径，未设置则跳过 vcpkg |
| `MYLIB_VCPKG_ROOT` | （空） | vcpkg 根目录，自动构建工具链路径 |
| `MYLIB_VCPKG_MANIFEST_MODE` | `AUTO` | vcpkg 清单模式：`AUTO`/`ON`/`OFF` |
| `MYLIB_BUILD_EXAMPLES` | `ON` | 是否构建示例程序 |
| `MYLIB_BUILD_TESTS` | `OFF` | 是否构建测试 |
| `MYLIB_ENABLE_ASAN` | `OFF` | Debug 模式下启用 AddressSanitizer（内存越界检测） |

### 构建目标

通过 umbrella target `mylib` 可一次性构建所有模块：

| 目标 | 说明 | 库类型 |
|------|------|--------|
| `mylib` | 总入口，链接所有子模块 | INTERFACE |
| `mylib_debug` | 调试工具集 | STATIC |
| `mylib_message` | 日志系统 | STATIC |
| `mylib_id` | UID 生成 | HEADER_ONLY |
| `mylib_config` | 配置管理 | STATIC |
| `mylib_file` | 文件操作 | STATIC |
| `mylib_argparse` | 命令行解析 | HEADER_ONLY |
| `mylib_parser` | 文本解析统一模块 | STATIC |
| `mylib_runtime` | 运行时基础设施（线程池 + 内存池 + 设备 + 注册表） | STATIC |
| `mylib_runtime_memory` | 内存池子模块 | STATIC |
| `mylib_runtime_device` | 设备能力检测子模块（CPU/GPU/性能监视） | STATIC |
| `mylib_runtime_registry` | 通用注册表子模块（键值 + 类型注册） | STATIC |
| `mylib_network` | 网络通信 | STATIC |
| `mylib_communication` | IPC/Python/aria2/FFmpeg/Whisper/Docker | STATIC |
| `mylib_communication_adb` | ADB 设备管理 / 屏幕流 / 单指触控 / UI 树（communication/adb 子模块） | STATIC |
| `mylib_ai_client` | LLM 客户端 | STATIC |
| `mylib_ai_neural_network` | 神经网络（布局抽象 + 配置驱动 + 注册根治） | STATIC |
| `mylib_ai_network` | 神经网络框架 | STATIC |
| `mylib_ai_network_gpu` | AI GPU 后端 | STATIC |
| `mylib_CV` | 计算机视觉 | STATIC |
| `mylib_rhi` | 渲染硬件接口 | STATIC |
| `mylib_rhi_dx12` | DX12 后端 | STATIC |
| `mylib_rhi_opengl` | OpenGL 后端 | STATIC |
| `mylib_engine` | 游戏引擎基建（r4 注册表接线 engine_registry + 主循环 engine_loop + r3 ui 画布承接 + r2 上下文宿主层；r1 坐标层仍 header-only；r3 源需 SDL2 门禁；r4 起 DEPENDS +runtime） | STATIC |
| `mylib_UI` | 窗口 UI 核心 | STATIC |
| `mylib_ui_sdl2` | SDL2 UI 适配 | STATIC |
| `mylib_ui_rhi` | RHI UI 适配 | STATIC |
| `mylib_ui_core` | UI 控件体系 | STATIC |
| `mylib_module_loader` | 动态模块加载 | STATIC |
| `mylib_python` | Python 集成 | STATIC |
| `mylib_aria2` | aria2 下载 | STATIC |
| `mylib_ffmpeg` | FFmpeg 处理 | STATIC |
| `mylib_whisper` | Whisper 语音识别 | STATIC |
| `mylib_docker` | Docker IPC：命令透传与容器/镜像/网络封装 | STATIC |

## 模块列表

### 基础模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [message](include/message/README.md) | 日志系统：异步归档、控制台操作、ANSI 颜色、进度条、桌面通知、TensorBoard Logger、{} 格式化输入、scanf 风格类型限定输入、Node 子系统（**仿 ROS 订阅式收发**：同进程共享路由 + 跨进程 Master 订阅注册/发布扇出、RPC 服务、组播发现带订阅表、命名空间隔离、定向组播 `publish_to`，自实现网络库替代 httplib；含 **Python 侧载接入**） | STATIC | [docs](docs/开发手册/message/) |
| [id](include/id/README.md) | 唯一标识符（UID）生成与管理，线程安全 | HEADER_ONLY | — |

### 核心模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [config](include/config/README.md) | JSON 配置管理：单例模式、嵌套键查询、线程安全读写锁 | STATIC | — |
| [parser](include/parser/README.md) | 文本解析统一模块：HTML 解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、命令行参数、JSON、YAML（通用，自研）、标准 ONNX（protobuf）、通用文本流 | STATIC | [docs](docs/development/parser/) |
| [file](include/file/README.md) | 跨平台文件/路径操作，多编码读取（GBK/UTF-8/UTF-16）、目录遍历、文件搜索 | STATIC | — |
| [runtime](include/runtime/) | 运行时基础设施：线程池（动态扩展、任务令牌）+ 内存池（预算控制、BufferPool、Arena、TypedPool）+ **设备能力检测**（CPU 指令集/GPU 可插拔探测/性能监视）+ **通用注册表**（线程安全键值存储 + 类型/工厂注册） | STATIC | [docs](docs/开发手册/runtime/) |
| [module_loader](include/module_loader/README.md) | 动态模块加载、依赖拓扑排序、循环检测、生命周期管理 | STATIC | — |
| [version](include/version.hpp) | 版本号定义 | HEADER_ONLY | — |
| [mylib_modules](include/mylib_modules.h) | 模块列表枚举 | HEADER_ONLY | — |

> **注意**：`thread` 模块已迁移到 `runtime` 模块。原 `#include "thread/pool.hpp"` 通过转发头文件保持向后兼容。

### 通信模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [network](include/network/README.md) | 跨平台 TCP/UDP/HTTP 网络通信，RAII、异步回调、路由匹配、组播发现、HTTP API（客户端/服务器/解析器） | STATIC | [docs](docs/开发手册/network/) |
| [communication](include/communication/README.md) | 进程间通信（IPC）：Python 集成（venv/uv）、aria2 下载（RPC）、FFmpeg 视频音频处理、Whisper 语音识别 | STATIC | — |

### 工具模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [argparse](include/argparse/README.md) | 轻量级命令行参数解析器，类 Python argparse API | HEADER_ONLY | — |
| [communication/adb](include/communication/adb/README.md) | ADB Android 设备管理、screenrecord 屏幕流、单指触控、uiautomator UI 树（零 OpenCV） | STATIC | — |

### AI 模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [AI/client](include/AI/client/README.md) | 统一 LLM 客户端：OpenAI / Anthropic / Ollama / MiMo / LM Studio，流式输出、工具调用、深度思考、SSE 解析器（4 格式自动识别）、LRU+TTL+磁盘持久化缓存、多后端并发池 | STATIC | [docs](docs/ai/client/) |
| [AI/neural_network](include/AI/neural_network/README.md) | 神经网络框架（模块化，配置驱动）：**布局抽象**（`LayoutKind` image/sequence，注册时声明布局，DAG 构建时校验兼容性）；13 种注册算子（Conv2d/BN/Dense/ReLU/Sigmoid/SiLU/MaxPool/AvgPool/Upsample/Concat/C2f/SPPF/DetectHead）+ **融合算子 `conv_bn_silu`**（推理态 conv→bn→silu 单 pass 融合，GPU 已生效）；**DAG 自动推导**（`fuse_conv_bn_silu` pass）+ **路由一致性**（`DAGBuildResult.connections` 保存融合后生效连接）；**注册根治**（`ensure_built_in_registered()` 幂等入口，消除 45+ 处 force_register 冗余）；**CMake 拆分**（`mylib_ai_neural_network` 独立目标）；YoloV8 联合损失（CIoU+BCE+DFL）、DAG 构建器、DAGTrainer（按 connections 拓扑执行前向/反向，检测损失走整批 [B,C,H,W] 一次前向 + 逐样本损失/梯度切片 + 整批一次反向；val/test 评估走 Dataset 基类统一 `indices_by_split` 接口）、TaskAlignedAssigner 目标分配、Optimizer（SGD/Adam/AdamW）、LRScheduler、DataLoader + DetectDataset、InferenceEngine DAG 模式+DFL decode+NMS、**AsyncInferenceEngine 异步流水线**（单 worker 串行 predict + 有界输入队列深度 2 DropOldest + 结果单槽最新覆盖 + AsyncResult frame_id，demo 最新框表模式消费；2026-10-20：**submit_frame 裸帧提交** worker 内 letterbox + **motion_compensator 运动补偿**取结果侧速度×延迟外推框，默认开）、CheckpointIO（JSON/YAML/ONNX）、YOLOv8n/s/m/l/x 预设配置、VersionRouter + V1/V2 Handler；**GPU 权重驻留**（Parameter 版本号置脏、conv2d/dense 权重 GPU 驻留零重传、BN 训练态统计驻留 GPU、SPPF 整链 GPU 驻留前向）；**全算子 GPU 常驻反向**（2026-10-18：R1–R8 补齐 Activation/Dense/ChannelSlice/Concat/ElementwiseAdd/LayoutAdaptor/DetectHead/Attention 的 backward_gpu_tensor 或 backward_gpu_multi_tensor；trainer bwd_gpu_multi 多输出接线 + X1 权威写回；fp16 packed 变体全链 + fp16/32 混合态审计）；**GPU 大图切分保护**（RHI `device_info` 设备限制 + `max_tile_elements()` 16M 兜底）；**显存监控 + GL 错误链路**（`query_vram()`、大缓冲分配落盘、dispatch 错误经 `take_last_error()` 传播） | STATIC | [docs](docs/开发手册/ai/neural_network/) |
| [AI/tts](include/AI/tts/tts_interface.h) | 语音合成接口 | HEADER_ONLY | — |
| [audio](include/audio/README.md) | 工厂模式音频系统：SDL2 后端，多轨道混音，支持 OGG/MP3/FLAC | STATIC | — |

### 计算机视觉模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [CV](include/CV/) | 计算机视觉模块：图像缩放（Lanczos/CAS锐化）、帧插值（光流法）、图像哈希（aHash/dHash/pHash/颜色直方图）、ORB 特征检测与匹配（OrbDetector 复用实例、均匀网格筛选、可选 CLAHE/LSD、BF/Good/FLANN 匹配）、Felzenszwalb 图像分割、绘图子模块（`CV::plot`：折线图/混淆矩阵/标签分布 + 多图拼版，轴范围/刻度/图例自动推导）、stb_image IO（load_image / save_image：png/jpg/bmp 落盘、自动建父目录）、相机采集（RgbCamera / StereoCamera 双目：拼接布局自动判定 + 深度图 GPU compute 四段管线（匹配→左右一致性→EMA 时域平滑，7 张常驻纹理复用）回退 SGBM；打开提速/验收/兜底两处共享同源实现 `camera/camera_backend_utils.h`（`CV::camera_backend`，header-only）——MSMF 提速 env + 启动后端候选 DSHOW→CAP_ANY + 6帧丢2实测帧率 0.8×验收 + 兜底重开，RgbCamera 仍不 set 分辨率/帧率）、屏幕捕获（DXGI Desktop Duplication）、GPU 加速后端（RHI OpenGL/DX12 双后端 5 算子全支持、大图 tile 切分保护、纹理/staging LRU 缓存、插帧批处理、金字塔光流（低分辨率反向流 + FP16 rg16f 链路）、插帧质量补偿（软空洞标记/空洞填充/边缘感知混合）、CAS 锐化 GPU 入口；着色器按文件拆分于 gpu/shaders/） | STATIC | [开发手册](docs/开发手册/cv/) |

### 图形渲染模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [rhi](include/rhi/README.md) | 渲染硬件接口抽象层：OpenGL 4.6 / DirectX 12、**后端显式注册**（唯一入口 `force_register_all()` + `backend_registry::instance()` 首用防御兜底 + `MYLIB_RHI_HAS_*` 全局存在性宏，见「当前要点 · RHI 后端注册机制显式化」）、PBR 材质、场景图、后处理、WebUI（HTTP/WebSocket服务器、WebGL 2.0命令翻译、资源管理）、**调试层**（单一开关 `RHI_DEBUG_ENABLE`，关闭态零成本，见「当前要点 · rhi 调试层复活与日志减负」）、资产加载、字形图集（glyph_atlas）、SDF 圆角矩形/文本渲染、字体 fallback 链 | STATIC | — |

### 游戏引擎模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [engine](include/engine/) | 游戏引擎基建（大前期，r1+r2+r3+r4 已落地）：世界坐标层 `engine::core`（`core/coordinate.h`——全引擎权威约定：右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序；手写 `clip_space{opengl,directx12}` perspective/ortho（GL 深度 -1→1 / DX12 0→1，无全局 GLM 宏）、`look_at`、`euler_yxz_to_matrix`、`unproject`/`unproject_screen`/`screen_to_ray`）；**r2 上下文宿主层 `engine::core::contextHost`**（`core/context_host.h` + `src/engine/context_host.cpp`，静态库 `mylib_engine`——物理上下文池 GL share group / DX12 单 device LUID 归并、逻辑上下文引用计数与乱序析构防御、GL 线程独占违规计数、coexist 共存告警；经 `rhi/context.h` `context_provider` 槽透明接入外部零改动，回滚开关 `MYLIB_RHI_CONTEXT_HOST=0`）；**r3 ui 画布承接 `engine::core::uiCanvasBridge`**（`core/ui_canvas_bridge.h` PIMPL 轻头 + `src/engine/ui_canvas_bridge.cpp`，SDL2 门禁条件编译——引擎绘制经 ui 自绘画布 canvas（模式 A `set_paint`）承接直出，交付=变色渐变三角形 91 帧×60ms 驻留；承接关键：模式 A 不塞 ui 批 ⇒ `end_frame` 早退不覆盖）；**r4 runtime 接线**（`core/engine_registry.h` + `src/engine/engine_registry.cpp`——`register_engine_types()` 幂等权威入口，条目 `engine.context_host`（`contextHostSubsystem` 12/12 方法全量委托）+ `engine.ui_canvas_bridge`（`MYLIB_ENGINE_HAS_UI_BRIDGE` 门禁）+ `register_engine_ecs_types()` ECS 预留占位，`engine.` 前缀防撞、already_exists 归一幂等；`core/engine_loop.h` + `src/engine/engine_loop.cpp`——`engineLoop` 主循环：start/stop 幂等（外部串行口径 + 宿主认领归属）、每帧回调线程池并行、`load_async`/`load_asset_async` 引擎内存令牌记账、不关全局线程池不擅调 `Runtime::init`；DEPENDS +runtime）；r1–r4 全部完成；测试 `tests/engine/test_coordinate.cpp` 12 + `test_context_spike.cpp` 5 + `test_context_host.cpp` 9 + `test_ui_canvas_bridge.cpp` 3 + `test_engine_runtime.cpp` 9 用例（ctest 5/5，exe 输出 `build/tests/{Release,Debug}/engine/`，截图产物 `build/tests/engine/ui_canvas_bridge_shots/` 不入库） | STATIC（`mylib_engine`；coordinate.h 仍 header-only） | [docs](docs/开发手册/engine/) |

### 用户界面模块

| 模块 | 说明 | 库类型 | 文档 |
|------|------|--------|------|
| [UI/Window](include/UI/Window/README.md) | 窗口 UI：23+ 控件、Fluent/Material 主题、SDL2/OpenGL/DX12 后端、多窗口系统、侧边栏、拉伸布局引擎、动画引擎（easing/tween/animation_manager）、console_output 控件（ANSI 色/环形缓冲）、TreeView 控件、Markdown 渲染器、Dock 停靠系统（旧坐标快照 HTML 已移除）、**声明式+无阻塞重构**：主题令牌（theme_tokens，S0）＋声明式地基（`ui_node` IR＋代码内联 DSL＋数据绑定骨架＋声明式编译器，S1）＋声明式布局引擎（约束＋两趟求解 box_solver，S2）＋无阻塞异步（后台调度+回投+主循环去忙等，S3）＋HTML 语义声明＋JS 声明式绑定（与 DSL 同 IR，S4）＋无边框外壳（frameless_window 声明式工厂，S4.5）＋验收修补 T1–T3（声明式 view 视图、sdl2 资源析构安全、`window_ui_demo` 交互式验收程序） | STATIC | [docs](docs/ui/window_ui/) |
| [UI/Terminal](include/UI/Terminal/README.md) | 终端 UI：Canvas 双缓冲差异渲染（逐格 diff + 单次写入 + 无变化零 I/O）+ 屏幕归属协调（多画布叠加处理）、UTF-8/CJK 支持、交互控件（TextInput/Spinner/ListView/TreeView/InteractiveMenu）、OpenCode 主题 | HEADER_ONLY | — |

## 统一错误处理

项目使用 `mylib::result<T, E>` 作为统一错误处理类型，逐步替换 `bool` 返回、异常抛出与自定义 result 结构。

### 已迁移模块

| 模块 | 领域错误类型 | 模块级 result 别名 |
|------|--------------|-------------------|
| [config](include/config/config_error.hpp) | `config::error` | `config_result<T>` |
| [network/platform](include/network/platform_error.hpp) | `network::platform_error` | `platform_result<T>` |
| [AI/network](include/AI/network/core/error.h) | `AI::network::network_error` | `AI::network::result<T>` |
| [AI/client](include/AI/client/client_error.h) | `AI::llm::client_error` | `client_result<T>` |
| [communication](include/communication/communication_error.hpp) | `comm::communication_error` | `comm_result<T>` |

### 使用约定

- 模块在自己的命名空间内定义错误枚举 `E`
- 在同命名空间内重载 `std::string error_message(E)`，供 ADL 自动解析
- 提供 `to_mylib_error(E)` 映射到项目级 `mylib::error_code`
- 状态查询、缓存命中等语义合理的场景保留 `bool` 返回，保持向后兼容

### 示例

```cpp
#include "config/config_error.hpp"
#include "config/config.hpp"

auto result = config::ConfigManager::get_instance().load("res/config.json");
if (result.ok()) {
    // 成功
} else {
    // result.error_string() 通过 ADL 返回中文错误描述
    std::cerr << result.error_string() << "\n";
}
```

## 外部依赖

### 核心依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| fmt | 格式化输出 | 10.0+ |
| nlohmann-json | JSON 解析 | 3.11+ |
| cpp-httplib | HTTP 客户端/服务器 | 0.14+ |
| OpenSSL | HTTPS 支持 | 3.0+ |

### 图形与渲染依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenGL | 图形渲染后端 | rhi/opengl |
| GLEW | OpenGL 扩展加载 | rhi/opengl |
| GLFW | 窗口管理（GLFW 后端） | rhi/glfw |
| GLM | 数学库 | rhi, UI |
| DirectX Headers | DX12 渲染后端 | rhi/directx12 (Windows) |
| OpenCL | GPU 计算 | CV/gpu |

### UI 与媒体依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| SDL2 | 窗口管理、渲染 | UI/Window, rhi/sdl2 |
| SDL2_image | 图像加载 | UI/Window |
| SDL2_ttf | 字体渲染 | UI/Window |
| SDL2_mixer | 音频播放（OGG/MP3/FLAC） | audio |

### AI 与视觉依赖

| 依赖 | 用途 | 模块 |
|------|------|------|
| OpenCV | 图像处理 | CV |
| whisper.cpp | 语音识别 | communication/whisper |

## 项目结构

> 以下目录树基于当前仓库实际结构生成，已排除隐藏文件、只读文件及构建输出目录（`build/`、`build-linux/`）。第三方运行时与资源目录仅展示顶层，具体内容见源码。

```
My_lib/
├── cmake/                          # CMake 模块与构建工具函数
│   ├── DependencyManager.cmake
│   ├── InstallRules.cmake
│   ├── Logging.cmake
│   ├── ModuleHelpers.cmake
│   ├── MylibUtils.cmake
│   ├── Platform.cmake
│   ├── Variables.cmake
│   └── mylib-config.cmake.in
├── docs/                           # 项目文档与开发手册
│   ├── 开发手册/
│   │   ├── ai/                     # AI 模块手册（client / network）
│   │   ├── debug/
│   │   ├── engine/                 # 游戏引擎基建手册（r1 坐标 / r2 上下文宿主 / r3 ui 画布承接 / r4 注册表与主循环）
│   │   ├── message/
│   │   ├── network/
│   │   ├── parser/
│   │   ├── thread/
│   │   └── ui/                     # Window UI 开发手册
│   ├── ai_module_dev_log.md
│   ├── communication_whisper_design.md
│   ├── debug_dev_log.md
│   ├── docker_ipc_design.md
│   ├── message_node_design.md
│   ├── network_module_dev_log.md
│   ├── rhi_dev_log.md
│   ├── vcpkg-linux-setup.md
│   ├── window_ui_dev_log.md
│   └── 项目开发统合文档.md
├── examples/                       # 示例程序
│   ├── ai_cli/                     # AI 命令行示例（前后端职责拆分）
│   ├── docker-helper/              # Docker 容器管理平台示例
│   ├── my-cloud/                   # 私有云系统示例（已搁置）
│   ├── 大庚剑阵/                   # WindowUI(SDL2) 飞剑粒子动画复刻
│   ├── 手机管理/                   # 手机管理 phone（adb 设备列表 / 屏幕流实时显示）
│   ├── 灵枢/                       # 单 exe 多角色本地 AI 工具（前端启动器/后端常驻/业务命令）
│   ├── CMakeLists.txt
│   └── demo_terminal_ui.cpp
├── include/                        # 头文件（混合库：header-only + 编译单元声明）
│   ├── AI/
│   │   ├── client/                 # LLM 统一客户端
│   │   ├── network/                # 神经网络框架（旧分支，已停止维护）
│   │   ├── neural_network/         # 神经网络（新分支，配置驱动）
│   │   ├── inference/              # AI 黑盒推理框架（AI::inference，from()链式API）
│   │   ├── tts/                    # 语音合成接口
│   │   └── README.md
│   ├── audio/                      # 音频系统（SDL2 后端、多轨道混音）
│   ├── communication/              # 进程间通信与外部工具集成（aria2/docker/ffmpeg/python/whisper/adb）
│   ├── config/                     # JSON 配置管理
│   ├── CV/                         # 计算机视觉模块（algo/capture/camera/concepts/gpu/hash/interpolation/io/scaling）
│   ├── debug/                      # 调试工具集与测试框架（debug::test 单元测试框架）
│   ├── engine/                     # 游戏引擎基建（core/coordinate 世界坐标层 header-only + core/context_host 上下文宿主层 + core/ui_canvas_bridge ui 画布承接桥 PIMPL + core/engine_registry 注册表接线 + core/engine_loop 主循环脚手架）
│   ├── file/                       # 跨平台文件/路径操作
│   ├── id/                         # 唯一标识符生成
│   ├── message/                    # 日志/通知/进度条/Node 子系统（api/core/fmt/node）
│   ├── module_loader/              # 动态模块加载
│   ├── mylib/                      # 项目级公共类型（result.hpp 统一错误处理）
│   ├── network/                    # TCP/UDP/HTTP 网络通信（api/ + core/）
│   ├── parser/                     # 文本解析统一模块（argparse/core/html/json/onnx/yaml）
│   ├── rhi/                        # 渲染硬件接口（asset/debug/directx12/glfw/material/opengl/postprocess/scene/sdl2/webui/window）
│   ├── thread/                     # 高性能线程池（已迁移到 runtime，转发头文件）
│   ├── runtime/                    # 运行时基础设施（device/memory/registry + thread_pool/task_token）
│   ├── UI/
│   │   ├── declarative/            # 声明式重构（S0–S4.5）：ui_node IR / DSL / 编译器 / 布局引擎 / 异步 / 语义HTML / JS 绑定 / 无边框外壳
│   │   ├── Terminal/               # 终端 UI
│   │   └── Window/                 # 窗口 UI（adapter/backend/control/core/utils）
│   ├── config.hpp
│   ├── mylib_modules.h
│   ├── stb_image.h
│   ├── stb_truetype.h
│   └── version.hpp
├── res/                            # 资源文件与第三方二进制（bin/dataset/models 等）
├── src/                            # 源文件实现（与 include 模块对应，另含 ai_network/ai_network_gpu/ui_core/ui_rhi/ui_sdl2/rhi_dx12/rhi_opengl）
├── tests/                          # 单元/集成测试（debug::test 框架，按模块分目录）
│   ├── ai/                         # AI 网络/GPU/卷积/YOLOv8/训练/DAG 测试
│   ├── engine/                     # 游戏引擎测试（coordinate 世界坐标层 + context_host/spike 上下文宿主层 + ui_canvas_bridge 画布承接 + engine_runtime 注册表与主循环 r4，exe 输出 build/tests/<配置>/engine）
│   ├── message/                    # 消息系统测试
│   ├── runtime/                    # 运行时/线程池/内存池测试
│   ├── network/                    # 网络库测试
│   ├── communication/              # 通信模块测试
│   ├── parser/                     # 解析器测试
│   ├── ui/                         # UI 模块测试
│   ├── rhi/                        # RHI 渲染后端/WebUI 测试
│   ├── cv/                         # 计算机视觉测试
│   ├── mycloud/                    # my-cloud 私有云系统测试
│   ├── core/                       # 基础模块测试（config/argparse/id/file）
│   ├── misc/                       # 独立测试
│   └── release/                    # 可执行程序输出目录（按模块分子目录）
├── .gitignore
├── CHANGELOG.md
├── CMakeLists.txt
├── CMakePresets.json
├── CONTEXT.md
├── README.md
├── publish.bat
├── vcpkg-configuration.json
├── vcpkg-proxy-env.bat
├── vcpkg-proxy-env.sh
└── vcpkg.json
```

> 各模块的详细文件列表与 API 说明见对应模块目录下的 `README.md`。

## 示例程序

### ai-cli — AI 统一命令行工具

采用**前后端职责划分 + 模块化拆分**架构：`main.cpp` 仅保留前后端区分（`main` / `run_server` / `run_frontend` 分派 + 信号 + 初始化），其余职责拆分为 `src/` 模块文件归档。

**职责划分原则**：前端只负责「读取并向后端发送信息」（提交训练配置、轮询取回展示），前端进程不再自执行系统命令；性能监控从前端进程迁移至服务端。

**模块结构**（`examples/ai_cli/src/`）：
- `src/common/`：平台工具 + 线程安全日志环（`log_ring`）
- `src/server/`：`training_parser`（表驱动解析 + `TrainingState` 状态库）、`training_ipc`（ProcessPipe 拉起 `tools/train_models`）、`vision_ipc`（常驻管理 `tools/vision`）、`sysinfo`（系统性能采集 + 定时缓存）、`server_http`（HTTP 路由 / 模拟 AI / `run_server`）
- `src/frontend/`：前端客户端（只读 + 只发送、`run_frontend`，含 `run_vision_page` 视觉检测子界面）

**后端 API**：`GET /api/sysinfo` 返回服务端每约 1 秒定时缓存的 CPU/内存/GPU/显存，前端轮询取回；各 API 详见 [API 文档](examples/ai_cli/docs/API.md)。

**详细文档：** [ai-cli 示例程序文档](examples/ai_cli/README.md)

### 大庚剑阵 — WindowUI(SDL2) 粒子动画复刻

`examples/大庚剑阵/sword_formation.cpp`：用本库的 WindowUI + SDL2 复刻原 three.js 原型（`index.html`）的「青竹蜂云剑」飞剑粒子群动画，500 把剑、四种阵型（莲花 / 护盾 / 游龙 / 大庚）与全部物理参数一一对齐。

- **交互**：鼠标跟随 + 按住键切阵型、滚轮缩放、滑块增减剑数（50~1200）、ESC 退出；**挂载手势识别（1.14.29）**：ORB 关键点分布规则检索引擎——握拳→剑盾护体、摇滚→大庚剑阵、枪指/剑指→游龙随行、张掌→莲花现世（中位数过滤 → 粗网格聚类 → 指簇/散布/紧凑度三特征 → 规则表模糊打分 → 滞回防抖），手势激活时优先于鼠标控制
- **炫彩剑阵 + 调色盘**：RGB 灯效模式（黄金角分址 + 时间旋转）；HSV 色盘面板自定义剑阵颜色
- **性能架构**：SoA 连续存储 + 无状态 system 管线（formation/steering/projection）+ 软件 framebuffer（CPU 写 RGBA，每帧仅一次纹理上传 + 一次 blit）；均匀空间哈希网格做 O(n) 多邻居分离（鱼群分离）
- **窗口**：走库的高级封装 `declarative::create_frameless_window`
- **构建/运行**：`cmake --build build --config Release --target example_dageng_sword_formation`；构建后自动复制 MSVC 运行时 DLL

详见 [示例 README](examples/大庚剑阵/README.md)。

### my-cloud — 私有云存储系统

> **状态：已搁置**
> 搁置原因：对应功能（私有云存储客户端/服务器、REST API、WebUI 文件管理）尚未完善，Window UI 与 RHI WebUI 后端仍在演进，示例难以保证稳定运行。
> 重新评估条件：待 RHI WebUI 协议层与 Window UI 控件体系稳定、端到端文件上传/下载/预览流程验证通过后再行恢复。

**my-cloud** 是私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含桌面客户端（Window UI）和服务器（WebUI + REST API）。

**详细文档：** [my-cloud 示例程序文档](examples/my-cloud/README.md)

### docker-helper — Docker 容器管理平台

> **定位：** Docker IPC 方向的主力验证示例
>
> **背景：** 项目中所有参与开发的开发者都需要维护 Docker 环境，现有 Docker 管理程序因网络问题难以部署。因此使用本库编译示例程序，提供开箱即用的容器管理方案。

**当前阶段：** 因外部开发交付压力，开发进程延期。已完成后端 API（14 个端点）与 Web 管理界面的基础架构，侧边栏导航等前端交互问题有待后续排查修复。

**未来规划：** 守护进程继续使用 Web 界面，供内网不同计算机远程访问；前端的桌面端考虑引入当前主线之一的 Window UI 框架做验证与示例，提供本地原生操作体验。Web 与 Window UI 互补共存。

**核心功能：** 前后端分离架构（server / frontend 双模式）、HTTP 服务托管 Web 管理界面、RESTful API 驱动（14 个 API 端点）、Docker IPC 客户端封装（`docker_ipc::docker_client`）、线程安全的内存日志环（1000 条上限）、跨平台：Linux 完整实现，Windows 空 API 桩。

**详细文档：** [docker-helper 示例程序文档](examples/docker-helper/README.md)

### 测试程序（按模块分目录组织在 `tests/` 下）

原 `examples/` 中的 51 个测试程序已统一迁移到 `tests/` 目录，并按功能模块分子目录存放（`tests/ai`、`tests/message`、`tests/runtime`、`tests/ui`、`tests/rhi` 等），`examples/` 仅保留真正的示例程序。每个模块子目录均有独立 `CMakeLists.txt`，顶层 `tests/CMakeLists.txt` 统一挂载并注册到 CTest。

启用测试构建：

```bash
# 配置并启用测试
cmake -B build -S . -DMYLIB_BUILD_TESTS=ON

# 一键编译 AI 模块全部测试（test_ai 聚合目标）
cmake --build build --config Debug --target test_ai

# 按测试名称选择性编译单个测试
cmake --build build --config Debug --target test_yolov8

# 运行全部测试
ctest -C Debug --test-dir build --output-on-failure
```

测试可执行程序统一输出至 `tests/release/<模块名>/`（如 `tests/release/ai/test_yolov8.exe`）。

主要测试程序：

| 文件 | 用途 |
|------|------|
| `tests/ai/test_yolov8.cpp` | YOLOv8 GPU 训练完整测试 |
| `tests/ai/test_yolov8_variant.cpp` | YOLOv8 yaml scales 变体加载与构建 |
| `tests/ai/test_model_save.cpp` | 模型保存格式（.pt/.json）测试 |
| `tests/ai/test_inference_framework.cpp` | AI 黑盒推理框架测试（6 项） |
| `tests/ai/test_gpu_backward.cpp` | GPU 反向传播正确性测试 |
| `tests/ai/test_gl_layer_consistency.cpp` | GL vs CPU 逐层一致性对拍 |
| `tests/ai/neural_network/test_yolov8_batch_train.cpp` | YOLOv8 整批 [B,C,H,W] 训练路径测试（Phase4） |
| `tests/cv/`（scaling/hash/interpolation/algo/orb/io） | CV 各子模块测试 |
| `tests/rhi/`（test_rhi_dx12 / test_rhi_vk_* / test_rhi_register_fallback / test_gl_bind_state 等 26 个） | RHI 核心与后端测试；`test_rhi` 自 2026-12-01 起为**聚合构建目标**（STANDARDS §4.6，一键构建本目录全部测试，非可执行测试） |
| `tests/ui/test_terminal_ui.cpp` | 终端 UI 单元测试（40 项） |
| `tests/ui/test_window_ui.cpp` | 窗口 UI 单元测试（91 项） |
| `tests/runtime/`（test_thread / test_device / test_registry） | 线程池 / 设备能力检测 / 注册表测试 |
| `tests/core/`（test_config / test_file / test_id） | 基础模块测试 |
| `tests/message/`（test_message / test_message_comprehensive / test_message_fmt / test_message_node） | 消息系统测试 |
| `tests/network/`（test_network / test_network_api / test_httplib_direct） | 网络通信测试 |
| `tests/communication/`（test_communication / test_python / test_aria2 / test_ffmpeg / test_ffmpeg_error / test_adb / test_whisper） | 通信模块测试 |
| `examples/demo_terminal_ui.cpp` | 终端 UI 可视化演示（示例程序） |

## 技术债务与工程规范

本项目持续进行技术债务清理，保持代码健康和构建效率。

### 统一错误处理

- 统一类型：`mylib::result<T, E>`（定义于 [`include/mylib/result.hpp`](include/mylib/result.hpp)）
- 默认错误码：`mylib::error_code`
- 模块可保留领域错误枚举（如 `AI::network::network_error`、`file::mkdir_error`），通过 `mylib::result<T, 模块错误枚举>` 返回
- 已完成迁移：config、network/platform、AI/network、AI/client、communication（详见上方[已迁移模块表](#已迁移模块)）

### 头文件依赖规范

- 优先使用前置声明替代 `#include`
- 大型类/管理器使用 Pimpl 模式隔离实现细节
- 禁止头文件循环依赖
- 已完成：AI/network `network.h` ↔ `api/api.h`、UI/Window `control.h` ↔ `control/model.h`、RHI `shader_loader` Pimpl 化

### CMake 变量命名

- 统一使用 `MYLIB_*` 前缀
- 当前主构建已无 `MY_*` 混用

### 旧代码归档

- 废弃代码通过 Git tag 归档，不再保留于主分支工作树
- 归档标签：`archive/old-backups-2026-07-02`

## 开发文档

### 项目管理

| 文档 | 说明 |
|------|------|
| [项目上下文](./CONTEXT.md) | 项目状态、开发上下文、当前进度 |
| [变更日志](./CHANGELOG.md) | 详细变更记录（按日期倒序） |
| [项目开发统合文档](./docs/项目开发统合文档.md) | 全局开发规划与技术决策 |
| [AI 模块开发记录](./docs/ai_module_dev_log.md) | AI模块开发进度、阻断性问题、重构计划（整合10个离散文件） |

**YOLOv8 pt 外部验证工具**（位于 `../../python/`，非本仓库源码，依赖 `../../python/.venv-12`）：

| 工具 | 说明 |
|------|------|
| [dump_pt_meta.py](../../python/dump_pt_meta.py) | 解析 YOLOV8PT 自定义格式 pt 文件的魔数/元数据/参数数量/文件大小 |
| [verify_yolov8_pt.py](../../python/verify_yolov8_pt.py) | 按 C++ 自身结构重建参数流，逐层切分验证自洽性 + 参数有效性统计 + 与 ultralytics 结构差异报告 |
| [infer_yolov8n.py](../../python/infer_yolov8n.py) | 用官方 YOLOv8n(COCO) 权重对测试图推理并保存可视化 |

### AI — Client 模块 (`docs/ai/client/`)

LLM 客户端框架（OpenAI / Anthropic / Ollama / MiMo / LM Studio）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/client/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/client/01_architecture_and_design.md) | 四层架构、设计模式、SSE 解析器、依赖图 |
| [02 — 生命周期与状态](docs/ai/client/02_lifecycle_and_state.md) | 客户端创建、连接管理、重连策略 |
| [03 — 核心类型](docs/ai/client/03_api_core_types.md) | `llm_config`、`llm_response`、`llm_error`、`capabilities` |
| [04 — Client 与 Factory](docs/ai/client/04_api_client_factory.md) | 注册式工厂、后端创建、池化 |
| [05 — 后端实现](docs/ai/client/05_api_backends.md) | OpenAI / Anthropic / Ollama / MiMo / LM Studio |
| [06 — 基础设施](docs/ai/client/06_api_infrastructure.md) | `llm_http_client`、`llm_sse_parser`、`llm_cache`、`client_pool` |
| [07 — 高级指南](docs/ai/client/07_advanced_guides.md) | 扩展新后端、缓存策略、多后端并发 |
| [08 — 反模式](docs/ai/client/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### AI — Network 模块 (`docs/ai/network/`)

神经网络计算模块（训练、推理、GPU 加速、兼容层、强化学习）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ai/network/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ai/network/01_architecture_and_design.md) | 五层架构、CPU/GPU 双后端、`result<T>`、数据流向 |
| [02 — 核心类型](docs/ai/network/02_core_types.md) | `tensor_data`、`result<T>`、量化类型、二进制解析器 |
| [03 — 激活与损失](docs/ai/network/03_activate_and_loss.md) | 激活函数、MSE / CrossEntropy / MAE / Huber |
| [04 — 优化器与调度](docs/ai/network/04_optimizer_and_scheduler.md) | SGD / Adam / AdamW、LR Scheduler、梯度裁剪 |
| [05 — 网络层](docs/ai/network/05_layers.md) | 全连接、卷积、池化、批归一化、Dropout |
| [06 — GPU 加速](docs/ai/network/06_gpu_acceleration.md) | GPU 后端、缓冲区、计算着色器、着色器缓存 |
| [07 — 统一 API](docs/ai/network/07_api_layer.md) | `network` / `trainer` / `inference` / `data_loader` / `metrics` |
| [08 — 兼容层](docs/ai/network/08_compatible_layer.md) | `compatible_base`、YOLOv8 / GGUF、GPU dispatch |
| [09 — 强化学习](docs/ai/network/09_reinforcement_learning.md) | `q_learning_agent` 模块类、Q 表、JSON 持久化 |

### Message 模块 (`docs/开发手册/message/`)

消息系统（日志、通知、进度条、TensorBoard、Node 节点通信）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/message/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/message/01_architecture_and_design.md) | 消息系统架构设计 |
| [02 — 生命周期与状态](docs/开发手册/message/02_lifecycle_and_state.md) | 生命周期管理 |
| [03 — 核心抽象](docs/开发手册/message/03_api_core_abstractions.md) | 核心 API 抽象 |
| [04 — 进度条与 TensorBoard](docs/开发手册/message/04_api_progress_and_tensorboard.md) | 进度条与 TensorBoard Logger |
| [05 — 节点子系统](docs/开发手册/message/05_api_node_subsystem.md) | 节点子系统（含 §7.1 仿 ROS 订阅式收发、命名空间、定向组播） |
| [06 — 集成与最佳实践](docs/开发手册/message/06_integration_and_best_practices.md) | 集成指南与最佳实践 |
| [07 — Python 侧载接入](docs/开发手册/message/07_sidecar_python.md) | Python 经组播/订阅网络收发消息（3 条路径 + 可运行脚本） |

### Runtime 模块 (`docs/开发手册/runtime/`)

运行时基础设施（线程池 + 内存池 + 设备能力检测 + 通用注册表）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/开发手册/runtime/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/开发手册/runtime/01_architecture_and_design.md) | 三层架构、模块划分、数据流向 |
| [02 — 内存池 API](docs/开发手册/runtime/02_api_memory.md) | MemoryToken / MemoryAllocator / BufferPool / Arena / TypedPool |
| [03 — 线程池 API](docs/开发手册/runtime/03_api_thread_pool.md) | thread_pool 单例完整接口 |
| [04 — 集成指南](docs/开发手册/runtime/04_integration_guide.md) | 模块依赖、CMake 配置、向后兼容 |
| [05 — 设备能力检测 API](docs/开发手册/runtime/05_api_device.md) | cpu_info / gpu_info / device_info / CpuProbe / GpuProbe / PerformanceMonitor |
| [06 — 通用注册表 API](docs/开发手册/runtime/06_api_registry.md) | RegistryValue / KeyValueRegistry / TypeRegistry / registry() / thread_registry() |

> **注意**：原 `docs/thread/` 文档仍可参考，但推荐使用 `docs/开发手册/runtime/`。

### Debug 模块 (`docs/debug/`)

调试工具集（断言、栈回溯、崩溃安全）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/debug/README.md) | 文档索引、Quick Start、目录结构 |
| [01 — 架构与设计](docs/debug/01_architecture_and_design.md) | 调试工具架构 |
| [02 — API 参考](docs/debug/02_api_reference.md) | 完整 API 参考 |
| [03 — 崩溃安全与 NDEBUG](docs/debug/03_crash_safety_and_ndebug.md) | 崩溃安全机制与 Release 行为 |

### UI — Window 模块 (`docs/ui/window_ui/`)

窗口 UI 框架（SDL2 / RHI 后端、控件体系、主题系统）开发者手册。

| 文档 | 内容概要 |
|------|----------|
| [README](docs/ui/window_ui/README.md) | 文档索引、Quick Start、目录结构、构建配置 |
| [01 — 架构与设计](docs/ui/window_ui/01_architecture_and_design.md) | 窗口适配器架构、核心抽象层、数据流向 |
| [02 — 生命周期与状态](docs/ui/window_ui/02_lifecycle_and_state.md) | 窗口创建、事件循环、资源管理 |
| [03 — 核心抽象](docs/ui/window_ui/03_api_core_abstractions.md) | `ui_renderer`、`ui_context`、`ui_event`、`text_metrics`、`mock_renderer` |
| [04 — 多窗口与控件](docs/ui/window_ui/04_api_multi_window_scene_controls.md) | `window_manager`、`scene`、`control_base`（焦点/遍历）、`control::model` |
| [05 — 内置控件](docs/ui/window_ui/05_api_builtin_controls.md) | 23+ 控件：button、label、text_editor、dropdown、checkbox、sidebar、panel 等 |
| [06 — 主题与后端](docs/ui/window_ui/06_api_theme_adapter_backend.md) | `theme_manager`、`theme_palette`、渲染后端适配 |
| [07 — 高级指南](docs/ui/window_ui/07_advanced_guides.md) | 自定义控件、Mock 渲染器测试、性能优化、i18n |
| [08 — 反模式](docs/ui/window_ui/08_anti_patterns.md) | 常见错误用法与最佳实践 |

### 专题报告与设计文档

| 文档 | 说明 |
|------|------|
| [Window UI 审查报告](docs/window_ui_code_review_2026-06-16.md) | Window UI 代码审查：P0-P3 共 20+ 项问题及修复方案 |
| [Window UI 开发记录](docs/window_ui_dev_log.md) | 整合7个离散文件：审查报告、Phase B崩溃分析、多窗口设计、标题栏依赖、Sidebar/Dock设计、布局引擎、HTML UI Loader |
| [RHI 开发记录](docs/rhi_dev_log.md) | 整合4个离散文件：架构优化（6阶段完成）、渲染层审查、后端整合方案、抽象去后端词汇（9-Step完成） |
| [AI 模块开发记录](docs/ai_module_dev_log.md) | 整合10个离散文件：CLI阻断问题、CLI重构、客户端重构v2、网络重构、API简化、GGUF集成、训练优化、收敛修复 |
| [消息节点设计](docs/message_node_design.md) | 消息节点子系统设计 |

## 开发规范

**权威文件：[STANDARDS.md](STANDARDS.md)。本节只作入口指引，不重复细则，历史表述与 STANDARDS 冲突时一律以 STANDARDS 为准。**

| 主题 | STANDARDS 条款 |
|---|---|
| 命名（蛇形/大驼峰/k 前缀/全大写宏、命名空间主分支::子分支） | §1 |
| 头源分离与目录收敛 | §2 |
| 注释（禁 `**`、反引号、代码围栏、emoji） | §3 |
| 测试（`debug::test`、`test_`/`bench_`、CTest、聚合回归目标） | §4 |
| examples 仅收明确交付产物 | §5 |
| 开发手册 engine 样式与同轮同步 | §6 |
| 提交前自查清单 | §7 |
| 功能复用与反哺 | §8 |
| 根文档职责分工（README/CHANGELOG/CONTEXT/STANDARDS） | §9 |

> 旧表述「全中文注释和命名」与 §1 命名规范相左，已删；标识符按 §1 取蛇形/大驼峰，注释可用中英文混写（§3.1）。

## 项目里程碑

### 当前活跃方向

| 阶段 | 状态 | 说明 |
|------|------|------|
| DX12 二期推理 GPU（T10）+ DEMO-UI 终端入口（D1-v3）（2026-11-21，**已完成、可交付**） | ✅ | T10.2 设备能力/回退语义、T10.3 V3 单帧 GPU 执行器、T10.4 13 键对拍 **4/4** 与 `test_gpu_*` **35 条 / 33·2**（两例 GL 豁免）、两干净窗 bench + 显存三路（4.2×/3.9×）；D1-v3 demo 接真实相机 + 3 帧在途、测试职能迁 tests；plan_hash 台账 `3438dcde6ccf0240`(demo)/`041c8bda42cf7007`(tests --threads 4)；挂账清单见方案 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` §10 |
| 推理并行长程任务 T5 收尾批 + T7 批（2026-11-07 接续会话收口，`3029a6d4` + `11dc0205`） | ✅ | T5：C3 断言收口结果级 + bench `--device rhi` 接线 + v2_interop=0 口径归因 + compute_shader 退出期 0xC0000005 修复 + 手册 D1–D12 清扫（修复审查轮闭环）；T7：run_yolov8 InferRev V1/V2 菜单 + AsyncParallelEngine 错峰派发修复（用户实跑 V2 卡顿改善，吞吐 −2~4% 有条件接受）；错峰派发后两组定向 ctest **15/15 绿**；挂起台账照登（bench 2.5× 正式复测由 T7 承接 R18/R19、−5.1% 挂起、红名单与 C3 遗留两项留专项） |
| 推理 V1/V2 并行 + 算子内并行（T4a–T4d）收尾 | 🔧 | 引擎/决策器/V1 缺省接入已提交（CPU @160 V2/V1 2.883×）；2.5×/单帧正式验收留最终质量轮（DX12 主战场），@160 real V1 修后 −5.1% 挂起，T5（DX12）/T6（GL，挂起）待办 |
| full_trainer 头/源分离 + 训练 val/test 分流 | ✅ | network.h → full_trainer.cpp 迁移；streaming_dataset 头/源分离 + split 字段；NDJSON 自动 7/1/2 分流（seed42）；训练集仅用 train split（val/test 隔离）；val/test 分流评估；1.14.19 |
| YOLOv8 GPU batch>1 训练 | ✅ | DX12/OpenGL 双后端 batch=4 正常收敛，loss 从 22→19.6 趋势向下 |
| DX12 三硬件队列 + 暂存池 | ✅ | RHI v1.4.0：DIRECT/COMPUTE/COPY 队列 + 256MB 有界暂存池 |
| GL 加速链优化 | ✅ | 真 GEMM + Buffer/Descriptor 池 + 命令批处理；GL batch=4 反超 CPU |
| AI 模块 Phase 1 调研 + DX12 路径启用 | ✅ | DX12 批处理悬垂缓冲崩溃已根因修复（1.14.20），`test_gpu_cpu_benchmark_dx12` 2/2 PASSED |

### AI 模块 Phase 1 调研与 DX12 路径启用（2026-09-13）

**调研范围**：新神经网络分支内存泄漏排查 + 旧分支显存管理迁移评估 + DX12 路径启用差距分析。

**已完成修复**：
- **H1**: `compute_context` 析构函数释放 `vram_mon_` 裸指针泄漏
- **H3**: `TensorRouter::store_compute()` 移除双重 CPU 数据存储（内存减半）
- **H4**: Conv2d GPU backward 复用 forward 权重缓存（消除冗余上传）
- **H5**: Conv2d CPU backward 预分配临时缓冲（减少峰值内存）
- **T2-VRAM**: `compute_context_vram.cpp` 接入 DX12 VRAM 查询 + `vram_info.usage_pct`
- **HLSL cbuffer**: 22 个 HLSL shader 统一添加 `register(b0)` + 16 字节对齐填充
- **算子 DX12 分支**: 所有算子添加 DX12 后端 shader 选择逻辑
- **DX12 benchmark**: 新建 `test_gpu_cpu_benchmark_dx12.cpp`

**阻塞问题已根因修复（1.14.20，2026-09-13）—— DX12 批处理悬垂缓冲崩溃**：

原现象为 `test_gpu_cpu_benchmark_dx12` 训练/推理两端必崩（`Access violation - no RTTI data!`，实为 MSVC `std::__non_rtti_object`）。根因不在描述符集 `allocate`，而是：批处理录制模式把**裸 `buffer*`** 快照进延迟执行的 lambda，而神经网络分支的 GPU 缓冲直接创建（**不经任何缓冲池**）、由算子的局部 `GpuTensor` 独占；算子返回后缓冲对象即被销毁，批尾执行 lambda 时 `uav_barrier` 内部的 `dynamic_cast` 打到悬垂内存。

修复：`include/rhi/compute_shader.h` 在批处理快照时以 `shared_ptr` 保活被引用的 storage buffer 至本批执行结束。验证：`test_gpu_cpu_benchmark_dx12` **2/2 PASSED**；GL 侧回归 `test_gpu_cpu_benchmark` **2/2 PASSED**。

**可考量（本次未改动，候选后续项）**：
- `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向而非降级为 `result.error_message`；
- 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景。

**详细报告**: `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`

### 已完成里程碑

| 阶段 | 说明 |
|------|------|
| Robot Control 相机→yolov8-pose 链路提效 + py 红点追踪（2026-12-08~09） | 根因定案 674 片 sendto 占 97.6%→JPEG q90 压缩实测 25–27 fps（C2 协议零改）；去自订阅+depth/image 同频、fps 探针、启动提速（依赖跳过+ready 200ms+--reinstall-deps）、--log-dir 日志落文件、红点 LAB 追踪+"口"字绘制+帧行 l 字段；T5 全量编译 C1–C7 全过、单测 5/5+回归 127/21 绿；方案 `docs/compose/plans/2026-12-08-Robot-Control-相机到yolov8-pose组播链路提效与日志治理.md` |
| Robot Control 包管理启动器 --list/--run + 3D 视图修正（2026-11-29） | 路线 1 串行 T1–T3、T5 每任务实现轮+只读质量轮 + T4 最终质量轮**通过**（Debug+Release 双构建、C3 全证据复跑、C1 归因 0 无法归因）；零库改动（C2），示例侧 package/ 包体系 + 链式启动 + Job Object 生命周期 + 俯视视角；方案 `docs/compose/plans/2026-11-29-robot-control-package-launcher.md` |
| Robot Control 机器人控制系统主程序（2026-11-26~29） | 仿 ROS 三 exe（`rocore`/`sim_robot_node`/`ext_node_demo`）rhi/gl 五区 rviz 式 UI + 跨进程组播 + 模板二进制分片重组（1368 B 口径）；路线 1 串行 T1–T6 + T7 最终质量轮**通过**，ui_rhi 渲染器独立任务路线 2 全闭环；反哺 ui/engine/runtime/message 共 11 项 + 15 本手册页（§4.6 六列全勾）；方案 `docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md` |
| message 节点仿 ROS 订阅式收发 + 隔离增强（2026-11-26） | 同进程共享路由 + 跨进程 Master 订阅注册/异步扇出 + 命名空间/定向组播/组播公告订阅表；`test_message_node` 21/21（含跨进程双向 ack 回环）；Python 侧载手册 07 + 三脚本；方案 `docs/compose/plans/2026-11-26-message-node-subscription-pubsub.md` |
| 线程池 SMT 并行效率与尾部衰减静态归因（2026-11-07） | T1–T5 + 附录 A–E 定稿；bench 实采 32T 扩展比 18.22 = 113.8% 物理核 / 56.9% 线程（δ≈0.76）、并发度 30.05/32；零代码改动 |
| 推理 V1/V2 并行线 T4a–T4d（2026-11-02~05） | V1 行为锚定、InferRev 工厂、V2 并行引擎与异步在途层、算子内多线程内核与宽度决策器、V1 缺省接入；CPU 真实模型 @160 V2/V1 吞吐 2.883× |
| ONNX 协议线 T1–T3（2026-11-01~02） | 自描述 attribute/dims、标准算子图双形态导出、ultralytics 标准图库内直读（真实 yolov8n.onnx 直读出框） |
| GL 加速链 11 任务 | T1-T16 落地 + P0 修复（loss 22.30→7.30） |
| AI 客户端框架 v2 | 5 后端统一 HTTPS、SSE、LRU 缓存、并发池 |
| Window UI 审查修复 | P0-P3 共 20+ 项：布局引擎、Sidebar、控件重构 |
| 终端 UI 重构 | 代码量 -53%，Canvas 差异渲染 |
| debug::test 框架 | 自动注册、断言宏族、崩溃拦截；51 个测试迁移 |
| YOLOv8 功能完善 | 真实数据集训练、推理接口、GPU 后端 |
| GPU 反向传播 | 7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试 |
| 配置驱动数据加载 + 统一推理契约 | DatasetConfig 并入 NetworkConfig.dataset；数据集注册（[type]+fallback 回退）；统一 InferenceResult + 可插拔 PostProcessor 解码器 |
| V3 引擎线 T1–T12（2026-11-13~18） | IR 唯一真源 + 注册表契约、编译管线/ExecPlan、JSON 与标准 ONNX 双前端、参考解释器 + 并行执行器、多任务 IR（cls/reg/kpt 多分支）、train/infer 编译变体、数据层与 target 适配器、七步后处理与 per-stream 时序、**单 ONNX 主路径 + 标注协议（外部可解析）**；T12 验收记录见 [docs/开发手册/ai/neural_network/v3/acceptance.md](./docs/开发手册/ai/neural_network/v3/acceptance.md)；性能门 +0.3%~+2.4% 为用户 2026-11-18 裁定的**已知偏离**（不改阈值/断言） |

## 已知限制与未来扩展

> **Network 统一训练 API 当前限制与规划**

| 维度 | 当前状态 | 未来扩展方向 |
|------|----------|-------------|
| **模型支持** | MLP（ann_network）+ YOLOv8（CNN），从 YAML 加载配置 | Transformer 等更多模型；自定义网络结构注册 |
| **数据集格式** | NDJSON（自动转换为 COCO） | COCO、VOC、YOLO 等格式直接加载 |
| **验证策略** | val split 分流 + 随机抽全量 fallback | mAP 计算、混淆矩阵等评估指标 |
| **GPU 训练** | CPU/DX12/GL 三后端，batch>1 已验证；**fp16 混合精度路线 A+B 已落地**（autocast=1：显存/IO ≈−50%，原生 half 乘步耗时再 −7.6%，demo 默认开）；**全算子 GPU 常驻反向已补齐**（2026-10-18：单输入 backward_gpu_tensor + 多输入 backward_gpu_multi_tensor + trainer bwd_gpu_multi 接线，含 detect_head 三阶段反向与 attention 全链；fp16/32 混合态守卫审计通过）；run_yolov8 混合精度开关（终端 UI，缺省开启） | 多 GPU 数据并行、分布式训练 |
| **模型格式** | ONNX 导出（1.14.18）+ JSON 序列化 | PyTorch 权重转换、TensorRT 加速 |
| **可视化** | BMP 损失曲线 + 标定图 | PNG（OpenCV）、TensorBoard 日志、交互式可视化 |

## 许可证

本项目采用 MIT 许可证，详见 [LICENSE](LICENSE) 文件。
