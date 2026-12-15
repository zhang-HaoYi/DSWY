# 手机管理（phone）

adb 设备管理主程序：设备列表、屏幕流实时显示、显示尺寸控制。
由原 `tests/communication/adb/adb_demo.cpp` 迁出并重写为示例交付物。

- 目标：`phone`
- 构建：`cmake --build build --config Release --target phone`
- 产物：`build/bin/<CFG>/手机管理/phone.exe`（详见下方「构建与产物」）

## 构建与产物

构建（命令行 / IDE 生成器均可）：

```bash
cmake --build build --config Release --target phone
# Debug 同理：--config Debug
```

构建成功后，`phone.exe` 同目录会被自动填充为一个可直接运行、可整目录拷走的交付包：

```
build/bin/Release/手机管理/
├── phone.exe
├── README.md                ← 构建后从本仓库源码目录复制
├── *.dll                    ← 运行期依赖（见下）
└── bin/
    ├── ADB/adb.exe          ← 复制自仓库 res/bin/ADB
    └── FFMPEG/ffmpeg.exe    ← 复制自仓库 res/bin/FFMPEG
```

构建后 `POST_BUILD` 会自动复制四类内容（内容一致则跳过，不重复写）：

| 复制项 | 来源 | 落点 | 实现 |
|--------|------|------|------|
| 说明文档 | `examples/手机管理/README.md` | 程序目录 | `copy_if_different` |
| MSVC 运行时 DLL | VS `Redist/MSVC/<ver>/<arch>` | 程序目录 | `copy_msvc_runtime.cmake` |
| 运行期依赖 DLL（递归闭包） | vcpkg 安装树 `bin/`（Release）/ `debug/bin`（Debug） | 程序目录 | `copy_runtime_dlls.cmake` |
| adb / ffmpeg 可执行 | 仓库 `res/bin/ADB`、`res/bin/FFMPEG` | 程序目录 `bin/<名称>/` | `copy_directory_if_different` |

**运行期依赖 DLL（与 msbuild 运行 dll 对齐）**：`copy_runtime_dlls.cmake` 以 `$<TARGET_RUNTIME_DLLS:phone>` 给出的直接依赖（`opencv_core/imgproc/imgcodecs/highgui/videoio`）为起点，用 `dumpbin /dependents` 递归求闭包，把 OpenCV 再依赖的 `zlib1 / libpng16 / libwebp(+decoder/demux/mux) / libsharpyuv / tiff / jpeg62 / liblzma` 一并复制——这正是 msbuild 在 `VCPKG_APPLOCAL_DEPS=ON` 下自动带出的「运行 dll」集合。显式递归复制的目的在于不依赖 AppLocal 的触发时机（命令行直接链接、非 VS 生成器等场景同样保证产物完整）。系统 DLL（`kernel32`、`api-ms-win-*` 等）与 MSVC 运行时不在该闭包内：前者由系统提供，后者由 `copy_msvc_runtime.cmake` 负责。

## 1. 命令

```
phone --list                                        # 设备列表（serial / state / model / transport）
phone --showscreen <serial> [codec]                 # 实时显示屏幕流
phone --show <serial> [codec]                       # 同上（等价写法）
phone --showscreen <serial> --show 720p             # 显示尺寸链条
phone --help                                        # 帮助（无参数等价 --help）
```

通用选项：

| 选项 | 说明 |
|------|------|
| `--adb <path>` | 显式 adb 路径（覆盖查找顺序，无效直接报错不回退） |
| `--ffmpeg <path>` | 显式 ffmpeg 路径（同上） |
| `--duration-sec <n>` | n 秒后自动退出（默认 0 = 到 q/ESC） |

codec：`auto`（默认，h264→h265→png）/ `h264` / `h265` / `png`。

## 2. 显示尺寸（--show <分辨率>）

`--show` 按取值有两种语义，互不冲突：给设备序列号 = 显示命令；给分辨率 = 显示尺寸。

| 写法 | 含义 |
|------|------|
| `720p` | 1280x720；竖屏帧自动切成 720x1280 |
| `1080p` | 1920x1080；竖屏帧自动切成 1080x1920 |
| `<宽>:<高>` | 显式尺寸（如 `1000:600`），等比缩放进该框，比例不同居中补黑 |

- **只影响显示，不影响采集**：采集尺寸仍按设备显示几何自适应（长边 ≤1280）。
- 程序把帧缩放到该尺寸后显示，**窗口像素尺寸 == 缩放后帧尺寸**，OpenCV 不再二次插值。
- 允许放大：`--show 1080p` 在 720p 采集下会真正放大到 1920x1080。
- 别名：`--分辨率` / `--resolution` / `--show-size`（与 `--show <分辨率>` 等价；中文选项名同时接受 UTF-8 与系统 ANSI 两种 argv 编码）。

## 3. 依赖可执行文件查找顺序

adb 与 ffmpeg 统一遵守（`phone_pipe.hpp` 的 `find_tool`）：

1. 显式参数 `--adb` / `--ffmpeg`（路径无效直接报错，不回退）
2. 程序位置 `/bin/<名称>/<exe>`（`<名称>` = `ADB`、`FFMPEG`）
3. 程序位置 `/res/bin/<名称>/<exe>`（兼容仓库既有 `res/bin` 布局）
4. 环境变量 `MYLIB_ADB_PATH` / `MYLIB_FFMPEG_PATH`
5. `PATH`

「程序位置」由 **file 模块** `file::get_executable_path()` 解析真实 exe 路径，**与当前工作目录无关**。
启动日志会打印命中来源，例如 `（来源: 程序目录 bin/ADB/adb.exe）`。

ffmpeg 额外处理：仓库内置精简版只有 rawvideo 解复用器、没有复用器，Windows 下会用一次
`-muxers` 探测挑出真正能解码的候选。

## 4. 采集尺寸与旋转

- 采集尺寸取设备当前显示几何（`dumpsys window displays` 的 `cur=WxH`）的同朝向等比缩小版
  （长边 1280）：竖屏 720x1280 / 横屏 1280x720。固定竖屏尺寸会让 `screenrecord` 把横屏内容缩放后
  信箱化（「9:16 + 大黑框 + 缩小 16:9」的根因）。
- 后台线程轮询显示几何，旋转/尺寸变化时 `stop()` + `start()` 重启屏幕流换采集尺寸，
  解码管线（rawvideo 切帧尺寸固定）在首帧按新尺寸重建。
- PNG 模式走 `exec-out screencap -p`，输出为设备原生分辨率，不受采集尺寸约束。

## 5. 显示几何探针（网络设备专项）

用户报告的「网络连接下屏幕方向探针不可用」的实测根因与修复：

- **根因**（实测 `192.168.0.190:35553`）：`screenrecord` 运行期间，**常驻 adb shell 会话会失效**
  （`dumpsys window displays` ack 超时，无论超时设多大），而**新建的一次性 adb 进程稳定可用**
  （实测 171~226 ms / 30 KB，连续 5 次全部成功）。此前探针在串流之后才建会话 → 永久连不上。
- **修复**：
  1. 探针会话在**启动屏幕流之前**建立并完成首次探针（`display_watcher::wait_ready`）；
  2. 网络设备（serial 含 `:`）**从一开始**就用「每轮一次性 adb 进程」轮询（`use_persistent_shell_=false`），
     不再依赖会失效的常驻 shell；
  3. 本地设备仍用常驻 shell（开销低），一旦失效自动切一次性模式，不再反复重建会话刷失败日志；
  4. 多源回退：`dumpsys window displays(cur=)` → `wm size` + `dumpsys input(SurfaceOrientation)`
     → 保留上一次已知几何（不清成 0x0）；
  5. 设备侧非零退出只记错误，不再当会话故障；连续失败时轮询间隔自适应拉长（上限 8 s）。
- **验证**：12 s 跑测 `ERR 0 条`、`geometry_polls=15 / hits=15`、`geometry_source=一次性 adb`。

## 6. 诊断摘要

运行结束打印 `=== phone summary ===`，重点字段：

| 字段 | 含义 |
|------|------|
| `display` / `capture` | 设备显示几何 / 实际采集尺寸 |
| `show_size` / `window` | 请求的显示尺寸 / 实际窗口像素（应相等，1:1） |
| `window_rebuilt` | 是否发生过「关窗后重建」（窗口尺寸不应漂移） |
| `geometry_polls/hits/fallbacks/command_errors` | 探针轮询次数 / 命中 / 回退 / 设备侧非零退出 |
| `geometry_oneshot_hits` / `geometry_shell_starts` | 一次性 adb 命中次数 / 常驻 shell 启动次数 |
| `geometry_source` | 最近一次几何来源 |
| `frame_sizes` | 各解码尺寸的帧数（证明旋转切换生效） |

环境变量 `MYLIB_PHONE_FRAME_DUMP=<目录>` 可把每种帧尺寸各存一帧 PNG（诊断黑边/模糊）。

## 7. 退出码

| 码 | 含义 |
|----|------|
| 0 | 成功 |
| 1 | 运行失败（依赖不可用 / 设备连不上 / 无采集能力 / 解码失败） |
| 2 | 用法错误或显示能力不可用（无 OpenCV / 无 GUI） |

## 8. 已知限制

- 无 OpenCV 时 `--show` 不可用（返回 2），`--list` / `--help` 正常。
- 网络设备每轮探针会起一个 adb 进程（约 200 ms 周期开销）；这是为保证串流期间探针可用的
  有意取舍，本地设备不受影响（仍走常驻 shell）。
- 窗口被用户关闭后会按上次显示尺寸重建窗口并继续显示（这是 OpenCV `imshow` 的既有行为）。
