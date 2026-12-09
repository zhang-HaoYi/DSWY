# MyLib

一个综合性的 C++ 实用工具库，提供丰富的跨平台功能模块。

**版本**: 1.14.35
**更新日期**: 2026-11-06
**C++ 标准**: C++20
**构建系统**: CMake 3.20+

最新变更请查看 [CHANGELOG.md](CHANGELOG.md)（当前版本 1.14.35）。

**开发规范（命名 / 文件编排 / 注释 / 测试 / examples 交付 / 开发手册）见 [STANDARDS.md](STANDARDS.md)——新增与变更代码必须遵守，历史存量按其 §0 渐进整改。**

## 当前要点

### Robot Control 相机→yolov8-pose 链路提效与日志治理 + py 侧红点追踪（2026-12-08~09，T1–T15 + 还债 + T5 全过，**已交付**）
- **交付面**：① 根因定量——分段插桩坐实 image 每帧 921600 B 切 674 片、674 次 sendto = 67 ms（占 publish 97.6%），与订阅方/缓冲/拷贝无关（T11 否证 SO_SNDBUF、T14 分段实测）；② 按用户裁定用 image JPEG q90 压缩（640×480 与 depth 逐像素对齐不变、codec 字段 0=raw/1=jpeg、payload 头 5→6 u32、MLFG 协议本体零改动），实测 **image 25–27 fps 达标**；③ 永久去掉相机内 4 个自订阅探针 + 3 个 discovery socket，RX 取证改 transport stats + 外部探针；④ depth 与 image 由 `image_rate_hz` 同频（默认 27，`--rate` 别名，cloud 独立并钳制）；⑤ `camera_fps_probe` 独立 fps 探针（request 链式拉起相机 --quiet）；⑥ 启动提速：探测④ uv pip list 输出复用比对 requirements + uv pip check + `--reinstall-deps`，ready 窗口 1500→200 ms；⑦ `--log-dir` 子进程日志落文件（默认 CREATE_NEW_CONSOLE 不回归）；⑧ py 侧红点追踪——LAB a 通道阈值 + 开运算 + 连通域（相对面积/跨度 + 填充率，跨分辨率自适应），抗过曝/抗阳光大红域，"口"字靶框绘制，帧行 `l:{p,k}` 每帧发布；⑨ 手册（09/05）+ README 同步、`set_multicast_interface` 单测 5/5。
- **关键验证**：T5 最终质量轮 7 个 exe 全量编译 exit 0、C1–C7 逐条过、回归 test_udp_mcast_transport 5/5 + fragment 127 + message_node 21 全绿、端到端 25–27 fps 用户亲自确认；红点原图复验质心 (157.8,129.7) 命中真光斑（修复前误选墙上噪点 (72.5,131.9)），11 项合成图回归全过、检测 ~2 ms/帧。**非阻断遗留**：嘈杂背景（多候选面积相近 + 边缘噪声）红点仍有误检，干净场景正常，留接续会话优化。方案 `docs/compose/plans/2026-12-08-Robot-Control-相机到yolov8-pose组播链路提效与日志治理.md`。

### Robot Control 专项 2.5：python 侧 yolov8-pose 魔改模型联动（2026-12-06~07，T1–T5 全过，**已交付**）
- **交付面**：三块收口——① `examples/python_sidecar` 5 文件迁入新建交付物集 `examples/Robot Control Python Node/python_sidecar/`，`examples/Robot Control/CMakeLists.txt` 复制块改源路径，`yolov8-pose` 用 `GLOB_RECURSE CONFIGURE_DEPENDS` 逐文件复制（滤 `__pycache__`），产物落 `build/bin/<cfg>/Robot Control/package/` 不变；② `res/bin/UV` 整目录 POST_BUILD 复制到 `bin/UV/{uv.exe,uvx.exe}`，uv 查找链（`src/communication/python/uv.cpp:40-44`、`src/AI/tool/venv.cpp:20-42`）新增 exe 旁 `bin/UV/uv.exe` 候选置于 `Get-Command` 之前，PATH 失明下仍可发现（不修环境变量尾部 LF 根因）；③ 把 `E:\文档\work_space\python\除草机-框选-关键点模型` 的本地改版 yolo 包最小集（third_party/ultralytics 350 文件 + src 7 py + infer/realtime + configs + runs/2026-11-90 权重）复制为 `examples/Robot Control Python Node/yolov8-pose/`，新增 `node_main.py`（约 560 行：MLFG 32B 大端头重组 + FNV-1a topic_hash + 500ms 超时 + depth 权威尺寸按 camera_info 比例换算的 3D 门控 + 复用 realtime 管线 + rtv2.0 经 POST /msg 发布 + cv2 双窗口）；`config/robot_control.json` 与两相机节点新增 1Hz `camera_info` 话题供 python 订阅缓存。
- **关键验证**：路线 1 全门禁通过——T1/T3 质量轮通过；T4 质量轮发现并修复致命启动崩溃（`MulticastFrameSource` 补 `__enter__`/`__exit__` 对齐 realtime.py:496-501）后修复审查通过；T5 最终质量轮：三目标 Release 构建成功、node_main.py 源==包 SHA256 一致（修复已同步）、PATH 失明探针命中 exe 旁 uv 0.7.6、`test_python.exe` EXIT=0、Python 单元 6/6（MLFG/CRC/500ms/比例换算/深度 resize/stride 不盲信）、装包后真实 torch2.9.1+cu128 CUDA 前向 PASS、`rocore --run yolov8-pose --smoke120` EXIT=0 且 node READY>1500ms（崩溃未复现）、GUI 60.4fps、进程内组播分片重组+内参换算分段证据 PASS、基线 diff 干净、STANDARDS §7 全过。方案 `docs/compose/plans/2026-12-06-Robot-Control-python侧yolov8-pose魔改模型联动.md`，检查点 `docs/compose/checkpoints/s-44fa8b5bcb/`（本会话 s-dbbaac550c 经 handoff 合并）。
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
- **plan_hash 台账**：demo `budget=32` ⇒ **`3438dcde6ccf0240`**；tests 侧 `--threads 4` ⇒ **`041c8bda42cf7007`**（`test_v3_acceptance` ALL PASSED）。
- **性能与显存**：两干净窗 W2/W3（电源 100% Turbo、`build_procs=none`、300 s 冷却）V1/V2 的 GPU 相对 CPU 已落盘（V1 real 1.52–1.82×、V1 latency `e2e_p50` 0.519–0.625×、V2 real 0.54–0.70×）；V3 臂缺 bench 口径（挂账 §10-10）。显存三路：单帧 +32.88 MB / 两帧 77.40 MB、释放不回落，几何倍率 **4.2× / 3.9×**。
- **遗留**：挂账 9/10/11（GL 两例定性、bench 补 V3 GPU 臂、`[BENCH-ENV]` 补电源与真实 UMD）、无 DX12 机器 skip(77) 未真机验证、GLSL→HLSL 翻译器**完全挂起**；逐项见 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` §10。

### 推理并行长程任务 T5 收尾批 + T7 批（2026-11-07 接续会话收口，已提交 `3029a6d4` + `11dc0205`）
- **接续基线**：基于 `00c88734` 的两笔提交——`3029a6d4`（T5 收尾批，11 路径）+ `11dc0205`（T7 批，9 路径）。
- **T5 收尾批（`3029a6d4`，11 路径）**：① C3 断言按 R15③/R17④ 收口结果级（recognizer 只留 NaN 门、bench parity 改 boxes_equal 结果级，tp/lat/R10/R11 阈值全未动）；② 归因发现 bench `--device rhi` **从未接线**（历史「DX12 读数」实为 CPU @640，2307ms≈CPU 2637ms；用户观察 0.2s/框=DX12 真值、24fps=相机刷新）→ 接线落地（两臂 set_device(RHI)+逐臂 device 自证+设备不一致即测量无效门）；③ v2_interop=0 归因=official 图近链式无 fan-out 的计数口径，非故障；④ compute_shader.h 退出期 0xC0000005 修复（根因 MSVC 主线程 thread_local 析构早于 atexit → ~compute_context→shutdown→local_binding_table().erase 访死表；析构路径 shutdown(false) 不取本线程 TLS、表存储原样零泄漏、不自制线程池不碰 runtime；7 场景 exit 0、RHI VERDICT 正常产出）；⑤ 手册 D1–D12 清扫（行号 26+3 处、buffer_pool epoch 章、dx12_context T5 三处、C3 口径句；strict 引用 102→137 全过 0 残留）——全部经修复审查轮闭环。
- **T7 批（`11dc0205`，9 路径）**：① run_yolov8 菜单第 9 项可选 InferRev V1/V2（缺省 V1、rev 只经引擎初始化参数、C2 零键零宏）、DemoAsyncLayer 适配（V2 走 AsyncParallelEngine、无运动补偿 WARN、V2×GL 显式拒绝）、滚动性能统计（rev 标签+平均/最新帧耗时+等效 FPS）；V1 路径逐字不变（diff 恰 2 处机械替换）；② 用户实跑：V2 ≈447–504ms/5–9FPS、V1 ≈299ms/5.5FPS，观感「3 帧流畅→大卡顿」；③ 载体错峰派发修复（根因：AsyncParallelEngine 3 执行槽 0 排队缓冲令牌环，相机节拍下相位聚簇、3 连发+296–401ms 空窗、73% 丢弃；修复=派发间隔下限滚动 EMA(service)/max_inflight + bootstrap 450ms 先验 + 条件变量事件驱动；探针 max gap 433→189–289ms、间隔≈150ms、C4 全不变量保持、test_async_parallel 9/9 含新 T9 时间线用例）；④ 吞吐稳态 −2~4%（≤0.25fps）用户裁定**有条件接受**不回滚、bootstrap 先验保留；2 minor（async_parallel_engine.md:18 TOC 锚、§8 措辞）留档不修。
- **挂起/遗留台账（照登）**：性能模块（bench 2.5× 正式复测）挂起由 T7 承接（方案 R18/R19）；C1 遥测=结构性证明；640 采样不跑；ctest 维持对应集；−5.1% 挂起；红名单（基线 4 复现+test_onnx_standard_export 绿+新红 test_rhi_dx12 HLSL X3000/test_gpu_cpu_benchmark NDJSON 留档不修、**test_ultralytics_recognizer raw_diff 因 C3 收口转绿**、3 个编译失败旧目标只报告不修）；C3 遗留两项（confidence 单列探针、gemm 余数 FMA 化）留专项；F1/F2/F3（T7 质量轮备注）留档；真实负载 V2 时间线取证未做（用户实跑验证由用户执行）。
- **最终验证门（2026-11-07 收尾轮，错峰派发 `11dc0205` 后补跑）**：两组定向 ctest 全绿——RHI/GPU 6 目标（test_v2_dx12_parallel / test_gpu_detect_head / test_gpu_batch_recording / test_rhi_deferred_submit_dx12 / test_rhi_deferred_submit_gl / test_dx12_buffer_pool）**6/6 Passed**；推理 9 目标（test_ultralytics_recognizer / test_parallel_inference / test_async_inference / test_async_parallel / test_intra_op_parallel / test_intraop_scheduler / test_inference / bench_inference_v1v2_smoke / bench_inference_v1v2_real_smoke）**9/9 Passed**，合计 15/15、0 失败。

### 线程池 SMT 并行效率与尾部衰减静态归因（2026-11-07，静态定稿）
- **交付**：`docs/compose/plans/2026-11-06-线程池-SMT-并行效率与尾部衰减静态归因.md` —— T1–T5 每任务实现轮+质量轮、最终质量轮全过；§2.1 实采基线 + 附录 A–E；三量分列（SMT 效率 / p95-p99 尾部 / 臂间 −5.1%），**纯静态归因、零代码改动、不构建不跑 ctest**。
- **2026-11-07 bench 实采**（AMD Ryzen 9 9955HX 16C32T，空机窗口，`bench_thread_pool.exe` 未重建，HEAD `d3315a63`）：32T 扩展比 **18.22** = **113.8% 物理核 / 56.9% 每线程**（δ≈0.76）、平均并发度 **30.05/32**、前 16 任务落 16 个互异物理核 + 17–32 为 SMT 兄弟；5 轮满载无停摆、仅最后 ~1–2 ms 衰减；off 臂并行墙钟不劣于 on（配对 +0.51% 噪声内）——32T 损失来自兄弟统一降速（核当量≈1.14），非慢块拖尾/主 LP 空转；−5.1% 归窗口/布局待复采。

### 推理 V1/V2 并行线 T4a–T4d：V2 并行引擎、算子内并行决策器与 V1 缺省接入（2026-11-02~11-05，已提交）
- **T4a V1 定锚 + V2 并行引擎（`138923de`）**：V1 按行为锚定定为语义基线，三处强制同步锚点不动（逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码）；新增 `IInferenceEngine` 抽象 + `InferRev` 工厂（rev 只经引擎初始化参数传入、缺省 V1，不入 NetworkConfig/配置文件/CMake 宏）+ **V2 `ParallelInferenceEngine`**（单引擎单算子集单权重，帧间流水线推进，每算子使用守卫 + 输出句柄交接，帧内 inter-op + 每帧一次批提交）+ **`AsyncParallelEngine` 异步在途层**（缺省 3 帧在途、可配、保序交付、满队列丢最旧并计 dropped；V2 声明并发预测走专用帧线程，V1 压回池任务单发）+ 基准 `bench_inference_v1v2`（同进程两臂、打印适配器与 DX 调试层状态）。
- **T4b 算子内多线程内核（`911b6717`）**：`core/intraop_parallel` 块执行器 + conv2d/pooling/concat 三算子分块并行内核（并发安全靠每算子使用守卫），起步用静态阈值（conv2d 256 列 / pooling 2048 元素 / concat 16384 元素）。
- **T4c 并行宽度决策器（`eb0b85f8`）**：新增 `core/intraop_scheduler`（decide/run/note 三件套）统一取代三处静态阈值——四滑窗负载、每块最少工作量（grain）、单线程探针 + 实测加速比闸门（kMinSpeedup=1.25）、冷启动保护、关闭态每 256 次再探索；V2 引擎注入帧上下文（在途帧 + 就绪节点）；拒绝分支连 gemm_mt 一起关。
- **T4d V1 缺省接入 + 池内闸门修正（`6d17b484` + `8b90b68e`）**：V1 生产 predict 路径缺省吃算子内并行（入口设线程局部 hint=hardware_concurrency、宽度由决策器裁剪，`inference_engine.cpp` 仅 2 hunk 6+/6−、总行数 610 不变、三锚点逐行不动），同步/异步两路径实测吃到（新增 T8/T9/T6 用例）；修复批把池内第一道闸回原单线程路径（`nominal_width_context` 不得绕过负载/grain/加速比闸门，池内并行执行不可用即回原串行路径），2 个测试断言跟随意图改写、6 篇手册同步。范围边界：predict_batch / predict_batch_with_config / detect 不在 hint 作用域内，仍为旧行为。
- **一致性口径（C3 结果级收口）**：V1/V2 判「框集合一致 + box/conf ≤1e-5」（实测 box 最大差 ≤1.788e-07、@320 逐位对拍 memcmp 0.000）；真实图原始张量差 1.6~5.5e-5 定性为两臂块划分不一致时 gemm N 余数标量路径（两次舍入）与微核 FMA 链（一次收缩）的固有 ULP 差（两臂等宽恒 0.000e+00、`MYLIB_GEMM_MT=0` 读数不变）；用户裁定不改 gemm，缺陷已登记 CONTEXT 已知问题。
- **关键实测**（AMD Ryzen 9 9955HX 16C32T，CPU 档，真实 yolov8n，2026-11-02）：@160 在途 3 real 档 V1 5.97 fps → V2 17.23 fps = **2.883×**（≥2.5 目标，逐轮 2.882/2.881/2.885；官方直出 2.878×、@640 2.486×）；单帧 @160 在途 1：V1 167.08 ms → V2 174.13 ms（V2 慢 4.2%，`--intraop 1` 复测 1.001，差额全部来自算子内并行的池提交开销）；CPU 绝对性能属既定（@640 约 2637 ms/帧）。
- **测试与手册**：新增 `test_parallel_inference` 9 + `test_async_parallel` 8 + `test_intra_op_parallel` 5 + `test_intraop_scheduler` 9 + `test_async_inference` 15（原 14 + T4d 1），V1 既有 `test_inference` 17 断言不放宽；手册同步 `docs/开发手册/ai/neural_network/`（inference 四篇、core 三篇、operators 三篇、runtime 两篇）。
- **挂账**：2.5× 与单帧延迟的正式验收留最终质量轮（DX12 主战场，须同调试层状态两臂）；@160 real 档 V1 修后背靠背 A/B 吞吐 0.949（−5.1%）挂起（p50 +1.27% 带内、latency 档与 @320 四项全带内），用户裁定不再复采、留最终质量轮或专项处置；T5（DX12 调试层探测 + 同状态两臂断言）未实施，T6（GL 显存口径/池加锁/V2 显式退化）挂起；全量最终质量轮未做。

### runtime 线程池全大核计算位图 + 物理核优先定向投递（2026-11-04，提交 98a5c65）
- **硬件能力查询**：新增 `runtime::device::cpu_topology`（`include/runtime/device/cpu_topology.hpp` + `src/runtime/device/cpu_topology.cpp`）——LP→物理核映射、处理器组、NUMA 节点、`EfficiencyClass`、异构判定，`logical_thread_count()` 作为全库单源头（Windows 走 `GetLogicalProcessorInformationEx`）；顺修 Linux `physical_cores` 恒 1 的解析 bug，`cpu_info` 同步接入。
- **计算位图与亲和性**：`thread_pool` 新增公开只读 `compute_bitmap`（`lp_class` 异构字段 + `lp_order` 物理核优先序，16C32T = 0,2,…,30,1,3,…,31）；`init` 末尾 `enable_affinity=true`、主核心上限按计算位图夹紧、`max` 按夹紧后 core 推导；核心线程经 `SetThreadGroupAffinity` 单 LP 绑定；单线程绑定失败重试 3 次后整机回退（位图清零 + 已绑定线程复位全核），不因亲和性拒服务。
- **三态槽分层定向投递**：单个原子任务槽按 `core_load==0 → ==1 → 溢出/扩容` 三态分层定向，优先落到空闲物理核；旧共享队列路径完整保留为退化路径（绑定不可用或被禁时逐位回退）。
- **诊断与开关**：每任务日志默认关闭（`MYLIB_THREAD_POOL_LOG` 打开）；`dispatch_stats()` 为诊断 API；`MYLIB_POOL_FORCE_TOPOLOGY` / `MYLIB_POOL_FORCE_BIND_FAIL` 为仅测试钩子。
- **基准与测试**：新增 `bench_thread_pool`（四场景 + 停摆探针 + ABBA 配对）与 `test_cpu_topology` / `test_thread_pool_affinity` / `test_thread_pool_dispatch`，并修复 `test_runtime_integration`；10 个相关目标构建 exit 0、ctest 9/9 绿。
- **关键实测**（本机 AMD Ryzen 9 9955HX，16C32T）：`lp_order`=0,2,…,30,1,3,…,31；提交序前 16 任务落 16 个不同物理核、17–32 为 SMT 兄弟；32 任务闭环 tier1=16 / tier2=16 / overflow=0；忙池 1e6 提交 84.8–91.3 ns/任务；同二进制 ABBA 10 对配对差 ①仅提交吞吐 +5.57%、①端到端 +3.33%、②提交延迟 −5.27%（on 更优）、③并行墙钟 +2.53%（门限 4.70%，剔除异态对后 +2.67%/门限 2.94%）、④前 16 任务不同物理核 16 vs 6 —— **无劣化项**；关闭期并发提交（6 线程持续提交 + 关池）20/20 绿。
- **手册**：`docs/开发手册/runtime/03_api_thread_pool.md` 重写、`05_api_device.md` 补拓扑、`01_architecture_and_design.md` 架构接线、`runtime/README.md` 升 v1.2.0、`thread/03_api_thread_pool.md` 加迁移横幅。
- **挂账**：T0 基线冻结遗留 LAN-1（~30ms 慢轮）未闭合、LAN-2/3/4/6/7/8 口径与探针分辨力待办；**最终质量轮经用户裁定跳过**（以相关目标构建 + ctest 替代）；未做全量构建；非 Windows / >64 LP / 异构机未验证；`temp_workers_` 只增不减；`dispatch_stats()` 为诊断 API 非稳定契约、两个 `MYLIB_POOL_*` 为仅测试钩子。

### ONNX 协议线 T1–T3 + T0 收尾：自描述、双形态导出与 ultralytics 标准图直读（2026-11-01~11-02，已提交）
- **T1 自描述补全与库内重建（`70174d23` + `d432617d` + `80da40bf`）**：新增 `versioning/onnx/onnx_selfdesc`（属性映射表覆盖 builtin_registry 全部可导出算子、属性采集以活算子为准、图输入输出维度逐节点传播）+ `onnx_network_config::load_network_config_from_onnx()`（demo 内联重建逻辑下沉为库内公共入口，单 onnx 不再依赖外部 `_config.json`）；`save_onnx` 逐节点写 attribute、graph.input/output 带 dims 与 elem_type、metadata 补 `mylib_graph_form`/`mylib_attr_schema` 等键；顺修 parser FLOAT 属性 wire type（旧实现按 1 判定会静默丢弃标准 FLOAT 属性）并把 attribute_type 枚举对齐官方 onnx.proto 数值；新增 `test_onnx_format` 7 用例 + `test_checkpoint` 2 用例。
- **T2 标准算子图双形态导出（`5fd9bc26` + `681dfd3a`）**：新增 `versioning/onnx/graph_ir`（标准算子图 IR + 内部⇄标准算子映射表 + BN 恒等化/权重重排/DFL 锚点共享件）与 `standard_exporter`（c2f/sppf/detect_head/conv_bn_silu 展开标准子图），`checkpoint_io::save_onnx` 双形态出口：融合图逐字节不变、标准图另落 `<base>_standard.onnx`（metadata `mylib_standard_form` 交叉引用）；detect_head 按官方语义展开后与仓内真实 yolov8n.onnx 节点直方图逐项相等，参数量 3,173,088 = 源 3,151,904 + 恒等 BN 21,184；`test_onnx_standard_export` 6 用例。
- **T3 ultralytics 识别器（`814eb313`）**：新增 `versioning/onnx/ultralytics_recognizer`，按映射表反向识别 c2f/sppf/detect_head/conv_bn_silu/concat/upsample，标准图直读进内部融合 DAG（BN 恒等化、DFL 表达识别后丢弃、bottom-up 跳连由图边还原、卷积 OIHW→[O,I*K*K]）；公共入口 `load_ultralytics_onnx` / `apply_recognized_weights` / `save_recognized_onnx`，失败给 9 态 `recognizer_status` + 未识别节点清单，不静默降级；`test_ultralytics_recognizer` 5 用例（真实 yolov8n.onnx 直读→建网→predict 出框，与离线脚本产物两臂 raw/逐框 ≤1e-5）。
- **T0 收尾与资产口径（`8ed44e81` / `aa37e587` / `fddef520`→`5cf9bedb`）**：yolov8 demo 官方 onnx 直读回退入库并修临时文件三隐患；测试资产缺失统一 CTest `SKIP_RETURN_CODE` 绿灯 + `MYLIB_REQUIRE_ASSETS` 严格模式；真实模型资产口径对齐（yolov8n-office-old 配对产物为回归对照档、office 官方直出为主档）。
- **手册**：新增 `versioning/onnx/{onnx_selfdesc,onnx_network_config,onnx_recognizer}.md`，`versioning/checkpoint_io.md`/`onnx_export.md`/`ultralytics_model_loading.md`（§10 库内直读）同步，ai README 索引重盘。

### 智能体预设框架 AI/agent T1–T9 收口（2026-10-31，已提交）
- **模块本体**：新子模块 `AI/agent`（静态库 `mylib_ai_agent`，`include/AI/agent` 六头 + `src/AI/agent` 七源，命名空间 `AI::agent`）——自流转长跑智能体预设框架：预设装载（exe 目录 `config/character setting.md` + `rule.md` + `example.md`，缺失兜底）→ 上下文装配（渲染逐字节确定性、工具文本按名排序）→ 主 LLM 调用（失败指数退避）→ 双协议输出解析（标记协议为主、JSON 封底，皆败按空输出续转）→ 内嵌/脚本工具执行 → **原始事实与摘要双通道回灌**（[工具结果]/[外援回复] 原始事实 + [记忆] 摘要）→ 无条件轮转；唯一退出 = 宿主 `stop()`（轮次边界生效）或模型侧硬错故障停（LLM 退避耗尽 / 空摘要重试 3 次耗尽）；单工作线程 + 无界输入队列；主/外援双 `llm_client` 实例（外援可空，未配置一次性 `_war`）；工具块一次流转上限 2、超限强制收束；sleep 内嵌工具自控速（上限钳制）。
- **AI::tool 内嵌通道**：`EmbeddedTool` C++ 内嵌工具（与脚本工具并列、同返回形状）+ `ToolExecutor` 只读清单访问器 + 接受已初始化列表的构造重载（框架构造期 `init_tool_list` 恰一次、全程不重扫）；脚本工具路径零行为变更。
- **五个内嵌工具 + 感知 CV 隔离**：`user_profile` / `task_list` / `focus_window` / `screen_capture` / `sleep`；感知走 `screen_grabber` / `foreground_prober` 纯抽象，默认适配器单文件 `perception_cv.cpp` 隔离 CV 依赖（focus 默认空 + 一次性 `_war`）；screen_capture 图像经 image part 传输、base64 不进文本。
- **T8 构建接入 + demo**：`src/AI/agent/CMakeLists.txt`（条件依赖 CV）+ 根伞状目标 `mylib` 补 `mylib_ai_agent`（顺带补 `mylib_ai_tool`）+ InstallRules 导出集 + `mylib_modules.h` 登记；`examples/智能体陪伴/` 控制台 demo（stdin 插话、每轮回调打印，`MYLIB_BUILD_EXAMPLES` 默认 ON）。
- **T9 测试与回归**：`tests/ai/agent/` 全绿——`test_ai_agent` **31 用例 [PASSED]** + `test_ai_agent_bridge` **1 用例 [PASSED]**（FakeClient 注入驱动 agent_loop，覆盖渲染确定性 / 脏输出矩阵 / 工具块上限 / 摘要重试→故障停 / 双通道同渲染 / 记忆滚动 / stop 边界 / 桥接文件唯一性 / min_interval 与 sleep 夹取 / 外援语义 / bat 脚本工具端到端 / 图像 part）；回归 `test_ai_tool` **10** / `test_ai_tool_init` **5** 全绿；库源码零改动。
- **手册 + 流程**：`docs/开发手册/ai/agent/` 全套八份（README、01_architecture、preset、context_builder、output_parser、perception、embedded_tools、agent）+ `docs/开发手册/ai/tool/03_embedded_tools.md`；T1–T8 每任务「实现轮 + 只读质量轮」全 PASS，T9 实现轮 PASS，**两级质量轮（T9 + 最终）经用户裁定（2026-10-31）免做**，以文档更新直接收尾。
- **挂账**：py 格式脚本工具 agent 端到端未跑（执行链路已由 bat 用例端到端覆盖）、sleep 默认上限 60000 未做 60 秒实测（注入 cap=100 验证夹取语义）、默认 focus_window 一次性 `_war` 未单测；另有一份内容级 P2 台账（T4–T7 手册措辞、demo `clip()` substr 按字节截断破坏 UTF-8、mylib_office 残留三处）留后续批次处理。

### CQGLW_TAA behavior_rev 版本锚 + 配置键表归位（2026-10-25，已提交）
- **动机**：模型 config 只记「用户显式写的那几个键」（外部官方模型 `loss.params` 甚至全空），其余全靠库当下默认值——默认一改，同一模型文件的行为就**静默变了**。`behavior_rev` 给「没说的地方用哪套默认」钉版本号：缺省 `"V1"` = 2026-10-19 R-Geo 定稿默认（冻结，**不得改成缺省最新**）；`"V2"` 空占位与 V1 逐值相同（当前代码下两 rev 行为逐位相同，测试钉死）。优先级链：显式键 > rev 展开 > 内建默认（显式键永远赢）；播种只在 `behavior_rev` 显式出现时发生（缺键路径与引入前逐位相同）；只对 cqglw_taa 生效（task_aligned 键表无此键 ⇒ 静默忽略）；serialize 回环写出（V2 模型存盘不丢版本）。
- **键表归位 C1**：`AssignerBase::config_keys()` 自述接口 + cqglw **25 键** / task_aligned **4 键**权威表 `kKeySpecs`（键序 = serialize 输出序，存量键逐字节兼容）；`yolov8_loss.cpp` 删硬编码 `assigner_keys[]`/`k_map_only_keys[]`，setup 先创建分配器再按表过滤累积、serialize 按 `map_only` 取值——loss 只透传不再持有键名清单。预设共享尾显式钉 `"behavior_rev":"V1"`（语义锚点，零行为）。
- **验证**：15 套件 **260/260 绿** = §8.1 基线 248 + 新增 12（test_assigner 40→48 / test_yolov8_config 8→12，含 office 真实空 params 夹具、回环逐字节、三臂位级）；FNV `0xf14b8c5450fc0b08` 未漂移、§8.3 四 hex 未重标；**探针源码零改动**。质量轮（只读独立）FAIL→修复轮→修复审查轮 PASS。
- **挂账**：V2 待实验定型改值（须同步手册 §5.9/§8.4/预设）；A1（λ=0 不存 score_ema）未裁决、A2 记忆逐出不动。
- **手册**：`cqglw_taa_assigner.md` 新增 §5.9（版本锚全文+V1 展开清单）与 §8.7；`ultralytics_model_loading.md` 新增 §7「外部模型的配置约定」；`yolov8_loss.md`/`assigner.md`/`yolov8_presets.md` 同步。

### 游戏引擎基建 r5「ECS 组件全阶段 r5.1–r5.4」（2026-10-23，未提交）—— r1–r5 全阶段收口
- **Archetype/Chunk 数据层**（新增 `include/engine/ecs/{entity,storage,view,system,world}.h` + `src/engine/ecs/{storage,view,system,world}.cpp`，编入 `mylib_engine`，纯 CPU 无新增 DEPENDS）：实体句柄 `entity{index, generation}`（index 0 保留 + 代数防悬挂）、组件类型 ID/操作表 + 512 行 SoA chunk + archetype 桶链 + 签名→桶映射、增删组件即迁移（尾行 swap-remove 回填，失败目标行回滚完备/源行 moved-from）、`view_of<Ts...>` 桶集驱动查询（空查询自然退化，`exclude`/`any` 仅占位且实例化编译失败）、`systemTable` 稳定序串行执行、`world` 唯一对外主入口 + `bind_loop` 打通 engineLoop；**不建 `ecs.h` 聚合头**。
- **注册表条目 `engine.ecs_world`**（`register_engine_ecs_types()` 占位体替换为 `register_once<engine::ecs::world>`）：幂等不覆盖、`register_engine_types()` 三分组总入口结构未改；`create_typed<world>` 每次得到**独立世界**（实例型，区别于 `contextHostSubsystem` 多实例操作同一静态门面）。
- **测试 `tests/engine/test_ecs.cpp` 8 金标 + 真空 0/8**：实体生命周期/代数防悬挂（invalid 1→9）· 组件迁移与回填（migration 4→12）· 桶分组（migration 1..7）· 多组件视图（`view<A,B>` 产出集逐名相等）· 10 万实体规模冒烟（archetype 4 / migration 150000）· 系统稳定序（`{a,c,d,b}`）· loop 帧打通（`run(3)` / 计数 3）· `engine.ecs_world` 幂等 + 实例隔离 + 未登记名 `not_found`。
- **构建**：`src/engine/CMakeLists.txt` 源列表 +4（`ecs/*.cpp`）；`tests/engine/CMakeLists.txt` 无条件建 `test_ecs`，第 ⑧ 例触达 `engine_registry.o` 时按 `test_engine_runtime` 先例条件携带 ui/SDL/GL 链接面（partial-UI 构型链接限制已在 `engine/README.md` §5.3/§9 披露）。
- **验证**：定向构建 0 错；ctest `tests/engine` **6/6 全过**——`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9) | test_ecs(8)`；`test_ecs` 直跑 **8/8**、真空 **0/8**、编号 **#251**（ctest 总量 251）；最终质量门 **PASS-with-risks**（交付面无阻断；风险仅证据面：全量 251 未跑 + 历史检查点缺失）。
- **开发手册**：新增 `docs/开发手册/engine/ecs/{entity,storage,view,system,world}.md` 五本七章式手册，更新 `engine/README.md` 与 `core/engine_registry.md`；文件↔手册严格同构（5 头 / 4 cpp / 5 手册）。
- **挂账（如实）**：① runtime TypeRegistry 无类型指纹（沿用 `engine.` 前缀规避，runtime 改动另轮）；② world 实体/组件变更**外部串行**、`bind_loop` 每 world 至多一次且 world 须比 loop 长寿；③ `exclude`/`any` 仅前向声明占位，并行 system 调度/空桶回收/场景树迁移留后续轮次。

### CPU 混合精度扩展 + CPU 反向/流水优化：P0→P3-B 八刀闭环（2026-10-22，未提交）
- **背景与范围**：GPU 侧 fp16/fp32 混合精度（P0–P6）闭环后，把混合精度延伸到 **CPU 残余热路径**并对 **CPU 反向段 / 批内批间流水** 做重叠优化（方案 `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md`，接续 `2026-10-21-cpu-mixed-precision-handoff-r2.md`）。八刀 **P0 重测归因 → P1-A 旧通道收口（梯度不出 GPU）→ P1-B merge in-place → P2-A GEMM 行块并行 `gemm_mt` → P2-D CPU 反向 half 缓存（`cached_col_` 打包 half 真释放）→ P2-E GEMM half 操作数 `gemm_f16`/`gemm_mt_f16` → P3-A 批预取双缓冲 `BatchPrefetcher` → P3-B 批内 TAA 前半流水（选型 A 仅清洗段池化）**，全部四轮质量闭环；P1-C/P2-B/P2-C/P3-C 按 P0 归因除名。
- **精度/流水开关**：一律复用既有 `TrainConfig::autocast`（C1b 零新增配置键）；env 故障回退键 `MYLIB_GEMM_MT` / `MYLIB_BATCH_PREFETCH` / `MYLIB_TAA_PIPELINE` 走「精确匹配 `{0,off,OFF}`」口径；`autocast=0` OFF 轨位级保旧（C1）。
- **关键事实**：**AVX512-FP16 本机=0**（探针原读 EBX.23=OSPKE 位误读的假阳性已全链更正，真判据 leaf7 EDX.23=0 + VFMADD231PH 执行 #UD 双阻断）⇒ P2-E 走 F16C/`vcvtph2ps` 流式转换 + fp32 FMA 唯一合法分支，native 与 unpack+fp32 位级一致。
- **验证**：最终全量质量轮 **PASS**——ctest **18/18 全绿**（15+ 任务套件含 FNV/hex 双金标）；全量构建预存失败面 65 目标全为预存/环境/并发、**本任务引入=0**；OFF 轨四刀位级证据链完整；e2e 位级锚 P3-A `24.881001`、P3-B sample `24.881001` / two_pass `24.821482`（ON==OFF）。
- **开发手册**：`docs/开发手册/ai/neural_network/` 下 core/fp16.md（§3.7/§3.8/§7/§8）、core/gemm.md（§4.6/§4.7/§5.5/§5.6）、operators/conv2d_operator.md（§5.4/§5.5/§5.6）、training/dag_trainer.md（§11/§12）已随轮更新。
- **挂账**：未提交；GPU 性能臂（C9）未跑（本机无 GPU 显示环境）；P2-E `_mm512_madd_ph` 吞吐路线待硬件+工具链双具备后挂回；e2e 0xC0000005（线程池×日志析构）间歇挂账。

### 游戏引擎基建 r4「runtime 接线与文档收尾」（2026-10-20，未提交）—— r1–r4 全阶段收口
- **引擎子系统注册表接线 `engine::core::register_engine_types()`**（新增 `include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`，编入 `mylib_engine`）：幂等权威入口（宿主 + 渲染管线 + ECS 预留三分组），把引擎条目登记进全局共享表 `runtime::registry::type_registry_index()`——条目 `engine.context_host`（`contextHostSubsystem` 包装静态门面，生命周期/查询/观测判别面 12/12 方法全量委托、零自有状态）、`engine.ui_canvas_bridge`（`uiCanvasBridge` 本体，`MYLIB_ENGINE_HAS_UI_BRIDGE` 宏门禁、无 SDL2 构建不登记）；`coordinate.h` 无状态留白不注册；`register_engine_ecs_types()` 恒成功占位 = 后续 ECS 扩展点；`engine.` 点分前缀 = 全局表命名空间防撞（`already_exists` 归一为幂等成功、类型指纹缺失如实挂账）。
- **引擎主循环脚手架 `engine::core::engineLoop`**（新增 `include/engine/core/engine_loop.h` + `src/engine/engine_loop.cpp`）：`start/stop` 幂等（**外部串行口径【重要】**注释；宿主认领归属：start 前判 `contextHost::is_active()`，他方激活不认领、stop 不动他方）；`register_update`/`update`/`run` 每帧回调快照 → 线程池 submit → `task_token` 逐个收齐（单回调异常不中断收割、成功才推进帧号）；`load_async` 异步加载；`load_asset_async` 走 `Runtime::token("engine")` 内存池真实分配 → loader 填充 → 归还（异常当场归还）；**不 shut_down 全局单例线程池**（只清自家状态）、不擅自调 `Runtime::init`（非幂等）。
- **测试 `tests/engine/test_engine_runtime.cpp` 9 用例 + 真空 0/9**：注册幂等不覆盖（计数 creator 钉死）· 条目创建与 names · 宿主条目激活/回收与他方激活不动 · 渲染条目初始态 · 8 回调并行 ≥2 线程 · load_async 结果取回 · 内存 token 分配→0x5A 写入→读回/超预算拒绝 · 线程池两态生命周期 · 宿主认领正反路径。
- **构建**：`src/engine/CMakeLists.txt` +2 源、`DEPENDS` +runtime、桥接门禁宏；`tests/engine/CMakeLists.txt` 新目标（创建条件与补链条件对齐，不足则 WARNING 跳过）。
- **验证**：ctest `tests/engine` **5/5 全过**——`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9)`（含 r1–r3 回归）；质量门 PASS-with-fixes（1×P1 + 5×P2）→ 修复轮 6 项全闭环。
- **挂账（如实）**：① runtime TypeRegistry 无类型指纹、同名冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② engineLoop start/stop 外部串行口径；③ transform_node 反向 yaw 已知偏差（r1 记录）；④ 后续 ECS 走 `register_engine_ecs_types()` 扩展点。
- **开发手册**：新增 `docs/开发手册/engine/core/engine_registry.md`、`core/engine_loop.md`，`engine/README.md` 已按 r1–r4 更新。

### run_yolov8 推理延迟优化：letterbox 移入 worker + 运动补偿（2026-10-20）
- **R4 `submit_frame` 裸帧提交**（`async_inference_engine.{h,cpp}`）：主线程只交 BGR 像素指针（拷贝入队即返），worker 内 letterbox → Tensor → predict；画布边长从 `postprocess_config()` 推导（要求方图 >0，读画布持 `config_mutex_` 独立锁域防热更新竞争）；`submit(Tensor)` 旧语义零变化。配套 `data::compute_letterbox_meta` 纯算术助手——与 `letterbox_bgr_to_nchw` **单一事实源**（位级一致契约），demo 主循环用它推导画框映射。
- **R3 运动补偿 `motion_compensator`**（命名空间级可单测组件）：取结果侧（try/wait 共用 `take_result_locked_`，在 `result_mutex_` 下）按「框速度 × 实测延迟（submit→take）」线性外推——同 class IoU 贪心匹配（0.3）+ 速度 EMA（α=0.5，中心 2 分量平移）+ 轨迹 TTL=2 + 延迟钳 0.25s + 单轴位移钳 0.5×边长 + 逐边钳 [0,1]；失败不碰轨迹、成功空结果清轨迹、开关关=位级不变；仅处理 detections[0]（batch=1 语义）；`Options::motion_compensation` **默认开** + `Stats::motion_compensated` 计数。
- **demo 终端菜单开关**：配置菜单编号 8「运动补偿」二级子菜单（照混合精度样式），`RunAppConfig` 默认 true；主循环改 `submit_frame` + `compute_letterbox_meta`，主线程热路径去掉 letterbox 像素变换。
- **P0 真机取证与修复**：首版用户实测「一出框即崩」——根因 = process() TTL 老化循环在 push 新轨迹后按变更后 `tracks_.size()` 索引 push 前分配的 `track_matched`（`vector<bool>` 越界 UB）；修为「先 age → erase 超 TTL → 再 push」（新建 age 恒 0），崩溃现场入回归用例。
- **验证**：`test_async_inference` 新增 **14/14 绿**（meta 单源位级 / 裸帧 vs Tensor 位级一致 / 补偿关=直接 predict 位级一致 / 开=合成序列全分支 + P0 回归）+ `test_inference` 17/17 回归绿 + run_yolov8 Release 构建通过；质量门 PASS-with-fixes（2×P1：latency 钳测试区分力、submit_frame 画布读数据竞争）→ 修复轮 → 独立复审 PASS。
- **外推参数可调**：`motion_compensator::config` 具名常量（IoU/α/TTL/延迟钳/位移钳），真机手感过冲或抖动时调参即可。

### 游戏引擎基建 r3「ui 画布承接通路」（2026-10-19，未提交）
- **承接桥 `engine::core::uiCanvasBridge`**：新增 `include/engine/core/ui_canvas_bridge.h` + `src/engine/ui_canvas_bridge.cpp`（编入静态库 `mylib_engine`，SDL2 门禁）——引擎绘制经 ui 库**自绘画布**（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出；**PIMPL 轻头**（SDL/GL/UI 重头仅实现 TU 引入）⇒ 测试 TU 不含 SDL/GL/UI 头、普通 `int main` 不链 SDL2main。
- **承接原理**：`sdl2::window` → `create_opengl_adapter`/`create_dx12_adapter`（`owns_window=false`）→ `window_manager::register_window` → scene 挂 canvas（全窗口 bounds）→ `set_paint` 装模式 A 回调（回调内立即经 rhi 录制三角形并 `submit_and_wait`）；**承接成立关键 = canvas 模式 A 不向 ui 批次塞顶点 ⇒ ui 批恒空 ⇒ `end_frame` 早退不清屏、不覆盖引擎绘制**。
- **交付物**：不断变换颜色的渐变色三角形，呈现时长 **91 帧 × 60ms 驻留 ≈ 5.5 秒**（GL 与 DX12 两路对齐，用户要求「太短看不清」后加长）；观测面 `canvasBridgeStats`（created/is_gl/宽高/frame_count/draw_count/error_count）+ GL 首末帧 BMP 截图自写落盘。
- **测试**：新增 `tests/engine/test_ui_canvas_bridge.cpp` 3 用例（目标门禁 SDL2+ui 目标+OpenGL/GLEW，链接配方对齐 tests/ui：WHOLE_ARCHIVE ui 后端 + SDL2_image/ttf 兼容式），exe 输出 `build/tests/{Release,Debug}/engine/`；截图产物 `build/tests/engine/ui_canvas_bridge_shots/`（`.gitignore` 已防入库）。
- **验证**：ctest `tests/engine` **4/4**（坐标 12 + spike 5 + 宿主 9 + 桥 3）。① 宿主激活期建桥 `is_hosted()==false`（ui 适配器直造上下文、不经 `context_factory` 钩子，「同一物理 device」红利不适用——**事实断言非缺陷**）+ 共存计数 0 + 关窗物理池归零；② GL 91 帧无错 + `glReadPixels` 像素断言（顶点/质心非背景 (16,16,16)、三顶点异色=渐变、首末同点色差>40=变色；实测 A'=(187,33,34) 红/B'=(34,187,34) 绿/C'=(34,33,187) 蓝、首末色差 290.6）+ 首/末帧 BMP；③ DX12 链路冒烟（呈现时长对齐 GL）。
- **质量门两轮修复**：根因 = VAO 顶点属性配置先于 VBO 绑定，`glVertexAttribPointer` 把残留 `GL_ARRAY_BUFFER` 固化进 VAO ⇒ 三角形**静默不上屏**（GL 无报错）；修为「先建 vbuf→绑定→配置→解绑」。另修：create 失败按 message 分环境/代码类（代码类判 FAIL 不掩盖）、DX12 submit 全败留痕跳过、shutdown 前后 `make_current`/`done_current`、SDL2_image/ttf 链接口径对齐 tests/ui、`glReadPixels` 降为仅首末帧、`canvasBridgeStats` camelCase。
- **DX12 定性更正（用户复核裁定）**：此前把 DX12「渲染内容不可见」判为【预存失败/历史遗留】——**经用户复核确认系早期测试写法有误，DX12 管线实际正常（目测管线正常）**；按裁定**不改代码**（测试预存失败留痕口径保持现状），文档定性一律以本条为准（见 `docs/开发手册/engine/core/ui_canvas_bridge.md` §6）。
- **后续**：r1 坐标层✓、r2 上下文宿主层✓、r3 ui 画布承接✓、r4 runtime 接线✓——**r1–r4 全部完成**（r4 见上方「游戏引擎基建 r4」小节）。

### BN running 统计全链修复：导出推理「全 100% 废框」病根闭环（2026-10-18，未提交）
- **病根三重盲区**：① GPU(GL/DX12) 训练分支从不更新 BN running（EMA 仅 CPU 前向有，生产缺省 DX12 ⇒ running 恒 0/1 初值）；② 融合拓扑（conv_bn_silu/C2f/SPPF）下 ONNX 保存/加载不携带统计；③ 训练侧验证从不 `set_training(false)`（全吃 batch=1 统计）——只有 run_yolov8 真 eval 暴露：BN 用 0/1 → 激活失归一化 → logit 饱和 → **全部 1.00 置信度废框**。官方 yolov8n 无此病（统计有效/已折叠）。
- **修复① GPU running EMA**（`batch_norm_operator.{h,cpp}`）：训练分支置 `pending_running_stats_`；批录制中挂起、非批立即读回；统计搭既有梯度读回通道（grad epilogue：collect→multi 下载→finish 恰一次 EMA，与 CPU 逐位同式）；eval 不更新、回退不双更新；复合算子递归钩子全覆盖；顺带修 2D 输入 `spatial=0` 除零。
- **修复② ONNX 多 BN 持久化**（`checkpoint_io.cpp`）：新命名 `op_{i}_bn_{k}_running_mean/_var`（k=`collect_bn_in_tree` DFS 序，save/load 共用）；树内 n≥1 全套写出（**C2f/SPPF 多 BN 亦覆盖**）；load 纯增量三级：新名优先（缺 k 报错）→ 旧名 `op_{i}_running_*` 只读回兼容 → 两缺静默（官方零影响）；param 回填/嗅探/JSON 零触碰。
- **修复③ val 切 eval 口径**（`dag_trainer.cpp`）：`eval_training_guard`（RAII）套 `evaluate_loss`/`run_inference_vis_`——训练侧验证首次与生产推理同口径；训练路径 FNV 金标原值不动；暖机效应注释登记（小数据集 running 洗 0/1 初值需数十轮，早期 val 仍可能偏怪，不加开关）。
- **验收**：test_checkpoint 18 / test_gpu_batch_norm 9（GL+DX12 EMA 金标 diff=0）/ test_dag_trainer 11（守卫 `seq=FTFT eval_fwd=4`）/ FNV `0xf14b…` 原值 / test_yolov8_e2e 6；**用户真机**：face 重训 50ep 导出 run——无杂框、位置尺寸正确、conf 0.33~0.66，全 1.00 病消失。⚠️ 旧模型 running 全程 0/1 不可救，须重训；头文件布局变更两轮，发布前整库重编。
- **后续**：CQGLW 软目标 conf 天花板（0.33~0.66=校准到 `t=soft×w`）审查由用户自办——核心文件 `cqglw_taa_assigner.{h,cpp}` / `yolov8_loss.cpp`（:595 记忆切换、:667 eval 切片）/ `ciou_geometry.h`，手册 `docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md`。

### 异步推理流水线 AsyncInferenceEngine（2026-10-18，未提交）
- **动机**：`run_yolov8` 实时推理原为采集→letterbox→predict→绘制严格串行，推理忙时画面冻结跳帧。
- **`AsyncInferenceEngine`**（`include/AI/neural_network/inference/async_inference_engine.h`）：接管已构建 `InferenceEngine`，单 worker 串行 `predict`（`TensorRouter` 无锁禁并发）；输入有界 FIFO 默认深度 2、队满丢最旧（吸收抖动）；结果单槽最新覆盖 + `AsyncResult{result, frame_id}`（不改公共 `InferenceResult`）；`update_postprocess_config` 帧间热更新；`predict` try/catch 防 terminate。
- **RHI 纯加法**：`context::make_current_on_thread()` 虚方法（GL override `glfwMakeContextCurrent`，DX12 默认 true）——worker 线程切绑 GL 上下文。
- **demo 最新框表模式**（用户裁定）：不做帧配对，`last_detections` 成功空结果立刻清框、失败保留旧框，每迭代画在当前帧（固定分辨率 letterbox meta 每帧相同）；画面永不冻结，框滞后约一个推理周期（~40ms）。质量门 FAIL→修复→复审 PASS→真机回归→删配对；用户验收「效果很好」。
- **硬约束**：`InferenceEngine`/`dag_trainer`/`evaluate_loss`/`run_inference_vis_` 零改动（训练器验证侧不经异步封装）。

### 游戏引擎基建 r2「RHI 上下文宿主层」（2026-10-18，未提交）
- **宿主 `engine::core::contextHost`**：新增 `include/engine/core/context_host.h` + `src/engine/context_host.cpp`（新静态库 target `mylib_engine`）——物理上下文池（GL 同适配器 share group 共享纹理/程序/缓冲；DX12 按适配器 LUID 归并单 device，判据 `GetAdapterLuid`）+ 逻辑上下文引用计数（最后一个 shutdown/析构才销毁物理条目，乱序析构不悬空）+ GL 线程独占违规计数（`gl_thread_violation_count`，他线程抢占不静默窃取）+ coexist 共存告警（`coexist_warning_count`，只观测不阻断）。
- **透明接入**：`include/rhi/context.h` 纯新增 `context_provider` 槽（`atomic<shared_ptr>` 快照）+ `context_factory::create` 4 行空判分支——**现有上下文接口签名零变化，外部调用一行不改即享宿主红利**；槽未激活 = 旧路径逐位一致；宿主不接管的后端回退 registry。
- **回滚开关**：`MYLIB_RHI_CONTEXT_HOST=0/off/false/no` 拒绝激活（部署级回滚）+ `deactivate()` 运行时回滚（已创建上下文不受影响）。
- **spike 实测固化**：GL 独立上下文不共享 vs share group 共享（纹理/程序 `glIsTexture` 实证）、线程独占（他线程 `glfwMakeContextCurrent` 抢占失败）、DX12 本机双造同 LUID(115662)、单 device 双交换链 S_OK、`ID3D12Device`→`IDXGIDevice` QI 返回 `E_NOINTERFACE`（改用 `GetAdapterLuid`）。
- **验证**：tests/engine ctest 3/3（坐标 12 + spike 5 + 宿主 9，宿主含槽并发回归、宿主提交通道压测、回滚两态、DX12 双交换链防御）；rhi 冒烟 `test_rhi_register_fallback` 与 OpenGL 后端冒烟通过（后者为纯打印无断言目标，已于 2026-12-01 按 STANDARDS §4.2 摘除）；质量门 PASS-with-fixes 已修。
- **共存约束（宿主激活期）**：禁止创建/销毁未走宿主（context_provider）的无窗口 GL 上下文——旧路径 `gl_context` 析构会 `glfwTerminate()` 连坐销毁宿主 share group 全部窗口；此类操作须整体落在 `activate()` 之前或 `deactivate()` 之后。

### T7 DX12 缓冲池 LRU 驻留上限（2026-10-17，已提交）
- **背景**：n 系列模型训练显存贴边崩溃（高危立修）；旧池精确尺寸分组且 free 只进不出，高形状多样性工况 DEFAULT 驻留单调累积。
- **机制**：2 幂分桶（min 1KB，同 GL）+ 每桶 LRU 驻留预算（默认 64MB，`set_bucket_vram_budget` 可调）+ 空闲对象总数 ≤2048 + OOM **跨桶**全局 LRU 救援（`delete_free_at` 唯一物理 delete 收敛点）。
- **拷贝夹取 P0**：2 幂放大 DEFAULT 后 `copy_from_upload`/`copy_to_readback` 按 `min(m_size, 暂存宽)` 拷，防 `CopyBufferRegion` 越界 DEVICE_REMOVED。
- **池纪元 generation**：物理 delete 推进纪元并入描述符缓存完整键，共池双调度器驱逐后另一端 miss 重建（防同址假命中）；6 处 `set_pool_linkage` 第 4 回调接线，GL 恒 0。
- **验证**：test_dx12_buffer_pool 7/7、test_gpu_c2f 28/28、gl_command_batch --dx12 7/8（预存失败）、DX12 30 轮 loss 5.3660=T6 锚逐位；质量门 FAIL→修复→复审 PASS。

### 游戏引擎基建 r1「世界坐标层」（2026-10-17，未提交）
- **权威坐标约定**：新增 `include/engine/core/coordinate.h`（`engine::core`）——全引擎世界坐标唯一口径：右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序。
- **数学库（手写，无全局 GLM 宏）**：`clip_space{opengl,directx12}` 手写 perspective/ortho（GL 深度 -1→1 / DX12 0→1）、`look_at`、`euler_yxz_to_matrix`、`unproject` / `unproject_screen` / `screen_to_ray` 系列。
- **测试**：新增 `tests/engine/`（`test_coordinate.cpp` 12 用例全过 + CMakeLists，glm 缺失时 WARNING 跳过），`tests/CMakeLists.txt` +1 行挂载。
- **已知偏差**：`rhi/scene/transform_node.h` 的 `set_rotation_euler` 用反向 yaw（游戏惯例），与右手定则相反——r1 未改 rhi，留待后续适配层处理。
- **后续**：r2（引擎 rhi 上下文宿主层）已于 2026-10-18 完成（见上「游戏引擎基建 r2」）；r3（ui 画布承接通路）已于 2026-10-19 完成（见上「游戏引擎基建 r3」）；r4（runtime 接线与文档收尾）已于 2026-10-20 完成（见上「游戏引擎基建 r4」）——r1–r4 全部完成。

### GPU 负载与显存优化任务序列 T1–T6 闭环 + ONNX 保存格式审查（2026-10-16）
- **T1 基线**：`test_vram_pool_baseline`（`TrainConfig::on_epoch_end` 钩子 + `buffer_pool()` 访问器）双后端 31 点采样；档案 `docs/compose/plans/2026-10-15-gpu-load-vram-baseline.md`
- **T2 归因+基建**：未计时段黑箱 61.9%/67.8%→**0.1%**（主去向 `bwd_cpu_compute`）；RHI 批延迟等待 `end_batch_submit_deferred`/`wait_deferred` 双后端真延迟（旧语义逐位不变）
- **T3**：GL 多缓冲读回批量化 `grad_epilogue` **517→267ms（−48%）**（根因=未覆写基类逐缓冲 glFinish）；双缓冲权传方案裁定弃、GPU 优化器搁置
- **T4**：detect_head 反向=CPU 最大头（≈35% 总墙钟）→ **6 链线程池并行 branch_bwd −60%**，30 轮 loss 逐位全等；TAA 并行因 CQGLW 状态机裁定维持串行
- **T5/T6 裁定（先归因后不动刀）**：批尾等待已最窄/deferred 无挪位窗口/拆批源不在场——均不做；周期事件四细键实测（JSON 检查点 97.6MB 病灶、事件全开 2.3-2.8s/轮）、batch 甜点 GL=bs2/DX12=bs4——四子项全走配置层不做线程化。T7–T12 归档挂账（长跑与稳定向），T13/T16 待立项
- **ONNX 审查**：用户命题为真——图线性链（真 DAG 边=0、零 attribute）+ NetworkConfig 不可推导；推荐 `mylib_config` 入 metadata_props（方案 A+D），报告 `docs/compose/plans/2026-10-16-onnx-save-format-audit.md`
- 新测试：test_vram_pool_baseline / test_rhi_deferred_submit / test_epoch_event_cost；回归锚=loss 位级 5.233958/5.366019 贯穿全程

### CV 相机探测 `enumerate_cameras` 提速（2026-10-14，真机验证）

- **根因三连**：原实现逐索引 `cv::VideoCapture(index, CAP_ANY)` 串行探测且**漏调 `ensure_msmf_fast_open()`**（每个索引都走 MSMF 21s/设备级慢路径）；读帧未接 `cv::Exception`（流死掉时 terminate 崩进程）；单索引卡死会无限阻塞整个枚举。
- **四层提速**：①探测前补调 `ensure_msmf_fast_open()`；②MF 预筛（`count_video_inputs_win_mf`，毫秒级无句柄打开）数出系统视频设备数 n，探测上界收缩为 `min(max_probe, n+1)`，不存在的索引不再逐个秒级枚举；③后端候选复用 `camera_backend::backend_candidates()`（Windows 下 DSHOW 优先数百 ms、CAP_ANY 兜底），探测不再 set 分辨率（避免流重协商）；④单索引探测包 detach 线程 + shared promise 实现 3s 超时保险（超时 `_war` 告警后跳过；禁用 `std::async`——其 future 析构会阻塞等待，超时保护失效）。
- **异常安全**：构造/读帧全程接 `cv::Exception`，lambda 主体整体兜底 catch，杜绝异常逃逸出线程入口触发 `std::terminate`。
- **回滚开关**：`CV::k_use_fast_probe`（非 constexpr，可运行时/调试器翻转，置 false 仅关闭 MF 预筛，其余安全增强仍生效）。
- **语义不变**：接口签名、打开即记录、读不出帧仍记录并 `_war`、失败静默不刷屏、static 缓存 + mutex、`refresh` 强制重探，全部保留；`src/CV/CMakeLists.txt` WIN32 补链 `mfplat mfuuid mf`。真机验证「快多了」。

### 推理/数据/模型管理五项补强：DAG 加载 + letterbox 公共化 + 类别标签 + 模型扫描（2026-10-14）

- **A-DAG 权重加载**：`InferenceEngine::load()` 在 `dag_state_` 存在时走 `CheckpointIO::load_into(path, dag->operators)` 加载 DAG 检查点，线性链行为不变（`save()` 仍仅线性链）。
- **D-letterbox 公共化**：新增公共接口 `data/letterbox.h`——`letterbox_bgr_to_nchw(bgr, w, h, img_size, letterbox_meta&)` 与逆变换 `unletterbox`/`map_box_back`（与原 DetectDataset 私有实现逐位一致），`DetectDataset::load_and_letterbox` 复用之，训练/推理/后处理共用一套变换口径。
- **E-类别标签**：`DetectDataset::class_names()`（NDJSON/COCO 两路、稠密 id 对齐）+ `Dataset` 基类默认空表；train_yolov8 训练启动后写 `checkpoint_dir/class_name.txt`（逐行、id 升序），`ModelManager::load_class_names` 加载侧读取，缺文件回退空表→显示 `cls<id>`。
- **F-模型扫描**：`ModelManager::list_models()` 识别 `<name>_best.<ext>`/`<name>_final.<ext>`（onnx/json/bin 同理），优先级 **_best > 无后缀 > _final**（path/file_size/file_name 体现）；新增 `resolve_model_file()`。质量门：test_checkpoint 9/9、test_inference 17/17。

### ONNX 标准化收尾：BN running 持久化 + 预设官方参数化（2026-10-12）

- **CheckpointIO 标准 ONNX（`3a2321b9` + BN 补齐未提交）**：`save_onnx` 导出标准 protobuf ModelProto（完整节点图 + initializer，MYONNX 魔数协议彻底废弃，旧文件加载报「已废弃请重新导出」）；**BN running_mean/var 仅 ONNX 补齐**——作为 `op_{i}_running_mean/_var` initializer（不挂节点 input），load 端两者皆缺→静默兼容旧文件、仅一个→报错、都在→校验回填 `set_running`，修复跨进程加载后 BN 用错推理统计的输出偏差；JSON/YAML 分支零改动。test_checkpoint 9/9。
- **parse_from_file 宽路径（`0827d918`）**：MSVC 窄字符 ifstream 按 ANSI 页（ACP=936）解释 UTF-8 中文路径致打开失败，改 `mylib::file::read_bytes(sf::u8path)`（parser `DEPENDS file`），UTF-8 中文 exe 目录下的生产加载路径同步受益。test_onnx 4/4（含真实 `yolov8n.onnx` 262 节点/127 权重/DFL 锚点/拓扑前向完整性校验，`c280f05d`）。
- **YOLOv8 预设官方参数化**：`YOLOV8N_JSON` 改官方 yolov8n 口径——通道 [16,32,64,128,256]、c2f n 按 depth 0.33 折算 [1,2,2,1]+[1,1,1,1]、detect in [64,128,256]，实测 2,457,507 参数（nc=1，本库浅 detect 头非官方 6 层塔故非 3.2M）；原窄版原样保留为 `YOLOV8_SMALL_JSON`（215,331 分毫未差，name="small"）。version+loss+connections 抽 `MYLIB_YOLOV8_SHARED_TAIL` 宏字面量共享，类型保持 `char[]` 全仓 35 处调用零改动，键级 diff **零丢失**（shortcut/reg_max=16/loss 全系数等特殊配置两版全保留）。
- **demo 双预设**：`MODEL_PRESETS` 覆盖 `yolov8n`（官方 ~2.5M）+ `yolov8small`（~0.2M 最快），选择逻辑按表泛化；JSON 检查点走 `network_config_path` 分支绕过预设表，旧检查点不受影响。
- **金标改绑与重采**：权值级金标（FNV 全权重 `0xf14b…`、`bs1_golden_checksum`）改绑 SMALL（采集基线=窄通道=现 SMALL）；`test_batch_grad_scale` 预存红金标 `0x7eef…` 重采为 `0xf14b…`（seed=42 三方逐位一致）。质量门 R1 PASS / R2 FAIL→修复→复审 PASS。

### RHI 后端注册机制显式化（2026-10-10，未提交）

- **唯一显式注册入口**：`rhi::force_register_all()`（`include/rhi/force_register_all.h`，签名不变）实现改为显式调用各后端注册纯函数 `opengl::register_backend()` / `directx12::register_backend()`（`src/rhi_opengl/gl_backend_register.cpp` / `src/rhi_dx12/dx12_backend_register.cpp`），**不再依赖静态自动注册对象的构造时机**——静态实例曾被链接器剥离导致注册空洞（已知事故的根治）。静态自动注册实例（gl/dx12_backend_register.cpp 与 opengl_backend.h/dx12_backend.h 匿名 namespace）全部移除；`force_register()` 保留为兼容转发；`backend_auto_register` 类保留但标 `@deprecated`。
- **防御性兜底**：`backend_registry::instance()` 首用时调用新增的 `ensure_backends_registered()`（`include/rhi/backend_registry.h`）防御性补齐本构建全部已含后端——调用方忘记 `force_register_all` 也不会踩剥离空洞。三重并发保护（atomic 快路径 + thread_local 同线程重入放行 + mutex 跨线程串行 + RAII 异常复位）；`register_backend` 改 emplace 幂等（重复注册不插入、不告警刷屏）。
- **全局存在性宏**：顶层 CMakeLists.txt 在 `add_subdirectory(src)` 前定义 `MYLIB_RHI_HAS_OPENGL`（OpenGL+GLEW 找到）/ `MYLIB_RHI_HAS_DX12`（WIN32），与后端目标存在条件严格一致；**宏=本构建是否包含该后端**（非按目标传播，保证全部 TU 定义一致、无 ODR 分裂）。
- **拓扑（防循环依赖）**：「声明在头（前向声明 register_backend）、实现随库（后端 .cpp）、最终 exe 解析」——mylib_rhi 不新增对后端库的 CMake 链接依赖。
- **符号面补链口径**：全局宏下，触达 `backend_registry::instance()` / `context_factory::create` 的 TU 会引用本构建全部已构建后端的 register_backend 符号 ⇒ 该 exe 须链接全部已构建后端（已补链 tests/rhi 统一 foreach 段、tests/cv stereo demo 补 dx12；口径注释见 `tests/rhi/CMakeLists.txt`）。
- **双口径裁定 = 兜底方案**：链了已构建后端即注册可用（新测试 `tests/rhi/test_rhi_register_fallback.cpp`：普通链接无 WHOLE_ARCHIVE、全程不调 force_register_all，create 成功）；未构建/未注册类型 create() 抛明确 `rhi_error("未注册的渲染后端类型...")`，不静默空注册。
- **验收与波及面**：tests/rhi 19 目标构建过、CTest 16/17（唯一失败 test_rhi_dx12 的 2 子测试为存量 GLSL→HLSL 翻译器 X3000，范围外）；tests/cv 3 相机 demo、tests/ui 18/24（6 失败为存量坏测试）、examples 三项全过。**已知波及**：tests/ai、tests/mycloud 等验收范围外目录中「触达 instance() 但未链全后端」的目标新增 LNK2001——按「tests 用完即弃」口径不修，恢复时按符号面补链口径统一补链两后端。质量门两轮 PASS。

### RHI 计算热路径性能优化第二差分（2026-10-10，提交 7071816d）

- **范围与硬约束**：改 5 文件 + 1 测试——`include/rhi/command_queue.h`、`include/rhi/compute_shader.h`、`include/rhi/directx12/dx12_command.h`、`include/rhi/directx12/dx12_descriptor_set.h`、`src/CV/gpu/gpu_backend.cpp`（仅陈旧注释）、`tests/ai/test_gl_command_batch.cpp`（新增反证探针）；G1-G7：对外公有虚接口零变化、GL 行为不变优先、不破坏 RHI 抽象，`push_constant_1_N`/批模式安全规则/DX12 三队列与 transfer_fence/GL 单上下文规则全不动
- **V4 批队列与命令快照去深拷贝**：gl_submitter 内部 `priority_queue`→按 (priority 升序, batch_id 升序) 全序的 `std::deque`（有序插入 + move-front 出队，出队零深拷贝、出队序与旧比较器逐位一致）；`recorded_command::name` 仅 Debug 保留（Release 省逐条字符串拷贝）、record_* push_back 改 move；批快照改「每录制段一次分配的共享 `batch_dispatch_context`」——命令体只存 shared_ptr ctx + uint32 索引（旧实现每 dispatch ≥3 次 vector 深拷贝 + std::function 堆分配 + 出队整批深拷贝），pc/barrier 目标/保活 owners/narrow/dims/set/管线 move 进 entries；ctx 在 begin_batch / end_batch 段末（含 flush）/shutdown 释放，end_batch submit 改 `std::move`
- **V5 描述符指纹**：长串键（两 vector 全拷贝 + std::sort + 十余次 to_string）→ 64 位 FNV-1a 指纹（按 binding 序、零 string 构造）定位 `unordered_map<uint64_t, vector<entry>>` 桶 + **桶内完整键逐字段二次比对**（含 resource 指针 + discriminant：buffer→字节数、texture→原生句柄；指纹故意不含 discriminant ⇒ 地址复用致指纹恒同时由完整键拦下）；新键接受集合是旧字符串键的**子集**（更严不放宽）；小 N 栈上插入排序替代 vector 全拷贝；反证注入开关 `RHI_DESC_CACHE_FORCE_HASH_COLLISION=1`（全指纹恒同）与 `RHI_DESC_CACHE_NO_BUCKET_COMPARE=1`（跳过桶内比对），可运行时直接赋值
- **V6 DX12 屏障聚合与视图缓存**：`uav_barrier` 同录制段按资源去重收集、`flush_uav_barriers()` 一次 `ResourceBarrier(N)`，flush 点覆盖全部资源访问录制方法及 `get_command_list()`（防裸列表录制越过聚合屏障）；回退开关 `RHI_DX12_LEGACY_PER_BARRIERS=1` 逐条立即发射供 A/B，dispatcher 侧同帧屏障集合与计数不变（uav_barrier_count 恒 24292）；UAV 描述符视图按堆槽位缓存 (资源, 尺寸/格式, raw)，绑定变化整段重建时未变槽跳过 `CreateUnorderedAccessView`，非 UAV 视图创建即作废对应槽
- **V7 set_shader 热路径**：先用 32 字节栈缓冲取源码头构造 cache_key（与旧 `substr(0,32)` 逐字节一致）查着色器缓存，命中只更新轻量字段（name/entry_point/local_size/push_constants/push_constant_data_/shader_cache_key_），KB 级 shader_source 全量复制仅发生在未命中编译时；新成员 `shader_cache_key_` 承载描述符缓存 shader_id
- **验收**：7 编译目标全过（test_gl_command_batch / test_gpu_c2f / test_dx12_buffer_pool / test_rhi_dx12 / test_gpu_cpu_benchmark / test_gpu_cpu_benchmark_dx12 / test_command_queue）；数值对拍与 T1 后基线逐项一致——c2f 22/22（loss 轨迹 max_diff=0）、test_gl_command_batch 7/8 双后端（新探针 `desc_cache_collision_probe` 绿 + `batch_release_reacquire` 预存失败不变）、test_rhi_dx12 4/6（HLSL X3000 预存失败同基线）、buffer_pool/command_queue 全过；GL bench loss 34.1510→16.8302、DX12 34.1510→15.2377、dispatch 22380/32790/43200/34989/45399、uav_barrier 24292、desc_cache clear=277 keep=1、infer max_diff=0.000000 全部与基线相同（仅耗时随并行负载波动，按 T1 纪律不下性能结论）
- **反证门 + 屏障 A/B + 质量门**：探针三臂——默认 7/8 绿；臂A `FORCE=1`（全指纹恒同）探针 1/1 绿 ⇒ 桶内完整键拦下强制碰撞错命中；臂B `FORCE=1+SKIP=1` 探针 1/1 绿且断言错命中形态（h2 保持 -2 哨兵未被写、h1 被第 2 个 dispatch 错误覆盖为 in*3）⇒ 错命中可复现，两臂对照即完整反证链；屏障 A/B：`RHI_DX12_LEGACY_PER_BARRIERS=1` vs 默认聚合的 loss/dispatch/uav 计数/desc_cache/infer max_diff 全部相同、test_gl_command_batch --dx12 均 7/8；质量门子代理审查 PASS（G1-G4 逐条核对），1×P1 + 5×P2 全部修复并重跑全量门禁绿；遗留 batch_release_reacquire 预存失败待查 + 同址同尺寸 buffer 地址复用仍依赖池退役清缓存纪律兜底

### RHI 计算热路径性能优化第一差分（2026-10-09，提交 b577afc6）

- **范围与硬约束**：仅改 `include/rhi/compute_shader.h` + `include/rhi/opengl/gl_command.h` 两文件；对外虚接口零变化、GL 行为不变优先（收窄必带回退开关）、不破坏 RHI 抽象，`push_constant_1_N`/批模式/DX12 三队列/GL 单上下文规则不动
- **V1 日志门控**：`compute_shader.h` 全部 [DIAG]/[DEBUG]/绑定日志（含串拼接）移入既有开关 `enable_debug_log`（默认 false）；`gl_command.h` 命令缓冲生命周期与 glDispatchCompute 日志移入新开关 `gl_dispatch_debug_log`（`RHI_GL_DISPATCH_DEBUG_LOG=1` 可开）；`_err`/`_war` 错误路径日志不动
- **V2 错误探测收敛**：dispatch() 默认不再逐 dispatch 前后 `glGetError`（`dims_text` 移入错误分支），改为 end() 绑定段末/批尾统一探测一次（while 排空逐条 `gl_record_error_text` 转译），`take_last_error`→`result.error_message` 链路不变；`RHI_GL_FULL_ERROR_CHECK=1` 恢复逐 dispatch 全查诊断模式
- **V3 屏障窄化+去重**：uav_barrier 掩码窄化为 `GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT`（`RHI_GL_LEGACY_ALL_BARRIERS=1` 回退 ALL 且关去重）；新增私有 `issue_memory_barrier()` 同段去重（无写命令且掩码被覆盖 → 跳过，写脏标记 `m_write_since_barrier_`），单算子路径每 dispatch 3-7 次 glMemoryBarrier 合并为 1 次；`resource_barrier()` 接入去重（掩码保持 ALL）
- **验收**：5 验收目标编译全过；GL A/B train 12437→8371ms（-32.8%）、推理 7039→3350 / 7624→3148ms（-52%/-59%），dispatch 持平；DX12 时间比持平 max_diff=0 不回归；test_gpu_c2f 22/22 diff=0 逐位、test_gl_bind_state 4/4、test_gl_command_batch 6/7（batch_release_reacquire 改前预存失败）；反证门（ALL+全查）与窄化路径数值一致；默认配置热路径零日志

### 双目深度相机收尾：EMA 时域平滑 + 纹理常驻 + 启动提速/深度质量（2026-10-09，提交 9dbe1287 → 84b2e1a3）

- **时域 EMA 平滑（第 4 段 dispatch，`2867b774`）**：新增着色器 `k_stereo_ema_glsl`——`final = 0.6·cur + 0.4·hist`，ping-pong 双 r32f 纹理轮换历史；cur/hist 无效（-999 阈值）取 cur 不填洞；`|Δ|>4.0` 直接采纳防运动拖影；**α=0.6 与跳变阈值 4.0 固化在着色器内，无新公有参数**；readback 源改为 EMA 输出，readback 成功后才翻转 flip（失败帧历史保持有效）
- **7 张深度纹理常驻复用（`ensure_depth_textures`）**：左右灰度 r8×2 + 正向/反向/合成视差 r32f×3 + EMA ping-pong×2——尺寸不变时零 `create_texture`，消除原先每帧 5 张 GL 纹理建/销开销（主循环 14FPS 的瓶颈项）；重建时 ema_a/b 上传 -1000 哨兵保证首帧正确起步
- **四段 GPU 管线 + 三 dispatcher**：①正向匹配（Pass A/B 滚动 1-2-1 视差轴平滑 + 亚像素）→ ②反向匹配（交换左右目、视差域取负镜像）→ ③`k_stereo_combine_glsl` 左右一致性合成 → ④EMA 时域平滑；`ensure_gpu_pipeline` 六步进度日志 1/6~6/6（步 6 编译 EMA 调度器，第三个 dispatcher），shutdown 按 dispatcher→纹理→device→context 顺序释放
- **R1 启动提速 + R2 深度质量（`9dbe1287`）**：后端候选序列 DSHOW→CAP_ANY + **实测帧率验收门（读 6 帧、丢 2 帧预热、≥0.8×请求帧率）**；GPU 管线预热移锁外 + 异常转 CPU 回退（修 `std::terminate`）；R2.1 两遍法唯一性（平滑域判定）+ 亚像素插值 + filterSpeckles；R2.2 左右一致性三段 dispatch（修 combine 着色器局部变量遮蔽 image uniform——NVIDIA 真机崩溃根因）
- **R2.3 视差轴代价平滑（`b0dddeee`）**：Pass A/B 滚动三元组 1-2-1 平滑（每步 1 次 SAD、总量仍 2N），唯一性/次优在平滑域判定；默认 `uniqueness_ratio` 10→5、`k_lr_tol` 1.5→2.0；匹配窗口闭区间修复（原 9×9 块实际采 8×8）；质量门 20 万组随机仿真零偏差
- **DSHOW MJPG 时机修复（`418619ec`）**：MJPG 请求移到分辨率协商之后（先 FOURCC 后 set(W/H) 会被协商重置回 YUY2 5fps），保证 FOURCC 为最后一次 set ⇒ DSHOW 秒级启动 + 满帧率胜出
- **打开提速推广到 RgbCamera（`84b2e1a3`）**：新建 header-only `include/CV/camera/camera_backend_utils.h`（`CV::camera_backend`）承载权威实现（MSMF 提速 env / DSHOW→CAP_ANY 候选 / DSHOW MJPG 唯一 set / cv::Exception 捕获防 terminate / 6帧丢2实测 fps / 0.8×验收门 / 兜底重开），`RgbCamera::init` 消费——原 CAP_ANY 裸开（MSMF 慢路径 ~21s）改为与双目同源的候选+验收+兜底，仍不 set 分辨率/帧率（行为兼容），成功日志含后端名+实测 fps，顺手修 `m_frame_interval` 除零；`stereo_camera.cpp`/`camera_base.h` 零改动（真机三轮回归稳定代码），两处同源语义经质量门对照确认
- **双目 demo 深度默认参数 u=0/s=100/lr=1（`3b718119`）**：`tests/cv/test_cv_stereo_camera.cpp` init 后显式 `set_depth_params` 覆盖库默认 u=5，启动即真机 A/B 最佳视觉状态（关唯一性检验、散斑开、左右一致性开）
- **demo 调试热键（`tests/cv/test_cv_stereo_camera.cpp`，左下角 OSD 实时显示四项参数状态）**：`1` 唯一性检验 5↔0（恢复值随 R2.3 新默认 5）、`2` 散斑过滤 100↔0、`3` 左右一致性 lr_check 开关（仅 GPU 路径消费）、`4` GPU↔CPU SGBM 对照；ESC 退出

### DAGTrainer 模型保存「两次保存」重构 + YOLOv8 demo 模型名与预设解耦（2026-10-07）

- **DAGTrainer 模型保存重构**（`src/AI/neural_network/training/dag_trainer.cpp`）：删除训练循环内每 epoch 的无条件模型导出，改为与 `full_trainer` 命名一致的两次保存——`{model_name}_best.{ext}` 最优模型（基准 metric = 该轮 val_loss，无验证结果时回退训练 avg_loss；metric 创新低即用当前权重覆盖导出，受 `cfg.export_cfg.enabled` 门控）+ `{model_name}_final.{ext}` 最后模型（训练结束导出一次）；best 导出失败仅告警不中断训练（后续更低 metric 轮次仍可覆盖出正确 best）
- **YOLOv8 训练 demo 模型名与预设解耦**（`examples/yolov8_demo/train_yolov8.cpp`）：修「选网络预设顺带覆盖 model_name（用户自定义名被冲掉）、预设匹配失败回退也改写 model_name」的 bug——model_name 现为独立输出名称（决定 `res/models/<model_name>/` 目录与导出文件名），预设（MODEL_PRESETS）只决定网络结构；新增 `TrainAppConfig::selected_preset_name` 记录显式选择，预设解析优先级 = 显式选择 > 按 model_name 匹配（旧行为兼容）> 默认预设回退，所有回退不改写 model_name

### 「多图不学」定责链闭环 + denom_scope 批级共享分母（2026-10-06，提交 dd2c6699 → f578f8bd）

- **定责结论（apple 741 图 100ep 完整跑 40 观测 + 三套剂量单元测试）**：模型效果按**每图 GT 数**单调恶化（nGT=1 → IoU 0.764 / 2-4 → 0.222 / ≥5 → 0.048 全灭）；**batch 无罪**（batch16 单框照样 0.76+，原前提中 batch=1 与单框图混杂）；**分配器无罪**（`test_assigner_multigt_dose` 15 例：两臂 M_gt 剂量曲线全平、30 轮轨迹无旋转饥饿、四类突变复审全红）；**loss 归一「批内相对剥夺」定罪为候选根因 P1**（`test_yolov8_loss_multigt_dose`：每样本私有分母 → 同批内 nGT=5 图每锚梯度弱 5×、cls_neg 图级亦∝1/nGT；官方 ultralytics 为批级共享分母 target_scores_sum——GitHub 源经 jsDelivr 镜像在线核实）
- **修复=阶段① `denom_scope`（`f578f8bd`，白名单 19 键）**：缺省 `sample` **位级保旧**（FNV/hex 基线铁证）；`batch`=两遍协议——pass1 逐样本 compute **真实 assign 写多槽收 Σ** → pass2 gradient 消费槽（**硬约束红线：任何只读预跑收集都错——CQGLW 状态随 assign 顺序推进，唯一合法=两遍真实 assign，每样本每步恰 1 次 assign 有差分断言**）；box/dfl÷Σwsum、动态 cls÷Σnum_pos、非动态键不变；eval 恒 sample（探针 val_loss 窗口不断）；分配器文件零改动
- **阶段③ 概念验证（`600f050c`）**：混批分析性重标三档 D 候选（D_w=195/D_t=131.4644/官方式负锚）全 FLAT（0.99999999），私有对照反向金标恰 7.0——金标①~⑰ 17 处手算（含跨尺度 topk 截断勘误，质量门独立重排验证）
- **配套观测事实**：批内 IO 警告=验证路径缺 Prologue 的确定性签名（与 batch 无关、非区分信号；`forward_impl_` 补 Prologue 仍待裁决）；`log_enable=false` 时 `_war/_err/_inf` 只上控制台不落盘；pos=13×nGT 是 topk=13 设计行为且批次日志**只显示末样本**；官方 TAL 实况（topk 经 loss 传 10、冲突归最高 IoU、align 用 CIoU、小框候选下限 stride_val=16）
- **zhizhiworkroom 纯小密 GT 对照实训（2026-10-11 晚，`res/models/zhizhi`）**：新数据集 10 图（train 8 / val 2）、138 框、GT/img mean 13.8（min 10）、**全部 GT diag=17.1px（100%<50px）纯小且尺寸统一**——100 轮训练 best/final 双保存 + 每 10 轮 val 可视化齐全，PR 低阈值段 P≈0.92/R≈0.74、高阈值段 P=1.0/R≈0.69，**8 训练 + 2 未见图泛化正常（用户目视）**。对照意义：apple 的「大框包全部」在**无大 GT 混杂**的纯小密分布下未复现 ⇒ 佐证根因与**尺度混杂分布**强相关，而非「多图」本身或「小 GT 天然不可学」（与 R0 候选池探针边界自洽：模型能出合理小框 ⇒ 池内有合理锚）；⚠️ 本次 γ 配置不可考（`_inf` 不落盘），不构成 `size_select_gamma` 训练验收
- **待办**：**apple 短程 A/B 实训（denom_scope=batch vs sample，用户执行中）**——B 臂 nGT≥5 IoU 抬升且单框不回退 ⇒ 根因坐实；空 target 两遍协议中风险补测；官方质量口径 Σ(soft×w) 校准选项

### CQGLW_TAA + Yolov8Loss 全面针对性测试 + 三修复（2026-10-05 合入，任务全周期 10-04~10-05）

- **测试三件套**（质量门全 PASS，金标独立手算 15+/12+/8+ 处）：
  - `test_cqglw_taa_targeted` **49 例**：A 数值金标 10 / B 状态机时序 7 / C 配置守卫 9 / D 记忆身份 8 / E 输入防御 9 / F 多GT 6；
  - `test_yolov8_loss_targeted` **37 例**：A 中央差分梯度对拍 10（含分母四臂、cqglw 阶段A/B、三子项隔离、neg_cls_denom 三态）/ B 解析金标 4 / C setup 守卫 6 / D R2a-R2b 缓存生命周期 / E eval 只读 / F 异常计数 / G 边界 + **专项 5**（指纹 cls/l/t/r/b 五字段灵敏度矩阵、同图跨步记忆、真实 ndjson 双图、batch>1 pred_slice 跨样本复用、clamped 官方语义金标）；
  - `test_yolov8_ciou_probe` **7 例**（取证探针转正）：CIoU 分项 FD 对拍 + box-only e2e 回归门槛（修后实测 ×3 标定）+ 退出 AV 取证 VEH。
- **三修复（用户逐项裁决，质量门全 PASS）**：
  - **neg_cls_denom 三态键**（`954c691f`）修 negMax 卡门：缺省(-1)→动态 `÷max(num_pos,1)` 与 pos 对称、0→回退÷na（旧行为位级复现）、>0→固定、负值拒收；白名单 17→**18 键**；compute 报告与 with_grad 梯度同口径（R6 约定）；**用户实测：÷na 训练质量不如新键值**；
  - **serialize_config 配置回环 + read_float int 分支**（`1c707f7a`）：serialize 定位=checkpoint 恢复完整状态——白名单 18 键 + cls_loss_on_negatives/block_order/assigner_type 全补齐，回环 serialize→setup→二次 serialize 逐字节一致；read_float 补 int 第三跳（修 int 字面量被静默吞）；
  - **clamped 前后向绑定**（`170c1e4d`，P1）：官方 ultralytics DFLoss **clamp-then-CE 照算**（在线核实）——前向删「clamped 跳过 DFL」、反向删「线性常数追加」（与前向任何项不同源的凭空项，Adam m/√v 会把持续常数分量放缩成 O(lr) 每步位移）；前后向绑定缺一不可；
  - **reg 梯度链四处系统性错误**（`488b745b`，多图打不中可能主因之一）：ltrb→cxcywh 反向 d_cx 符号（反号主因）、d_dec stride 乘÷倒置（256× 量级）、ciou_grad IoU 项活跃条件+缺 `(union+inter)`+缺 p_area 三重缺陷、shape 项 4/π²→8/π² + alpha−iou 耦合项补漏。**「仅极端几何触发」被推翻**——常规几何 1.49e-2 被旧 A 组容差 1.5e-2 掩盖 5 周 ⇒ A 组容差逐臂重标（task_aligned 收紧 1.5e-2→7.5e-3）+ 探针回归基线。
- **R3 全量回归**（`49a29abe`）：**18+4 套件 240 用例内容全绿**；修测试侧 12 项（GLEW 补链 12 目标——含登记已久的 test_config_parser/test_yolov8_config、`ensure_built_in_registered` 补 3 处、e2e/config 对齐「只用 n」37 算子架构、3 处已裁决语义的基线归因更新）。
- **退出阶段间歇 AV 取证定位（库侧，修不修待裁决）**：`worker_loop → print → LogFileManager::add_log → initialize → archive_all_logs_on_startup → archive_log_by_type → AV`——尾部线程池 worker 未先于日志停止、访问已析构 LogFileManager；内容无害（结果先输出）、高负载必现。
- **规则（ADR 已登记）**：「移植自旧分支生产验证」**不作金标**——金标只能是官方源码或手算；梯度对拍容差须紧容差逐超限归因标定，stop-grad 结构差与 FD 噪声分离归因（隔离臂是关键手段）。
- **训练动态观察中**：neg_cls_denom 与 reg 梯度链修复对早期训练/多图泛化的实际影响（VAL-VIS conf/框显现曲线；「不除na 长跑出完美框」为并行线，两者不互斥）。

### YOLOv8 训练：TAA 还原 + CQGLW_TAA 两阶段分配器（新默认，2026-09-26，R5/R6 于 2026-09-28 合入并验收）

- **R1 TAA 还原**：`task_aligned_assigner` 删「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键 → 纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t=soft×w`、box/DFL×w、分母 `num_pos→Σw`；task_aligned 恒不填 weights ⇒ w≡1 逐位官方）；质量门修复：best_align/best_iou 仅 in_gt 候选统计
- **R2 CQGLW_TAA 新默认分配器**（`cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：两阶段状态机——阶段A 按 GT 类置信度选 Top-K（废框进得来）+ CIoU 中心距几何门控 `w_geo=clamp(1−ρ²/gt_diag²,0,1)`（分母 = GT 自身对角线；stop-gradient；ρ 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`）与 ciou_forward/ciou_grad 单一事实源）；negMax EMA（一步滞后、初值 1.0 = 门关）< 0.5 后进阶段B：按 `align=score^α·IoU^β` 选样 + 对齐度损失加权 + per-anchor **q_ema 持续质量记忆**顶升 `soft_B=min(1,q_ema/gtmin)`（先算 soft 后更新记忆、非正样本 β 衰减——防顶废框/顶框飘逸）；阶段B 选样键为 align 的 EMA 滑窗（`align_ema`，λ=0.9）；`num_pos==0` 贪心兜底 soft=w=1；诊断插桩（首次切换/顶升/阶段A 废框普查整百心跳/阶段B 心跳，全 `_log` 落盘）
- **R3 拆泵**：阶段A soft 曾用 `score/best`（置信度泵，实测正样本均 t=0.879、negMax 300+ 轮才 <0.5）→ 改 `soft=iou` 拆泵；阶段B 顶升改 q_ema 记忆
- **R4 质量分层 + 日志死锁修复**：阶段A soft 改 `soft=pow(iou/iou_best, soft_gamma)×iou_best`（`soft_gamma` 默认 6.0，正样本均 t 降到 0.328，塌陷提速、EMA 门历史首次打开 ema=0.4885）；`print.cpp` 日志 size 分割死锁修复（原持 `file_mutex_` 重入归档 49 次全失败从不分段；修为检查不持写锁、先 flush 后分割、写失败不丢条）
- **R5 阶段A soft 线性下限（方案甲，2026-09-28）**：`soft=max(幂律项, soft_floor×iou)`，新键 `soft_floor` 默认 0.5——修 R4 把「conf 最佳锚」（val 可见框来源）的 t 压到 ≈0.304、100 轮跌破检测线 0.25 好框消失的问题；可见锚 t 下限 0.5×iou×w 不破线，废锚仍被幂律压住（2026-09-28 验收：280 轮废框全灭、好框 0.91 稳）
- **R6 align EMA 滑窗 + q_ema 加权负样本（B2b 归因实验转正，2026-09-28）**：`align_ema`（λ=0.9）——阶段B 选样键由本轮 align 改为 per-anchor `q_align` 记忆，w/soft 仍用本轮 align；`falloff_boost`（k=5.0）——非正样本 `target_weights=1+(k−1)×q_ema`，with_grad 梯度 ×w，**÷na 全局分母与正样本链不动**；**beta=2 预设定稿**（模块默认 β 仍 6，预设 `loss.params` 覆盖为 2；B2b 实验：β 6→2 后 negMax 从停滞变持续下降 ⇒ 「换人托底」假说成立）
- **配置驱动穿透**：`assigner_type` 与白名单键跨 setup **累积**（缺键保留旧值）；优先级 `cfg.assigner_params` > TrainConfig 显式 > 网络 JSON `loss.params` > 模块内建默认；白名单 **29 键 = 24 分配器键 + 5 loss 侧键**（2026-10-19 R-Geo 口径）——分配器 24 键：`topk, alpha, beta, eps, top_boost_negmax, top_boost_ema, top_boost_gtmin, greedy_fallback, boost_ema, soft_gamma, soft_floor, align_ema, stage_a_score_ema, conflict_rule, falloff_boost, falloff_skip_starved_gt, monitor_interval, min_pos_iou, size_select_gamma, select_w_geo_gamma, w_geo_boost_enable, w_geo_boost_min, w_geo_boost_qmin, boost_no_align_dilute`；loss 侧 5 键：`cls_monitor_interval, pos_cls_denom, neg_cls_denom, denom_scope, size_weighted_loss`；默认分配器三处切 `cqglw_taa`
- **R-Geo w_geo 压入选样与 conf 顶升（2026-10-19，未提交）**：针对「软目标 conf 天花板」（推理 conf 0.33~0.66=校准到 `t=soft×w`）——R1 选样键缺省乘 `w_geo^γ`（`select_w_geo_gamma` 默认 **1.0=开**，居中锚优先、偏心废框更难进 topk，阶段 A 压废框加速）；R2 阶段 B soft 双路径（路径1 `q_ema≥gtmin` → soft=1 且 **w 去 align_ratio 折损**只受 w_geo 门控，多锚可达 t≈0.75-1.0；路径2 `w_geo≥0.8∧q≥0.1` → soft=1 但保持折损，qmin 防新面孔噪声）；风险规避=折损豁免只给路径1（防多锚满值→共享特征抬升→塌陷变慢）。全量质量门 15 套件 248 用例绿
- **测试基线**（2026-10-19 R-Geo 后）：`test_assigner` **40**、`test_yolov8_loss` **34**、`test_cqglw_taa_targeted` **55**、`test_yolov8_loss_targeted` **38**、`test_assigner_multigt_dose` **15**、`test_yolov8_assign_state` **6**、`test_cqglw_taa_cand_pool_probe` **3** / `test_cqglw_taa_size_select_probe` **9**（R-Geo 验收 15 套件 248 用例全绿）；task_aligned hex 基线 `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2`；**cqglw hex/FNV 新基线见手册 §基线固化**（`cqglw_taa_assigner.md`）；已知遗留：`test_dataset` 16/17（c490a21d 断言滞后）、`test_message_comprehensive` phase1 格式验证既有错配 + phase2 本机会挂死、dag_trainer 每 100 epoch 的 `_log` 副本两轮运行均缺失（根因未定）；GLEW 缺链已于 R3 修复；**demo 训练 3.9→4.2 s/step 回退取证中**（跨 exe 阶跃、γ 均 0、非 size_select 引入，待二分 `f9e3907e` vs `43237790`）

### YOLOv8 loss 冻结项（勿再动，2026-09-22 排查教训；⚠ 2026-10-05 勘误见各条）

- **cls 单独 `÷tss`**：仅把 cls 分母改为 `max(Σsoft,1)` 后验证零框（tss≈1 时 cls 梯度放大约 8400×），已回退 `÷na`。**勘误（2026-10-05）**：现行分母口径已由 `neg_cls_denom`/`pos_cls_denom` 两键独立控制——pos 缺省÷max(num_pos,1)（91a1dcb7）、neg 缺省÷max(num_pos,1)（954c691f，0 态可回退÷na）；÷tss 禁令本身仍有效
- **关闭负样本分类损失**：官方 `v8DetectionLoss` 在全量 anchor 上算 BCE（负样本 target=0），错误关闭导致「雷霆大框」、真框消失；`cls_loss_on_negatives_` 默认已恢复 `true`；梯度分母 `num_pos` 改循环前预统计（原流式计数放大靠前正样本梯度）
- **box/DFL×soft**、**去掉 DFL clamp 线性旁路**：曾导致零框或真框消失；「官方对齐」改动曾整文件回退到 `1fa16935` 基线；`val_conf` 默认 0.25。**勘误（2026-10-05）**：「去掉 clamp 线性旁路」经官方取证后**定稿执行**（`170c1e4d`）——ultralytics DFLoss 是 clamp-then-CE 照算、不存在线性旁路；当年回退系前后向未绑定/缺配套所致，本轮前向删 skip + 反向删线性项**绑定修改**，探针金标（ΣCE 手算 + FD 对拍）与五套件零翻红验收；box/DFL×soft 禁令仍有效
- **高置信负样本压制定论**：87% 框实为 `negMax≈0.87` 的高置信负样本（曾为正样本、中心漂出）；不改 `÷na`/负样本 BCE/soft 公式，足够轮次可压掉（500 epoch 计划、epoch 300 已 `negHi=0`、`negMax=0.256`）。**勘误（2026-10-05）**：negMax 卡门根因已定责（pos 缺省改÷num_pos 后正负不对称）并以 `neg_cls_denom` 独立键修复——「不改÷na」的保守口径由三态键取代（缺省动态、0 态仍逐位复现旧行为）

### GPU 常驻训练性能（P0–N3 + R1–R6，2026-09-22 空闲机墙钟验收）

- **约束**：C1 设备一致性 + C2 最小上下载；批录制 Compute 段禁止 PCIe IO（观测 `flush/dl/wu/up/term_mid` 全 0）；落地三段式训练步、参数梯度批尾读回、批上传窗口、upsample/Detect 半 GPU、关批 drain + Epilogue multi 下载、UAV barrier 缩窄（−68%）
- **R1 传输同步**：三段 CPU wait → 队列侧 fence 衔接（专用 `transfer_fence` + `submit_transfer_three_phase`，开关 `k_use_transfer_queue_wait` 可回退）；`fence_wait` **3092→1276**（↓58.7%）
- **空闲机墙钟**（CPU R9 9955HX / GL Radeon 610M / DX12 RTX 5090）：DX12 bs=1 **3.1→0.5s**（目标 ≤1.5 ✅）、bs=16 **5.1→3.8s**（目标 ≤4.5 ✅）；GL bs=1 **0.7s** 持平、bs=16 **9.3→10s**（+0.7s，接近噪声待复测）；观测：批内 IO 全 0、`multi_dl=0`、fence 分项 `sum≡总`、`desc_cache keep≥1`；合入提交 `257fb47a` → `d0a78277` → `e5f0c258`；**R7 未做**
- **方案**：[2026-09-22-gpu-resident-training-perf-optimization.md](docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md)

### D5 已修：DX12 池化反向 gather 化 + 门禁开闸（2026-09-22）

- **修法**：`pooling_shader.h` 四个反向着色器改 **gather 式（每输入一线程、无原子）**，first-max 与 CPU 逐位一致；`dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图；`pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**（函数保留，便于日后若再关只改一处）
- **验收**：`test_gpu_pooling_backward` 24/24（DX12 重叠 MaxPool max_diff=0）、`pooling_general` 20/20、`backward_tensor` 18/18、`sppf` 4/4、`c2f` 22/22、`benchmark_dx12` 2/2（无「拒绝走 GPU」回退）

### 神经网络分支架构审查 + 下一步路线图（2026-09-15）

- **当前状态**：单任务 CNN DAG 训练框架（YOLOv8），DAG 构建/算子注册/GPU 加速/训练流水线已完善
- **下一步目标**（优先级：混合 > 多任务 > MoE）：
  - **P1 混合架构**：补齐 Transformer 组件（LayerNorm/FFN/PE/Dropout），实现 CNN+Transformer 混合管线
  - **P2 多任务学习**：多 loss + 多 head + 辅助监督点
  - **P3 MoE**：Expert/Gating/TopK 路由 + 负载均衡

详见 [docs/ai_module_dev_log.md §18](docs/ai_module_dev_log.md) 和 [CONTEXT.md](CONTEXT.md)。

### 灵枢 · 本地 AI 工具示例（2026-12-04 全量重构）

`examples/灵枢` 已由旧「AI 聊天客户端」全删重建为单 exe 多角色本地 AI 工具：

- **单 exe 多角色**：无参前端启动器（探活 → 拉起 `--server` → UI 占位/退出 0）、`--server` 后端常驻（127.0.0.1 三端点 /health、/api/command Bearer、/admin/shutdown + exe 旁 lingshu.ctl）、6 个业务命令（--list/--set/--llama/--search/--install/--show）前端 HTTP 转发后端执行、`--stop` 本地停机、`--help` 静态帮助；退出码 0 成功 / 2 参数矛盾 / 3 拉起可达失败 / 业务失败透传
- **模型管理**：魔搭免鉴权公开 API 纯 C++ 搜索/安装（下载完整性三层策略：流式 + chunked 应用侧解码 + 字节数/SHA-256 断言删残）；模型目录两层扫描（一层旧形态 + 两层 发布者/模型，LM Studio 同构）；--server 侧 30s 快照增量扫描，--list 读缓存
- **llama.cpp 本地构建**：`--install llama` 判定表（--update pull/clone+构建；bin/ 有产物零 git/cmake）到 %TEMP%/lingshu/llama.cpp，GPU 开关探测（CUDA/ROCm），产物按整批口径拷 exe 旁 bin/（llama-server.exe + 构建树运行时 DLL llama*/ggml*/mtmd*，含 llama-server-impl.dll + 可选 VC 运行库，小写文件名去重逐个 copy_if_different）
- **config.json**：首次运行自动生成；键白名单 port/models_dir（models 别名归一）；端口三档 ctl > config > 默认 8765；port 变更需重启后端
- **comm 反哺**：新增 `mylib_communication_git`（GitClient clone/pull/version）与 `mylib_communication_llama`（LlamaServer 生命周期 + LlamaApi HTTP 封装）两独立目标，各带库级测试

**2026-12-06 增强（--run 端点修复 + 自维护上下文前端化 + llama 进程清理，T10/T11/T10b 全过）**：

- **--run 走对话端点**：修复 `--run` 误用 llama-server 原始续写端点 `/completion`（模型把「你好」当文档开头续写训练语料、输出整段无关文章）的问题，改走 `/v1/chat/completions` + messages 数组 + `chat_template_kwargs.enable_thinking=false`；SSE 解析改读 `choices[0].delta`，reasoning 折叠不污染正文。
- **自维护上下文在前端 CLI**：多轮 history 只存于前端 `run_chat.cpp` 内存（不进 `--server` 后端常驻进程，遵循 C1）；轮次与字节预算合并为单键 `cil_max_history`（默认 8，为后续 UI 多对话窗预留），预算 = `context_length`（用户 --set 值，缺省取 gguf 最大上下文，再缺省 4096）× 1.5 字节/token，满后滑窗丢最旧整轮。
- **llama 退出不留孤儿**：本次自启的 llama-server 纳入 Windows Job Object（KILL_ON_JOB_CLOSE）收管，后端被强杀时 OS 自动回收；注册表启动期 `prune_dead_entries` 清死条目；正常退出链与 `--server` 停机链未动，8765/8081/8082 上用户自有实例绝不触碰。
- **验证**：全链编译成功，`ctest -C Release -R '^test_lingshu'` **14/14 Passed**，最终质量轮 A–E 全过、零新增改动。非阻塞遗留：`enable_thinking=false` 未实机验证、强杀收割真机人工验收未做、`context_length=4096` 显式与缺省不可区分。

详见 [examples/灵枢/README.md](examples/灵枢/README.md) 与 [docs/开发手册/examples/灵枢/README.md](docs/开发手册/examples/灵枢/README.md)。

### AI Tool 模块（2026-09-19）

新增外部 Python 工具管理框架，为 LLM 提供工具调用能力：

- **工具发现**：扫描 `res/tools/` 下各工具目录，执行 `--requirements` / `--help` 自动获取元信息
- **环境就绪**：自动创建/复用 Python 虚拟环境，安装依赖，全程无需手动干预
- **工具执行**：`ToolExecutor::execute()` 解析 LLM JSON → 匹配工具 → 在对应 venv 中执行 → 返回 JSON 结果
- **uv 自动发现**：通过 `Get-Command` 查找系统 uv，无需手动配置路径
- **中文路径支持**：新增 `comm::shell_w` 宽字符执行，解决 PowerShell 引号嵌套 + 中文路径编码问题

工具编写规则见 [docs/开发手册/ai/tool/02_tool_writing_rules.md](docs/开发手册/ai/tool/02_tool_writing_rules.md)。

### CV GPU 后端强化：DX12 补全 + 大图切分 + 缓存批处理 + 金字塔光流（2026-10-02）

- **R1 DX12 补全**：`compute_optical_flow` / `motion_compensate` / `blend_frames` 补齐 DX12 实现（此前仅 upscale 有 DX12 路径），公共脚手架 `Dx12ComputeFramework`（RAII，三段式提交：上传+UAV 过渡→dispatch→归位+读回）；修复 dispatch 与上传混录同段导致读回垃圾、输入纹理 UAV/SRV 状态不匹配两个继承缺陷 ⇒ **DX12 插帧链路首次可用**
- **R2 大图切分保护**：5 个 compute 着色器 GLSL+HLSL 新增 `tile_offset`/`tile_end`，整图常驻 + 按 tile（上限 2048、按设备 work_group_count 收紧）多次 dispatch；GL 补齐 `GL_MAX_TEXTURE_SIZE` 检查，超纹理上限仍硬拒绝回退 CPU；**同时修复存量 P0**：GL `set_uniform_int` 只写不读、命名 uniform 从未生效 ⇒ 全部改 `push_constant_1_N` 约定（float 位表示），GL/DX12 共用 `make_xxx_push_constants`
- **R3 性能优化**：GL 四 impl 迁移 RHI 纹理（废弃手工 glGenTextures/glBindImageTexture）；新增 `gpu_texture_cache`（GL 纹理 + DX12 staging 双 LRU，容量 8，键 `w|h|format|slot`）；DX12 command pool 成员复用；插帧 GL 路径 warp×2 批处理（同步 5→4 次，DX12 因批内 image UAV barrier 缺失保持逐级同步）；激活闲置 `m_cas_dispatcher` ⇒ 新增 `GpuBackend::cas_sharpen` / `ComputeManager::cas_sharpen` / `gpu.h` 对外入口（sharpness∈[0,2]、contrast∈[0,1] 夹取对齐 CPU）
- **R4 金字塔光流**：`interpolation::config` 新增 `pyramid_levels`（默认 2，clamp[1,4]，最粗层 <32px 自动减层）；新增 refine 着色器（初值=上层 flow ×2 上采样，±2 局部搜索），顶层复用 full-search，levels==1 与旧版逐位一致；DX12 检测 `TypedUAVLoadAdditionalFormats` 不支持时自动回退单层并告警
- **R10 遮挡感知混合**：DX12 合并多帧插帧新增遮挡感知 blend——前后向流一致性检测产出 r32_float 可见性图（R10b 勘误：软坡度线性衰减替代二值硬阈值，消除边缘逐帧 0/1 跳变的果冻感；vis 在 coord 直读而非经 warp 目标点间接采样，避免边缘门控与内容错配的碎片化），blend 权重按 `(1−t)·vis / t·vis` 归一化加权，消除运动边缘拖尾伪影（面条）；`interpolation::config::occlusion_aware` 门控（默认 true，与设备 TypedUAVLoad 支持取与），关闭或设备不支持时行为与之前完全一致（零新增开销）
- **R11 亚像素光流**：光流着色器（full-search/refine × GLSL/HLSL）在整数 argmin 后对 x/y 两轴独立 SAD 抛物线拟合（delta clamp ±0.5、邻域越界先 clamp 回搜索范围），输出分数流消除 warp 边缘 ±0.5px 错位及遮挡门控切换时的碎片化；`interpolation::config::flow_subpixel` 门控（默认 true），关闭时与 R10 行为完全一致
- **R12 warp 符号方向修复（P0 根因级）**：光流为前向流、插帧 gather 重构采样点应为 `coord−ratio·flow`（减号），而公共 warp 原语为加号且调用点传正 ratio ⇒ warp 内容沿运动反向偏移（面条/碎片化的真正根因，R8~R11 各轮属症状缓解；静态区域不受影响故长期未被发现）——全部插帧调用点改传负 ratio（GPU 7 处 + CPU 2 处，公共原语语义不动），DX12 单帧 API 经转发自动修复
- **R13 levels==4 + vis 空间中值**：合并插帧泛化 levels==4（顶层 1/8 分辨率 full-search ⇒ 全分辨率有效 ±128px，快速位移不再撞 ±64px 上限）；vis 图改单张 rg32f 并新增 ⑦¾ 空间中值批（复用 flow_median 算子），消除遮挡边界逐像素权重碎片切换；demo 配置改 4 层
- **R14 减计算量（2026-10-04）**：`interpolation::config` 新增 `block_size`（默认 8，clamp [4,16] 偶数，6 处硬编码调用点下传）与 `refine_static_skip`（默认 true，|init|<0.25px 直接输出初值跳过 refine 搜索）；`low_res_backward`（默认 true，仅 DX12 合并插帧 multi_level 生效）反向流仅金字塔最粗层 full-search + 1 个整图 upsample 批，省 (levels−1) 反向 refine 批 + (levels−1) upsample 批；四份光流 shader `block_sad` 加 `sad_limit` 早退（返回值 ≥ 当前 min_sad，argmin 逐位等价）；新增倍率自适应 upsample 算子 `k_flow_upsample_scale_*`（中心对齐双线性 + 幅值 ×(dst/src)，levels≥3 反向整图 4×/8× 正确）
- **R15 内存/带宽/同步（2026-10-04）**：RHI 层新增 `r16g16_float` 格式映射（types/gl_utils/dx12_utils/dx12_texture_staging）；光流链 rg32f→rg16f 全链切换（shader 14 处声明 + gpu_backend.cpp 21 处 staging，shader 内 SAD/中值/一致性累加保持 FP32；R16G16_FLOAT UAV load 与 rg32f 同属 `TypedUAVLoadAdditionalFormats` 门控，零新增回归面）；CPU 边界 bit 级 half↔float 转换工具 + 转换点配对（上传 ×5 读回 ×2，公共 API 仍 CV_32FC2）；DX12 单算路径层间 GPU 上采样（消除 2×(levels−1) 次 CPU 回读+resize+上传，新槽位 44/48+l/52+l）
- **R16 质量补偿（2026-10-04）**：warp（motion_compensate_shader）双线性邻域出界计数输出 alpha=n·255/4 软空洞标记（恒开，rgba8 通道语义扩展）；`hole_filling`（默认 true，blend 权重乘采样有效性后归一化——单侧空洞自动由另一侧填充、双侧空洞回退原样）；`edge_aware_blend`（默认 true，仅遮挡 blend：两补偿帧色差经 smoothstep(0.10,0.25) 得 conf，跨物体边缘区偏向 vis 胜者避免混色）；两开关关闭时输出与改动前逐位一致；独立 blend_frames/motion_compensate API 行为不变

详细文档见 [docs/开发手册/cv/README.md](docs/开发手册/cv/README.md)。

### CV 着色器拆分 + 双目相机 StereoCamera（2026-10-01）

- **GPU 着色器存放重构**：`include/CV/gpu/compute_shaders.h`（原 470 行单一着色器大文件）拆分为 `include/CV/gpu/shaders/` 每着色器一文件（lanczos_upscale / cas_sharpen / optical_flow / motion_compensate / frame_blend，各含 GLSL+HLSL 双变体，`namespace CV::gpu::shaders`）；原文件保留为门面（`gpu_backend_type` 枚举 + `get_xxx_shader` 选择器转发），`gpu_backend.cpp` 零改动
- **双目相机 `StereoCamera`**（`include/CV/camera/stereo_camera.h`，`StereoCamera : public CV::CameraBase`）：三种拼接布局 `stereo_layout{automatic, top_bottom, left_right, dual_device}`——automatic 按 2× 单目分辨率打开设备读回实际分辨率自动判定拼接方向；采集循环拆分拼接帧为左右目（成对缓存单 mutex，无撕裂）；`get_left_image` / `get_right_image` / `get_depth_image` 三种取图接口
- **深度计算**：自持专用深度线程（条件变量唤醒，GL 上下文线程独占）——GPU 路径 RHI OpenGL compute（SAD 块匹配着色器 `shaders/stereo_depth_shader.h`，tile 16×16 + 共享内存），GL 不可用或 dispatch 失败自动回退 `cv::StereoSGBM`（CPU，失败日志仅首次打印）；DX12 路径预留待实现；深度参数 `stereo_depth_params` 可 `set_depth_params` 动态调整（加锁快照）；runtime 内存池（BufferPool + MemoryToken）用于左右拆分与深度中间缓冲

详细文档见 [docs/开发手册/cv/README.md](docs/开发手册/cv/README.md)。

### CV 绘图子模块 + save_image 落盘（2026-09-28）

- **`CV::plot` 绘图**：纯面向过程 4 个自由函数——`draw_line_chart`（折线图）/ `draw_confusion_matrix`（混淆矩阵蓝白渐变）/ `draw_dataset_distribution`（标签分布柱状图）/ `draw_charts`（`std::variant` 混合多图拼版，cols 自动 `ceil(sqrt(n))` 网格）；用户只传数据，轴范围/nice 刻度/调色板/图例/计数标注全部自动推导；中文标签以序号降级（Hershey 无中文字体）
- **`CV::io::save_image` 补全**（原为未实现占位）：基于 `stb_image_write.h`，按扩展名分发 png/jpg/bmp，自动建父目录
- **错误处理**：全走 `mylib::result<T, cv_error>`；测试 `tests/cv/test_cv_plot.cpp` 19 用例全通过

详细文档见 [docs/开发手册/cv/README.md](docs/开发手册/cv/README.md)。

### CV ORB 封装优化重构（2026-09-15）

`CV::algo` ORB 封装重构为可复用检测器并全面增强，支持：

- **`OrbDetector` 类**：内部复用 `cv::ORB` 实例与灰度缓冲（`gray_buf_`），适合逐帧调用；构造时传入 `OrbConfig`
- **配置全面穿透**：`fast_threshold` 默认 20→10（低纹理调优）、新增 `score_type`（HARRIS/FAST）、`uniform_grid` 网格分桶均匀筛选（特征点不扎堆）
- **可选功能（配置驱动，默认零开销）**：`clahe_clip > 0` 启用 CLAHE 预处理；`enable_lsd` 启用 LSD 线特征（`OrbResult.line_segments`）；`detect_and_compute` / `detect` 新增 `mask` 参数
- **`orb_match_flann`**：FLANN + LSH 近似最近邻匹配（KNN + Lowe ratio test），大规模特征时优于 BF
- **日志去重**：仅检出数量变化时打印，避免逐帧刷盘

详细文档见 [docs/开发手册/cv/README.md](docs/开发手册/cv/README.md)。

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

### 代码规范
- 全中文注释和命名
- 关键逻辑必须添加注释
- 遵循项目现有代码风格

### 文档规范
- 任务完成后立即更新 README
- 记录上下文变更
- 维护 CHANGELOG

### Git 规范
- 任务完成且无错误后自动提交
- 提交信息清晰描述变更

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
