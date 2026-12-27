# communication / adb —— adb 屏幕流、触控推流与 UI 布局树

> 位置：`include/communication/adb/`（公共头）+ `src/communication/adb/`（实现，细节在 `detail/`）
> 命名空间：`comm::adb`（detail 层在 `comm::adb::detail`）
> CMake 目标：`dswy_communication_adb`（`dswy_add_library`，PUBLIC 依赖 `communication` + `runtime`）

## 模块概述

本模块以 **adb CLI + `comm::ProcessPipe`（argv 数组，不经文本 shell）** 为唯一传输手段，向上提供四类能力：

| 能力 | 入口 | 说明 |
|------|------|------|
| 设备管理与命令直传 | `adb_client` / `adb_session` | devices / connect / get-state / shell / exec-out / exec-in / push / pull / install |
| 屏幕流 | `screen_stream` | `screenrecord` 常驻推流，H.265 → H.264 → PNG 三阶回退，170s 主动重启或 `--time-limit 0` 无限长 + 看门狗 |
| 单指触控推流 | `touch_input` | `sendevent` 优先、`input` 兜底，MOVE 合并、ack 可靠、失败强制抬起 |
| UI 布局树 | `ui_inspector` | `uiautomator dump` → 自包含最小 XML 解析器 → `ui_node` 树 |

设计要点：

- **库本体不解码**：H.264/H.265 只切 NAL、封装 envelope、交付原始码流；解码只存在于示例程序
  `examples/手机管理`（`phone_pipe.hpp`：ffmpeg 子进程 + rawvideo 切帧，`main.cpp`：OpenCV 显示）。**库本体零 OpenCV 依赖**。
- **示例程序的采集尺寸自适应**（属示例程序行为，库不改）：`phone --showscreen`
  默认取设备当前显示几何（`dumpsys window displays` 的 `cur=WxH`）的同朝向等比缩小尺寸（竖屏 720×1280 /
  横屏 1280×720，长边 1280），旋转后重启屏幕流并重建 ffmpeg 管线（rawvideo 切帧尺寸固定），窗口按帧真实
  比例 resize（窗口层面缩放，画布里不补黑边）。固定竖屏尺寸会让 `screenrecord` 把横屏内容缩放后信箱化，
  即「9:16 + 大黑框 + 缩小 16:9」的根因。
  显示尺寸另由 `--show 720p|1080p|<宽>:<高>` 指定：帧解码后等比缩放到该尺寸再显示，不影响采集尺寸。
  网络设备（serial 含 `:`）的显示几何探针走多源回退（`dumpsys window displays` → `wm size` +
  `dumpsys input` → 保留上次几何），设备侧命令非零退出不再被当成会话故障。
- **三层结构**：上层分发层（`adb_client`/`adb_session`/`screen_stream`/`touch_input`/`ui_inspector`，
  组合而非继承，无虚基类、不注册进 communicate 分发）→ 中层协议层
  （`detail/envelope`、`detail/nal`、`detail/screenrecord_backend`、`detail/stream_state`、
  `detail/touch_device`、`detail/touch_encoder`、`detail/ui_xml`）→ 下层传输层
  （`detail/transport`：只经 adb CLI + `comm::ProcessPipe`）。
- **统一错误模型**：`adb_error` + ADL `error_message` + `adb_result<T> = dswy::result<T, adb_error>`。

## 核心类与函数表

| 类型 / 函数 | 头文件 | 关键成员 | 说明 |
|-------------|--------|----------|------|
| `adb_error` | `adb_error.hpp` | 二十余项枚举 | 模块领域错误；`error_string()` 经 ADL 输出中文描述 |
| `adb_result<T>` | `adb_error.hpp` | `ok()` / `value()` / `error_string()` | 统一返回类型 |
| `adb_config` | `adb_types.hpp` | `adb_path`、`serial`、`exec_timeout_ms`、`max_output_bytes`、`allow_unsafe_raw` | 传输层配置；路径解析「显式 > `DSWY_ADB_PATH` > PATH」 |
| `adb_client` | `adb_client.hpp` | `list_devices()`、`connect(host_port)`、`disconnect()`、`create_session(serial)`、`version()`、`set_adb_path()` | 设备层门面；`create_session` 默认 `auto_connect + verify_device` |
| `adb_session` | `adb_session.hpp` | `bind()`、`close()`、`shell(argv)`、`exec_out(argv)`、`exec_in(argv, data)`、`push()`、`pull()`、`install()`、`screen()`、`touch()`、`ui()`、`stats()` | 一台设备一条会话：状态机 `created→bound→ready→closed/failed`；argv 逐项校验 + 设备侧单引号转义；`shell_raw()` 需 `allow_raw_shell` + `allow_unsafe` 双开关 |
| `screen_stream` | `screen_stream.hpp` | `start(stream_config)`、`stop()`、`state()`、`capability()`、`stats()`、`set_frame_sink()`、`next_frame()` | 屏幕流（PIMPL）；帧交付二选一：回调（仅回调期有效）或有界队列副本 |
| `stream_config` | `screen_stream.hpp` | `codec_preference`、`width/height`、`bit_rate`、`time_limit_sec`、`restart_margin_sec`、`watchdog_timeout_ms`、`max_payload_bytes` | 采集参数；默认 720×1280 / 8 Mbps / 170s 重启 / 5s 看门狗 |
| `stream_capability` | `screen_stream.hpp` | `supports_h265/h264/png`、`probed_*`、`help_parsed`、`supports_time_limit_zero`、`size_supported` | 三态能力（未探测 ≠ 不支持） |
| `stream_stats` | `screen_stream.hpp` | `frames`、`bytes`、`seq_last`、`restarts`、`drops`、`resyncs`、`current_codec`、`state`、`last_error` | 只读统计快照 |
| `frame_envelope` | `envelope_view.hpp` | `version`、`flags`、`seq`、`timestamp_us`、`payload_size`、`checksum`、`checksum_ok`、`payload` | POD 视图；`codec_type()` / `restart()` / `keyframe()` |
| `codec` | `envelope_view.hpp` | `h264=0` / `h265=1` / `png=2` | 与线上 codec 位一一对应，不得重排 |
| `touch_input` | `touch_input.hpp` | `connect()`、`tap()`、`swipe()`、`perform(gesture)`、`probe()`、`active_mode()`、`stats()` | 单指手势；sendevent/input 双模 |
| `touch_config` | `touch_input.hpp` | `serial`、`adb_path`、`mode`、`move_merge_window_ms`、`batch_max_points`、`ack_timeout_ms`、`probe_samples`、`probe_success_ratio`、`max_retries`、`rotation_override`、`adaptive_batching`、`degrade_after_failures` | 触控参数；`adb_path` 空 = 按「显式 > `DSWY_ADB_PATH` > PATH」解析，经 `adb_session::touch()` 创建时自动继承会话已解析路径；显式无效直接报错不回退 |
| `ui_inspector` | `ui_inspector.hpp` | `dump()`、`find_by_text()`、`find_by_resource_id()`、`find_by_class()`、`parse()`、`clear_cache()` | 布局树查询（文本命中含 content-desc 兜底） |

### C5 envelope 规格（逐字节，小端）

| 偏移 | 长度 | 字段 | 说明 |
|------|------|------|------|
| 0 | 1 | `version` | 低 4 位 = 协议版本（当前 `1`），高 4 位 = flags |
| 1 | 4 | `seq` | 帧序号（u32，回绕按 u32 处理） |
| 5 | 8 | `timestamp_us` | 采集时间戳（u64 微秒，单调不倒退） |
| 13 | 4 | `length` | payload 字节数（u32；**默认上限 8 MiB**，可 `stream_config::max_payload_bytes` 调大，解码器对超限候选帧直接拒绝） |
| 17 | N | `payload` | 编码后码流原始字节（H.26x = 单个 Annex-B NAL；PNG = 完整 PNG） |
| 17+N | 4 | `checksum` | **CRC32C**(17 字节头 + payload)，小端 |

flags（`version` 高 4 位，保持原始位序）：

| 位 | 含义 |
|----|------|
| bit4..5 | codec：`0`=h264，`1`=h265，`2`=png，`3` 保留 |
| bit6 | `RESTART`：流重启后的首帧 |
| bit7 | `KEYFRAME`：IDR/IRAP（PNG 恒为 1） |

单帧固定开销 `envelope_overhead_size = 21` 字节（17 头 + 4 校验）。

## 文件结构树

```
include/communication/adb/
├── adb_client.hpp          # 设备列表/连接/会话创建（T6 门面）
├── adb_config.hpp          # adb 路径解析 + serial 白名单校验
├── adb_error.hpp           # adb_error / adb_result / error_message
├── adb_session.hpp         # 设备会话门面 + detail 命令构造（argv 断言共用）
├── adb_types.hpp           # adb_config / device_info / adb_auth
├── envelope_view.hpp       # C5 帧 envelope POD 视图、常量、codec/flags
├── screen_stream.hpp       # 屏幕流公共面（stream_config/capability/stats/frame_data）
├── touch_input.hpp         # 单指触控推流
├── ui_inspector.hpp        # UI 布局树（ui_node/ui_dump/ui_options）
├── README.md               # 本文件
└── detail/                 # 实现细节头（跨 TU/单测使用故以 DSWY_API 导出，非对外承诺 API；公共头不得包含）
    ├── envelope.hpp        # 编解码器 / NAL 切分 / CRC32C / 重同步
    ├── nal.hpp             # Annex-B 起始码扫描
    ├── screenrecord_backend.hpp # 可注入后端面（进程工厂/时钟/探测/stream_engine）
    ├── stream_state.hpp    # 流状态机显式转移表
    ├── transport.hpp       # adb CLI 传输层（ProcessPipe 封装）
    └── ...                 # escape / touch_device / touch_encoder / ui_xml

src/communication/adb/      # 同名实现（*.cpp + detail/*.cpp）
examples/手机管理/          # 手机管理主程序 phone（main.cpp + phone_pipe.hpp；--list/--showscreen/--show <分辨率>；人工判据，非 ctest 门禁）
```

## 使用示例

```cpp
#include "communication/adb/adb_session.hpp"

// 1) 会话 + 命令直传（argv 化，不经文本 shell）
comm::adb::session_options options;
options.serial = "127.0.0.1:16480";          // 含 ':' 且离线时自动 adb connect
comm::adb::adb_session session(options);
if (auto bound = session.bind(); !bound.ok()) {
    return 1;                                 // bound.error_string() 给出中文原因
}
auto sdk = session.exec_out({"getprop", "ro.build.version.sdk"});
session.push("E:/tmp/a.txt", "/data/local/tmp/a.txt");

// 2) 屏幕流：回调收取 envelope（payload 仅在回调期内有效）
auto screen = session.screen().value();
screen->set_frame_sink([](const comm::adb::frame_envelope& frame) {
    // frame.codec_type() / frame.seq / frame.restart() / frame.payload
});
comm::adb::stream_config scfg;                // 默认 720x1280、h265→h264→png、170s 重启
if (auto started = screen->start(scfg); !started.ok()) { return 1; }
// ... 消费帧；stop() 返回后不再有回调（不要在回调线程内调用 start/stop）
screen->stop();
auto stats = screen->stats();                 // frames/bytes/restarts/drops/seq_last
```

```cpp
// 3) UI 查询：文本优先，content-desc 兜底
auto ui = session.ui().value();
if (auto node = ui->find_by_text("确定"); node.ok()) {
    const auto center = node.value().bounds.center();
}
```

## 依赖关系

| 方向 | 内容 |
|------|------|
| 依赖 | `communication`（`comm::ProcessPipe` 进程管道）、`runtime`（`thread_pool` 分发、`MemoryToken`/`BufferPool` 帧缓冲）、`message`（日志） |
| 被依赖 | 无（不参与 communicate 分发/注册器；独立目标按需链接） |
| 明确不引入 | OpenCV / ffmpeg / 新增 vcpkg 依赖；不自实现 adb server 协议；不建映射表 |

## 注意事项

- **C5 兼容性**：`version` 高 4 位承载 flags、`checksum` 为 CRC32C（非 CRC32/IEEE）；改字段即破坏线上兼容。
  解码侧对「声明长度 > 上限」「CRC 不符」「版本低 4 位 ≠ 1」的候选帧一律拒绝并重同步。
- **C13 日志**：全部日志走 message 模块的 `MES::_log`。`MES::get_log_enable()` **默认 false ⇒ 控制台不输出**，
  由 `LogFileManager` 写盘归档；热路径（每帧/每个 MOVE 点/每次 ack/每次读块）**不打点**，只打状态变化、重启、
  降级、失败（同类 ≥1s 限流）。不要在调用方另建日志文件或用 `std::cout` 诊断库行为。
- **C15 设备边界**：
  - 模拟器 `127.0.0.1:16480` 是默认测试设备（serial 含 `:`，测试/程序内自动 `adb connect`）；
  - 真机 `078BD08041A00540` **只允许用于视频推流验证**（screenrecord h26x 链路、envelope 收流、观看程序），
    禁止在其上跑触控注入 / push / pull / install / shell 直传等有副作用的用例；真机用例由独立开关
    `DSWY_ADB_TEST_REAL_DEVICE` 门控，未设置时 SKIP；真机号不得硬编码进 `src/`。
  - **真机套件白名单**：即使 `DSWY_ADB_TEST_REAL_DEVICE=1`，设备用例也只在 `adb_stream`
    （屏幕流 / PNG 兜底 / 能力探测只读）套件运行；`adb_touch`、`adb_ui`、`adb_facade` 等其余套件
    一律 SKIP 并打印原因（套件名 + C15），绝不进入设备操作。每个设备用例启动时打印
    `serial=<serial> mode=REAL|SIMULATOR`，便于核对本次运行落在哪台设备。
  - 门控环境变量：`DSWY_ADB_TEST_DEVICE=<serial>`、`DSWY_ADB_PATH=<adb.exe>`、
    `DSWY_ADB_TEST_REAL_DEVICE=1`（仅真机视频推流）。
- **延迟归因**：库侧（解析 + envelope + 回调分发）是 **µs 级**；端到端延迟的主要来源是设备侧
  `sendevent` 每事件 **27–48 ms** 的注入开销与 `screenrecord` 编码/重启（重启断流约 1.4–4.2s）。
  统计帧率低时先分清「设备发送慢」还是「客户端读慢」，`stats().drops/resyncs` 与 `last_error` 是分界证据。
- **PNG 兜底代价**：`screencap -p` 一帧一进程，实测 **1–3 s/帧**（720p 量级约 20 KiB/帧），只作最后兜底；
  长时间观看程序不要指望 PNG 的连续性，它的价值是「h26x 全挂时仍有画面 + 验证 envelope/重启逻辑」。
- **screenrecord h265 支持因机型而异**：`--output-format=h265` 在部分设备/模拟器上直接失败，
  而 `--help` 也不一定列出 `--output-format`；能力探测必须「试跑 + 首字节校验」，绝不能只看 help。
  127.0.0.1:16480 实测：h264 可用、h265 不可用、`--time-limit 0` 可用。
- **`--time-limit 0` 不可尽信**：help 明示可去限时才用；否则按 170s（180s 上限 − 10s 余量）主动重启。
  即使使用 0，也要靠看门狗兜住「设备仍强制 180s 截断」的机型（表现为 EOF → 重启 → RESTART 置位）。
- **重启串行**：先停旧进程再起新进程（不用双录制并存），seq/timestamp 继续单调、首帧 `RESTART`、
  参数集随新流重发；设备端 `screenrecord` 在客户端断开后约 1.1s 才退出，快速 start/stop 可能与残留进程短暂冲突。
- **线程约束**：`start()`/`stop()` 不得在帧回调线程内调用（回调由本类持有并 join 的线程执行，会自我等待）；
  帧缓冲用 `MemoryToken`/`BufferPool`，默认 `max_queue_bytes = 16 MiB`（约 16.9 MB/流记账），多流并发需调小。
- **协议安全**：`shell`/`exec_out`/`exec_in` 只接受 argv 向量，逐项拒绝 NUL/CR/LF/控制字符并做设备侧单引号转义；
  `shell_raw()` 必须同时满足 `session_options::allow_raw_shell` 与调用参数 `allow_unsafe`，放行/拒绝都写审计日志。
- **公共头约束**：本目录公开头不得 include `communication/process_pipe.hpp`、`runtime/thread_pool.hpp` 等实现细节头；
  实现细节只能放 `detail/`，detail 头符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）。
