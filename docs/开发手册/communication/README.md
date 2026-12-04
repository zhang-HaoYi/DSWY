# communication 分支开发手册

> 适用范围：`My_lib/include/communication/` 与 `My_lib/src/communication/`
> 模块分工：进程通信核心（Communication / ProcessPipe / shell）+ 八个外部程序集成子模块（adb、aria2、docker、ffmpeg、python、whisper、git、llama），共 58 个对外头文件、约 9 个 CMake 目标。
> 手册拆分方案：**严格同构**——每个 `.hpp` 对应一册 `.md`，子目录进同名子目录（含各 `detail/`），见 §2.3 完整手册树。

## 1. 这个分支是什么

communication 分支是库内的**进程间通信与外部程序集成层**，解决三类问题：

1. **进程通信底座**：在 Windows / Linux 上创建子进程、经管道双向通信（`Communication`、`ProcessPipe`）、执行一次性 Shell 命令（`shell` / `shell_w`）。
2. **外部工具封装**：把 adb（Android 设备）、aria2c（下载）、FFmpeg（音视频）、Docker CLI（容器）、uv/venv（Python 环境）、whisper（语音识别）、git（仓库 clone/pull）等外部可执行程序封装成 C++ 接口，库内不静态链接这些工具，一律经子进程调用。
3. **统一错误模型**：核心与各子模块用 `mylib::result<T, E>` + 模块领域错误枚举 + ADL `error_message()` 返回错误，避免 bool/异常混用（aria2 例外，用异常）。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 命名空间隔离 | 核心在 `comm::`，子模块各占独立命名空间（`comm::adb`、`comm::git`、`aria2_rpc::`、`docker_ipc::`、`ffmpeg::`、`python::`、`whisper::`），互不依赖，仅依赖核心 |
| 外部程序经子进程调用 | 一律 `comm::ProcessPipe`（argv 数组）或 `popen`/`_popen`；adb/git 强制 argv 化、禁文本 shell 拼接 |
| 错误返回类型别名 | 核心 `comm_result<T>`、docker `docker_result<T>`、adb `adb_result<T>`、git `git_result<T>`；python/ffmpeg/whisper 复用 `comm_result<T>`；aria2 用异常 |
| `success = 0` | 每个领域错误枚举第一项必须是 `success = 0`（adb/git/docker 头注释明确） |
| 路径编码（Windows） | 文本→`filesystem::path` 全程显式解码（UTF-8 严格→CP_ACP 退路→空），argv 进 `CreateProcessW` 走 UTF-8；`shell_w` 用 `_wpopen` |
| 日志统一走 message | 库内统一 `print(MES::_*, ...)`，不直接 `std::cout`/`printf`（adb 测试/示例程序例外） |

## 2. 文件清单与归属

### 2.1 对外头文件（按目录）

| 相对路径 | 归属 | 作用 |
|---|---|---|
| `communication/communication.hpp` | core | 基础进程通信类 `comm::Communication` |
| `communication/process_pipe.hpp` | core | 高级进程管道类 `comm::ProcessPipe` |
| `communication/shell.hpp` | core | 一次性 Shell `comm::shell` / `comm::shell_w` |
| `communication/communication_error.hpp` | core | `communication_error` + `comm_result` + `error_message` |
| `communication/shared_detail.hpp` | core | 公共工具（分隔符/可执行判定/throw/base64） |
| `communication/communication_module.hpp` | core（伞） | 聚合 communication/process_pipe/shell + whisper + docker |
| `communication/adb/**`（9 头 + detail 9 头） | adb | Android 设备采集与注入 |
| `communication/aria2/**`（1 头 + detail 3 头） | aria2 | aria2 JSON-RPC 下载客户端 |
| `communication/docker/**`（4 头 + detail 2 头） | docker | Docker CLI 透传与封装 |
| `communication/ffmpeg/**`（1 头 + detail 3 头） | ffmpeg | FFmpeg/FFprobe 封装 |
| `communication/python/**`（5 头） | python | Python 环境/venv/uv/脚本管理 |
| `communication/whisper/**`（2 头 + detail 2 头） | whisper | Whisper 语音识别封装 |
| `communication/git/**`（4 头 + detail 2 头） | git | git clone/pull 封装 |
| `communication/llama/**`（5 头 + detail 3 头） | llama | llama-server 子进程生命周期 + HTTP 接口封装 |

### 2.2 实现与构建

| 相对路径 | 说明 |
|---|---|
| `src/communication/CMakeLists.txt` | 分支伞构建，`add_subdirectory` core/python/aria2/ffmpeg/whisper/docker/adb/git/llama |
| `src/communication/core/CMakeLists.txt` | 定义 `mylib_communication`，PUBLIC 链接 `mylib_message`，传递 nlohmann_json |
| `src/communication/shared_detail.cpp`、`core/*.cpp` | core 实现 |
| `src/communication/{adb,aria2,docker,ffmpeg,python,whisper,git,llama}/*.cpp` | 各子模块实现 |

### 2.3 本手册文件（完整树，与源码同构）

```text
docs/开发手册/communication/
├── README.md                         ← 本文件
├── communication.md  process_pipe.md  shell.md  communication_error.md
├── communication_module.md  shared_detail.md
├── adb.md                            ← 旧子模块组粒度汇总册（被 adb/ 逐头手册取代，
│                                        独有的设备门控/延迟归因已并入本文件附录）
├── adb/
│   ├── adb_error.md  adb_types.md  adb_config.md  adb_client.md  adb_session.md
│   ├── envelope_view.md  screen_stream.md  touch_input.md  ui_inspector.md
│   └── detail/
│       ├── envelope.md  escape.md  nal.md  screenrecord_backend.md  stream_state.md
│       └── touch_device.md  touch_encoder.md  transport.md  ui_xml.md
├── aria2/
│   ├── aria2_rpc.md
│   └── detail/  aria2_types.md  aria2_rpc_transport.md  aria2_daemon.md
├── docker/
│   ├── docker_ipc.md  docker_error.md  docker_result.md  docker_types.md
│   └── detail/  docker_transport.md  docker_command_builder.md
├── ffmpeg/
│   ├── ffmpeg_wrapper.md
│   └── detail/  ffmpeg_path_manager.md  ffmpeg_encoder.md  ffmpeg_probe.md
├── python/  python.md  venv.md  uv.md  types.md  script_manager.md
├── whisper/
│   ├── whisper_wrapper.md  whisper_types.md
│   └── detail/  whisper_config.md  whisper_worker.md
└── git/
│   ├── git_types.md  git_error.md  git_client.md  git_config.md
│   └── detail/  path_text.md  transport.md
└── llama/
    ├── README.md  llama_server.md  llama_api.md
```

> 特殊情况：
> - `communication_module.hpp` 是伞入口（含 core 三件套 + whisper + docker），归 core。
> - header-only / 纯类型头照常成册并在头部注明：`communication_error`、`shared_detail`（实现在 core）、`docker_result`、`docker_types`、`adb_types`、`adb_error`、`envelope_view`、`git_types`、`git_error`、`python/types`、`python/script_manager`、`whisper_types`、`git/detail/path_text`。
> - 根级 `adb.md` 与源码树不同构（根级无 `adb.hpp`），保留作 adb 整体速览；逐头细节以 `adb/` 子目录各册为准。
> - 源码内各子目录的 `README.md` 属历史背景文档，与实现冲突时以本手册为准。

## 3. 文件引入方式

### 3.1 用户侧 `#include`

```cpp
// 仅基础进程通信
#include <communication/communication.hpp>
#include <communication/process_pipe.hpp>
#include <communication/shell.hpp>
// 伞入口（间接拉入 nlohmann/json，经 docker）
#include <communication/communication_module.hpp>
// 单个外部程序集成
#include <communication/adb/adb_session.hpp>     // umbrella：screen_stream/touch_input/ui_inspector
#include <communication/aria2/aria2_rpc.hpp>
#include <communication/docker/docker_ipc.hpp>
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <communication/python/python.hpp>
#include <communication/whisper/whisper_wrapper.hpp>
#include <communication/git/git_client.hpp>      // T1 已落地：clone/pull/version
#include <communication/llama/llama_server.hpp>  // T2 已落地：生命周期 + HTTP 接口
```

各册 §2 给出该头自身的相对引入树（如 `adb_session.hpp` 伞含 `screen_stream.hpp`/`touch_input.hpp`/`ui_inspector.hpp`）。

## 4. 公共约定

### 4.1 各模块错误枚举

| 模块 | 枚举 | 册 |
|---|---|---|
| core | `communication_error`（21 值） | [communication_error.md](./communication_error.md) |
| adb | `adb_error`（24 值） | [adb/adb_error.md](./adb/adb_error.md) |
| docker | `docker_error`（9 值） | [docker/docker_error.md](./docker/docker_error.md) |
| git | `git_error`（12 值） | [git/git_error.md](./git/git_error.md) |
| llama | `llama_error`（13 值） | [llama/README.md](./llama/README.md) |
| python | 复用 `communication_error` | [python/python.md](./python/python.md) |
| ffmpeg | 复用 `communication_error` | [ffmpeg/ffmpeg_wrapper.md](./ffmpeg/ffmpeg_wrapper.md) |
| whisper | 复用 `communication_error` | [whisper/whisper_wrapper.md](./whisper/whisper_wrapper.md) |
| aria2 | 无 result，经 `comm::detail::throw_error` 抛 `std::runtime_error` | [aria2/aria2_rpc.md](./aria2/aria2_rpc.md) |

### 4.2 comm::detail 公共工具（[shared_detail.md](./shared_detail.md)）

`get_path_separator` / `is_executable_exists` / `throw_error`（noreturn，抛 runtime_error） / `base64_encode`。

### 4.3 路径解析优先级（adb / git 一致策略）

显式路径 > 环境变量（`MYLIB_ADB_PATH` / `MYLIB_GIT_PATH`）> PATH。**显式非法不回退**（直接 `*_path_invalid`），避免 PATH 中另一个可执行文件被静默使用。

## 5. 最小开始

见 §2.2 构建说明与 [process_pipe.md §6](./process_pipe.md)（ProcessPipe 启动/读/停完整示例）、[adb/adb_session.md §6](./adb/adb_session.md)（设备会话）。链接 `mylib::communication`（core），子模块按需链接各自目标。

## 6. 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 进程管道（异步/回调） | core | `comm::ProcessPipe` | [process_pipe.md](./process_pipe.md) |
| 基础双向通信 | core | `comm::Communication` | [communication.md](./communication.md) |
| 一次性 Shell 命令 | core | `comm::shell` / `shell_w` | [shell.md](./shell.md) |
| Android 设备采集/注入 | adb | `comm::adb::adb_session` 等 | [adb/](./adb/adb_session.md) |
| 多协议下载 | aria2 | `aria2_rpc::aria2_client` | [aria2/aria2_rpc.md](./aria2/aria2_rpc.md) |
| 容器管理 | docker | `docker_ipc::docker_client` | [docker/docker_ipc.md](./docker/docker_ipc.md) |
| 音视频处理 | ffmpeg | `ffmpeg::FFmpegWrapper` | [ffmpeg/ffmpeg_wrapper.md](./ffmpeg/ffmpeg_wrapper.md) |
| Python 环境/脚本 | python | `python::set_python` / `venv_*` / `uv` | [python/python.md](./python/python.md) |
| 语音识别 | whisper | `whisper::whisper_wrapper` | [whisper/whisper_wrapper.md](./whisper/whisper_wrapper.md) |
| git 仓库操作 | git | `comm::git::GitClient` | [git/git_client.md](./git/git_client.md) |
| llama-server 生命周期与推理接口 | llama | `comm::llama::LlamaServer` / `LlamaApi` | [llama/README.md](./llama/README.md) |

## 7. 依赖与平台

### 7.1 依赖树

```text
mylib_communication (core) → mylib_message (+ nlohmann_json，仅 communication_module→docker 间接)
├── mylib_communication_adb → communication + runtime
├── mylib_communication_git → communication + message
├── mylib_communication_llama → communication
├── aria2   → nlohmann_json + cpp-httplib (+ communication 工具)
├── docker  → nlohmann_json
├── ffmpeg  → file + communication(ProcessPipe)
├── python  → communication(shell)
├── whisper → file + thread + communication
└── git     → communication + message
└── llama   → communication
```

### 7.2 平台差异

| 平台 | 实现方式 | 限制 |
|---|---|---|
| Windows | `Communication`/`ProcessPipe`：`CreatePipe`+`CreateProcessW`；`shell`：`_popen`(powershell)，`shell_w`：`_wpopen`(cmd) | 全功能 |
| Linux/macOS | `ProcessPipe`：`pipe`+`fork`+`execvp`+`poll`；`shell`：`popen`(bash) | `Communication` 为占位；Docker IPC Windows 空桩、Linux 真实 |

## 8. 手册使用建议

- **快速上手**：[README §5](#5-最小开始) + 目标模块册的「完整示例」节。
- **查 API**：直接打开对应头同名的册（树见 §2.3），每册 §4 是逐字签名的 API 参考。
- **排错**：先查各模块「类型定义」错误全表（§4.1 链接），再看册内「行为详解 / 常见问题」。
- **adb 专项**（设备门控/延迟/手机管理 demo）：见下方附录。

## 附录：adb 设备门控、延迟归因与手机管理 demo

（迁移自根级 `adb.md`，属跨头的分支级行为；逐头接口仍以 `adb/` 各册为准。）

### A.1 库本体不解码

`comm::adb` 只切 NAL、封装 envelope、交付原始字节，**零 OpenCV、零 ffmpeg、零新增 vcpkg 依赖**。解码只出现在测试/示例程序。

### A.2 延迟归因

| 环节 | 量级 | 说明 |
|---|---|---|
| 库侧解析 + envelope + 回调分发 | µs 级 | 单帧 CRC32C 与拷贝为主成本，非瓶颈 |
| 设备侧 `sendevent` 注入 | 27–48 ms / 事件 | 触控端到端主项；MOVE 合并决定手感 |
| `screenrecord` 编码 + 传输 | 10–30 ms/帧 | 随设备负载波动 |
| 流重启断流 | 1.4–4.2 s | 设备编码器回收；断开后约 1.1s 退出 |
| PNG 兜底 | 1–3 s/帧 | 一帧一进程，仅兜底 |

帧率异常先看 `screen_stream::stats()`：`drops/resyncs` 高⇒客户端消费慢或缓冲溢出；`restarts` 增长⇒设备侧断流/时限；`last_error` 给出原因。

### A.3 测试与设备门控（C15）

- **离线门禁**：`test_adb.exe`（不设 `MYLIB_ADB_TEST_DEVICE`）全过；设备用例打印 SKIP 退出 0。
- **设备用例**：`MYLIB_ADB_TEST_DEVICE=<serial>` + `MYLIB_ADB_PATH=<adb.exe>`；serial 含 `:` 时 setup 自动 `adb connect`（须同一进程内 connect + 使用）。
- **真机白名单**：默认设备 `127.0.0.1:16480` 为模拟器；真机 `078BD08041A00540` 需 `MYLIB_ADB_TEST_REAL_DEVICE=1`，且**只有 `adb_stream` 视频推流套件放行**，`adb_touch`/`adb_ui`/`adb_facade` 在非视频套件一律 SKIP。判定为纯函数 `decide_device_mode(serial, 开关, 套件名)`，由离线单测守门。

### A.4 手机管理主程序 demo（`examples/手机管理/`，目标 `phone`，人工辅助，不入 ctest）

- 命令：`--list`（列设备）、`--showscreen <serial> [auto|h264|h265|png]`（实时显示，`--duration-sec <n>` 到时退出，`q`/ESC 随时退出）、`--show <分辨率>`（`720p`/`1080p`/`<宽>:<高>` 指定**显示尺寸**，不改采集尺寸）、`--help`。
- **采集尺寸自适应横竖屏**：取设备当前显示几何（`dumpsys window displays` 的 `cur=WxH`）的同朝向等比缩小版（竖屏 720×1280 / 横屏 1280×720，长边 1280）；固定竖屏尺寸会让 `screenrecord` 把横屏内容信箱化（「9:16+大黑框+缩小 16:9」根因）。后台线程用一条常驻 adb shell 会话轮询几何（周期目标 900ms），几何变化即重启屏幕流换尺寸。
- PNG 模式例外：`exec-out screencap -p` 输出设备原生分辨率，不按采集尺寸缩放。
- 依赖查找顺序：显式 `--adb`/`--ffmpeg` > 程序位置/bin/<名称>/<exe> > 程序位置/res/bin/<名称>/<exe> > 环境变量 > PATH。
- **验收判据**：存一帧 PNG 量「非黑像素占整帧比例」（>90% 且宽高比等于设备比例⇒无信箱黑边）。模拟器静态画面下 `screenrecord` 只出极少量帧，核对帧率前先让画面动起来。

### A.5 根级 `adb.md` 状态

根级 `adb.md`（约 25 KB）保留作 adb 整体速览；其逐头细节（envelope 字节布局、命令安全、线程内存模型、FAQ、待确认）已拆分到 `adb/` 与 `adb/detail/` 各册，并补入 git 子模块未覆盖的内容。需要单一 adb 总册时仍可查阅 `adb.md`，但**新增内容以 `adb/` 子目录逐头手册为准**。
