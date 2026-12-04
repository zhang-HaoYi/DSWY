# communication / adb 开发手册

> 模块根：`include/communication/adb/`（公共头）、`src/communication/adb/`（实现与 `detail/`）
> 命名空间：`comm::adb` / `comm::adb::detail`　CMake 目标：`mylib_communication_adb`
> 对应模块 README：`include/communication/adb/README.md`

## 模块定位

`comm::adb` 是库内 **Android 设备经 adb CLI 的采集与注入层**，替代旧的 `adb::` 分支（`include/adb` + `src/adb`，
已整体删除，不保留转发头与兼容别名）。它只做四件事：

1. **设备与会话**：`adb_client`（devices/connect/version）、`adb_session`（绑定、命令直传、文件与安装）；
2. **屏幕流**：`screen_stream` —— `screenrecord` 常驻推流，H.265 → H.264 → PNG 三阶回退、
   180s 时限处理（`--time-limit 0` 或 170s 主动重启）、看门狗与串行重启；
3. **触控推流**：`touch_input` —— 单指 down/move/up，`sendevent` 优先、`input` 兜底、MOVE 合并、ack 可靠；
4. **UI 布局树**：`ui_inspector` —— `uiautomator dump` → 最小 XML 解析器 → `ui_node` 树与查询。

**库本体不解码**：H.264/H.265 只做 Annex-B NAL 切分 + envelope 封装 + 交付原始字节；PNG 只是兜底 payload。
零 OpenCV、零 ffmpeg、零新增 vcpkg 依赖。解码只允许出现在测试程序（C14 观看程序）。

边界（明确不做）：不自实现 adb server 协议、不做 `app_process`/scrcpy server 注入、不做多指手势、
不做 logcat/forward/reverse/reboot/fastboot/无线配对、不改 `communication` core 行为、不建设备映射表。

## 引入方式与依赖

```cmake
# 库内使用（模块分发表登记在 include/mylib_modules.h，CMake 见 src/communication/CMakeLists.txt）
mylib_add_library(
    NAME communication_adb
    ...
    DEPENDS communication runtime
)
```

- 头文件引入：`#include "communication/adb/adb_session.hpp"`（伞入口，内含 screen_stream/touch_input/ui_inspector）；
  只用流时 `#include "communication/adb/screen_stream.hpp"` 更轻。
- 链接：`mylib_communication_adb`（PUBLIC 依赖 `communication`、`runtime`）。
- 路径解析：`adb_config::adb_path` 为空时按 **显式 > 环境变量 `MYLIB_ADB_PATH` > PATH** 解析；
  显式路径非法时不回退（直接 `adb_path_invalid`）。
- 路径编码（T10）：所有「文本 → `std::filesystem::path`」统一走 `src/communication/adb/detail/path_text.hpp`
  的 `from_utf8()`（严格 UTF-8 → 失败按 `CP_ACP` 显式解码 → 仍失败返回空 path，按 `adb_path_invalid` 处理）；
  解析入口全程 `try/catch`，进程内执行 `setlocale(LC_ALL,"zh_CN.UTF-8")` 后解析非 ASCII 路径不再抛
  `filesystem_error`（push/pull/install 的本地/APK 路径编码非法返回 `invalid_argument`）。
- 本地路径进 argv（T10/P2）：push/pull/install 的本地路径（远端设备路径如 `/data/local/tmp/...` 保持原样，
  **不做** Windows 归一化）先按上面规则归一化为 `path`、再 `to_utf8()` 回 UTF-8 才拼进 adb argv——
  `process_pipe` 按 `CP_UTF8` 解释 argv 后 `CreateProcessW`，若直接把 ACP（GBK）原始字节交给 argv，adb 会收到
  U+FFFD 并报「文件不存在」。这样「本地存在性校验的路径」与「adb 实际打开的路径」是同一文件；
  错误 message 中的本地路径同样以 UTF-8 呈现（`describe_path`）。
- 测试与观看程序：`MYLIB_ADB_TEST_DEVICE=<serial>`、`MYLIB_ADB_PATH=<adb.exe>`；serial 含 `:` 时测试/程序内自动
  `adb connect`（adb server 可能随调用进程回收，务必**同一进程内 connect + 使用**）。真机另需
  `MYLIB_ADB_TEST_REAL_DEVICE=1`，且只有 `adb_stream` 视频推流套件放行（详见「测试与设备门控」）。

## 类型定义

| 类型 | 所在头 | 要点 |
|------|--------|------|
| `enum class adb_error` | `adb_error.hpp` | `success=0` 起；含 `adb_not_found/adb_path_invalid/serial_invalid/invalid_argument/process_start_failed/process_io_failed/timeout/nonzero_exit/output_limit_exceeded/unsafe_raw_forbidden/shell_not_running/shell_ack_timeout/shell_restart_failed/device_not_found/internal_error/invalid_state/capability_unsupported/ui_dump_failed/parse_error/node_not_found/device_offline/device_unauthorized` |
| `template<class T> adb_result` | `adb_error.hpp` | `= mylib::result<T, adb_error>`；`ok()/value()/error_string()`，`error_string()` 经 ADL 取中文描述 |
| `adb_config` | `adb_types.hpp` | `adb_path`、`serial`、`exec_timeout_ms=15000`、`shell_ack_timeout_ms=3000`、`max_output_bytes=8MiB`、`log_throttle_ms=1000`、`allow_unsafe_raw=false`、`prefer_no_pty=true` |
| `device_info` / `adb_auth` | `adb_types.hpp` | 设备条目（serial/state/model/…）与 raw 操作授权（serial + `allow_unsafe_raw` + `reason`） |
| `session_options` | `adb_session.hpp` | `adb_path`、`serial`、`command_timeout_ms=10000`、`io_timeout_ms=15000`、`allow_raw_shell=false`、`auto_connect=true`、`verify_device=true` |
| `session_state` / `session_stats` | `adb_session.hpp` | `created/bound/ready/closed/failed`；统计 `commands/failures/shell_restarts/pushes/pulls/installs/state/last_error` |
| `transfer_options` | `adb_session.hpp` | `timeout_ms`（0=用 io 超时）、`create_parent_dirs=true` |
| `codec` | `envelope_view.hpp` | `h264=0`、`h265=1`、`png=2`（与线上 codec 位一致，禁止重排） |
| `frame_envelope` | `envelope_view.hpp` | `version/flags/seq/timestamp_us/payload_size/checksum/checksum_ok/payload`；`codec_type()/restart()/keyframe()/version_byte()/frame_size()` |
| `stream_state` | `screen_stream.hpp` | `idle/starting/streaming/restarting/degraded/stopping/stopped/failed`（转移表见 `detail/stream_state.hpp`） |
| `stream_config` | `screen_stream.hpp` | `codec_preference{h265,h264,png}`、`width=720`、`height=1280`、`bit_rate=8'000'000`、`time_limit_sec=0`（0=自动策略）、`restart_margin_sec=10`、`watchdog_timeout_ms=5000`、`png_interval_ms=200`、`max_queue_bytes=16MiB`、`max_restarts=5`、`use_capability_cache=true`、`max_payload_bytes=8MiB` |
| `stream_capability` | `screen_stream.hpp` | `screenrecord_version`、`supports_*`、`probed_*`、`help_parsed`、`supports_time_limit_zero`、`size_supported`、`probe_error`；`any_supported()/supported(c)/probed(c)` |
| `stream_stats` / `frame_data` | `screen_stream.hpp` | 统计快照；`frame_data{envelope, payload}` 与 `view()` |
| `touch_config` / `touch_stats` / `gesture` / `touch_mode` / `touch_probe_report` | `touch_input.hpp` | 触控参数、统计、单指手势、模式（sendevent/input）、探针报告；`touch_config::adb_path` 为空时按「显式 > `MYLIB_ADB_PATH` > PATH」解析，`adb_session::touch()` 自动继承会话已解析路径（C8） |
| `ui_node` / `ui_dump` / `ui_options` / `ui_stats` | `ui_inspector.hpp` | 布局节点（bounds/attributes/children，可拷贝、`find_first`）、dump 结果、查询选项、统计 |

C5 envelope（小端）：`[version:u8][seq:u32][timestamp_us:u64][length:u32][payload][crc32c:u32]`；
`version` 低 4 位 = 1、高 4 位 = flags（bit4..5 codec，bit6 RESTART，bit7 KEYFRAME）；
`checksum = CRC32C(17 字节头 + payload)`；`length` 默认上限 **8 MiB**（超限拒绝，不静默截断）；
单帧开销 21 字节。字段表与 `envelope_view.hpp`、模块 README 逐项一致。

## API 参考

### 路径与设备

| API | 签名 | 说明 |
|-----|------|------|
| `validate_adb_executable` | `adb_result<void> validate_adb_executable(const std::string& path)` | 存在且为普通文件，否则 `adb_path_invalid` |
| `resolve_adb_path` | `adb_result<std::string> resolve_adb_path(const std::string& explicit_path = "")` | 显式 > `MYLIB_ADB_PATH` > PATH |
| `validate_serial` | `adb_result<void> validate_serial(const std::string& serial)` | 首字符字母/数字，其后 `[A-Za-z0-9._:-]`，长度 1..64 |
| `adb_client::list_devices` | `static adb_result<std::vector<device_entry>> list_devices(const std::string& adb_path = "", ...)` | 解析 `adb devices -l` |
| `adb_client::connect` | `adb_result<void> connect(const std::string& host_port)` | `adb connect`（TCP 设备） |
| `adb_client::create_session` | `adb_result<std::shared_ptr<adb_session>> create_session(const std::string& serial[, session_options])` | 创建并（默认）绑定会话 |

### 会话

| API | 签名 | 说明 |
|-----|------|------|
| `bind` | `adb_result<void> bind()` | 解析路径 → 校验 serial → `auto_connect` → `get-state`；失败置 `failed`，`closed` 返回 `invalid_state`，已 `ready` 幂等成功 |
| `close` | `void close()` | 幂等；停持久 shell 与惰性组件 |
| `shell` | `adb_result<std::string> shell(const std::vector<std::string>& argv)` | 持久 shell（`-T`），argv 逐项校验 + 设备侧单引号转义；输出已剥 `\r`，不含 ack |
| `shell_raw` | `adb_result<std::string> shell_raw(const std::string& raw, bool allow_unsafe)` | 唯一不转义入口；`allow_raw_shell` 与 `allow_unsafe` 同时为真才放行，均写审计日志 |
| `exec_out` | `adb_result<std::string> exec_out(const std::vector<std::string>& argv)` | 二进制安全（不经 PTY），返回原始 stdout |
| `exec_in` | `adb_result<std::string> exec_in(const std::vector<std::string>& argv, const std::string& data)` | 把 data 写入设备命令 stdin |
| `push` / `pull` | `adb_result<void> push(const std::string& local, const std::string& remote, const transfer_options& = {})` / 同名 `pull` | 本地路径经 `from_utf8→to_utf8` 归一后进 argv（ACP 字节可传），远端原样；pull 自动建父目录（可关）；失败带 stderr 摘要 |
| `install` | `adb_result<void> install(const std::string& apk, bool replace = true)` | APK 必须存在且为普通文件；本地路径同样归一为 UTF-8 进 argv |
| `screen` / `touch` / `ui` | `adb_result<std::shared_ptr<screen_stream>> screen()` 等 | 惰性创建并缓存，不自动 start/connect |
| `stats` / `state` / `last_error` | `session_stats stats() const` 等 | 只读快照，任意线程可调 |

### 屏幕流

| API | 签名 | 说明 |
|-----|------|------|
| `start` | `adb_result<void> start(const stream_config& = stream_config{})` | 成功 = 泵线程已启动；探测/首进程失败进 `failed`（原因在 `stats().last_error`） |
| `stop` | `void stop()` | 幂等；返回后不再有回调 |
| `state` / `capability` / `stats` | 同名只读快照 | 任意线程可调 |
| `set_frame_sink` | `void set_frame_sink(frame_sink sink)` | 回调交付（payload 视图仅回调期有效）；设置后 `next_frame()` 不再出帧 |
| `next_frame` | `adb_result<frame_data> next_frame(int timeout_ms = 0)` | 有界队列副本（可长期持有）；空/超时 `timeout` |
| `clear_capability_cache` | `void clear_capability_cache(const std::string& serial = "")` | 清 serial（空=全部）能力缓存，下次 `start` 重新探测 |

### 触控与 UI

| API | 签名 | 说明 |
|-----|------|------|
| `touch_input::connect` | `adb_result<void> connect()` | 探针（权限 + `getevent -pl` + 试注入）决定 sendevent/input；adb 路径取 `touch_config::adb_path`（会话创建时自动继承），显式无效直接报错不回退 |
| `tap` / `swipe` / `perform` | `adb_result<void> tap(double x, double y)` / `swipe(x1,y1,x2,y2,duration_ms)` / `perform(const gesture&)` | 单指；失败强制抬起 |
| `probe` / `active_mode` / `stats` | `touch_probe_report probe() const` 等 | 探针结论、当前模式、统计（含 P50/P95 样本） |
| `ui_inspector::dump` | `adb_result<ui_dump> dump(int timeout_ms = 8000)` | dump 到 `/data/local/tmp` 再 `exec-out cat`，XML 自解析 |
| `find_by_text` | `adb_result<ui_node> find_by_text(std::string_view needle, bool exact = false)` | 文本匹配；**text 为空时以 content-desc 兜底** |
| `find_by_resource_id` / `find_by_class` / `parse` / `clear_cache` | 见头文件 | 资源 id / 类名查询、纯解析入口（离线单测用）、清缓存 |

## 行为详解与并发约定

### 屏幕流启动与回退

1. **能力探测**：`screenrecord --help`（该设备输出在 stderr，实现合并 out+err 解析）→ 判定版本 / `--size` /
   `--time-limit 0`；再按 `codec_preference` 顺序「试跑 + 首字节校验」：H.265 失败 → H.264 → PNG 兜底；
   首个确认可用即**短路**（更低位编码保持「未探测」）。
2. **时限策略**：help 明示 `Set to 0 to remove the time limit` ⇒ `--time-limit 0` + 看门狗；
   否则 `180s − restart_margin_sec(10) = 170s` 主动重启。**不得默认相信 0**（部分机型仍强制 180s）。
3. **重启**：时间到 / 看门狗（默认 5s 无数据）/ EOF / 环形缓冲溢出均触发；**串行**（先停旧、再起新）；
   `seq`/`timestamp` 继续单调，重启首帧 `RESTART` 置位，参数集随新流重发；`max_restarts`（默认 5）超限进 `failed`。
4. **PNG 兜底**：每轮 `exec-out screencap -p` 一个进程一帧（实测 1–3s/帧），`codec=png`、`KEYFRAME=1`、
   首帧 `RESTART`；失败计 `drops` 并吃重启预算。流处于 `degraded`（仍在出帧）。

### 线程、队列与内存（C9）

- **一个专用泵线程**做阻塞读（`read_output(50)`），阻塞 IO 不进 runtime 线程池；NAL 切分 + envelope 封装在同线程完成。
- **回调分发**优先投递到已初始化的 `runtime::thread_pool`，未初始化/投递抛异常时退回专用分发线程；
  帧序由「单 drain 任务互斥」保证。**`start()`/`stop()` 不得在回调线程内调用**（会自我等待）。
- **帧缓冲**：`MemoryToken("adb.screen_stream")` + `BufferPool`(64KiB) 的字节环形缓冲，
  `max_queue_bytes`（默认 16 MiB，按约 258 块预分配 ≈16.9 MB/流）同时约束环 + 解析器滞留；
  `next_frame` 帧队列溢出按「丢最旧帧逐帧计 drops」；字节环溢出按事件计 1 次 drops 并显式重启（不静默续流）。
- `stop()` 最多等 2s 清 busy（兜住线程池关闭窗口）；`stop()` 返回后不再有回调。
- 只读快照（`state/stats/capability/options/serial/adb_path/last_error`）可任意线程调用。

### 命令安全（C4/C8）

- 一律 argv 数组（`comm::ProcessPipe`），**禁止** `comm::shell()`/文本行拼接/`popen`/`fgets`；
  唯一例外：测试程序启动 ffmpeg 解码子进程（库侧 `ProcessPipe::start()` 启动 ffmpeg 会挂起），
  改由 `examples/手机管理/phone_pipe.hpp` 内 `child_pipe` 直连 `CreateProcessW` 三管道
  （手机管理主程序 `phone` 解码 H.26x 时使用）；
- `shell`/`exec_out`/`exec_in` 逐项拒绝 NUL/CR/LF/控制字符，逐项做设备侧 POSIX 单引号转义，单条命令 ≤ 64 KiB；
- `shell_raw` 是唯一原样入口，双开关 + 审计日志（`MES::_log`）；
- 二进制流走 `exec-out`，持久 shell 剥离 `\r`、设备侧 stderr 重定向，不假设干净输出；
- 所有字节流过 envelope 校验（CRC32C + 长度上限 + 重同步），不假设帧边界对齐。

### 日志（C13）

- 统一走 message：默认 `MES::_log`（`MES::get_log_enable()` 默认 false ⇒ 控制台不输出，由 `LogFileManager` 写盘归档）；
- 热路径零打点（每帧/每 MOVE 点/每次 ack/每次读块），只打状态变化/重启/降级/失败，同类 ≥1s 限流；
- `MES::_err`/`MES::_war` 只用于用户可见的一次性失败，不在重连/重试循环里刷；
- 库内 `std::cout`/`printf` 命中数为 0（质量控制命令：`rg "std::cout|printf\(" src/communication/adb`）。

### 测试与设备门控（C15）

- **离线门禁**：`build/tests/Release/communication/test_adb.exe`（不设 `MYLIB_ADB_TEST_DEVICE`）全过；设备用例打印
  SKIP 并退出 0，不阻塞离线门禁。
- **设备用例门控**：`MYLIB_ADB_TEST_DEVICE=<serial>` + `MYLIB_ADB_PATH=<adb.exe>`；serial 含 `:` 时测试 setup 自动
  `adb connect`（adb server 可能随调用进程回收，同一进程内 connect + 使用）。
- **模式与白名单**：每个设备用例启动打印 `serial=<serial> mode=REAL|SIMULATOR`。默认设备 `127.0.0.1:16480` 为模拟器；
  真机 `078BD08041A00540` 需 `MYLIB_ADB_TEST_REAL_DEVICE=1`，且**只有 `adb_stream`**（屏幕流 / PNG 兜底 / 能力探测只读）
  套件放行，`adb_touch` / `adb_ui` / `adb_facade` 等非视频套件一律 SKIP 并打印原因（C15：真机只允许视频推流）。
  判定逻辑为纯函数 `decide_device_mode(serial, 开关值, 套件名)`，由离线单测
  `adb_device_gate.real_device_whitelist` 守门（不读环境变量、不触碰设备）。
- **设备用例清单**：`adb_stream.device_screenrecord_smoke` / `adb_stream.device_png_cache_and_restart`、
  `adb_touch.device_touch_smoke`、`adb_ui.device_dump_smoke`、`adb_facade.device_session_smoke`；能力不足时 SKIP 并写明原因。
- **手机管理主程序**（`examples/手机管理/main.cpp`，目标 `phone`，人工辅助，不纳入 ctest）：
  `--list` 列当前设备（serial/state/model/transport）、`--showscreen <serial> [auto|h264|h265|png]` 实时显示
  （`--duration-sec <n>` 到时自动退出，`q`/ESC 随时退出）、`--help` 打印命令格式/参数/示例；无参数等价 `--help`。
  `--show <serial>` 是 `--showscreen` 的等价写法；`--show <分辨率>` 接在显示命令之后，指定**显示尺寸**
  （`720p` / `1080p` 横竖随帧朝向自适应，或 `<宽>:<高>` 显式尺寸，帧等比缩放到该尺寸后再显示，不改变采集尺寸）。
  解码管线在 `phone_pipe.hpp`；输出目录 `build/bin/<CFG>/手机管理/`（依赖复制到同目录 `bin/ADB`、`bin/FFMPEG`）。
  依赖可执行文件查找顺序：显式参数 `--adb`/`--ffmpeg` > 程序位置/bin/<名称>/<exe>
  > 程序位置/res/bin/<名称>/<exe> > 环境变量 `MYLIB_ADB_PATH`/`MYLIB_FFMPEG_PATH` > PATH；
  「程序位置」由 file 模块解析真实 exe 路径，与当前工作目录无关。控制台输出统一走 message
  （`MES::get_console().set_console_utf8()` + `print`），直接 `std::cout` 中文在 Windows 控制台会乱码。
  - **采集尺寸 / 显示比例自适应横竖屏**（demo 与观看程序同口径）：采集尺寸取设备当前显示几何
    （`dumpsys window displays` 的 `cur=WxH`）的同朝向等比缩小版——竖屏 720×1280、横屏 1280×720，长边 1280。
    不再固定 720×1280：`screenrecord --size` 在进程生命周期内固定，设备旋转后系统会把内容缩放后信箱化
    （实测横屏 16:9 内容塞进 720×1280 时非黑像素只剩 30.71%，画面 720×405 居中）——这正是「9:16 + 大黑框 +
    缩小 16:9」的根因。缩小版与旧默认同量级，软编帧率不掉档（模拟器实测 1080p 原生采集约 28 fps、
    1280 长边约 68 fps）。
  - 后台线程用**一条常驻 adb shell 会话**轮询显示几何（`detail::adb_transport::open_shell` +
    `shell_session::run_batch` 执行 `dumpsys window displays`，解析逻辑不变），周期目标 900 ms（扣除 dumpsys
    执行时间补足，实测约 0.91 s/次）；不再每轮新建 adb 进程——修复前 1 s 一个新 adb + 设备侧 shell，
    即用户看到的「`<ProcessPipe>` 频繁重复创建」。会话异常/设备掉线时 `close()` 并按 1 s/2 s/4 s（上限 5 s）
    退避重开（库内自动重启关闭，由本线程自己计数/退避）；停止时置停止标志并 join 线程，线程退出前 close（`stop()` 末尾再幂等 close），退出后不残留 adb shell；
    摘要里的 `geometry_polls/hits/shell_starts/shell_restarts` 用于核对轮询次数与重开次数。几何变化即
    `stop()`+`start()` 重启屏幕流换尺寸（seq/统计跨重启累计，重启首帧带 `RESTART`），旧 ffmpeg 管线先
    `stop()`、新尺寸在首帧重新 `start()`（rawvideo 切帧尺寸随管线重建），帧队列清空避免旧尺寸帧喂进新管线；
    窗口用 `WINDOW_NORMAL` + `resizeWindow` 按帧真实比例等比缩放到主屏 85% 区域内（窗口层面缩放，画布里不补黑边）。
    `--width/--height` 显式给出时保持旧的固定尺寸行为。
  - **PNG 模式例外**：PNG 走 `exec-out screencap -p`（单进程单帧），输出为设备原生分辨率（模拟器
    1080×1920），不按上面的采集尺寸（720×1280 等）缩放；只有 H.26x 路径按显示几何取同朝向等比尺寸。
    窗口仍按帧真实比例缩放。
  - **验收判据**：存一帧 PNG 量「非黑像素占整帧比例」（>90% 且宽高比等于设备比例 ⇒ 无信箱黑边），
    不必肉眼盯窗口。模拟器注意：静态画面下 `screenrecord` 只出极少量帧（16480 实测 5 s 仅 1 帧，滚动/播放
    视频时才按 25 fps+ 出帧），核对帧率与尺寸切换前先让画面动起来，否则 stats 会显得异常低。

### 延迟归因

| 环节 | 量级 | 说明 |
|------|------|------|
| 库侧解析 + envelope + 回调分发 | **µs 级** | 单帧 CRC32C 与拷贝是主成本，非瓶颈 |
| 设备侧 `sendevent` 注入 | **27–48 ms / 事件** | 触控端到端延迟的主项；MOVE 合并直接决定手感 |
| `screenrecord` 编码 + 传输 | 10–30 ms/帧量级 | 随设备负载波动（本机实测 71–643 帧/6–9s） |
| 流重启断流 | **1.4–4.2 s** | 设备编码器回收；客户端断开后设备侧约 1.1s 才退出 |
| PNG 兜底 | **1–3 s/帧** | 一帧一进程，仅兜底 |

帧率异常时先看 `stats()`：`drops/resyncs` 高 ⇒ 客户端消费慢或缓冲溢出；`restarts` 增长 ⇒ 设备侧断流/时限；
`last_error` 给出最近一次重启/失败原因。

## 常见问题

- **`capability_unsupported`**：三阶探测均失败。先确认 `adb devices` 里设备为 `device`（非 `offline/unauthorized`），
  再看 `capability().probe_error`；部分模拟器 `screenrecord --help` 输出在 stderr 且不含 `--output-format`，
  以「试跑首字节」为准，不要只信 help。
- **H.265 不可用**：`--output-format=h265` 支持**因机型而异**（127.0.0.1:16480 实测不支持，h264 可用）；
  需要 h265 时用真机做**视频推流验证**，且必须由 `MYLIB_ADB_TEST_REAL_DEVICE` 门控并打印 serial。
- **流跑 ~180s 后重启**：设备忽略了 `--time-limit 0`；这是预期兜底（EOF → 重启 → `RESTART`），
  长跑判据看 `restarts/seq_last/decoded` 是否连续，而不是「有没有重启」。
- **`test_adb.exe` 首次运行报 adb not found / 设备丢失**：adb server 随上一个调用进程被回收，
  必须**同一进程内** `adb connect` + 使用；测试 setup 已按 env 自动 connect（serial 含 `:` 时）。
- **shell 输出混入 `\r`/回显**：优先 `-T` 关 PTY（`prefer_no_pty=true`），实现已剥 `\r`；raw 入口不要用于二进制。
- **回调里调 `stop()` 卡住**：违反线程约定（自我等待）；把停止动作移出回调线程（投递到主线程或置标志）。
- **多流并发内存偏大**：默认 `max_queue_bytes=16 MiB` ⇒ 约 16.9 MB/流记账；按分辨率/并发数调小。
- **PNG 路径帧率极低**：正常（1–3s/帧）。要连续画面就得用 H.26x；PNG 只验证 envelope/重启/降级逻辑。
- **`mylib_adb` 报错/找不到**：旧目标已删除，改用 `mylib_communication_adb`；伞目标与 `cmake/InstallRules.cmake`
  均已同步，若仍出现说明有并行改动或旧 build 缓存，重新 configure 即可。

## 待确认清单

- [x] 设备侧 >3 分钟长跑：2026-11-28 用 C14 观看程序在 127.0.0.1:16480 跑 200s（实测 201.2s），
  连续解码 4079 帧 / 20.3fps / 0 restarts；170s/180s 时限重启分支仍只在假时钟单测覆盖。
- [ ] H.265 实机链路（真机 `078BD08041A00540`）尚未验证：需 `MYLIB_ADB_TEST_REAL_DEVICE` 门控下单独跑视频推流用例。
- [ ] PNG 兜底在真实设备上的连续性/重启表现只用假 screencap 覆盖（本机 h264 可用，探测短路）。
- [ ] 触控端到端 P50≤5ms / P95≤15ms 的验收仍需在 USB 真机与模拟器上分别记录样本（模拟器本机已可用）。
- [ ] sendevent 坐标映射在「多分辨率 + 旋转」组合下的覆盖度：当前有 override 配置，缺系统性真机矩阵。
- [ ] `uiautomator dump` 在需要无障碍设置/OEM 定制机上的失败码与重试策略需按机型补充。
- [x] C14 观看程序 ffmpeg 解码链路（2026-11-28 打通）：库侧 `ProcessPipe` 启动 ffmpeg 时 `start()` 挂起，
  观看程序改为自实现 `child_pipe`（`CreateProcessW` + stdin/stdout/stderr 三管道 + 读写线程 +
  写进度看门狗 + 关闭 stdin/`TerminateProcess` 兜底）。127.0.0.1:16480 实测 `--codec auto --no-display`：
  8s 解码 100 帧/11.0fps；200s（201.2s）解码 4079 帧/20.3fps、0 restarts、drops=37（queue）；
  带显示 5s 解码 96 帧、exit 0（本机 GUI 可用，仅验证 imshow 不崩溃，画面需人工肉眼确认）。
  两个坑：① `res/bin/FFMPEG/ffmpeg.exe` 是精简版（只有 rawvideo 解复用器、没有 rawvideo 复用器，
  用它输出会报 "not a suitable output format"），必须挑带 rawvideo muxer 的 ffmpeg（本机 PATH 上的 8.1.1）；
  ② 不要加 `-fflags nobuffer`（实测该参数让 ffmpeg 零帧输出），裸 h264 另加
  `-analyzeduration 0 -probesize 32` 才能免去默认 5s 预热。
- [ ] 根 `README.md`/`CONTEXT.md` 的模块表仍引用旧 `adb` 位置，属收尾项，需用户授权后同步。
