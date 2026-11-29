# Robot Control —— 机器人控制系统主程序（示例）

> 方案：`docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`
> 当前进度：T1 骨架 + 跨进程组播 → T2 property-grid 反哺 → T3 五区布局 → T4 中央 3D 视图与取点工具 → T5 数据链路闭环与配置 → **T6 反哺清单核对与手册同步**（T7 最终质量轮 待做）
> 包管理（`--list`/`--run`）：`docs/compose/plans/2026-11-29-robot-control-package-launcher.md`（T1/T2 已实现，见 §2.1）

## 1 这个示例是什么

仿 ROS 的机器人控制主程序：UI 主程序 exe 走 rhi 后端 **gl 路径**（`opengl_window_adapter` 2D/3D 混排帧流程），按 rviz 参考截图实现五区布局、双侧页签、Displays 属性树、**中央 3D/地图渲染视图与视图取点交互**、内嵌终端与快捷指令；`sim_robot_node` 作为独立 exe 演示跨进程组播接入（同协议即未来真实硬件节点的接入方式）；`ext_node_demo` 是**外部第三方节点接入验收物**（方案 C3）。

| 产物 | 路径（构建后） |
|---|---|
| 主程序 `rocore`（**留根**） | `build/bin/<cfg>/Robot Control/rocore.exe` |
| 模拟驱动节点（包 `sim_robot_node`） | `build/bin/<cfg>/Robot Control/package/sim_robot_node/sim_robot_node.exe` |
| 外部节点验收物（包 `ext_node_demo`） | `build/bin/<cfg>/Robot Control/package/ext_node_demo/ext_node_demo.exe` |
| python 节点包 `python_sidecar`（构建复制） | `build/bin/<cfg>/Robot Control/package/python_sidecar/{announce,publish,subscribe}.py` + `request.json` + `requirements.txt` + `models/robot.stl` |
| 包清单 | 各包目录内 `request.json`（源端入库 `examples/Robot Control/package/<包名>/`，POST_BUILD 复制） |
| 配置 | `rocore` 旁 `config/robot_control.json`；sim/ext 各在自己包目录 `config/`（POST_BUILD 随 `$<TARGET_FILE_DIR>` 复制） |
| STL 资产 | `build/bin/<cfg>/Robot Control/assets/robot.stl`（rocore 旁）；D10 另复制 `package/python_sidecar/models/robot.stl` |
| 运行时 DLL | sim 包目录 **26** 个 / ext 包目录 **7** 个 DLL（MSVC 运行时 + vcpkg applocal 随 `$<TARGET_FILE_DIR>` 跟随） |

> 产物名说明：CMake target 仍为 ASCII 的 `robot_control`（C6），产物名 `rocore`（robot control core）—— 用户 2026-11-28 显式裁定覆盖「中文 OUTPUT_NAME」先例，仅限本示例，已记入方案 §7 台账。

### 1.1 三个 exe 的角色

| exe | 角色 | 依赖面 |
|---|---|---|
| `rocore.exe`（CMake target `robot_control`） | **UI 主节点**：rhi 后端 gl 路径起窗口，五区布局 + 中央 3D 视图 + 数据桥订阅回填 + 返航/快捷指令下发；组播组内发布 `ui_status`/`shutdown`/`home_point`/`quick_cmd`，订阅 `heartbeat` 与全话题数据 | ui / rhi / engine / message / parser / SDL2 |
| `sim_robot_node.exe` | **模拟驱动节点 demo**：按 §4.4 频率发布 odom/scan/battery/tf/map/path/costmap/pointcloud/depth/heartbeat，接收返航点与快捷指令并行为化响应——同协议即未来真实硬件节点的接入方式 | message / parser / runtime / network（**无 UI 依赖**） |
| `ext_node_demo.exe` | **外部第三方节点接入验收物**（方案 C3）：只链接 message+parser，证明第三方节点无需本程序任何 UI 侧模块即可挂上同一组播协议 | message / parser / file / runtime / network（**无 UI/rhi/engine/SDL2 依赖**） |

## 2 构建与运行（方案 §8 口径）

```powershell
# 配置（一次性）
cmake -S . -B build -DMYLIB_BUILD_TESTS=ON -DMYLIB_BUILD_EXAMPLES=ON
# 构建（<cfg> = Debug | Release）
cmake --build build --config Debug
# 定向构建本示例（三产物）
cmake --build build --config Debug --target robot_control sim_robot_node ext_node_demo
# 运行主程序（不带包参数 = 只起 GUI）
build\bin\Debug\Robot Control\rocore.exe
# 包管理（§2.1）：列包 / 按包名拉起（链式，全部成功才进 GUI）
build\bin\Debug\Robot Control\rocore.exe --list
build\bin\Debug\Robot Control\rocore.exe --run sim_robot_node
# 单跑节点（包目录内直启，package/ 新路径）
build\bin\Debug\Robot Control\package\sim_robot_node\sim_robot_node.exe
build\bin\Debug\Robot Control\package\ext_node_demo\ext_node_demo.exe
# 自动化冒烟（T3 11 步 + T4 9 步 + T5 数据链路取证，退出码 0）
build\bin\Debug\Robot Control\rocore.exe --smoke --stats-every 60 --inject-home --shot <ASCII 路径.png>
# 测试（聚焦，跳过会挂起的 test_message_comprehensive；--timeout 240 必带）
ctest --test-dir build -C Debug --output-on-failure -R "(ui|message|engine|runtime)" -E comprehensive --timeout 240
```

> `--shot` 不能直接写含中文的路径（`stbi_write_png` 限制，T1/T3 先例）：先写 `%TEMP%` 的 ASCII 文件，再移动到 `logs/`。

rocore 须从终端运行以获得子进程 stdout（双击/无控制台启动时子进程输出无处写入）；所有验收命令均在终端执行。

**主程序命令行参数**：

| 参数 | 说明 |
|---|---|
| `--smoke [帧数]` | 自动事件冒烟（默认 420 帧），到时自动关窗退出 |
| `--shot <路径>` / `--shot-frame <帧号>` | 在指定帧读后缓冲写 PNG（swap 之前） |
| `--mock` | **一键切回 mock 数据**（§4.9 留的开关）：不建立订阅，界面标记回 `MOCK(4.9)` |
| `--stats-every <帧>` | 每 N 帧打一行 RX 计数 + 分片统计（默认 60，0=关闭） |
| `--inject-home` | 自动化验收用：帧 120/160/200/240 依次下发 home_point 与 go_home/pause/resume |
| `--resize-test` / `--dropdown-test` | T4 修复轮取证探针（五区重排 / 下拉弹层） |
| `--list` | 扫描 exe 旁 `package/`，逐目录校验 `request.json`，**每行打印一个有效包名后即退出**（不建窗、不联网、不 init 组播）；`package/` 不存在 → 输出空、退出 0。与其它参数同传时 `--list` 优先（先于 `--run` 判定）。已知口径见 §2.1 |
| `--run <包名>` | 按包目录 `request.json` 拉起包（exe 直启 / python = venv 复用或创建 + 幂等装依赖 + 启 entry），链式展开 `packages[]`（**子先父后**），**全部成功才继续进 GUI**；任一步失败 → 回收已启动子进程 + 非零退出（1）+ 不建窗。可与 `--smoke`/`--stats-every` 等叠加（实测 `--run sim_robot_node --smoke 600` 退出 0）；缺包名参数退出 1。详见 §2.1 |

**sim_robot_node 命令行参数**：

| 参数 | 说明 |
|---|---|
| `--duration <秒>` | 到时自动退出（0 = 直到收到 shutdown 话题） |
| `--name <节点名>` | 默认 `sim_robot_node` |
| `--drop-rate <0..1>` | 发送侧人为丢片概率（验收 §4.4 重组超时丢弃） |
| `--reorder` | 分片发送前打乱顺序（验收乱序归位） |
| `--quiet` | 抑制每帧话题日志 |

### 2.1 包管理启动器（--list / --run，方案 2026-11-29）

exe 旁新增 `package/` 目录：每个子目录是一个**包**，以 `package/<包名>/request.json` 声明如何启动；`rocore.exe --list` 列出全部有效包，`--run <包名>` 统一拉起（D1/D2）。

**包布局（构建后 `build/bin/<cfg>/Robot Control/`，rocore 留根）**：

```
rocore.exe                        # 主程序留根（不在任何包目录内）
config/  assets/  log/            # rocore 自己的配置/资产/日志
package/
├── .venv/python-3.12/            # python 包共享 venv（--run python 包首跑时创建）
├── sim_robot_node/               # sim_robot_node.exe + request.json + config/ + 26 DLL
├── ext_node_demo/                # ext_node_demo.exe  + request.json + config/ + 7 DLL
└── python_sidecar/               # announce/publish/subscribe.py + request.json
                                  # + requirements.txt + models/robot.stl
```

**request.json schema（D2 全字段）**：

| 字段 | 必填 | 类型 | 说明 |
|---|---|---|---|
| `name` | 否 | string | 缺省 = 包目录文件夹名 |
| `type` | 是 | string | `exe` 或 `python` |
| `entry` | 是 | string | 相对**包目录**的路径（exe 名 / py 脚本名），非空字符串 |
| `python` | `type=python` 必填 | string | Python 版本，如 `"3.12"` |
| `requirements` | `type=python` 必填 | string | 依赖文件相对**包目录**的路径，如 `requirements.txt` |
| `models` | 否 | string[] | 模型文件相对包目录路径；**缺失仅告警继续**（D8） |
| `packages` | 否 | string[] | 链式依赖包名（D4/D7） |

**有效性判定**（`--list` 只列有效包、`--run` 只接受有效包）：JSON 可解析 + 根为对象（`is_object`）+ `type ∈ {exe, python}` + `entry` 为非空字符串 + `type=python` 时 `python`/`requirements` 亦为非空字符串。任一不满足 → 该目录不算包：`--list` 不列出，`--run` 报「request.json 缺失或未通过 D2 校验」退出 1。`--run` 的包名参数拒绝路径分隔符与 `..`（D8，仅允许简单文件夹名）。

**venv 路径（D3）**：exe 旁 `package/.venv/python-<版本号>`（本批为 `package/.venv/python-3.12`），**同版本包共享**；`--run` 时存在即启用、不存在用 uv 创建（`uv venv --seed --python <版本>`），随后按 `requirements` **每次 --run 幂等安装**（uv 对已满足依赖 no-op，可反映 requirements 变更；安装失败即中止）。

**链式语义（D4/D7）**：`packages[]` 按**声明序 DFS** 展开、**子包先启动父包后启动**；访问集（in_stack）检测环，**发现环即报错中止**；任一步失败（包目录不存在 / request 无效 / entry 文件缺失 / venv 创建失败 / 依赖安装失败）→ 终止已启动子进程 + 非零退出 + **不进 GUI**。演示链声明：`sim_robot_node` 的 `packages` 含 `ext_node_demo`，故 `--run sim_robot_node` 即按「先 ext 后 sim」拉起完整两节点拓扑（日志 `启动顺序（子先父后）: ext_node_demo -> sim_robot_node`，两节点心跳互通）。

**子进程生命周期（D5）**：全部子进程句柄登记，优先 Windows Job Object（`KILL_ON_JOB_CLOSE`，rocore 崩溃也回收），退出路径显式终止兜底；rocore 正常退出/关窗/失败 return 均回收、无残留（证据 `logs/run_t2_11_lifecycle.log`：exe 路径回收 2 个、python 路径回收 1 个，退出后进程清单为空；venv 的 `Scripts/python.exe` 是 shim，其拉起的基础解释器孙进程同样随 Job 一并回收）。

**python_sidecar 接入与测试口径**：源在 `examples/python_sidecar/`（三 py + `request.json` + `requirements.txt`），构建时**按文件名逐个复制**进 `package/python_sidecar/`（5 文件，不带 `__pycache__`）；`request.models` 声明 `models/robot.stl`（D10，构建从本示例 `assets/` 复制进包，源端 python_sidecar 不放模型）。

- 首跑 `rocore.exe --run python_sidecar`：创建 `package/.venv/python-3.12` + 装依赖（**含 venv 创建约 6 s** 才进 GUI），随后 `-u` 启动 `announce.py`；
- 二跑：**venv 复用不重建**（日志 `venv 复用（不重建）`），但每次 `--run` 仍幂等跑一次 `uv pip install`（约 **0.3–0.4 s**，`uv exit=0`）——属 D3 既定语义；
- `announce.py` 输出三行：`[announce] HTTP 收消息: http://<host>:8899/msg/<topic>`、`[announce] 组播公告: …`、`[announce] 运行中… Ctrl+C 退出`；**端口 8899** 开始监听即为就绪口径；
- python 子进程以 `-u` + `PYTHONUTF8=1` 启动，保证子进程 stdout 与 rocore 的 UTF-8 日志**同流不乱码**。

**共享 venv 限制**：同版本 python 包共享同一个 `package/.venv/python-<版本>`；本批三包中仅 `python_sidecar` 一个 python 型，**实际无冲突**；若将来多个同版本 python 包依赖互相冲突，启动器不做隔离，需由使用者自行拆版本或调整依赖。

**venv 创建的 D3 适配事实（未改库，C2）**：库 `python::venv_create` 拼 uv 命令时未给含空格路径加引号，本示例路径含空格（`bin/<配置>/Robot Control/`）会令 uv 报错退出 → 实现为**先调库、失败回退** `python::uv` 的单引号形态 `venv '<路径>' --seed --python <版本>`，成败仍由库 `venv_check()` 判定，回退与原因逐次打 `[run]` 日志留证。

**已知口径（按 T1/T2 质量轮裁定）**：

- `--list` 进程 stdout 除 **3 行包名**外，另有 2 行库全局单例日志（`<Language>` 构造 / `<uid_manager>` 析构）+ 尾部 `ESC[0m`——均产生于 `main()` 之外、属库侧，**C2 零库改动禁改**；故口径 = **包名行恰 3**（字典序 `ext_node_demo` / `python_sidecar` / `sim_robot_node`），不苛求进程 stdout 恰 3 行；
- 库 `<Python>` 等日志行的路径部分为 GBK 字节在 UTF-8 控制台下**花屏**，取证以本实现的 `[run]` 行为准（`[run]` 行以 UTF-8 输出，路径显示正常）；
- python 首跑含 venv 创建约 6 s、二跑起每次 `--run` 仍幂等装一次依赖（0.3–0.4 s）——均属 D3/D6 既定语义，非性能回归。

**证据索引**：`logs/pkglist_t1.log`（--list 三包名 / 10 个坏包排除 / package 缺失空输出）、`logs/run_t2_01…run_t2_11_*.log`（链式顺序与心跳、venv 首跑/二跑、失败四例、环检测、models 告警、生命周期采样）。

## 3 目录结构

```
examples/Robot Control/
├── main.cpp                 # 主程序：窗口/帧流程/事件泵/取点接线/数据桥/冒烟
├── sim_robot_node.cpp       # 模拟驱动节点（全话题发布 + 指令响应，T5）
├── tools/ext_node_demo.cpp  # 外部第三方节点接入验收物（只依赖 message+parser）
├── CMakeLists.txt           # 门禁 + 链接配方 + config/assets 复制 + package/ 输出改位 + 三产物
├── assets/robot.stl         # 机器人网格（自有，见 §6）
├── config/robot_control.json
├── package/                 # 源端包清单（T1/T2，§2.1；仅入库 request.json）
│   ├── sim_robot_node/request.json   # packages 含 ext_node_demo（D7 演示链）
│   └── ext_node_demo/request.json
├── src/
│   ├── app_config.h         # 配置读取（exe 旁 config/，T5 扩全字段）
│   ├── package_manager.h    # 包管理：--list 解析校验 / --run 链式启动（T1/T2）
│   ├── ros_log.h            # [TX]/[RX] 统一日志（§4.10 格式）
│   ├── net/                 # T5 数据链路
│   │   ├── topic_msgs.h     # 话题载荷类型 + payload_traits 特化（C4 双轨）
│   │   ├── data_bridge.h    # 订阅 → UI 快照回填（替换 T3/T4 mock）
│   │   └── data_source.h    # MOCK/REAL 标记与一键切换点
│   ├── ui/five_zone_ui.h    # 五区布局装配（T3）
│   ├── ui/mock_data.h       # mock 数据源（T5 起由 data_bridge 回填）
│   └── view/
│       ├── scene_view.h     # 中央 3D 视图装配（相机 + 渲染件 + 取点）
│       └── view_data.h      # mock 图层数据（T5 起由 data_bridge 回填）
├── logs/                    # 实跑日志与截图证据
└── UI参考/                  # 参考截图（主蓝图 屏幕截图 2026-11-26 195332.png）
```

## 4 架构要点

- **帧流程（硬约束 C2）**：`begin_frame → begin_3d_scene → [view.draw 九类图层] → end_3d_scene → glViewport(0,0,w,h) → render_ui_overlay → scene.render → finish_ui_overlay → [swap 前截图] → render_ui`。
  > 3D 段会改 `glViewport` 与深度缓冲：**结束 3D 必须还原全窗口视口**，并在 3D 段内 `glClear(GL_DEPTH_BUFFER_BIT)`，否则 UI 被画进中央视口、或第二帧起图层全被深度测试剔除（T4 实测坑）。
- **事件**：RHI `process_events()` 为空实现，事件由 `window_manager` 泵 SDL 后 `dispatch_event` 外推（`main.cpp` 全局监听器）。
- **取点（方案 §4.8）**：
  - ui 侧 `UI/Window/interaction/pick_tool.h` —— 工具状态机（鼠标事件 → 视口内取点 → 回调）；
  - engine 侧 `engine/core/pick_math.h` —— `screen_to_ray` / `unproject` / 平面求交纯数学；
  - 应用层 `main.cpp` 在回调里把两者接起来，**两侧互不反向依赖**。
  - 坐标系 `map`（米），平面求交误差 `err ≤ 1e-3 m`（日志打印实际坐标与误差）；状态栏格式 `Frame: map  X: …  Y: …  Z: …  W: …`，取点默认姿态四元数 `(x,y,z,w) = (0,0,0,1)`。
- **渲染件族（方案 §4.3 反哺）**：`UI/Window/render/`（状态面 `layer_state` + 数据面 `view_scene_data` + 绘制面 `view_renderer`），九类图层由 Displays 树「View Layers」行开关。
- **反哺入库**：相机控制器 / 深度反投影 / STL 加载 → engine；渲染件族 / 取点工具 + property-grid 增补 → ui；每项均有开发手册页。

### 4.1 数据链路（T5，方案 §4.4 双轨）

```
sim_robot_node                                     rocore (robot_control)
  periodic_timer ─┬─ JSON 轨 ──http_transport──▶   data_bridge（订阅线程写快照）
                  │   odom 20Hz / battery·tf 2Hz     ├─ pump() 主线程每帧一次加锁拷出
                  │   heartbeat 1Hz                  ├─ mock::status_mut() / mock::bar() 回填
                  └─ 二进制轨 ─udp_mcast_transport─▶ └─ view.data() 图层回填（9 类图层）
                     scan 10Hz×500pt (2 片)
                     pointcloud 5Hz×10000pt (88 片)
                     depth 5Hz 64×48 (9 片)
                     map 1Hz 60×60 (11 片) / costmap / path
```

**线程模型**：订阅回调跑在传输层自己的线程（组播接收线程 / HTTP 服务线程），**只做「解析 + 加锁写快照」**；主线程每帧 `pump()` 一次加锁把快照拷进 `mock_data` / `view_scene_data`。回调里绝不碰 UI/GL。

**一键切回 mock（§4.9 切换点）**：`--mock` 命令行 或 `config.sim.use_mock=true` → `data_bridge` 不 attach，`data_source::is_real()` 保持 false，界面左页/终端页标记为 `MOCK(4.9) …`、状态条显示 `[mock]`；`scene_view::set_mock_layers(true)` 让图层走 `view_data` 的 mock 装配。

**反哺的 message 能力**（均有手册页）：
| 项 | 手册 |
|---|---|
| §4.4 分片/重组（32 B 头、500 ms 超时、16 MB 缓冲、丢弃率统计） | `docs/开发手册/message/08_api_fragment_codec.md` |
| UDP 组播载荷传输（承载分片、故障注入） | `docs/开发手册/message/09_api_udp_mcast_transport.md` |
| 模板类型化双轨载荷（traits + `advertise_typed`/`subscribe_typed`） | `docs/开发手册/message/10_api_typed_payload.md` |
| 周期定时采样（`periodic_timer`） | `docs/开发手册/runtime/07_api_periodic_timer.md` |

### 4.2 指令下发（§4.10 日志格式）

双方日志格式一致，由 `src/ros_log.h` 的 `log_tx` / `log_rx` 统一拼出，模板：

- 主程序下发：`[TX] topic=<topic> payload=<json>`
- 节点/对端接收：`[RX] topic=<topic> node=<name> payload=<json>`

示例链路：工具栏「Set Home」取点 → 主程序 `[TX] topic=/robot_control/home_point payload={<json>}` → 节点 `[RX] topic=/robot_control/home_point node=robot_control_ui payload={…}` + `[action] home_point accepted x=.. y=..`。

快捷指令（Go Dock / Pause / Resume / Reload Map / Clear Costmap）与工具栏「Go Home」→ `[TX]/[RX] topic=/robot_control/quick_cmd`，节点侧按 action 更新内部状态并打 `[action] quick_cmd <action> -> state=…`。

## 5 两 exe 演示与外部节点接入（方案 C3）

### 5.1 sim_robot_node 模拟驱动节点演示

`sim_robot_node.cpp` 是**独立 exe**：启动即按 §4.10/§4.4 频率发布全部 10 个话题（odom 20 Hz JSON、battery/tf 2 Hz JSON、scan 10 Hz×500 点二进制、pointcloud 5 Hz×10000 点≈88 片、depth 5 Hz、map/costmap/path 1 Hz、heartbeat 1 Hz），并订阅 `home_point`/`quick_cmd`/`shutdown`/`ui_status` 做行为化响应（`[RX]` + `[action]` 日志、pause/resume 改内部状态）。单跑即可观察 §4.4 尺寸预算与分片统计：

```powershell
build\bin\Debug\Robot Control\package\sim_robot_node\sim_robot_node.exe --duration 30   # 参数见 §2 表
```

### 5.2 ext_node_demo 外部节点接入方法

`tools/ext_node_demo.cpp` 是**独立 exe**，链接面只有 `mylib_message` + `mylib_message_node` + `mylib_parser` + `mylib_file` + `mylib_runtime` + `mylib_network`，**不链接** ui/rhi/engine/SDL2 —— 证明第三方节点无需本程序任何 UI 侧模块即可接入同一组播协议。

**第三方节点接入步骤**（照 `tools/ext_node_demo.cpp` 即可）：

1. **链接面**：只链 `mylib_message` + `mylib_message_node`（+ 需要配置时的 `mylib_parser`/`mylib_file`、`mylib_runtime`、`mylib_network`），不引入 ui/rhi/engine/SDL2；
2. **include 顺序**：`message/node/node_handle.h` 必须最先引入（内部保证 winsock2.h 先于 windows.h）；
3. **初始化**：`runtime::get_pool().init()` + `network::init()`（缺一不可，否则跨进程投递与 node 关停会挂）；
4. **建节点并加入组播**：`message::node::node_handle::create(name, "127.0.0.1", 0)` → `enable_multicast_discovery(group, port)`，地址端口与主程序 `config/robot_control.json` 的 `multicast.*` 一致（默认 `239.255.42.97:14550`）；
5. **收发同名话题**：JSON 轨用 `subscribe<T>` / `advertise<T>`；二进制大数据轨另需 `enable_udp_mcast(group, port)` + `subscribe_typed<T>` / `advertise_typed<T>`（同一 topic 只绑一种载荷类型，见手册 `10_api_typed_payload.md`）；
6. **日志对账**：按 §4.10 格式打 `[TX]` / `[RX]`（本示例复用 `src/ros_log.h` 的 `log_tx`/`log_rx`）。

```powershell
# 三进程同时跑：节点 + 外部节点 + 主程序
# 方式一（推荐，§2.1）：--run 按声明链先起 ext_node_demo 再起 sim_robot_node，
# 全部成功后 rocore 进 GUI 并统一回收子进程
build\bin\Debug\Robot Control\rocore.exe --run sim_robot_node --smoke 700 --stats-every 60
# 方式二：包目录内直启三进程（package/ 新路径）
build\bin\Debug\Robot Control\package\sim_robot_node\sim_robot_node.exe --duration 40
build\bin\Debug\Robot Control\package\ext_node_demo\ext_node_demo.exe --duration 35   # 每秒发 /robot_control/hello
build\bin\Debug\Robot Control\rocore.exe --smoke 700 --stats-every 60
```

验收取证：主程序日志出现

```
[RX] topic=/robot_control/hello node=ext_node_demo payload={"node":"ext_node_demo","rx_odom":43,"seq":3,"text":"hello from third-party node",…}
```

即证明「外部节点按同协议挂上来、其消息被主程序收到」。

## 6 STL 资产来源与许可（方案 §4.7）

| 项 | 内容 |
|---|---|
| 路径 | `examples/Robot Control/assets/robot.stl`（构建时复制到 `<exe 旁>/assets/`；D10 另复制 `package/python_sidecar/models/robot.stl` 供 `--run` models 校验） |
| 来源 | **本仓库程序生成（自有）**：由 6 个轴对齐长方体（底盘 0.60×0.40×0.20 m、顶塔 0.20×0.20×0.15 m、四轮 0.10×0.10×0.12 m）组合而成的 ASCII STL，共 72 个三角面 |
| 作者/许可 | 自有（本仓库作者），随本仓库分发；**无第三方模型参与** |
| 第三方模型 | **禁止引入来源不明的第三方模型**（方案 §4.7 硬口径）；库内 glob `*.stl` 开工时为空，故走「程序生成」路径 |
| 加载方 | `engine/asset/model/stl_model.h`（手册 `docs/开发手册/engine/asset/model/stl_model.md`） |

## 7 配置 schema（方案 §4.10）

`config/robot_control.json`（`parser::json` 读取）。**缺失字段用默认值；文件不存在不报错（全默认）并打日志**；解析失败同样回退全默认。

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `multicast.group` | string | `239.255.42.97` | 组播组地址（发现公告 + §4.4 载荷通道共用） |
| `multicast.port` | int | `14550` | 组播端口（两通道共用，靠魔数区分） |
| `topics.heartbeat` | string | `/robot_control/heartbeat` | 心跳 |
| `topics.ui_status` | string | `/robot_control/ui_status` | UI 状态（主程序→节点） |
| `topics.shutdown` | string | `/robot_control/shutdown` | 退出通知 |
| `topics.odom` | string | `/robot_control/odom` | 位姿（JSON 轨，20 Hz） |
| `topics.scan` | string | `/robot_control/scan` | 激光（二进制轨，10 Hz × 500 点） |
| `topics.battery` | string | `/robot_control/battery` | 电池（JSON 轨，2 Hz） |
| `topics.tf` | string | `/robot_control/tf` | TF（JSON 轨，2 Hz） |
| `topics.map` | string | `/robot_control/map` | 地图栅格（二进制轨，1 Hz 60×60） |
| `topics.path` | string | `/robot_control/path` | 路径（二进制轨，1 Hz 61 点） |
| `topics.costmap` | string | `/robot_control/costmap` | 代价地图（二进制轨，1 Hz 40×40） |
| `topics.pointcloud` | string | `/robot_control/pointcloud` | 点云（二进制轨，5 Hz × 10000 点 ≈ 88 片） |
| `topics.depth` | string | `/robot_control/depth` | 深度图（二进制轨，5 Hz 64×48） |
| `topics.home_point` | string | `/robot_control/home_point` | 返航点下发（JSON 轨，§4.10 日志格式） |
| `topics.quick_cmd` | string | `/robot_control/quick_cmd` | 快捷指令下发（JSON 轨） |
| `topics.hello` | string | `/robot_control/hello` | 外部节点示范话题（ext_node_demo） |
| `sim.scan_hz` | int | `10` | scan 频率（区间 1–30） |
| `sim.cloud_hz` | int | `5` | 点云/深度频率（区间 1–15） |
| `sim.odom_hz` | int | `20` | odom 频率（区间 1–100） |
| `sim.state_hz` | int | `2` | battery/tf 频率（区间 1–20） |
| `sim.map_hz` | int | `1` | map/costmap/path 频率（区间 1–10） |
| `sim.use_mock` | bool | `false` | true = 主程序用 mock 数据（等价 `--mock`） |
| `fixed_frame` | string | `map` | Fixed Frame（写入 odom/tf/home_point 的 `frame` 字段） |
| `ui.refresh_hz` | int | `30` | UI 刷新频率（区间 1–1000） |
| `log.level` | string | `info` | 日志级别（终端页） |

**字段生效验证**（T5 实测，`logs/run10_ui_cfg.log`）：把 `multicast.group` 改 `239.255.42.199`、`port` 改 `14599`、`fixed_frame` 改 `odom_test` 后两进程仍互通：

```
组播: 239.255.42.199:14599  fixed_frame=odom_test  ui_refresh_hz=30  log_level=info
[bridge] group=239.255.42.199:14599 joined=yes
[bridge] rx odom=54 battery=5 tf=5 hb=2 scan=37 cloud=18 depth=18 map=3 costmap=3 path=3
```

## 8 证据索引（T5）

| 证据 | 路径 |
|---|---|
| 单进程 sim 实跑（§4.4 尺寸预算 + 分片统计 + 定时器统计） | `logs/sim_run1.log` |
| 三进程实跑（sim + ext_node_demo + rocore，全话题 RX 计数 + 分片统计 + home/quick 双侧 + fps） | `logs/run13_sim.log`、`logs/run13_ext.log`、`logs/run13_ui.log` |
| 丢片/乱序验收（`--drop-rate 0.02 --reorder`） | `logs/run9_sim.log`、`logs/run9_ui.log` |
| 同进程 intra_process 共享路径 + §4.4 单测（92 项） | `logs/unit_fragment.log` |
| 配置字段生效验证（改 group/port/fixed_frame） | `logs/run10_sim_cfg.log`、`logs/run10_ui_cfg.log` |
| `--mock` 一键切回（界面标记回 MOCK） | `logs/run3_mock.log` |
| 聚焦 ctest（ui/message/engine/runtime，含新单测） | `logs/t5_ctest.log` |
| 实时数据闭环截图（状态条 `[real]`、电量 86%/24.6V、位姿、返航点、图层） | `logs/t5_shot_realtime.png` |

> 截图定量核验（Pillow 像素分析，SHA256 `4878CE6A…DBE0`）：1280×800，中央视口 1462 种颜色、暗像素 56.05%、亮像素 0.00%；左侧面板 / 顶部状态条 / 底部状态栏近白行均为 0（label 白底缺陷特征消失；右侧属性树白底为 property_grid 既有设计）。

## 9 证据索引（T4，历史）

| 证据 | 路径 |
|---|---|
| 冒烟日志（17 次点击 / 13 条 verify / 3 次取点 / 图层开关） | `logs/t4_smoke.log` |
| 五区 + 3D 视图 + 取点状态栏截图 | `logs/t4_view.png` |
| 聚焦 ctest（ui/engine） | `logs/t4_ctest.log` |
| 修复轮 1 冒烟日志（13 verify / 3 取点 / `robot_triangles=72` / `console_lines=12`） | `logs/t4fix1_smoke.log` |
| 修复轮 1 五区截图（属性树分隔线 + 深底浅字下拉 + 72 面机器人） | `logs/t4fix1_view.png` |
| 修复轮 1 终端页截图（console 自动换行取证） | `logs/t4fix1_console.png` |
| 修复轮 1 终端页冒烟日志（`--shot-frame 150`） | `logs/t4fix1_smoke_console.log` |
| 修复轮 2 冒烟日志（13 verify / 3 取点 err=0 / `robot_triangles=72` / ③ 相机 yaw·pan·zoom_toward 取证 / frames=420） | `logs/t4fix2_smoke.log` |
| 修复轮 2 五区截图（P4：TF X/Y 轴与地图内网格可见；工具栏条归网格白底） | `logs/t4fix2_view.png` |
| 修复轮 2 ③ 改前痛点复现日志（yaw 反向 / zoom 不朝向光标 Δ3.96 m / pan 跟手） | `logs/t4fix2_pain_before.log` |
| 修复轮 2 ⑤ resize 取证日志与截图（`--resize-test`，1280x800→1600x900→1000x640 五区重排） | `logs/t4fix2_resize.log`、`logs/t4fix2_resize.png` |
| 修复轮 2 ④ 三态截图（非悬浮 / 悬浮 / 弹层） | `logs/t4fix2_nohover.png`、`logs/t4fix2_before_hover.png`、`logs/t4fix2_popup.png` |
| 修复轮 2 聚焦 ctest（ui/engine + property_grid） | `logs/t4fix2_ctest.log`、`logs/t4fix2_ctest_pg.log` |
