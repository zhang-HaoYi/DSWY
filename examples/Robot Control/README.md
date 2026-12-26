# Robot Control —— 机器人控制系统主程序（示例）

> 方案：`docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`
> 当前进度：T1 骨架 + 跨进程组播 → T2 property-grid 反哺 → T3 五区布局 → T4 中央 3D 视图与取点工具 → T5 数据链路闭环与配置 → **T6 反哺清单核对与手册同步**（T7 最终质量轮 待做）
> 包管理（`--list`/`--run`）：`docs/compose/plans/2026-11-29-robot-control-package-launcher.md`（T1/T2 已实现，见 §2.1）
> 2 期（包环境探测 / 独立控制台 / 模型跟随包）：`docs/compose/plans/2026-11-30-robot-control-phase2-package-env-console-model.md`（T2 已实现，环境四段探测见 §2.1.1；T3 已实现，独立控制台与存活判定见 §2.1.2；T4 已实现，模型跟随根包与多格式加载见 §6.1/§6.2）

## 1 这个示例是什么

仿 ROS 的机器人控制主程序：UI 主程序 exe 走 rhi 后端 **gl 路径**（`opengl_window_adapter` 2D/3D 混排帧流程），按 rviz 参考截图实现五区布局、双侧页签、Displays 属性树、**中央 3D/地图渲染视图与视图取点交互**、内嵌终端与快捷指令；`sim_robot_node` 作为独立 exe 演示跨进程组播接入（同协议即未来真实硬件节点的接入方式）；`ext_node_demo` 是**外部第三方节点接入验收物**（方案 C3）；3 期 T3 起新增 `stereo_camera_node`（双目）与 `realsense_camera_node`（RealSense 深度）两个**相机包**（单进程各 3 `node_handle` 发 depth/cloud/image 三话题，见 §5.3/§5.4）。

| 产物 | 路径（构建后） |
|---|---|
| 主程序 `rocore`（**留根**） | `build/bin/<cfg>/Robot Control/rocore.exe` |
| 模拟驱动节点（包 `sim_robot_node`） | `build/bin/<cfg>/Robot Control/package/sim_robot_node/sim_robot_node.exe` |
| 外部节点验收物（包 `ext_node_demo`） | `build/bin/<cfg>/Robot Control/package/ext_node_demo/ext_node_demo.exe` |
| 双目相机包（包 `stereo_camera_node`，3 期 T3） | `build/bin/<cfg>/Robot Control/package/stereo_camera_node/stereo_camera_node.exe` |
| RealSense 深度相机包（包 `realsense_camera_node`，3 期 T3） | `build/bin/<cfg>/Robot Control/package/realsense_camera_node/realsense_camera_node.exe` |
| python 节点包 `python_sidecar`（构建复制） | `build/bin/<cfg>/Robot Control/package/python_sidecar/{announce,publish,subscribe}.py` + `request.json` + `requirements.txt` + `models/cup.pmx` |
| python 节点包 `yolov8-pose`（构建复制，12-06 T1 骨架 / T4 实现） | `build/bin/<cfg>/Robot Control/package/yolov8-pose/request.json` + `requirements.txt`（T4 起含 `node_main.py` 与其全量文件，配置期 glob 逐文件复制） |
| UV 工具链（12-06 T1，方案 C2） | `build/bin/<cfg>/Robot Control/bin/UV/{uv.exe,uvx.exe}`（源 `res/bin/UV`，POST_BUILD 整目录复制） |
| 包清单 | 各包目录内 `request.json`（源端入库 `examples/Robot Control/package/<包名>/`，POST_BUILD 复制） |
| 配置 | `rocore` 旁 `config/robot_control.json`；sim/ext 各在自己包目录 `config/`（POST_BUILD 随 `$<TARGET_FILE_DIR>` 复制） |
| STL 资产 | `build/bin/<cfg>/Robot Control/assets/robot.stl`（rocore 旁）+ `assets/models/`（robot.stl/cube.obj/minimal.gltf/minimal.bin/cup.pmx，2 期 T4）；另复制 `package/sim_robot_node/models/`（robot.stl + obj/gltf/bin 样本）与 `package/python_sidecar/models/cup.pmx` |
| 运行时 DLL | sim 包目录 **26** 个 / ext 包目录 **7** 个 DLL（MSVC 运行时 + vcpkg applocal 随 `$<TARGET_FILE_DIR>` 跟随） |

> 产物名说明：CMake target 仍为 ASCII 的 `robot_control`（C6），产物名 `rocore`（robot control core）—— 用户 2026-11-28 显式裁定覆盖「中文 OUTPUT_NAME」先例，仅限本示例，已记入方案 §7 台账。

### 1.1 六个 exe 的角色

| exe | 角色 | 依赖面 |
|---|---|---|
| `rocore.exe`（CMake target `robot_control`） | **UI 主节点**：rhi 后端 gl 路径起窗口，五区布局 + 中央 3D 视图 + 数据桥订阅回填 + 返航/快捷指令下发；组播组内发布 `ui_status`/`shutdown`/`home_point`/`quick_cmd`，订阅 `heartbeat` 与全话题数据 | ui / rhi / engine / message / parser / SDL2 |
| `sim_robot_node.exe` | **模拟驱动节点 demo**：按 §4.4 频率发布 odom/scan/battery/tf/map/path/costmap/pointcloud/depth/heartbeat，接收返航点与快捷指令并行为化响应——同协议即未来真实硬件节点的接入方式 | message / parser / runtime / network（**无 UI 依赖**） |
| `ext_node_demo.exe` | **外部第三方节点接入验收物**（方案 C3）：只链接 message+parser，证明第三方节点无需本程序任何 UI 侧模块即可挂上同一组播协议 | message / parser / file / runtime / network（**无 UI/rhi/engine/SDL2 依赖**） |
| `stereo_camera_node.exe`（3 期 T3） | **双目相机包节点**：单进程 3 `node_handle` 共享一台双目相机发 depth/cloud/左目 image 三话题；D12 米制零换算 + 标定覆盖 + 门⑩ 反投影自检（§5.3；真机已接入，门②③④⑤⑥ 已取证通过，证据见 §5.3 与 §8） | message / parser / runtime / network + mylib_CV + OpenCV（**无 UI 依赖**） |
| `realsense_camera_node.exe`（3 期 T3） | **RealSense 深度相机包节点**：单进程 3 `node_handle` 发 depth/cloud/彩色 image 三话题；米制断言 + D14 init failfast + IR 不发（D16，§5.4） | message / parser / runtime / network + mylib_CV + realsense2.dll（R9，**无 UI 依赖**） |
| `camera_fps_probe.exe`（本会话 T15） | **相机组播链路帧率取证探针**：独立只订阅 exe，统计 image/depth 两路实际 fps、同话题 seq 单调性与载荷字节数；`request.json` 链式拉起 `realsense_camera_node --quiet`，用途=帧率取证 | message / parser / file / runtime / network（**无 UI/rhi/engine/SDL2 依赖，无 OpenCV/realsense**） |

## 2 构建与运行（方案 §8 口径）

```powershell
# 配置（一次性）
cmake -S . -B build -DMYLIB_BUILD_TESTS=ON -DMYLIB_BUILD_EXAMPLES=ON
# 构建（<cfg> = Debug | Release）
cmake --build build --config Debug
# 定向构建本示例（六产物，3 期 T3 起含两相机包，本会话 T15 起含 camera_fps_probe）
cmake --build build --config Debug --target robot_control sim_robot_node ext_node_demo stereo_camera_node realsense_camera_node camera_fps_probe
# 运行主程序（不带包参数 = 只起 GUI）
build\bin\Debug\Robot Control\rocore.exe
# 包管理（§2.1）：列包 / 按包名拉起（链式，全部成功才进 GUI）
build\bin\Debug\Robot Control\rocore.exe --list
build\bin\Debug\Robot Control\rocore.exe --run sim_robot_node
# 单跑节点（包目录内直启，package/ 新路径）
build\bin\Debug\Robot Control\package\sim_robot_node\sim_robot_node.exe
build\bin\Debug\Robot Control\package\ext_node_demo\ext_node_demo.exe
build\bin\Debug\Robot Control\package\stereo_camera_node\stereo_camera_node.exe        # 需双目相机（HBVCAM-W2280U3-2，§5.3，已实测通过）
build\bin\Debug\Robot Control\package\realsense_camera_node\realsense_camera_node.exe  # 需 RealSense 设备（§5.4）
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
| `--list` | 扫描 exe 旁 `package/`，逐目录校验 `request.json`，**每行打印一个有效包名后即退出**（不建窗、不联网、不 init 组播）；`package/` 不存在 → 输出空、退出 0。与 `--run`/`--cmd` 等同传时 `--list` 优先（先于 `--run` 判定）；与 `--help` 同传时 `--help` 更高（§2.1.3）。已知口径见 §2.1 |
| `--run <包名…> [--cmd <值>]` | 拉起一个或多个根包（3 期 T1 多包链式）：按 CLI 顺序逐根展开 `packages[]`（**子先父后**），**跨根共享同一去重集**——共享依赖只启动一次（首见生效、启动顺序只出现一次），同名包重复列根记 `[run] WARN` 后跳过；**全部成功才继续进 GUI**；每包一个独立控制台窗口 + 存活探测；任一步失败 → 回收已启动子进程 + 退出码 1 + 不建窗。子句内 `--cmd <值>` 把命令值按空白拆词追加到**最近追加的根包** entry 的 argv（见下一行）；遇到其他 `--` 开头参数即**结束 run 子句**交回主循环（可与 `--smoke`/`--list`/`--ready-ms` 等交错）。缺包名、`--cmd` 前无根包、`--cmd` 缺值 → 退出码 1。详见 §2.1 |
| `--cmd <值>` | （仅 `--run` 语境）把 `<值>` **按空白拆词**后追加为该根包 entry 的命令行参数（exe 与 python 同构，python 形态为 `"py" -u "entry" 词…`）；**只绑显式根包**，依赖包永不绑定（按**包名**查表：`--run sim --cmd A ext --cmd B` 中 ext 同时是 sim 的依赖也照样拿到自己的 B）。值可整体以 `--` 开头，如 `--cmd "--duration 3"`。其前无根包或缺值 → 退出码 1 |
| `--ready-ms <毫秒>` | 每包启动后的**存活探测窗口**（毫秒）；未显式指定时 **exe 默认 200、python 默认 3000**（2026-12-25 T2：给 Python 冷启动与导入崩溃取证留窗口），显式指定则对所有包通用；`0` = 跳过存活探测（启动判定退回 CreateProcess + ResumeThread 两段，日志注明 `skipped`）。探测窗口期间多包**串行**等待，N 包按各包窗口累加（见 §2.1.2）。**3 期 T3 发现**：realsense 包 Debug 下子进程 CreateProcess→退出约 2.1 s（60 MB exe + DLL 装载），**默认 200 抓不住其启动失败，失败取证须 `--ready-ms 6000`**（证据 `logs/run3_t3_05_realsense_failfast.log`、`logs/run3_t3_10_gate12_device_failfast.log`） |
| `--help [包名]` | 3 期 T2 双形态（方案 §6 T2）：**不带包名** = 打印 rocore 自身用法全表（全部既有 flag + `--run` 多包/`--cmd` 新语法 + 示例）后退出码 0，**不建窗、不进 GUI、零子进程启动**；**带包名** = 定位并校验包（D8 包名校验 → 包目录定位 → D2 `request.json` 校验 → entry 解析）后以**匿名管道捕获该包 entry 自身 `--help` 的 stdout/stderr 原样回传** rocore stdout 后早退。退出码随 entry：entry 非 0 → rocore 同码非零并报错；**10 s 超时** → 杀掉 entry、报错、退出码 1。**优先级最高**：与 `--list`/`--run` 同传时 `--help` 胜出早退（`--help --list` 打印用法表而非包列表；`--run <包> --help` 不拉起任何包）。包名非法/不存在/包无效/entry 缺失 → 明确报错 + 退出码 1 + 无残留进程。与 `--run` 每包独立控制台中继的常驻排空管道互不混流（后者见 §2.1.2，help 转发见 §2.1.3） |

**sim_robot_node 命令行参数**：

| 参数 | 说明 |
|---|---|
| `--duration <秒>` | 到时自动退出（0 = 直到收到 shutdown 话题） |
| `--name <节点名>` | 默认 `sim_robot_node` |
| `--drop-rate <0..1>` | 发送侧人为丢片概率（验收 §4.4 重组超时丢弃） |
| `--reorder` | 分片发送前打乱顺序（验收乱序归位） |
| `--quiet` | 抑制每帧话题日志 |
| `--help` | 打印 sim_robot_node 参数表后退出（退出码 0，不起节点、不联网）；**未知参数行为保持既有口径不变**（继续忽略、不报错，3 期 T2） |

**realsense_camera_node 命令行参数**（3 期 T3，需 RealSense 设备；§5.4）：

| 参数 | 说明 |
|---|---|
| `--device <索引>` | 设备索引，默认 0；越界 → `[ERR] 设备索引越界` 退出码 1（D14） |
| `--serial <序列号>` | 按序列号指定设备（缺省用 `--device` 索引） |
| `--fps <帧率>` | 采集帧率，默认 30 |
| `--stride <步长>` | depth/cloud 降采样步长，默认 8（1 = 全分辨率） |
| `--rate <Hz>` | depth 与 image 共用发布频率（`--image-rate` 同义），默认 27 |
| `--image-rate <Hz>` | 彩色 image 发布频率，默认 27（与 `--rate` 同义，depth 同频） |
| `--cloud-rate <Hz>` | cloud 独立定时器频率，默认 5（上限钳到 image_rate_hz） |
| `--max-range <米>` | 超量程按无效 0.0f（与点云过滤同口径），默认 8.0 |
| `--duration <秒>` | 到时自动退出（0 = 直到收到 shutdown 话题） |
| `--quiet` / `--help` | 抑制逐帧 TX/RX 日志 / 打印参数表后退出（0，不联网不起节点） |

**stereo_camera_node 命令行参数**（3 期 T3，需双目设备；§5.3）：

| 参数 | 说明 |
|---|---|
| `--device <索引>` | 双目设备索引，默认 0 |
| `--fps` / `--stride` / `--rate` / `--image-rate` / `--max-range` / `--duration` / `--quiet` / `--help` | 沿用本表既有频率口径（depth/cloud 默认 10 Hz、左目 image 默认 5 Hz、`--help` 退出码 0）；**与上表 realsense 不同**——stereo 未参与 T13/T15 频率改动，其 `--rate`/`--image-rate` 仍为各自独立频率，不共用、默认仍为 10/5 Hz；T2B 起左目 image 改 JPEG q90 压缩（见 §5.3） |
| `--fx` / `--fy` / `--cx` / `--cy <像素>` | 覆盖单目内参（缺省沿用库内默认标定，**R3 规格书估值须标定**） |
| `--baseline <毫米>` | 覆盖双目基线（缺省 60 mm；传 0 使标定无效 → 节点报错退出码 1） |

### 2.1 包管理启动器（--list / --run，方案 2026-11-29）

exe 旁新增 `package/` 目录：每个子目录是一个**包**，以 `package/<包名>/request.json` 声明如何启动；`rocore.exe --list` 列出全部有效包，`--run <包名…>` 统一拉起（D1/D2；3 期 T1 起支持多根与 `--cmd` 传参，见下「多根 --run 与 --cmd 传参」；3 期 T2 起 `--help` 与 `--help <包名>` 打印自身用法、转发包 entry 用法，见 §2.1.3）。

**包布局（构建后 `build/bin/<cfg>/Robot Control/`，rocore 留根）**：

```
rocore.exe                        # 主程序留根（不在任何包目录内）
config/  assets/  log/            # rocore 自己的配置/资产/日志
package/
├── .venv/python-3.12/            # python 包共享 venv（--run python 包探测不可用时创建/重建，§2.1.1）
├── sim_robot_node/               # sim_robot_node.exe + request.json + config/ + 26 DLL + models/（robot.stl + obj/gltf 样本）
├── ext_node_demo/                # ext_node_demo.exe  + request.json + config/ + 7 DLL（无 models 声明，--run 回退默认）
├── stereo_camera_node/           # stereo_camera_node.exe + request.json + config/（3 期 T3 双目包，OpenCV DLL 跟随）
├── realsense_camera_node/        # realsense_camera_node.exe + request.json + config/ + realsense2{,d}.dll 与成对的 lz4{,d}.dll（R9 显式复制）
├── python_sidecar/               # announce/publish/subscribe.py + request.json
│                                 # + requirements.txt + models/cup.pmx（pmx 小样本，2 期 T4）
└── yolov8-pose/                  # request.json + requirements.txt（12-06 T1 骨架，T4 补 node_main.py 等）
```

**request.json schema（D2 全字段）**：

| 字段 | 必填 | 类型 | 说明 |
|---|---|---|---|
| `name` | 否 | string | 缺省 = 包目录文件夹名 |
| `type` | 是 | string | `exe` 或 `python` |
| `entry` | 是 | string | 相对**包目录**的路径（exe 名 / py 脚本名），非空字符串 |
| `python` | `type=python` 必填 | string | Python 版本，如 `"3.12"` |
| `requirements` | `type=python` 必填 | string | 依赖文件相对**包目录**的路径，如 `requirements.txt` |
| `models` | 否 | string[] | 模型文件相对包目录路径；**缺失仅告警继续**（D8）；**首个 CLI 根包的 models[0] 决定主界面模型**（2 期 T4 单根、3 期 T1 多根改取**首根**，§6.1；未声明回退 `assets/robot.stl`） |
| `packages` | 否 | string[] | 链式依赖包名（D4/D7） |

**有效性判定**（`--list` 只列有效包、`--run` 只接受有效包）：JSON 可解析 + 根为对象（`is_object`）+ `type ∈ {exe, python}` + `entry` 为非空字符串 + `type=python` 时 `python`/`requirements` 亦为非空字符串。任一不满足 → 该目录不算包：`--list` 不列出，`--run` 报「request.json 缺失或未通过 D2 校验」退出 1。`--run` 的包名参数拒绝路径分隔符与 `..`（D8，仅允许简单文件夹名）。

**venv 路径（D3）**：exe 旁 `package/.venv/python-<版本号>`（本批为 `package/.venv/python-3.12`），**同版本包共享**；`--run` 时**先做四段环境探测再决定是否创建**（见下节「2.1.1 python 包环境探测与损坏重建」，2 期 T2），可用即复用、不可用则清空重建；随后按 `requirements` **每次 --run 幂等安装**（uv 对已满足依赖 no-op，可反映 requirements 变更；安装失败即中止）。

#### 2.1.1 python 包环境探测与损坏重建（2 期 T2）

**用户诉求**：`uv` 管理的 py 程序包**启动时应先检测环境是否可用，而不是直接尝试创建环境**。故 `ensure_python_env` 改为「**先探测后创建**」：四段**只读**探测全部跑完（或提前判定失败）之后，才可能发生创建/删除动作。全部由示例侧用既有 `python::uv` / `python::venv_check` / `comm::shell_w` 拼装，**零库改动**（C3）。

**四段探测口径**（逐段打 `[run] env 探测N … PASS|FAIL|SKIP` 日志，便于取证）：

| 段 | 判定 | 实现 | 失败日志示例 |
|---|---|---|---|
| ① uv 可调用 | PATH 自动发现成功且 `uv --version` 输出以 `uv ` 开头 | 既有 `uv_available()` | `FAIL \| PATH 未发现 uv 且未 python::set_uv_path` |
| ② venv 内解释器可执行 | `<venv>/Scripts/python.exe` 存在**且**能跑起来 | 既有 `python::venv_check()`（`-c print('this is python')` 命中） | `FAIL \| 解释器不存在: …\Scripts\python.exe` |
| ③ 版本匹配 `request.python` | 跑 `<venv>/Scripts/python.exe -c` 打印 `major.minor`，与 `request.python` 按**组件边界**比对 | 示例侧 `probe_python_version()`（走 `comm::shell_w` = cmd.exe + 宽字符，避开 PowerShell 引号嵌套与中文路径） | `FAIL \| venv=3.12 ≠ request.python=3.11` |
| ④ uv 侧 pip 可用 | `uv pip list --python '<venv python>'` **退出码 = 0** | `run_uv_with_exit()` 回灌 `$LASTEXITCODE` | `FAIL \| … exit≠0` |

> **为什么③④是必要的**：① `venv_check` 只证明「解释器能执行」，**不校验版本** —— 目录名写着 `python-3.12`、里面其实是别的版本时 1 期会误判可复用；② 1 期只看「能跑」，不看包管理器是否可用，装依赖时才暴露失败。
>
> **④ 只探 uv 侧 pip，不查 venv 自带 pip**（用户裁定 D6）：本示例装依赖一律走 `uv pip install`，venv 内是否有 `pip.exe` 与本路径无关；用 `uv pip list --python <py>` 的退出码即可判定 uv→该解释器这条链路是否通。venv 自带 pip 的存在性（`--seed` 会带来）只是 uv 建 venv 的副产物，**不作为可用性判据**。

**顺序硬约束**：四段探测**全部发生在任何创建/删除动作之前**。前置段 FAIL 时后续段标 `SKIP` 并给出跳过原因（不做无意义探测）。

**分支语义（复用判定与重建）**：

| 现场状态 | 判定 | 动作 | 日志关键行 |
|---|---|---|---|
| `package/.venv/python-<ver>/` **不存在** | 无法探测出环境 | **创建**（库 `python::venv_create` 优先，失败回退 `python::uv` 单引号形态），创建后再跑一遍四段探测确认 | `env 判定: venv 目录不存在 → CREATE` → `env 复检通过（四段全 PASS）` |
| 目录存在且**四段全 PASS** | 环境**可用** | **复用，不重建**（不装解释器，秒级进入后续步骤） | `env 判定: 四段探测全 PASS → REUSE（复用，不重建）` |
| 目录存在但**任一探测 FAIL** | 环境**损坏或版本不匹配** | 判 `CORRUPT→RECREATE`：打印**将被删除的绝对路径** → `fs::remove_all` 清空 → 重建 → 再复检四段 | `env 判定: … CORRUPT→RECREATE（未PASS: ② python ③ version ④ pip）` → `CORRUPT→RECREATE 清空目录: <绝对路径>` |
| ① uv 不可用 | 无法建也无法验 | **直接中止**，不尝试创建 venv（避免留下半成品或联网等待） | `uv 不可用（env 探测① FAIL…）；不尝试创建 venv` |
| 创建后复检仍未全 PASS | 创建失败/环境不可用 | 整体失败，`err` 指出**哪一段不 PASS**，`--run` 中止并 `reap` 已启动子进程 | `venv 创建后复检失败（未PASS: …）` |

**删除安全**：清空重建是破坏性操作，删前校验**解析后的绝对路径确实位于 `package/.venv/` 之下**（组件级前缀比对，大小写不敏感），不满足则拒绝删除并报错（防误删到 `package/` 之外）。绝对路径全部打进日志留证。

**实测口径（2 期 T2 取证，日志见 `logs/run2_t2_*.log`）**：

- 首跑（删掉 `package/.venv`）→ 四段探测结论 + `CREATE` + 创建后复检四段全 PASS + 启动成功（`run2_t2_a_first.log`）；
- 二跑 → 四段全 PASS + `REUSE（复用，不重建）`，解释器未重装，仅幂等跑一次 `uv pip install`（`run2_t2_b_second.log`）；
- 删 `<venv>/Scripts/python.exe` → ② FAIL → `CORRUPT→RECREATE` 清空并重建成功（`run2_t2_c1_corrupt_missing_py.log`）；
- `request.python` 改 `"3.11"` 而 venv 内是 3.12 → ③ FAIL（`venv=3.12 ≠ request.python=3.11`）→ 判不匹配 → 清空重建；**离线/无 3.11 解释器时重建失败**（`uv venv --python 3.11 exit=1`）→ `--run` 中止、退出码 1、不建窗（`run2_t2_c2_version_mismatch.log`）——即**不匹配时的实际行为是「判损坏 → 清空重建」，重建不成才报错中止**；
- PATH 屏蔽 uv → ① FAIL，②③④ 标 SKIP，**不尝试创建**、`--run` 中止、退出码 1、无 `.venv` 残留、无残留子进程（`run2_t2_d_uv_unavailable.log`）。

**链式语义（D4/D7）**：`packages[]` 按**声明序 DFS** 展开、**子包先启动父包后启动**；访问集（in_stack）检测环，**发现环即报错中止**；任一步失败（包目录不存在 / request 无效 / entry 文件缺失 / venv 创建失败 / 依赖安装失败）→ 终止已启动子进程 + 非零退出 + **不进 GUI**。演示链声明：`sim_robot_node` 的 `packages` 含 `ext_node_demo`，故 `--run sim_robot_node` 即按「先 ext 后 sim」拉起完整两节点拓扑（日志 `启动顺序（子先父后）: ext_node_demo -> sim_robot_node`，两节点心跳互通）。

**多根 --run 与 --cmd 传参（3 期 T1）**：

| 规则 | 口径 |
|---|---|
| 多包语法 | `--run <包1> [<包2> …]`：第 1 个 token 为根包，其后**不以 `--` 开头**的 token 依次追加为新根包；run 子句在遇到**其他 `--` 开头参数**时结束，控制权交回主循环（`--smoke`/`--list`/`--ready-ms` 等照常生效，可与 `--run` 交错出现） |
| 跨根去重 | 各根按 CLI 顺序逐个展开，**共享同一个已展开集合**：共享依赖只入启动顺序一次（首见启动）；`--run ext_node_demo sim_robot_node`（ext 既是首根又是 sim 依赖）的日志为 `启动顺序（子先父后）: ext_node_demo -> sim_robot_node`，ext 只出现一次 |
| 重复列根 | 同名包重复列为根：**首见生效**，重复项打 `[run] WARN 重复根包，首见生效（跳过重复项）: <包名>` 后跳过（去重口径与依赖一致） |
| `--cmd` 绑定 | `--cmd <值>` 取**下一个 token 整体**作为命令值（即使以 `--` 开头也照取，如 `--cmd "--duration 3"`），按空白拆词后追加到**最近追加的根包** entry 的 argv；**只绑显式根包**，非根依赖包永远无附加参数；按**包名查表**，包既是依赖又是后置根时后置根的 `--cmd` 照常生效（`--run sim --cmd A ext --cmd B` → ext 拿 B）。`--cmd` 前无根包或缺值 → 报错退出码 1 |
| 完整命令行留证 | 每包启动前打一行 `[run] 命令行 [<包名>]: <最终 argv 拼接>`（含附加参数），作为 argv 构造证据；依赖包该行无附加词 |
| 模型跟随首根 | 多根时主界面模型取**首个 CLI 根包**的 `models[0]`（方案 R7；单根口径与 2 期 T4 一致） |

交错示例（两包各自收到各自参数，ext 同时是 sim 的依赖也不串参）：

```powershell
# sim 拿 --duration 4、ext 拿 --duration 12；ext 先作为依赖展开也不影响归属
rocore.exe --run sim_robot_node --cmd "--duration 4" ext_node_demo --cmd "--duration 12" --smoke 900
# 重复根包：首见生效 + WARN；共享依赖只启动一次
rocore.exe --run ext_node_demo sim_robot_node --smoke 100
```

**编码口径（3 期 T1）**：argv 的包名/命令值字节按进程 ANSI 代码页读入后**统一归一为 UTF-8** 再拼 `std::filesystem` 路径（仓库 `/utf-8` 编译口径）——否则非 ASCII 包名（如 `--run 不存在的包`）在窄串→宽字符转换处触发 C 运行库错误处理（abort 弹框、进程挂住）；归一后该失败用例恢复为**报错 + 退出码 1 + 不建窗 + 无残留**。

**子进程生命周期（D5）**：全部子进程句柄登记，优先 Windows Job Object（`KILL_ON_JOB_CLOSE`，rocore 崩溃也回收），退出路径显式终止兜底；rocore 正常退出/关窗/失败 return 均回收、无残留（证据 `logs/run_t2_11_lifecycle.log`：exe 路径回收 2 个、python 路径回收 1 个，退出后进程清单为空；venv 的 `Scripts/python.exe` 是 shim，其拉起的基础解释器孙进程同样随 Job 一并回收）。

**python_sidecar 接入与测试口径**：源在 `examples/Robot Control Python Node/python_sidecar/`（12-06 T1 迁移，三 py + `request.json` + `requirements.txt`），构建时**按文件名逐个复制**进 `package/python_sidecar/`（5 文件，不带 `__pycache__`）；`request.models` 声明 `models/cup.pmx`（2 期 T4，构建从 `tests/engine/res/models` 复制 pmx 小样本进包，源端 python_sidecar 不放模型文件）。

- 首跑 `rocore.exe --run python_sidecar`：四段探测（§2.1.1）→ 创建 `package/.venv/python-3.12` + 装依赖（**含 venv 创建约 6 s** 才进 GUI），随后 `-u` 启动 `announce.py`；
- 二跑：**四段探测全 PASS → venv 复用不重建**（日志 `env 判定: 四段探测全 PASS → REUSE（复用，不重建）`），但每次 `--run` 仍幂等跑一次 `uv pip install`（约 **0.3–0.4 s**，`uv exit=0`）——属 D3 既定语义；
- `announce.py` 输出三行：`[announce] HTTP 收消息: http://<host>:8899/msg/<topic>`、`[announce] 组播公告: …`、`[announce] 运行中… Ctrl+C 退出`；**端口 8899** 开始监听即为就绪口径；
- python 子进程以 `-u` + `PYTHONUTF8=1` 启动，保证子进程 stdout 与 rocore 的 UTF-8 日志**同流不乱码**。

**共享 venv 限制**：同版本 python 包共享同一个 `package/.venv/python-<版本>`；本批三包中仅 `python_sidecar` 一个 python 型，**实际无冲突**；若将来多个同版本 python 包依赖互相冲突，启动器不做隔离，需由使用者自行拆版本或调整依赖。

**venv 创建的 D3 适配事实（未改库，C2）**：库 `python::venv_create` 拼 uv 命令时未给含空格路径加引号，本示例路径含空格（`bin/<配置>/Robot Control/`）会令 uv 报错退出 → 实现为**先调库、失败回退** `python::uv` 的单引号形态 `venv '<路径>' --seed --python <版本>`，成败仍由库 `venv_check()` 判定，回退与原因逐次打 `[run]` 日志留证。**2 期起该回退只发生在「探测判定需要创建/重建」之后**（§2.1.1），探测阶段本身不触发任何创建。

**已知口径（按 T1/T2 质量轮裁定）**：

- `--list` 进程 stdout 除 **5 行包名**外，另有 2 行库全局单例日志（`<Language>` 构造 / `<uid_manager>` 析构）+ 尾部 `ESC[0m`——均产生于 `main()` 之外、属库侧，**C2 零库改动禁改**；故口径 = **包名行恰 5**（字典序 `ext_node_demo` / `python_sidecar` / `realsense_camera_node` / `sim_robot_node` / `stereo_camera_node`，3 期 T3 起两相机包入库），不苛求进程 stdout 恰 5 行；
- 库 `<Python>` 等日志行的路径部分为 GBK 字节在 UTF-8 控制台下**花屏**，取证以本实现的 `[run]` 行为准（`[run]` 行以 UTF-8 输出，路径显示正常）；
- python 首跑含 venv 创建约 6 s、二跑起每次 `--run` 仍幂等装一次依赖（0.3–0.4 s）——均属 D3/D6 既定语义，非性能回归；
- 每包启动固定多 `ready_ms`（默认 200ms，4 期 T8 由 1500ms 下调）存活探测窗口，链式 N 包串行探测约拉长启动 `ready_ms × N`；多包各持独立控制台窗口，自动化 `--smoke` 下会额外弹出一串控制台窗口（进程/窗口清单取证，不苛求截图）——均属 D1/D2 既定语义；
- **3 期 T3 相机包口径**：① `--ready-ms` 当时默认 1500（T8 后默认 200）**抓不住 realsense 启动失败**（Debug 60 MB exe + DLL 装载使子进程 CreateProcess→退出约 2.1 s），失败取证须 `--ready-ms 6000`（`run3_t3_05`/`run3_t3_10`，历史取证）；② **stereo 双目相机已接入并全部取证通过**（HBVCAM-W2280U3-2，3 期 T4 真机复跑）——真机门 ②③④⑤⑥ 与门⑮-stereo 关窗回收均 PASS（`logs/run3_t4_40` 三话题 RX 增长 + 米制断言 + 标定快照 / `logs/run3_t4_41` 左目 image RX 侧像素闭环 / `logs/run3_t4_43` `--cmd` 基线覆盖 / `logs/run3_t4_44` 关窗回收无残留，索引 `logs/run3_t4_70`）；2026-12-05 的「未接入 → 记未验证」口径（`run3_t3_11`）已被 T4 真机取证取代，仍按 D15 **不造假、不 mock、不加 `--mock`**；③ 两相机包内参/基线为**规格书估值**（R3，FOV 100° 与 EFL 矛盾未解），**须标定后方可用于精度评估、不作精度门**；④ realsense image 话题**曾因 674 片 sendto（67 ms/帧）只到 ~10 Hz**（旧取证 `timeout=6-7`、TX ~1.4 Hz；depth/cloud `drop_rate=0.00%`，见 `run3_t3_08`/`run3_t3_09`）——**该结论已被本会话 T15 取代**：image 改 JPEG q90 压缩后片数 674→约 30–74，实测 25–27 Hz；MLFG 协议本体（C2）始终未改，旧日志保留作历史取证。

**证据索引**：`logs/pkglist_t1.log`（--list 三包名 / 10 个坏包排除 / package 缺失空输出）、`logs/run_t2_01…run_t2_11_*.log`（链式顺序与心跳、venv 首跑/二跑、失败四例、环检测、models 告警、生命周期采样）、`logs/run2_t2_*.log`（2 期 T2 环境四段探测：a 首跑创建 / b 二跑复用 / c1 删解释器损坏重建 / c2 版本不匹配 / c2b 版本不匹配且 uv 下载解释器受阻 / d uv 不可用中止 / e 回归）、`logs/run2_t3_*.log`（2 期 T3 独立控制台与存活判定，见 §2.1.2）、`logs/run2_t4_*.log` 与 `logs/run2_t4_2_pmx_shot.png`（2 期 T4 模型跟随根包与多格式加载，见 §6）、`logs/run3_t1_*.log`（3 期 T1 多根 `--run` 与 `--cmd`：`01` --list 三包 exit 0 / `02` 跨根去重 ext 只启动一次 / `03` `--cmd "--duration 3"` 完整命令行 + 进程采样 sim 到时消失 / `04` 交错 `--cmd` 两包各自参数 + 采样 / `05` 不带 `--cmd` 对照 sim 持续存活 / `06` 重复根包 WARN / `07`–`09` 三个失败用例 exit 1 无残留 / `10` 单包 `--run` 回归 exit 0）、`logs/run3_t2_*.log`（3 期 T2 `--help`：`01` 自身用法全表 exit 0 / `02`–`04` sim·ext·python 三包转发 exit 0 / `05`–`07` 包名不存在·无效·非法 exit 1 / `08`–`09` 与 `--list`/`--run` 同传优先级 / `10` entry 失败退出码透传 / `11` 转发超时杀进程 / `12`–`14` C4 回归，见 §2.1.3）。

#### 2.1.2 包进程独立控制台与启动存活判定（2 期 T3）

**用户裁定（方案 D1/D2 + 方案 C8 + 2026-12-26 T1/T2 控制台回归修复）**：`--run` 拉起的每个包进程获得一个**独立可见的控制台窗口**（`CREATE_NEW_CONSOLE`），同时**逐包落日志文件**（stdout/stderr 双写到控制台与日志，不落盘口径已被 C8 与 T1 取证加固取代）；启动成功判定从「CreateProcess 返回值」升级为三段口径。

**独立控制台与日志双写（D1 + C8）**：

- `CreateProcessW` 以 `CREATE_SUSPENDED | CREATE_NEW_CONSOLE` 拉起 rocore.exe 自身的控制台中继模式（`--child-console-relay`），每包一个独立可见控制台窗口（标题 `rocore - <包名>`），顺序：先 `AssignProcessToJobObject` 收进 Job Object、再 `ResumeThread` 放行；
- Windows 下 `CREATE_NEW_CONSOLE` 与 `STARTF_USESTDHANDLES` 互斥，故由中继进程持窗口、以匿名管道 + 常驻排空线程拉起真实包 entry（`CREATE_SUSPENDED` → 收进同一 Job Object → `ResumeThread`），把 entry 的 stdout/stderr 先写逐包日志文件、再写自己的控制台窗口；排空线程常驻避免管道写满挂死，日志先写保证控制台暂挂时崩溃取证仍完整；
- python 包仍以 `-u` + `PYTHONUTF8=1` 启动（由中继进程设置并继承，不污染 rocore 自身环境），保证窗口与日志中文不乱码；日志文件默认落 `<包目录>/log/<安全包名>_<序号>.log`，`--log-dir` 可覆盖目录；
- rocore 侧 `[run]` 日志除启动与判定结论外，记录 `已分配独立控制台窗口 (CREATE_NEW_CONSOLE)`、中继 pid、entry pid 与日志路径。

**启动判定三段口径（D2）**：

| 段 | 判定 | 失败行为 |
|---|---|---|
| ① CreateProcessW 成功 | 返回非 0（含独立控制台分配） | 报错退出 1，不进 GUI |
| ② ResumeThread 成功 | 返回非 -1 | 终止该子进程 + 回收已启动链 + 退出 1 |
| ③ 存活探测 `ready_ms` | `WaitForSingleObject(hProcess, ready_ms)`：`WAIT_TIMEOUT` = 窗口期结束仍在运行 → **READY**；`WAIT_OBJECT_0` = 提前退出 → `GetExitCodeProcess` 取退出码判失败 | 终止已启动链（reap）+ 退出 1 + 不进 GUI |

- `ready_ms` 未显式指定时 **exe 200ms / python 3000ms**（2026-12-25 T2：Python 冷启动与导入失败取证窗口），`--ready-ms <毫秒>` 显式覆盖所有包，`0` = 跳过第③段（日志行 `ready 判定 [skipped]` 注明，口径退回①+②）；每次 `--run` 的窗口取值打一行 `[run] 存活探测窗口: ...`；
- ready 日志行含中继 pid、entry pid、窗口分配（`已分配独立控制台窗口`）、等待时长与结果（`READY` / `失败` / `skipped`）；存活探测由中继对真实 entry 执行，经控制管道回报 rocore；
- **多包串行探测**：链式包逐包启动、逐包等满 `ready_ms`，N 包约拉长启动时间 `ready_ms × N`（默认 200ms 时五包 ≈ 1s，T8 下调前为 7.5s；`--ready-ms 0` 可关闭）。

**与 Job Object 收管的兼容（D5）**：中继进程与真实包 entry 均 `AssignProcessToJobObject` 收进同一 Job Object（日志 `[job]`），rocore 正常退出/关窗/失败 return 时 `KILL_ON_JOB_CLOSE` 一并收割两者与其控制台窗口，无孤儿进程或窗口；排空线程随 entry 退出与管道 EOF 结束，不常驻泄漏。

**实测口径（2 期 T3 取证，日志见 `logs/run2_t3_*.log`）**：

- `--run sim_robot_node --smoke 200`：`ext_node_demo` 与 `sim_robot_node` 各自独立控制台窗口出现（窗口清单存证），每包 ready 判定行 `等待 1500ms 未退出 → READY [job]`（`run2_t3_a_run_sim.log`、`run2_t3_windows_t3s.log`/`t5s.log`）；
- 存活探测失败：临时包 entry 指向立即退出的程序（`hostname.exe`）→ `ready 判定 [失败] … 提前退出 exit_code=0` → 启动失败、退出码 1、不进 GUI、无残留子进程（`run2_t3_c_failfast.log`、`run2_t3_c_procs_before/after.log`）；
- `--ready-ms 0` → `ready 判定 [skipped]` 且启动明显变快（`run2_t3_d_ready0.log`）；`--ready-ms 3000` → `等待 3000ms 未退出 → READY`（`run2_t3_d_ready3000.log`）；
- 关 rocore（关窗）→ 前后进程/窗口清单对比：全部子进程与控制台窗口消失（`run2_t3_e_windows_before_close.log` / `after_close.log`）；
- `--list` 回归：五包名不变（`run3_t3_01_list.log`；3 期 T2 期为三包名，见 `run2_t3_f_list.log`）。

#### 2.1.3 --help 用法与包用法转发（3 期 T2）

**双形态**（方案 §6 T2 / D5）：

| 形态 | 行为 |
|---|---|
| `rocore.exe --help` | 打印 rocore 自身**用法全表**（全部既有 flag + 3 期 T1 `--run` 多包/`--cmd` 新语法 + 示例）后退出码 0：**不建窗、不进 GUI、零子进程启动** |
| `rocore.exe --help <包名>` | D8 包名校验（拒绝路径分隔符与 `..`）→ 包目录定位 → D2 `request.json` 校验 → entry 解析（相对包目录的绝对路径）→ **匿名管道捕获** entry 进程自身 `--help` 的 stdout/stderr **原样回传** rocore stdout → 早退，退出码随 entry |

| 规则 | 口径 |
|---|---|
| 优先级 | `--help` **高于 `--list` 与 `--run`**：同传时 `--help` 胜出早退（`--help --list` 打印用法表而非包列表；`--run <包> --help` 与 `--run --help` 均不拉起任何包、打印用法表）；`--list` 仍先于 `--run` 判定（T1 口径不变） |
| 退出码 | 自身用法表恒 0；转发路径**随 entry 透传**（entry `--help` 非 0 → rocore 同码非零 + 报错行）；**超时 10 s** → `TerminateProcess` 杀掉 entry + 报错 + 退出码 1；包名非法/包不存在/包无效/entry 缺失/建管道或 `CreateProcessW` 失败 → 报错 + 退出码 1；全部路径无残留子进程 |
| exe 与 python 同构 | exe：`"<entry>" --help`；python：`"<venv python>" -u "<entry>" --help`（venv 解释器 = `package/.venv/python-<ver>/Scripts/python.exe` 优先，缺失回退 PATH 的 `python`），cwd = 包目录，临时 `PYTHONUTF8=1` 跑完还原（同 `launch_one` 口径）。**help 转发不创建/不重建 venv、不跑四段探测、不装依赖**（argparse 的 `--help` 只需解释器与标准库） |
| 超时防挂死 | 捕获循环只读已到达的数据（`PeekNamedPipe`），**永不阻塞**在 `ReadFile`，并以 10 s 上限轮询进程退出 —— 子孙进程握着管道写端也不会挂死，超时即杀 |
| **R4 例外（1 期 D6 / 2026-12-26 T1/T2）** | `--help` 转发路径匿名管道捕获回传 rocore stdout；`--run` 运行路径由每包独立控制台中继以常驻排空管道把 entry stdout/stderr 双写到独立控制台与逐包日志（见 §2.1.2），两者互不混流 |
| 包侧实现 | `sim_robot_node.exe` 与 `ext_node_demo.exe` 本轮各补 `--help`（打印参数表 exit 0，**未知参数行为保持既有口径不变**，继续忽略不报错）；`python_sidecar` 的 entry `announce.py` 是 argparse 自带 `--help`，无需改动 |
| stdout 已知口径 | 与 `--list` 相同：进程 stdout 先出现 2 行库全局单例日志（`<Language>` 构造 / `<uid_manager>` 析构）+ 尾部 `ESC[0m`，产生于 `main()` 之外，属库侧 C2 零库改动禁改（见上「已知口径」） |

转发证据（`logs/run3_t2_*.log`，每份含命令 + 退出码 + 输出摘录）：`01` 自身用法全表 exit 0 且无「窗口已创建」/无子进程、`02`–`04` sim·ext·python 三包转发 exit 0（输出为各自用法）、`05` 包不存在 / `06` 包无效（目录在但 `request.json` 缺失）/ `07` 包名非法 → 均报错 exit 1、`08`–`09` 与 `--list`/`--run` 同传优先级、`10` entry `--help` 失败退出码透传、`11` 转发超时杀进程、`12`–`14` C4 回归（`--list` / 单包 `--run` / `--cmd`）。

## 3 目录结构

```
examples/Robot Control/
├── main.cpp                 # 主程序：窗口/帧流程/事件泵/取点接线/数据桥/冒烟
├── sim_robot_node.cpp       # 模拟驱动节点（全话题发布 + 指令响应，T5）
├── stereo_camera_node.cpp   # 双目相机包节点（3 期 T3，§5.3）
├── realsense_camera_node.cpp# RealSense 深度相机包节点（3 期 T3，§5.4）
├── tools/ext_node_demo.cpp  # 外部第三方节点接入验收物（只依赖 message+parser）
├── CMakeLists.txt           # 门禁 + 链接配方 + config/assets 复制 + package/ 输出改位 + 六产物（3 期 T3 含两相机包，T15 含 camera_fps_probe）
├── assets/robot.stl         # 机器人网格（自有，见 §6）
├── config/robot_control.json
├── package/                 # 源端包清单（T1/T2，§2.1；仅入库 request.json）
│   ├── sim_robot_node/request.json   # packages 含 ext_node_demo（D7 演示链）
│   ├── ext_node_demo/request.json
│   ├── stereo_camera_node/request.json    # 3 期 T3 双目包（D2 七字段）
│   └── realsense_camera_node/request.json # 3 期 T3 深度包（D2 七字段）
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

## 5 演示与外部节点接入（方案 C3；3 期 T3 起增两相机包，见 §5.3/§5.4）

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

### 5.3 stereo_camera_node 双目相机包（3 期 T3）

`stereo_camera_node.cpp` 是**独立 exe 包**：显式完整重载 `init(0, left_right, 1280x720, 30)` 单次采集，**单进程 3 个 `node_handle`**（depth / cloud / rgb）共享同一台双目相机，发布三话题 `/robot_control/depth`、`/robot_control/pointcloud`、`/robot_control/image_stereo`（频率/步长见 §2 参数表）。

**T2B 新语义（左目 image JPEG q90，与 §5.4 realsense T15 同口径）**：

| 项 | 口径 |
|---|---|
| 编码 | 左目 `get_left_image` 采得 BGR 后经 `cv::imencode(".jpg", left, buf, {IMWRITE_JPEG_QUALITY, 90})` 压缩发送，`im.codec=1`；`width/height/channels/step` 保持解压后原始尺寸 1280×720×3、step=3840，与深度逐像素对齐 |
| 失败回退 | 编码异常或空码流时回退 `codec=0` 原始 BGR，限流打一次 `[ERR] image JPEG 编码失败，回退 raw 原始 BGR（本轮只报一次）`；缓冲复用与异常防护同 realsense |
| 指纹与日志 | 指纹在 JPEG 编码之后对实际发送字节算 fnv1a32 并入 `image_ring`，维持 RX 自订阅探针 `tx_match`；TX 日志 `bytes=im.data.size()+24`（6 个 u32 头）并打印 `codec`/`frags`/`hash`，旧 2022 片/2764820 B 为 T2B 前 raw 口径 |
| Python 侧 | `node_main.py` 把 `TOPIC_IMAGE_STEREO` 加入 `WANT_TOPIC_HASH`，按话题分槽与 `image_realsense` 择新配对，优先按 `camera` 字段匹配 `camera_info`（stereo 1280×720/stride=8/align=false），不跨来源套用内参；详见 [双路 RGB 手册](../../docs/开发手册/examples/Robot Control/dual_rgb_pipeline.md) |

- **D12 零换算**：库标定直出米制，启动断言 `depth_unit()==CV::DepthUnit::meters`，否则打 `[ERR]` 退出码 1；节点内**不做任何视差换算**；`--fx/--fy/--cx/--cy/--baseline` 只组装 `stereo_calibration` 后经 `set_calibration` 覆盖（覆盖来源逐次打日志：`库默认标定` / `--cmd 覆盖`）；
- **门④ cloud 一致性自检**：每 20 帧抽样核对「同帧 depth + 内参反投影 == 发布点云」（tolerance x/y `1e-4`、z `1e-5`，不一致打 `MISMATCH`）；
- **门⑤ image = 左目**：`get_left_image` → `image_msg`，分辨率/抽样像素比对；
- **点云坐标系约定（2026-12-05 缺陷修复）**：`engine::core::backproject_depth` 输出为**光学系（+X 右 / +Y 下 / +Z 前）**，而消费链三处按机体系约定——`src/net/data_bridge.h` pump **原样透传无轴变换**、`sim_robot_node.cpp` 发布**机体系/世界系（+X 前 / +Y 左 / +Z 上）**、`src/view/view_data.h` mock 路径显式 `bx=p.z; by=-p.x; bz=-p.y`。故两相机包在 cloud 发布前做**光学系→机体系转轴 `xyz = (z, -x, -y)`**（与 mock 同式）；否则前方距离被渲染为世界 +Z，即用户人工验收报的「点云以原点为中心向上」缺陷——修复前 `logs/run3_t3_06_cloud_axis_before.log`（发布值=光学原样，z=1.478/5.175 向上）、修复后 `logs/run3_t3_07_cloud_axis_after_g9_g10.log`（门⑩ 三行采样：墙面 x≈3.5、桌面 z≈0、地面 z=-1.37，OK）；
- **门⑥ `--cmd` 覆盖示例**：`rocore.exe --run stereo_camera_node --cmd "--baseline 65 --rate 5"`（`[run] 命令行` 回显 + 标定覆盖来源 + 行为差异取证）。

**真机验证口径（3 期 T4 取证，取代 2026-12-05「未接入」口径）**：stereo 双目相机（HBVCAM-W2280U3-2）**已接入并全部验证通过**——真机门 ②③④⑤⑥ 与门⑮-stereo 关窗回收在 T4 逐条复跑 PASS：

- **门②** 三话题 RX 计数增长：直启 `--duration 22` 实测 depth 14→33→54→63、cloud 18→40→63→75、image tx 2→3→7→9，`tx_match` 全等（`logs/run3_t4_40_t3_stereo_run.log`）；
- **门③** 米制断言 + 标定快照 + 抽样 `d = fx·B/z`：启动打印 `[calib] fx=1000 fy=1000 cx=640 cy=360 W=1280 H=720 baseline=0.0600m`、`[unit] 断言通过 depth_unit()==CV::DepthUnit::meters`，抽样 `u=120 v=0 z=0.6316m d=fx*B/z=95.00px`（同 `run3_t4_40`）；
- **门④** cloud 一致性：样本 i=0/621/1155 发布 `xyz=(z,-x,-y)` 与期望机体系全等（同 `run3_t4_40`）；
- **门⑤** image = 左目原帧（T4 历史取证，T2B 前 raw 口径）：RX 侧像素抽样 11 个完整帧（`frags=2022`、`bytes=2764820`、`hdr(1280,720,3,3840)`），像素 FNV-1a32 与 TX hash 逐一相等（如 `seq1 0xe2479d04==0xe2479d04`、`seq9 0xea95aa4a==0xea95aa4a`）——证据 `logs/run3_t4_41_t3_image_rx_pixel.log`；T2B 改 JPEG q90 后片数与字节数按压缩码流下降，指纹仍为编码后实际发送字节，`tx_match` 口径不变；
- **门⑥** `--cmd "--baseline 65 --rate 5"`：`[run] 命令行` 完整回显、启动行 `rate=5.0Hz image_rate=1.0Hz`、`[calib] baseline=0.0650m 来源=--cmd 覆盖`——证据 `logs/run3_t4_43_t3_stereo_cmd_baseline.log`；
- **门⑮-stereo** 关窗回收：`rocore --run stereo_camera_node` 组播发现 peer(3)（depth/cloud/rgb 三节点）、bridge 收 `cloud=25 depth=23`，退出时 `[run] rocore 退出，回收子进程: 1 个子进程`、前后进程清单为空——证据 `logs/run3_t4_44_t3_rocore_stereo_cleanup.log`。

总索引 `logs/run3_t4_70_gate2_retest_index.log`（逐门「门号 → 复跑命令 → 证据文件 → PASS」）。原 2026-12-05「未接入 → 记未验证」口径（`logs/run3_t3_11_stereo_unverified.log`，含 Get-PnpDevice 实查、两包产物清单、门⑭ DLL sha256）已被上述真机取证取代，仍按 D15 **不造假、不 mock、不加 `--mock`**。

**R3 标定说明**：包内 `--fx/--fy/--cx/--cy/--baseline` 缺省为**规格书估值**（FOV 100° 与 EFL 矛盾未解），**须标定后方可用于精度评估，不作精度门**。

### 5.4 realsense_camera_node 深度相机包（3 期 T3）

`realsense_camera_node.cpp` 是**独立 exe 包**：`#include CV/camera/realsense_camera.h`（PIMPL，零 SDK 头泄漏）链 `mylib_CV`，单进程 3 个 `node_handle` 共享一台 RealSense（D435i 实测），发布三话题 `/robot_control/depth`、`/robot_control/pointcloud`、`/robot_control/image_realsense`。

**T13/T15 新语义（本会话改动，取代旧频率/探针口径）**：

| 项 | 口径 |
|---|---|
| 频率控制 | depth 与 image 由 `image_rate_hz` **同频**控制（默认 **27 Hz**，`--rate` 为 `--image-rate` 同义词）；去掉了进程内 4 个自订阅探针与 3 个 discovery socket——RX 改由外部消费方（`python node_main.py`、`camera_fps_probe`）与 transport `rx_fragments` 统计取证 |
| image 载荷头 | 由 5 个 u32 扩为 **6 个 u32**（追加 `codec`：0=raw 原始 BGR，1=jpeg q90 码流）；python `node_main.py` 按 `codec` 分支解码（`codec=1` 走 imdecode），`width/height/channels/step` 恒为解压后原始尺寸（640×480×3），与 depth 逐像素对齐；编码失败回退 raw 并限流打一次 `[ERR]` |
| 旧结论更新 | 原「674 分片 timeout」结论已被 T15 取代：JPEG q90 压缩把片数 674→约 30–74，sendto 耗时大幅下降，实测 25–27 Hz；MLFG 协议本体（C2）未改，旧日志仅作历史取证（详见 §2.1 已知口径④） |
| 与 §5.3 stereo 对照 | T2B 起 stereo 左目 image 同样改 JPEG q90（codec=1、失败回退 raw、编码后算指纹、日志 +24、原始尺寸 1280×720×3 不变），仅频率仍各自独立（10/5 Hz）与 camera_info 口径不同（stereo stride=8/align=false vs realsense stride=1/align=true）；Python 节点两路同时订阅并按来源择一 |

- **D14 init 失败非零整链中止**：设备枚举为空 / `--device` 越界 / 序列号不存在 / init·start 失败 / `depth_unit()!=meters` / 内参无效 → 打 `[ERR]` 后 `return 1`；`--run` 链路同步中止（`ready 判定 [失败] … exit_code=1` → 不建窗、不进 GUI、无残留）——证据 `run3_t3_04`（直启枚举 0 台）、`run3_t3_05`（`--ready-ms 6000` failfast）、`run3_t3_10`（设备在位下 `--device 5` 越界，A 直启 exit 1 + B `--run` 整链中止 exit 1）；
- **D16 三路发布**：depth（米制、无效 0.0f 判据 `z > 0`、与库 `get_depth_image` 原帧一致）、cloud（同帧 depth + `get_color_intrinsics` 反投影，门⑩ 每 20 帧抽样核对**发布值** == 机体系期望 `(z, -(u-cx)z/fx, -(v-cy)z/fy)`）、彩色 image（`get_color_image`，`ch=3` 分辨率 640×480）；**红外两路不发布**；
- **真机取证（历史取证，频率口径已被 T13/T15 更新）**：门⑧ `run3_t3_08`——`--run realsense_camera_node --ready-ms 6000` 起 3 节点，三话题 RX 计数持续增长（`[probe] rx depth 43→81→123 / cloud 42→80→123 / image 5→5→6`，`tx_match` 全等、`skip=0`、`unit_reject=0`），关 rocore 后 exit 0、进程清单 `none`（门⑮ Job 回收）+ 截图 `run3_t3_08_gate8_gui.png` 人工核验点云沿 +X 轴贴地铺开；门⑨⑩ `run3_t3_07`——`[unit] depth_unit()==meters` 断言、TX `unit:"m" z_min=0.415 z_max=7.930 valid=3817`、`image ch=3`、全程无 infrared 话题；门⑪ `run3_t3_09`——`--cmd "--rate 5"` 回显 `rate=5.0Hz`、`定时发布启动: depth/cloud=5.000000Hz`、`[probe] tx` 每 5 s +25（默认 10 Hz 为 +40/5 s，行为差异成立）；
- **`--ready-ms` 发现（历史）**：T8 前默认 1500（现默认 200）抓不住其启动失败（子进程 CreateProcess→退出约 2.1 s），**失败取证须 `--ready-ms 6000`**；
- **库侧观察（历史，已被 T15 取代）**：image 话题曾 674 分片组播重组超时（`timeout=6-7`、TX ~1.4 Hz，旧证据 `run3_t3_08`/`run3_t3_09`）；T15 采用 JPEG q90 压缩后片数 674→约 30–74，实测 25–27 Hz，depth/cloud `drop_rate=0.00%`，MLFG 协议本体（C2）未改。
- **quiet 档指纹口径（T7）**：quiet 档下 image 指纹校验关闭，`[probe]` 行会打印 `image_fingerprint=off(quiet 档两侧均不校验，image tx_match 恒 0 属预期)`；需要指纹校验请用 `--verbose`。该口径为 T7 改动带来，外部看板勿把 quiet 档的 `image tx_match=0` 读成发送/接收不一致。

## 6 STL 资产与主界面模型加载（方案 §4.7；2 期 T4 模型跟随根包）

| 项 | 内容 |
|---|---|
| 路径 | `examples/Robot Control/assets/robot.stl`（构建时复制到 `<exe 旁>/assets/` 与 `assets/models/`；另复制进 `package/sim_robot_node/models/` 供 `--run` 根包声明） |
| 来源 | **本仓库程序生成（自有）**：由 6 个轴对齐长方体（底盘 0.60×0.40×0.20 m、顶塔 0.20×0.20×0.15 m、四轮 0.10×0.10×0.12 m）组合而成的 ASCII STL，共 72 个三角面 |
| 作者/许可 | 自有（本仓库作者），随本仓库分发；**无第三方模型参与** |
| 第三方模型 | **禁止引入来源不明的第三方模型**（方案 §4.7 硬口径）；`assets/models/` 与包内 `models/` 的多格式样本（cube.obj/minimal.gltf/minimal.bin/cup.pmx）均构建时**从 `tests/engine/res/models` 复制**（CMake POST_BUILD），源端 `examples/` 不入库任何第三方模型文件（C5） |
| 加载方 | `engine/asset/modelDispatcher`（手册 `docs/开发手册/engine/asset/model/model_dispatcher.md`）统一加载，示例侧装配在 `src/view/view_data.h` 的 `build_mesh_from_model` |

### 6.1 主界面模型跟随根包（2 期 T4，方案 D3）

`--run <包名>` 成功拉起后，launcher 暴露根包解析结果（根包名 + `request.models` + 包目录），主界面机器人网格取**根包 `models[0]` 相对包目录解析出的绝对路径**；未声明（`ext_node_demo`）或声明项文件不存在时回退 exe 旁 `assets/robot.stl` 并打告警。日志口径：

```
[model] 模型来源: 根包声明  根包=sim_robot_node  models[0]=models/robot.stl
[model] 模型来源: 根包声明  路径: …\package\sim_robot_node\models/robot.stl
[model] WARN 根包声明的模型不存在，回退默认 assets/robot.stl: models/missing.stl（根包 sim_robot_node）   ← 回退场景
[model] 模型来源: 回退默认  路径: …\assets\robot.stl                                                      ← 无声明场景
[view] ready layers=9 robot_triangles=72 model_format=stl model_source=根包声明 model_error=none | …
```

### 6.2 支持格式与限制

- **支持格式**：`stl` / `obj` / `gltf` / `glb` / `pmx`（pmx 文件 = 单模型、目录 = 模型组，目录组成员全部合并）——由 `engine::asset::modelDispatcher` 按扩展名推断路由（`format=unknown` 交给 `from_extension`），示例侧按 `model->format()` 分支取内容合并进**单一单色 mesh_layer**（`scene_view` 持 dispatcher，`init()` acquire、`destroy()` release，borrow 覆盖 scene 生命周期配对）。`fbx`/`dae` 仍为 unsupported（r2 扩展点）。
- **限制（方案 D9）**：所有格式统一**单色网格**渲染——`mesh_layer` 只有位置+索引+单色，**无材质/贴图/UV 通道、无骨骼动画驱动**（pmx 只取顶点位置合并）；三角面数随格式与模型而异（日志 `robot_triangles=` 字段取证）。
- **包声明约定**：`sim_robot_node` 声明 `models/robot.stl`（自有 stl）、`python_sidecar` 声明 `models/cup.pmx`（pmx 小样本，构建时从 `tests/engine/res/models/茜特拉莉_夏日/杯.pmx` 复制、输出侧改名 `cup.pmx` 规避中文路径）、`ext_node_demo` 不声明（演示回退）。`--run python_sidecar` 即可在界面看到 pmx 网格（三角面数与 stl 明显不同）。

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
| `topics.image_stereo` | string | `/robot_control/image_stereo` | 双目左目图像（二进制轨，3 期 T3 stereo 包，`--image-rate` 默认 5 Hz；T2B 起 JPEG q90 codec=1，失败回退 raw，1280×720×3 原始尺寸口径，与 `image_realsense` 同入 Python 节点白名单择一） |
| `topics.image_realsense` | string | `/robot_control/image_realsense` | RealSense 彩色图像（二进制轨，3 期 T3 realsense 包，T15 后 `--image-rate`/`--rate` 与 depth 同频、默认 27 Hz；载荷头含 codec 字段，JPEG q90 codec=1，见 §5.4 与 §5.3 对照） |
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
| 3 期 T2 `--help` 自身用法全表（exit 0，不建窗不进 GUI 零子进程） | `logs/run3_t2_01_help_self.log` |
| 3 期 T2 `--help <包>` 三包转发（sim/ext/python 各 exit 0，输出为各自用法，§2.1.3） | `logs/run3_t2_02_help_sim.log`、`logs/run3_t2_03_help_ext.log`、`logs/run3_t2_04_help_python.log` |
| 3 期 T2 包名不存在/无效/非法 → 明确报错且非零退出 | `logs/run3_t2_05_fail_nonexistent.log`、`logs/run3_t2_06_fail_invalid.log`、`logs/run3_t2_07_fail_bad_name.log` |
| 3 期 T2 `--help` 与 `--list`/`--run` 同传优先级（`--help` 胜出早退） | `logs/run3_t2_08_priority_over_list.log`、`logs/run3_t2_09_priority_over_run.log` |
| 3 期 T2 entry `--help` 失败退出码透传 / 转发超时杀进程 | `logs/run3_t2_10_entry_fail_passthrough.log`、`logs/run3_t2_11_entry_timeout.log` |
| 3 期 T2 C4 回归（`--list` 三包 / 单包 `--run` / `--cmd` 均 exit 0 无残留） | `logs/run3_t2_12_regression_list.log`、`logs/run3_t2_13_regression_run_smoke.log`、`logs/run3_t2_14_regression_cmd.log` |
| 3 期 T3 `--list` 恰 5 包 + `--help` 两相机包转发 exit 0（门①⑦⑬） | `logs/run3_t3_01_list.log`、`logs/run3_t3_02_help_stereo.log`、`logs/run3_t3_03_help_realsense.log` |
| 3 期 T3 realsense init 失败 D14 非零整链中止 + `--ready-ms 6000` 口径（门⑫） | `logs/run3_t3_04_realsense_init_fail.log`、`logs/run3_t3_05_realsense_failfast.log`、`logs/run3_t3_10_gate12_device_failfast.log` |
| 3 期 T3 点云轴向缺陷修复前后对照（门⑩修正后口径；光学系→机体系转轴，§5.3） | `logs/run3_t3_06_cloud_axis_before.log`、`logs/run3_t3_07_cloud_axis_after_g9_g10.log` |
| 3 期 T3 realsense 真机门⑧ `--run` 3 节点三话题 RX 增长 + 门⑮ 关窗 Job 回收（含 GUI 截图人工核验点云沿 +X 贴地） | `logs/run3_t3_08_gate8_run_close.log`、`logs/run3_t3_08_gate8_gui.png` |
| 3 期 T3 门⑨ 米制 `unit:"m"`/无效 0(z>0)/彩色 `ch=3`/无 IR + 门⑪ `--cmd "--rate 5"` 行为差异 | `logs/run3_t3_09_gate9_cmd_rate5.log` |
| 3 期 T3 stereo 早期未接入口径（2026-12-05，已被 T4 真机取证取代，见下方 T4 行；D15 不造假）+ 门⑭ DLL sha256 | `logs/run3_t3_11_stereo_unverified.log` |
| 3 期 T3 C4 回归（`--list` 优先 / 多包失败 exit 1 无残留 / 单包 `--run`+`--ready-ms 300`+独立控制台+关窗回收 / venv 四段探测全 PASS） | `logs/run3_t3_12_c4_list_priority.log`、`logs/run3_t3_13_c4_run_ready_close.log`、`logs/run3_t3_14_c4_venv_sidecar.log` |
| 3 期 T4 全部验收条目复跑总索引（T1 7 条 / T2 5 条 / T3 16 条，逐条「门号 → 复跑命令 → 证据文件 → PASS」） | `logs/run3_t4_70_gate2_retest_index.log` |
| 3 期 T4 stereo 双目相机真机门②③④（三话题 RX 增长 / 米制断言+标定快照+`d=fx·B/z` 抽样 / cloud 一致性） | `logs/run3_t4_40_t3_stereo_run.log` |
| 3 期 T4 stereo 门⑤ 左目 image RX 侧像素闭环（11 帧 2022 分片、像素 FNV-1a32 与 TX hash 全等） | `logs/run3_t4_41_t3_image_rx_pixel.log` |
| 3 期 T4 stereo 门⑥ `--cmd "--baseline 65 --rate 5"` 覆盖生效（`[calib] baseline=0.0650m 来源=--cmd 覆盖`） | `logs/run3_t4_43_t3_stereo_cmd_baseline.log` |
| 3 期 T4 stereo 门⑮ 关窗回收无残留（组播 peer(3)、bridge `cloud=25 depth=23`、回收 1 个子进程） | `logs/run3_t4_44_t3_rocore_stereo_cleanup.log` |
| 3 期 T4 realsense 真机门⑧⑨⑩ 复跑 + 门⑪ `--cmd "--rate 5"` + 门⑫ init 失败非零整链中止 | `logs/run3_t4_42_t3_realsense_run.log`、`logs/run3_t4_47_t3_realsense_cmd_rate.log`、`logs/run3_t4_45_t3_realsense_device_oob.log`、`logs/run3_t4_46_t3_chain_abort.log` |
| 3 期 T4 门⑭ 两相机包 Debug/Release realsense2 DLL 在位可加载（O1/O2 精确矩阵，**修复前**口径） | `logs/run3_t4_48_t3_dll_r9_o1_o2.log` |
| 3 期收尾修复轮 O1/O2 修复后复验（`stereo_camera_node` 包内 realsense/lz4 计数 0、`realsense_camera_node` 包内 `realsense2{,d}.dll`+`lz4{,d}.dll` 四件齐全、双配置构建 exit 0） | 见 `CHANGELOG.md` 3 期小节「🐞 Fixed」条目 |

> 截图定量核验（Pillow 像素分析，SHA256 `4878CE6A…DBE0`）：1280×800，中央视口 1462 种颜色、暗像素 56.05%、亮像素 0.00%；左侧面板 / 顶部状态条 / 底部状态栏近白行均为 0（label 白底缺陷特征消失；右侧属性树白底为 property_grid 既有设计）。


## 9 仿 ROS 节点发现与单视图人工绑定（2026-12-25 T5）

用户裁定原文：「切换单视图。仿照ros，不默认订阅节点，但主程序需要知道有什么节点，这样，可以为某视图绑定某节点，就可以人工操作，则需动态订阅，但需要处理视图格式要求与节点不匹配时的问题，不崩溃，应该弹窗报错（库应该有弹出窗口控件）」。

| 项 | 口径 |
|---|---|
| 默认订阅 | `data_bridge::attach` 固定 10 个订阅（5 JSON + 5 二进制），不含 image/depth；3D 视图不再平铺深度栅格 |
| 节点清单 | 静态包清单 + 组播发现 peers + Master 在线节点，左侧 **Nodes** 页签每秒刷新 |
| 人工绑定 | Nodes 页用 < > 轮选节点/话题，点 **Bind Depth** / **Bind RGB** / **Unbind**，解绑立即反订阅并置 alive 防回调残留 |
| 单视图 | 工具栏 **3D View / Depth / RGB** 三选一；Depth 与 RGB 均经 `rhi::device / rhi::command_buffer` 纹理与着色器路径显示 |
| 格式防护 | 绑定前校验视图类型 vs 载荷类型，数据到达时校验 codec/w/h/channels/step/data.size 与 camera_info 来源尺寸；不匹配经 `popup_manager::show_info` 弹窗报错并拒绝/丢弃，不崩进程 |
| 冒烟 | `rocore.exe --smoke --t5-smoke`（注入格式不匹配，弹窗可见，ESC 关闭后进程存活） |
| 单测 | `ctest --test-dir build -C Release -R test_robot_dynamic_binding --output-on-failure` |
| 手册 | [dynamic_view_binding.md](../../docs/开发手册/examples/Robot Control/dynamic_view_binding.md) |

## 10 证据索引（T4，历史）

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
