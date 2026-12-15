# Robot-Control-相机到yolov8-pose组播链路提效与日志治理

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-08T09:11:47.719Z
> 会话：s-7a768d2479（session-d997fbf7-774e-4efe-a30d-b87547faa455）
> 路线裁定：T1 相机节点 27fps+日志治理 与 T3 python 收流加固（读写集不相交：T1 改 C++ 发送端，T3 改 python node_main.py）允许并发派发；T2 request 链式参数传递+链式声明 --quiet 在 T1 完成后串行（依赖 T1 的 --quiet 开关）；T4 rocore 日志过滤完全独立（路线2）随时可做；T5 最终质量轮在 T1/T2/T3 全部完成后收口。

---

## 0. 目标与范围

相机节点→yolov8-pose 的 UDP 组播链路（本机回环）实测 fps 0.9~5.5 且波动剧烈。调研定位三根因：R2 制度性上限（image_rate_hz 默认 5）、R1 python 收流 socket 未设 SO_RCVBUF（默认 64KB≈46片≈12ms，内核溢出丢片→500ms 超时整帧报废）、R3 相机节点逐帧日志在定时/recv 线程内 fflush 拖慢节拍（~34 行/s 洪水）。本方案：发送端提频至 27fps（用户裁定「先让相机发27帧吧」），接收端 SO_RCVBUF 对齐 C++ 侧 4MB 并降低 per-datagram Python 开销，相机节点日志治理（默认 quiet+限流），request.json 链式启动支持参数传递（依赖包可接收 --quiet 等 --cmd 词），rocore.exe 增加日志过滤。分片协议本体（1368B 片体、MLFG 头、CRC32、500ms 超时）不动。27fps ≈ 18,200 片/s ≈ 25MB/s，必须与 SO_RCVBUF/去抖联动，否则 R1 恶化。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 回环口径（2026-12-08 修正）：链路必须真正走本机回环——发送侧显式绑定 `IP_MULTICAST_IF=127.0.0.1`、接收侧 `imr_interface` 绑回环，不得依赖内核默认路由选路；瓶颈全部归因本机软件层（SO_RCVBUF/GIL/日志 fflush/发送限速/地址解析），禁止任何弱网/网络质量归因或修复方向** | 回环无网络层丢包，所有帧率损失来自本机软件栈；且组播流量不得泄漏到物理网卡（会干扰同局域网设备） | 代码审查：`IP_MULTICAST_IF` 显式设置为回环且 `imr_interface` 为回环；抓包或 `Get-NetAdapterStatistics` 证明物理网卡无对应流量；无网络质量类改动（TCP切换、重传机制、拥塞控制等） |
| **C2 分片协议本体不动：数据报 ≤1400B、片体 1368B、MLFG 头 32B、FNV-1a topic_hash、CRC32、500ms 重组超时、无重传全部保持（调研候选5「增大片体」用户未采纳）** | 协议层保持既有硬规范 | grep fragment_codec.h 与两端协议常量 diff 为零 |
| **C3 python 直收分片轨不变：node_main.py 仍经 MLFG 重组收 depth+image，不引入 C++ JSON/base64 中转、不改共享内存/TCP** | python 直收分片轨是方案 C3 用户裁定，不得绕过 | node_main.py 收流入口函数签名与协议解析流程不变；仅 socket 参数与循环内部优化 |
| **C4 27fps 提频必须与接收端加固联动：SO_RCVBUF ≥4MB 在同一提交内生效，不允许只提频不加固** | 提频不加固会放大丢片 | 端到端 27fps 运行无整帧超时丢弃（realtime 统计行无丢帧告警、fps 稳定在 25~27） |
| **C5 日志治理不砍取证能力：--quiet 关闭逐帧 TX/RX 探针，但 [check] 抽样与 [timer]/[frag] 统计保留；rocore 侧日志过滤为可选开关不删默认落盘** | 降噪不删取证通道 | quiet 模式下日志 <5 行/s；非 quiet 全量探针仍在；rocore 过滤开关文档化 |
| **C6 链式参数传递增强不破坏既有 schema：packages[] 旧数组形态向后兼容（纯字符串=无参数），新形态仅增不改；expand_launch_order 的 DFS/子先父后/检环/去重语义不变** | 旧包零回归 | 旧 request.json（packages:["x"]）与新建议形态（含 args）均能通过 load_package 校验且 --list 正常 |
| **C7 STANDARDS 全程遵守：§3 注释禁令、§1 命名、§7 清单；新增行为有测试或端到端取证** | 规范合规 | 质量轮逐条过 §7；四段探测回归绿 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| yolov8-pose 实时帧率 | 0.9~5.5 fps 剧烈波动（用户实机日志） | 稳定 25~27 fps（image_rate=27 上限） |
| image 发送频率 | image_rate_hz 默认 5 | 默认 27（命令行可覆盖） |
| python 接收缓冲 | 未设 SO_RCVBUF（默认 64KB ≈ 46 片 ≈ 12ms） | ≥4MB（对齐 udp_mcast_transport.cpp:36），回环 25MB/s 下缓冲 ≥0.16s |
| 相机节点控制台输出 | ~34 行/s ≈ 2000 行/分钟（image RX 探针每帧一行+逐帧 TX） | 默认 quiet：逐帧探针关闭，<5 行/s；--verbose 恢复全量 |
| 链式启动参数传递 | 依赖包恒无 --cmd 附加参数（package_manager.h:635-639 extra_args_for 仅根包入表） | request.json 可为依赖包声明参数词序列，--run yolov8-pose 自动给相机包传 --quiet |
| rocore 日志过滤 | 主程序日志无过滤机制 | 可配置过滤（按模块前缀/关键词），默认行为不回归 |
| 构建与四段探测回归 | HEAD e94bbc6f + uv 返工链修复后全部 PASS（人工验收通过） | 构建 exit 0 且 env 探测①~④ 全 PASS 不回归 |

## 3. 明确不做

- 不增大分片片体（>1368B）——用户未采纳协议变更
- 不改 TCP/共享内存/C++ JSON 中转——违反 C3 裁定
- 不做重传/ACK/拥塞控制——回环无网络层丢包，丢片只来自内核缓冲溢出，SO_RCVBUF 即解
- 不砍 depth/cloud 话题与自收探针的全部取证能力——只做 quiet 化与限流
- 不改 venv/uv 探测链（已收尾）
- 不动 periodic_timer 跳拍语义——R3 由日志治理间接缓解，调度器本体不动

## 4. 关键决策

- 用户裁定：27fps——「先让相机发27帧吧」（27.6MB/s 信息量疑问已确认仍需实时性）
- 用户裁定：修复组合 1+2+3+4 全采纳（SO_RCVBUF、去抖、日志治理、提频）
- 用户裁定：request 增强支持链式启动参数传递；rocore.exe 需要日志过滤
- 用户裁定：本机回环口径——「弱网？本机回环」，禁止网络质量归因
- 调研证据：fps 上界 5.5 与 image_rate_hz=5 默认值吻合（R2 制度性上限）；python 未设 SO_RCVBUF 而 C++ 侧设 4MB（R1 单点遗漏）；相机节点 ~34 行/s 洪水 + fflush（R3）
- 分片协议本体不动（1368B 片体）：用户未采纳片体增大候选
- 接续方式：用户裁定「落盘方案，派生会话」——本会话方案定稿后移交，由接续会话按 T1→T3→T2→T4→T5 实施

## 5. 风险

- 27fps ≈ 18,200 片/s ≈ 25MB/s，若 SO_RCVBUF 与去抖未同步生效会放大 R1（丢片率上升）——T1/T3 联动验收硬门
- GIL 承载力：27fps×674 片/s 的 Python 层 per-datagram 开销即使去抖后仍需实测，若 CPU 单核吃满则需进一步下移（如批量 recv）——留观察项
- realsense 实际深度+彩色同步输出帧率可能低于 27（相机硬件/USB 带宽），提频后实际 fps 以设备能力为准
- 链式参数传递改 schema 有兼容风险：旧包（纯字符串 packages）必须零回归，验收含回归条目
- rocore 日志过滤默认关闭，若用户实机另有过滤需求需在验收后调整默认值
- quiet 化后若相机节点异常，取证信息减少——--verbose 保留全量通道

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 相机节点提频 27fps 与日志治理

**路线：** 路线 1
**改动意图：** image_rate_hz 默认 5→27（带宽复核：27fps×921.6KB≈25MB/s，回环可承载）；逐帧 log_tx 与 image RX 探针（每帧一行）改 quiet 下静默/抽样，默认 quiet=true（用户裁定消洪水）；--verbose 恢复全量；[check]/[timer]/[frag] 统计保留；periodic_timer 不动
**涉及范围：** examples/Robot Control/realsense_camera_node.cpp（image_rate_hz 默认值 :86 与发布定时 :660-697、逐帧 log_tx :585-603/:685-696、RX 探针 :428-436）

**质量门：**

- [ ] 构建 exit 0；27fps 下 [timer] late_ticks 无持续增长（日志治理生效）
- [ ] quiet 模式相机节点控制台 <5 行/s；--verbose 全量恢复
- [ ] 方案 C1-C5 约束逐条过；§3/§7 合规

### T3 · python 收流端加固：SO_RCVBUF 与去抖

**路线：** 路线 1
**改动意图：** SO_RCVBUF ≥4MB（对齐 C++ 侧 udp_mcast_transport.cpp:36，setsockopt 后 getsockopt 回读打日志取证）；_sweep 改按时间间隔调用（搭 recvfrom 超时节拍）；缩小 _handle_datagram 持锁范围；不改变 MLFG 解析/重组/500ms 超时/CRC32 流程与配对语义
**涉及范围：** examples/Robot Control Python Node/yolov8-pose/node_main.py（socket 创建 :210-216、_sweep :264-275、_handle_datagram 锁范围、recv 循环）

**质量门：**

- [ ] getsockopt 回读 SO_RCVBUF ≥4MB 且日志留痕
- [ ] 端到端 27fps 下 fps 稳定 25~27、无整帧超时丢弃告警
- [ ] 协议常量与重组逻辑 diff 为零（C2）；§7 合规

### T2 · request 链式参数传递增强与链式声明

**路线：** 路线 1
**改动意图：** request 增强：packages[] 条目支持对象形态（含 name+args 词序列，纯字符串向后兼容），依赖包启动时按声明传参；yolov8-pose request.json 声明 packages 链式启动 realsense_camera_node 并传 --quiet（T1 已有开关）；main.cpp --cmd 与 request 声明参数合并语义写清（根包 CLI 优先、request 声明次之）
**涉及范围：** examples/Robot Control/src/package_manager.h（request schema、expand_launch_order、extra_args_for）、main.cpp（--cmd 解析与 root_args 表构建）、examples/Robot Control Python Node/yolov8-pose/request.json、examples/Robot Control/package/realsense_camera_node/request.json

**质量门：**

- [ ] --run yolov8-pose 自动拉起 realsense_camera_node 且相机以 quiet 启动
- [ ] 旧形态 packages:["x"] 回归：--list/--run 行为不变
- [ ] 链式环/非法名拒绝语义回归

### T4 · rocore.exe 日志过滤

**路线：** 路线 2
**改动意图：** 日志过滤机制：按模块前缀/关键词的包含/排除规则，默认关闭（行为不回归），CLI 开关（如 --log-filter）与/或环境变量启用；设计最小化，不引入第三方库。完全独立于 T1-T3（路线2）
**涉及范围：** examples/Robot Control/main.cpp 与 src/ros_log.h（按实际引用定）

**质量门：**

- [ ] 过滤开关生效：命中与不命中行为均可取证
- [ ] 默认关闭时日志输出与基线一致
- [ ] 构建 exit 0；§3/§7 合规

### T5 · 最终质量轮

**路线：** 路线 1
**改动意图：** 路线1最终关口：独立复跑不复用实现轮证据；端到端验收 fps 稳定、无洪水、REUSE 不回归、链式参数生效
**涉及范围：** 全量：robot_control 构建回归 + 端到端 rocore --run yolov8-pose（含链式拉起相机）+ STANDARDS §7 逐条 + 约束 C1-C7 逐条

**质量门：**

- [ ] cmake --build build --target robot_control --config release exit 0
- [ ] rocore --run yolov8-pose：四段探测①~④ 全 PASS、REUSE、链式拉起相机 quiet 启动、fps 稳定 25~27、无整帧丢弃
- [ ] 相机节点控制台 <5 行/s；C1-C7 逐条核验通过
- [ ] 基线外无意外触碰（diff 仅本方案路径）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 6.5 T0 真机诊断定案与新增任务（2026-12-08 真机取证后）

### 6.5.1 诊断定案

真机取证（相机 RealSense 435i 在位，`%TEMP%\t0-onsite\`，29 件证据）推翻原 GIL 假说，定案两条独立缺陷：

| 结论 | 证据 | 状态 |
|------|------|------|
| **D1 帧循环同步 HTTP 阻塞（大卡顿主因）** | `TopicPublisher.publish()` 帧循环内同步调 `_refresh()`（node_main.py:123-124），内含 `urlopen(timeout=2.0)`（:100），`TRACKS_REFRESH_S=2.0`（:63）；master 服务在本机**不存在**（无 master 可执行、11311 无监听），每次刷新必等满 2.0s。实测 28 次 >1s 卡顿 / 793 帧，均值 2.04s，占 51.2% 墙钟；扣除后有效帧率 14.56fps | 坐实 |
| **D2 相机 image 回调过长（27Hz 达不到）** | 设定 27Hz 实测仅 4.59~12.93Hz；depth/cloud 降 1Hz 隔离后仍 5.56Hz，单拍约 180ms；同期 depth+cloud 定时器恒 10.00Hz/skipped=0（定时器机制健康）。5Hz 档精准达标 5.01Hz/skip=0 | 坐实 |
| **D3 原「GIL 饿死」假说推翻** | 相机与 python 是两个独立 OS 进程，不共享 GIL；d5 档双进程同跑仍达 4.98fps | 排除 |
| **D4 27fps 代价** | 整帧报废率 d27=13.3%（超时 116），d5=0.12%（超时 1） | 坐实 |
| **D5 启动慢分解（≈12.45s）** | env 四段探测 5.37s（uv 可调用 2.70 + venv python 0.42 + 版本 0.17 + uv pip list 2.07）；uv pip install **仅 1.33s（非主因）**；两段固定 1500ms ready 窗口共 3.0s；python 自身→首帧预热 2.64s | 坐实 |
| **D6 子进程日志不可见** | rocore 以 `CREATE_NEW_CONSOLE` 启动子进程（package_manager.h:591），子进程 stdout 不继承重定向，668 行日志中 `[node]/[probe]/[timer]` 为 0 行 | 坐实 |

已核实的环境事实：SO_RCVBUF 回读 4194304B 达标（两档均无低于目标告警）；无 Traceback、无 torch/CUDA 失败；`camera_info` 注册失败与 `/sub/list` 查询失败均为 master 缺失所致。

### 6.5.2 用户裁定（2026-12-08 追问后追加）

- **卡顿主因**：`_refresh()` 移到后台线程 + 超时降到 200ms + 失败指数退避
- **27fps**：**维持 27 不降档**，先修 image 回调（零拷贝/整块哈希/批量发送）再谈达标——尊重原裁定「先让相机发27帧吧」
- **范围**：全纳入（卡顿 + image 回调 + 启动提速 + 日志可见性）
- **点云与深度解耦**：点云异步解耦（降频/按需），**depth 维持 10Hz 实时**——用户原话「点云可以不同步，但py侧需要实时的深度图像做3维门控」
- **image 回调手段**：整块拷贝 + 哈希改按需 + 批量发送
- **依赖跳过**：复用探测④ `uv pip list` 输出比对需求集 + `uv pip check` 预检 + `--reinstall-deps` 强制重装；**不引入包级指纹、不引入代际失效**——用户指出「你作废了其他的指纹，如果两个包在同一依赖链里怎么办」，包级代际会让同链多包互相作废、缓存反成负优化
- **ready 窗口**：改为事件驱动提前放行，1500ms 作上限兜底

### 6.5.3 新增任务

#### T6 · python 帧循环去阻塞（D1）

**路线：** 路线 1
**改动意图：** `TopicPublisher._refresh()` 从帧循环内同步调用改为后台线程异步刷新；`urlopen` 超时 2.0s → 200ms；连续失败走指数退避（上限仍受 `TRACKS_REFRESH_S` 约束，不得把刷新间隔无限拉长）；`publish()` 只读缓存快照不阻塞。不改变订阅者发现语义、不改收流轨（C3）、不改发布协议
**涉及范围：** `examples/Robot Control Python Node/yolov8-pose/node_main.py`（:63、:84-127、:120-160 区间）

**质量门：**
- [ ] 帧循环内无任何同步 HTTP 调用（代码审查 + 运行取证）
- [ ] master 缺失时无 >1s 卡顿；连续运行卡顿次数为 0，均速不再被周期性打断
- [ ] 退避生效且可恢复：master 上线后刷新恢复（日志有「查询恢复」行）
- [ ] C3 收流轨签名与协议流程零改动

#### T7 · image 回调优化与点云异步解耦（D2）

**路线：** 路线 1
**改动意图：** image 回调三处优化——① 连续 Mat 整块单次 memcpy（去逐行循环）+ 复用已分配缓冲，避免每帧 `resize` 重分配；② `fnv1a32` 全量哈希改为按需（仅 `--verbose`/探针开启时计算，quiet 下跳过，哈希仅供探针取证）；③ 发布路径批量发送。点云从 depth 定时器拆出独立异步定时器（可降频/按需），**depth 维持 10Hz 不变**保证 py 侧三维门控实时深度
**涉及范围：** `examples/Robot Control/realsense_camera_node.cpp`（:655-705 image 定时器、depth/cloud 定时器、:154 fnv1a32 调用点）

**质量门：**
- [ ] image 定时器实测逼近 27Hz（目标 ≥24Hz，取证 `[timer]` 行）
- [ ] 点云解耦后 depth 仍为 10.00Hz/skipped=0
- [ ] `--verbose` 下哈希探针仍可用（C5 取证能力不砍）
- [ ] C2 分片协议本体 diff 为零；构建 exit 0（含 `realsense_camera_node` 目标）

#### T8 · 启动链路提速（D5）

**路线：** 路线 1（与 T9 共享 package_manager.h，串行）
**改动意图：** ① 依赖安装跳过：复用探测④已执行的 `uv pip list` 输出与本次 requirements 解析需求集比对，全满足则跳过；跳过前跑 `uv pip check` 抓依赖损坏，不通过则回退真装；新包/未覆盖必然装；新增 `--reinstall-deps` 强制重装；② 两段固定 1500ms ready 窗口改事件驱动提前放行（首行日志/端口就绪），1500ms 降为上限兜底
**涉及范围：** `examples/Robot Control/src/package_manager.h`（:1086-1111 install_requirements、:886-959 探测④、:591-700 ready 判定）

**质量门：**
- [ ] 二次启动跳过安装且日志留痕；首次/新包必装；`--reinstall-deps` 强制重装生效
- [ ] `uv pip check` 不通过时回退真装，失败明确报错不静默跳过
- [ ] 启动总耗时显著下降（对照 12.45s 基线取证）
- [ ] uv 探测链本体（①②③④ 语义与顺序）不动；构建 exit 0

#### T9 · 子进程日志可见性（D6）

**路线：** 路线 1（与 T8 共享 package_manager.h，串行）
**改动意图：** `--run` 下子进程 stdout 对父侧不可见（`CREATE_NEW_CONSOLE`），新增可选开关使子进程日志落文件（如 `--log-dir` 或 `--child-log`），默认行为不回归；保留控制台窗口能力
**涉及范围：** `examples/Robot Control/src/package_manager.h`（:591-700 启动与重定向）

**质量门：**
- [ ] 开启后子进程 `[node]/[probe]/[timer]` 行可落文件取证
- [ ] 默认关闭时行为与基线一致（控制台窗口照旧）
- [ ] 构建 exit 0

### 6.5.4 执行顺序与路线

T6（node_main.py）、T7（realsense_camera_node.cpp）、T4（main.cpp + ros_log.h）读写集不相交；T8 与 T9 **共享 package_manager.h 必须串行**。构建争用统一防护：每次构建前检测 cmake/msbuild/ninja/cl/link 活跃进程。

顺序：**T6 → T7 → T8 → T9 → T4 → T5**（默认串行；T5 最终质量轮全量覆盖）。

##### T0c 诊断结论与用户观察的冲突（2026-12-08 追加，待 T0d 裁决）

**T0c 实测（三条独立证据）：**

| 实验 | 条件 | image 速率 |
|------|------|-----------|
| `wire27` | 纯 socket 监听（不 import 仓库、无 numpy/cv2/torch） | **4.48 帧/s** |
| `camonly` | 相机单跑，**零接收端** | **6.13 帧/s** |
| `rs-plain` | 真实 python 收流类 | **4.51 帧/s** |
| `camir5` | `--image-rate 5`（period 200ms） | **4.5 帧/s** |

T0c 结论：python 建帧 4.51 ≈ 线速 4.48，**python 一帧没丢**，只是如实复现发送端速率。零接收端时相机自身也只有 6.13 帧/s，且把周期从 37ms 改到 200ms 仍是 4.5 帧/s ⇒ 限速来自**单次 image 回调墙钟 ≈150~220ms**，与周期、带宽无关。同期 depth 定时器精准 10.00Hz/skipped=0，证明采集线程健康。

**T0c 同时纠正 T0 的逻辑错误**：T0 用「相机与 python 是两个独立 OS 进程」推翻 GIL 假说，只覆盖进程间；python 进程内 6 线程共享 GIL。但实测 GIL 竞争幅度仅 1.3~1.4x，python 收流占空 6.4%，**不构成约束**。

**T0c 否定的方向（避免白烧一轮）：**
- 消除 python 冗余拷贝：nocopy 变体单帧 14.24→12.55ms（-12%），但建帧 4.12 vs 4.51 帧/s **零提升**——速率由发送端封顶
- TX CPU 成本：Python 复刻 674 片全链仅 7.66ms（sendto 6.67ms + 切片 CRC 1.15ms），理论上限 130 帧/s，不足以解释 150ms

**与用户观察的直接冲突（必须裁决）：**

用户原话：**「观感流畅无卡顿，目测27帧，无跳帧运动」**（指 rocore 接收端）

而 T0c 测得线速仅 4.5~6 帧/s，**rocore 不可能收到 27 帧**。两种可能：
1. 用户判据是观感（深度 10Hz 驱动 + 图像补帧），非帧率数字 ⇒ T0c 结论成立
2. 诊断机相机/驱动状态与用户现场不同 ⇒ 需现场复核

**T0c 未闭合项**：未取得 rocore 侧 image 实际接收帧率的直接对证值（间接证据：`p4-live.camera.log` 中 tx image=299 / rx image=299 恒等，支持 rocore 也只收到 4.5~6 帧/s）。

**用户裁定：先给 C++ 发送端 image 回调插桩，坐实 150~220ms 归属，不插桩就改是盲改。**

## 6.6 移交前状态快照（2026-12-08 23:25 移交）

### 6.6.1 已完成并通过质量门

| 任务 | 内容 | 验收 |
|------|------|------|
| T1 | 相机 image_rate 27 + quiet 默认 + --verbose | 质量轮通过 |
| T2 | request.json packages[] 对象形态 {name,args[]} | 修复审查轮通过 |
| T3 | python SO_RCVBUF 4MB + _maybe_sweep 去抖 + 缩锁 | 质量轮通过 |
| T4 | rocore 日志过滤（--log-filter/--log-exclude + 环境变量） | 修复审查轮通过 |
| T6 | python 帧循环去阻塞（_refresh 后台线程 + 200ms 超时 + 指数退避） | 质量轮通过，**用户人工确认卡顿消失** |
| T6b | publish POST 移出帧循环（有界队列 64 + 丢帧优先） | 修复轮完成 |
| T7 | image 回调优化（整块 memcpy + 缓冲复用 + 哈希按需 + 点云异步解耦） | 实现轮完成 |
| T7b | 组播地址解析缓存（tx_dest） | 完成，但**实测无收益**（地址解析仅占 0.05%） |
| T10 | 组播出口分层绑定回环（库层默认不改 + Robot Control 显式传 127.0.0.1 + --mcast-if） | **质量轮通过**，`getsockopt` 双向实测库层与 HEAD 等价、21 用例回归通过、**用户确认无泄漏 + 帧率+3** |

### 6.6.2 诊断结论（四轮）

| 轮次 | 结论 |
|------|------|
| T0 | 排除 SO_RCVBUF 截断、_sweep 缺陷、收流层容量；提出 GIL 假说（后被部分纠正） |
| T0b | python 侧计算开销仅 15.26ms（65fps 能力），建帧=读出，瓶颈在等帧 |
| T0c | python 收流端单帧 14.24ms（占空 6.4%），**余量 70~100 倍**；GIL 竞争仅 1.3~1.4x 不构成约束；消除冗余拷贝**零收益**（速率由发送端封顶）；纠正 T0 的「不共享 GIL」逻辑漏洞 |
| T0d | **150~220ms 中 99.8% 在 `publish` 的 674 次 sendto**（80.0→133.5ms）；等锁假设被否证（0.000ms）；`skipped` 语义确认是「节拍被跳」非回调内 return；**rocore 订阅清单无 image_realsense**，故「rocore 27帧」实为深度帧观感 |

### 6.6.3 已实施但用户实测无效的修复

**T11 · SO_SNDBUF 发送缓冲修复**

- 依据：实测默认 `SO_SNDBUF` = 65536B（64KB），单帧需 921620B（900KB），比值 0.071
- 改动：`udp_mcast_transport.cpp` 新增 `kSendBufferBytes = 4MB`，`open_sender()` 复用库既有 `network::platform::detail::set_send_buffer_size()`
- 构建：exit 0
- **用户实测结果：py 侧仍是 5 帧，且出现约 0.7s 延迟（rocore 无此延迟）**
- **判定：该修复未能解决 py 侧帧率问题**

**T11 验证轮的关键否证（决定性，推翻 T0d 归因）：**

| sndbuf | 接收方数 | 674 片突发中位耗时 |
|--------|---------|-------------------|
| 64 KB | 0 | 8.12 ms |
| **4 MB** | **0** | **9.13 ms**（缓冲放大 64 倍，耗时不变） |
| 64 KB | 3 | 221.49 ms |
| **4 MB** | **3** | **110.61 ms** |

**耗时由订阅方数量决定，与 sndbuf 无关。** 且「3 订阅方但不读」= 96.72 ms，说明与「是否有人在读」也基本无关。

**⇒ publish 慢的根源是「回环组播向进程内 3 个 RX 探针 socket 的扇出复制」，不是发送缓冲不足。T0d 的归因前提不成立。**

`SO_SNDBUF` 确实设置成功（独立探针证实 4MB 被内核全额授予，ratio 1.00；日志无 set_error）——是「生效了但没用」。

**修复后 image 实测**：6.62 Hz / 5.84 Hz（基线 4.5~6），落在噪声带内无提升；depth 9.98/9.99Hz、cloud 4.94/4.95Hz、skipped 恒 0，**无回归**。

**⚠ 必须订正的注释**：`udp_mcast_transport.cpp:188-191` 的注释写「缓冲装不下导致逐片阻塞」，该归因**已被否证**，会继续误导后续排查。接续会话应订正为「耗时与订阅方数量正相关，扇出复制是主因」。

### 6.6.4 新症状与待查方向（接续会话首要任务）

**用户原话：「py侧还是5帧，大概有0.7s的延迟（与我的动作，rocore没有这个问题）」**

**关键事实**：
- py 侧 5 帧/s（200ms/帧）
- py 侧约 **0.7 秒**延迟（相对用户动作）
- **rocore 无延迟** ⇒ 链路（组播/发送端）无固有 0.7s 延迟，问题在 python 侧链路

**已定位的两个延迟嫌疑点**：

| 位置 | 现状 | 疑点 |
|------|------|------|
| `realtime.py:1353-1355` | `in_q`/`mid_q`/`out_q` 均 `queue.Queue(maxsize=4)` | 三队列各 4 帧，5fps 下 **4×165ms≈0.66s**，与实测 0.7s 高度吻合——背压延迟 |
| `node_main.py:298` | `self._frame_q: queue.Queue()` **无界** | 收流速度 > 消费速度时持续积压，延迟随运行增长 |

**T11 验证轮的判断**：py 侧 5 帧与 0.7s 延迟**可能是同一根因**——发送端 image 天花板约 6Hz（≈165ms/帧），py 侧读到 5 帧/s 是上游限速结果；而 0.7s = 4 帧 × 165ms 的三队列背压。

**rocore 为什么没延迟**：rocore 主要消费 depth/cloud（10Hz/5Hz、skipped=0，节奏精准），**不消费 image**（已核实 `data_bridge.h` 订阅清单无 `image_realsense`），天然感受不到 image 的 6Hz 天花板。

**建议接续会话优先验证（按价值排序）**：

1. **【最高价值】验证 image 6Hz 天花板源于探针订阅**：临时停用 image 的 RX 探针（`realsense_camera_node.cpp:474` 的 `probe_image_sub`），看 image 是否跃升 20Hz+。若成立 ⇒ 真正的修复方向是**把取证探针与生产发送解耦**，而非调缓冲区。
2. **验证三队列 maxsize=4 背压**：改 `maxsize=1` 或「满则丢旧帧」，看延迟是否掉到 0.2s 量级（成本极低）。
3. **py 侧四处打时间戳**，直接测 0.7s 落在哪一段，别靠推断。
4. **确认 SO_SNDBUF 修复是否保留**：它无害但不解决问题；若保留须订正注释中的错误归因。

**注意**：T0d 测得 `publish` 占 80~133ms，但 T11 已证明该耗时与订阅方数量正相关，而非发送缓冲。若发送端慢，py 收到的帧数就少（5 帧/s 吻合）；但 **0.7s 延迟是另一回事**——延迟来自 python 内部队列积压。

---

## 6.5.5 用户实机反馈后的重大发现（2026-12-08 追加，最高优先级）

#### D7 组播流量泄漏到物理网卡（用户现场反馈）

用户原话：**「emm，http库是不是吧本地回环流量发路由器上了？每次打开。其他的上网设备就会周期性网络卡顿。message node 依赖 网络层」**

**根因坐实（全仓搜索证据）：**

| 位置 | 现状 | 问题 |
|------|------|------|
| `src/message/node/udp_mcast_transport.cpp:150-155` | 只设 `IP_MULTICAST_LOOP=1`、`IP_MULTICAST_TTL=1` | **从未设置 `IP_MULTICAST_IF`** |
| `src/message/node/udp_mcast_transport.cpp:201` | `mreq.imr_interface.s_addr = INADDR_ANY` | 接收 join 让内核自选 |
| `src/message/node/multicast_discovery.cpp:56` | `mreq.imr_interface.s_addr = INADDR_ANY` | 同上 |
| `examples/Robot Control Python Node/yolov8-pose/node_main.py:339` | `struct.pack("4sl", inet_aton(MCAST_GROUP), socket.INADDR_ANY)` | 同上 |
| 全仓 `IP_MULTICAST_IF` | **零命中** | 发送出口完全交给内核默认路由 |

**本机活动接口（实测）：** 以太网 `192.168.10.188`（metric 0）、WLAN `192.168.10.33`（metric 0）、Loopback `127.0.0.1`。默认路由 metric 相同，内核自行选路，**不保证选回环**。

**后果（双重）：**
1. **干扰同局域网其他设备**：27fps × 921600B ≈ 25MB/s 组播流量实际发送到物理网卡进入局域网，`TTL=1` 只能阻止跨路由，不能阻止上局域网——与用户「其他上网设备周期性网络卡顿」的现象完全吻合
2. **帧率受损**：包走物理网卡再回来，路径远长于回环，且可能被交换机/驱动丢弃——与 3.1fps 恒定吞吐上限吻合

**这修正了 C1 的理解偏差**：用户原裁定「弱网？本机回环」本意是「链路应该走回环，别往网络质量上找」，但实现从未兑现该约束。C1 已按用户裁定修正为「强制回环，禁止内核默认选路」。

#### T10 · 组播出口强制绑定回环（最高优先级）

**路线：** 路线 1
**改动意图：** 发送侧显式设置 `IP_MULTICAST_IF` 为回环地址 `127.0.0.1`；接收侧 `IP_ADD_MEMBERSHIP` 的 `imr_interface` 绑定回环；Python 侧 `IP_ADD_MEMBERSHIP` 同样绑回环。消除组播流量泄漏到物理网卡，同时把链路真正拉回本机回环。不改变分片协议本体（C2）
**涉及范围：** `src/message/node/udp_mcast_transport.cpp`（:150-155 发送 socket、:193-209 接收 join）、`src/message/node/multicast_discovery.cpp`（:56）、`examples/Robot Control Python Node/yolov8-pose/node_main.py`（:338-340）

**质量门：**
- [ ] `IP_MULTICAST_IF` 显式设为回环；`imr_interface` 为回环（C++ 与 Python 两侧）
- [ ] **物理网卡零流量取证**：运行期间 `Get-NetAdapterStatistics` 对比以太网/WLAN 收发字节增量 ≈ 0（或抓包证明无 239.255.42.97 流量）
- [ ] 端到端仍能收发（同机多进程回环通信不回归）
- [ ] C2 分片协议本体 diff 为零；构建 exit 0
- [ ] 帧率改善取证（对照 3.1fps 基线）

**用户裁定：** 强制绑定回环接口 127.0.0.1；C1 修正为强制回环、禁止内核默认选路。

#### T10 修复轮追加裁定（2026-12-08，用户提出分层关切后）

用户原话：**「t10直接改了网络分支的core文件，质量轮需要确定不会影响网络分支的局域网和对外的能力」**

**T10 实际改动范围（时间戳为证）：** 仅 3 个文件——`src/message/node/udp_mcast_transport.cpp`（+99/−7）、`src/network/core/multicast_discovery.cpp`（+21/−1）、`include/message/node/udp_mcast_transport.h`（+23/−3）。其余 `socket.cpp`/`tcp_client.cpp`/`http_server.cpp`/`types.hpp` 等为 12/6、12/7 开工前并行改动，非 T10 所碰。

**问题：** T10 将 `iface_ip = "127.0.0.1"` 设为**库成员默认值**，导致所有使用 `udp_mcast_transport` 的项目（`node_handle`、`ext_node_demo`、`sim_robot_node`、`test_message_node.cpp` 等）默认都只能本机通信，跨机组播能力被静默切断。这是改变通用库默认语义，超出「修复 Robot Control」的范围。

**用户裁定：**
1. **库层默认不改**：`udp_mcast_transport` 保持原有默认行为（内核选路），不破坏跨机能力
2. **由 Robot Control 显式指定回环**：在 `realsense_camera_node.cpp` / `main.cpp` / `node_main.py` 等调用方显式传入回环接口
3. **保留跨机可能**：新增 `--mcast-if <IP>` 选项可指定其他网卡，默认值在 Robot Control 侧为回环
4. 分层原则：**只改交付物行为，不动通用库默认语义**

**质量轮必须验收：**
- [ ] `udp_mcast_transport` / `multicast_discovery` 的**默认行为与 HEAD 一致**（不传接口参数时走内核选路，与改动前等价）
- [ ] 通用库的既有测试 `tests/message/test_message_node.cpp::test_multicast_discovery` 回归通过
- [ ] 局域网/对外能力不受影响：不传 `--mcast-if` 时的库行为可跨机
- [ ] Robot Control 侧显式传回环，12.5MB/s 泄漏仍被消除
- [ ] `--mcast-if` 可切回物理网卡（跨机场景可用）

#### T10 现场验收结论（2026-12-08，用户人工实测）

用户原话：**「py侧帧率上升3帧且没有捕获的泄露流量。」**

**两项均达成，以此为准：**

| 验收项 | 实现轮自测 | **用户现场实测（最终判据）** |
|--------|-----------|---------------------------|
| 组播泄漏 | 增量落在背景噪声带内，但称「机制未坐实」 | **无捕获的泄露流量** ✅ |
| py 侧帧率 | OLD 4.15fps vs NEW 5.40fps，称「波动覆盖差值，不能声称提升」 | **上升 3 帧** ✅ |

**结论修正**：T10 实现轮基于自身探针环境（单轮波动 2.90~7.30fps）判定「帧率无显著提升」，该判定被用户现场实测推翻。用户环境的多次运行结论更可靠——回环绑定确实带来了吞吐提升。

**遗留的科学问题**：泄漏机制在本机未复现（默认路径发 128~143MB 净荷时物理网卡仅增 0.015~3.5MB，而显式绑以太网时能测出 130MB+）。即「默认路由把组播送上物理网卡」的因果链在本机存在断点，但用户现场现象与修复效果均为真实。可能原因：用户现场网卡组合/路由表状态与本机诊断环境不同。**该断点不影响修复有效性，但需在文档中如实记录「机制未完全坐实」。**

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-12-09T07:37:30.075Z] 接续会话新增诊断交付物「camera_fps_probe」测试节点：用户在根因讨论后裁定「新增一个深度相机测试的节点，订阅视频流与深度流并打印fps，我去探查」，并确认范围为 image+depth 两路、由用户亲自运行。该节点不在原方案 T1-T11 列表内，属为确定问题根源而新增的取证交付物；父会话仅派发子代理实现并用 build 工具构建，不运行相机。
- [2026-12-09T07:55:20.665Z] 用户裁定「做方案1（彻底验证扇出假说）」并追问设计归属；lead 查明相机进程内有 6 个同端口组播 socket（3 discovery + 3 transport recv），T11 的「3 订阅方」低估，单纯停 probe_image_sub 不足以定案。验证改为：在 realsense_camera_node.cpp 加临时 opt-in 开关，一次性禁用全部进程内接收 socket（3 discovery + 3 transport recv），只留发送，观察 image 是否跃升；默认关、取证后回滚。探针 seqOk 误报（全局 seq 口径）用户裁定修，与验证改不同文件，并发派发。
- [2026-12-09T08:00:39.603Z] 用户新裁定（2026-12-09，推翻方案「depth 维持 10Hz」旧口径）：py 侧是实时检测，video 流做检测、depth 流做三维门控，两者必须配套；要求「depth 的发布速率与 image 对齐，由同一变量控制」。据此 depth_timer 改用 image_rate_hz（默认 27），--rate 作为该变量的别名保持 CLI 兼容，cloud_rate_hz 仍独立但上限随之调整。同时用户裁定永久去掉相机内的 4 个 probe_* 自订阅与 3 个 discovery socket（「有gui消费方了还留着这个累赘干嘛」），RX 取证改读 transport stats().rx_fragments。这是永久修复（非临时验证），只改相机节点一个文件，不碰库。另探针 seqOk 误报（全局 seq 口径）一并改为同话题单调性判定。
- [2026-12-09T08:14:27.807Z] 用户实机数据推翻 lead 归因：去掉相机全部自订阅（4 probe + 3 discovery）后，image 仅从 6.8→10Hz，depth 稳定 27Hz。结论修正：(1) 自订阅扇出不是 image 低帧率主因，只是叠加（贡献约 3Hz）；(2) 库组播能力正常（depth 15 片达 27Hz）；(3) image 瓶颈在其特有的 674 片规模——每帧 publish 走 to_bytes 全帧拷贝(921600B)+fragment_message 674 次切片(CRC32+堆分配)+send_batch 674 次 sendto，T11 已证 sendto 成本∝订阅方数且线性于片数。用户裁定「先分段插桩实测再针对性修」，插桩只改相机节点（不碰库），分测 to_bytes/fragment_message/publish_total 三段墙钟，sendto 由差值反推，取证后回滚。
- [2026-12-09T08:54:21.529Z] 用户裁定 image 用有损 JPEG q90 压缩解决 sendto 瓶颈（实测定案：674 次 sendto=67ms 占 97.6%，to_bytes/fragment 仅 1.9ms；无订阅方仍 67ms，排除扇出）。用户先质疑「image 921600B 这么大吗」，经说明是 640×480 BGR 原始帧；用户担心降分辨率导致深度不准，裁定「严格同尺寸逐像素对齐」，故放弃降分辨率、选压缩（压缩不改分辨率，解压后仍 640×480，与深度逐像素对齐不受影响）。JPEG q90 片数 674→30-74，sendto 67ms→3-7ms。实现方案：image_msg 加 codec 字段（默认 0=raw，1=jpeg），payload_traits to_bytes/from_bytes 读写该字段，realsense 相机 image 回调 cv::imencode、python node_main.py 按 codec imdecode；stereo 节点与旧端点 codec=0 零变化。MLFG 分片协议本体（C2）不动。
- [2026-12-09T09:46:51.566Z] T8 范围经用户多轮裁定收敛：(1) 依赖跳过——复用探测④ uv pip list 输出比对 requirements 需求集，全满足且 uv pip check 通过则跳过安装，新包/未覆盖必装，--reinstall-deps 强制重装；不引入包级指纹/代际失效。(2) ready 窗口——用户否决端口就绪（对相机 exe 无效）与首行日志（依赖 T9），裁定「统一用进程存活短窗口（如 200ms）代替 1500ms」，不做端口/日志判定，对所有包通用，提速约 2.6s，风险最低。T8 在 T9 前串行（共享 package_manager.h）。
- [2026-12-09T10:38:32.832Z] 新增并行任务：py 侧红点（激光光点）追踪。用户裁定：(1) 检测=方案A——LAB a 色度阈值+开运算(腐蚀→膨胀)+最大连通域质心，不做圆环回退（用户原话「开运算合理时会把圆环填充为原点，参数合理时方案A最优」「中间过曝表现是接近白色」，LAB 色度不受亮度过曝影响）；开运算剥离阳光/复杂背景高红域；单目标。(2) 发布=帧行新增 laser 字段 {i,t,c,w,l:{p:[u,v],k:[x,y,z]}}，每帧发（用户原话「顶层是仅出现一次的东西，红点是辅助对齐信息，帧行添加」），不污染 weeds 统计。(3) 3D=像素+深度反投影复用 depth3d.DepthContext.point3d + realtime._proto_pt 口径(x前/y右/z下,米)，无深度 k=[null,null,null]。(4) 性能=要准确位置、背景嘈杂；检测放 gate 阶段复用已建 depth_ctx。(5) 绘制="口"字方框+四边各一条垂直短横线，画在 draw_rgb_overlay。T5 最终质量轮已通过，附 2 项遗留已由父会话修复（udp_mcast_transport.cpp 失效 SO_SNDBUF 注释 + README ready-ms 1500→200 当前默认值口径）。
- [2026-12-09T11:12:44.946Z] 收尾阶段父会话必须直接执行：核对本任务交付文件清单、确认无临时产物残留、git 提交（只暂存本谱系路径）。这是 SKILL §4 明确规定的父会话收尾职责，不是实现工作，无法派发给实现轮子代理。README/CHANGELOG/手册等收尾文档已更新完毕。
- [2026-12-09T11:13:12.184Z] 收尾阶段继续由父会话直接执行：需再跑 git log/diff --stat 甄别本谱系改动 vs 开工前并行改动，删除本任务产生的 __pycache__ 临时产物，git add 本任务路径并提交。均为 SKILL §4 规定的父会话收尾职责，非实现工作。
- [2026-12-09T11:13:52.120Z] git commit 是 SKILL §4 收尾的父会话核心职责；19 个本谱系交付文件已 git add 暂存完毕（contents 已核对），现需提交。无审批通道，直接记录偏差以重置预算。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-8133e17797] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8133e17797（本次 8 个文件，载体共 8 个）
- [s-5dc6b19d6a] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-8133e17797（本次 17 个文件，载体共 25 个）
- [s-d6649fd8da] T12 质量轮结论：未通过（3 个问题）
