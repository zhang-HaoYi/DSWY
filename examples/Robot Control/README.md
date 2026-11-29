# Robot Control —— 机器人控制系统主程序（示例）

> 方案：`docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`
> 当前进度：T1 骨架 + 跨进程组播 → T2 property-grid 反哺 → T3 五区布局 → T4 中央 3D 视图与取点工具 → T5 数据链路闭环与配置 → **T6 反哺清单核对与手册同步**（T7 最终质量轮 待做）

## 1 这个示例是什么

仿 ROS 的机器人控制主程序：UI 主程序 exe 走 rhi 后端 **gl 路径**（`opengl_window_adapter` 2D/3D 混排帧流程），按 rviz 参考截图实现五区布局、双侧页签、Displays 属性树、**中央 3D/地图渲染视图与视图取点交互**、内嵌终端与快捷指令；`sim_robot_node` 作为独立 exe 演示跨进程组播接入（同协议即未来真实硬件节点的接入方式）；`ext_node_demo` 是**外部第三方节点接入验收物**（方案 C3）。

| 产物 | 路径（构建后） |
|---|---|
| 主程序 `rocore` | `build/bin/<cfg>/Robot Control/rocore.exe` |
| 模拟驱动节点 | `build/bin/<cfg>/Robot Control/sim_robot_node.exe` |
| 外部节点验收物 | `build/bin/<cfg>/Robot Control/ext_node_demo.exe` |
| 配置 | `<exe 旁>/config/robot_control.json`（POST_BUILD 复制） |
| STL 资产 | `<exe 旁>/assets/robot.stl`（POST_BUILD 复制） |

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
# 运行
build\bin\Debug\Robot Control\rocore.exe
build\bin\Debug\Robot Control\sim_robot_node.exe
build\bin\Debug\Robot Control\ext_node_demo.exe
# 自动化冒烟（T3 11 步 + T4 9 步 + T5 数据链路取证，退出码 0）
build\bin\Debug\Robot Control\rocore.exe --smoke --stats-every 60 --inject-home --shot <ASCII 路径.png>
# 测试（聚焦，跳过会挂起的 test_message_comprehensive；--timeout 240 必带）
ctest --test-dir build -C Debug --output-on-failure -R "(ui|message|engine|runtime)" -E comprehensive --timeout 240
```

> `--shot` 不能直接写含中文的路径（`stbi_write_png` 限制，T1/T3 先例）：先写 `%TEMP%` 的 ASCII 文件，再移动到 `logs/`。

**主程序命令行参数**：

| 参数 | 说明 |
|---|---|
| `--smoke [帧数]` | 自动事件冒烟（默认 420 帧），到时自动关窗退出 |
| `--shot <路径>` / `--shot-frame <帧号>` | 在指定帧读后缓冲写 PNG（swap 之前） |
| `--mock` | **一键切回 mock 数据**（§4.9 留的开关）：不建立订阅，界面标记回 `MOCK(4.9)` |
| `--stats-every <帧>` | 每 N 帧打一行 RX 计数 + 分片统计（默认 60，0=关闭） |
| `--inject-home` | 自动化验收用：帧 120/160/200/240 依次下发 home_point 与 go_home/pause/resume |
| `--resize-test` / `--dropdown-test` | T4 修复轮取证探针（五区重排 / 下拉弹层） |

**sim_robot_node 命令行参数**：

| 参数 | 说明 |
|---|---|
| `--duration <秒>` | 到时自动退出（0 = 直到收到 shutdown 话题） |
| `--name <节点名>` | 默认 `sim_robot_node` |
| `--drop-rate <0..1>` | 发送侧人为丢片概率（验收 §4.4 重组超时丢弃） |
| `--reorder` | 分片发送前打乱顺序（验收乱序归位） |
| `--quiet` | 抑制每帧话题日志 |

## 3 目录结构

```
examples/Robot Control/
├── main.cpp                 # 主程序：窗口/帧流程/事件泵/取点接线/数据桥/冒烟
├── sim_robot_node.cpp       # 模拟驱动节点（全话题发布 + 指令响应，T5）
├── tools/ext_node_demo.cpp  # 外部第三方节点接入验收物（只依赖 message+parser）
├── CMakeLists.txt           # 门禁 + 链接配方 + config/assets 复制 + 三产物
├── assets/robot.stl         # 机器人网格（自有，见 §6）
├── config/robot_control.json
├── src/
│   ├── app_config.h         # 配置读取（exe 旁 config/，T5 扩全字段）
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
build\bin\Debug\Robot Control\sim_robot_node.exe --duration 30   # 参数见 §2 表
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
build\bin\Debug\Robot Control\sim_robot_node.exe --duration 40
build\bin\Debug\Robot Control\ext_node_demo.exe --duration 35   # 每秒发 /robot_control/hello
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
| 路径 | `examples/Robot Control/assets/robot.stl`（构建时复制到 `<exe 旁>/assets/`） |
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
