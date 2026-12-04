# communication / ffmpeg ffmpeg_wrapper 开发手册

> 模块文件：声明 `include/communication/ffmpeg/ffmpeg_wrapper.hpp`，实现 `src/communication/ffmpeg/ffmpeg_wrapper.cpp`
> 命名空间：`ffmpeg`　CMake 目标：ffmpeg 子模块（依赖 communication + file）
> 职责：FFmpeg/FFprobe 的 C++ 封装——视频转换/压缩/裁剪/缩放、音频提取、截图、媒体探测，带进度回调。
> 交叉：路径 [detail/ffmpeg_path_manager.md](./detail/ffmpeg_path_manager.md)、参数/进度 [detail/ffmpeg_encoder.md](./detail/ffmpeg_encoder.md)、探测 [detail/ffmpeg_probe.md](./detail/ffmpeg_probe.md)；传输底座 [../process_pipe.md](../process_pipe.md)；分支总览 [../README.md](../README.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`ffmpeg::FFmpegWrapper` 组合三个 detail 组件：

| 组件 | 头 | 作用 |
|---|---|---|
| `FFmpegWrapper`（本模块） | `ffmpeg_wrapper.hpp` | 对外方法 + 回调编排 |
| `path_manager` | `detail/ffmpeg_path_manager.hpp` | ffmpeg/ffprobe 路径检测 |
| `encoder` | `detail/ffmpeg_encoder.hpp` | 参数构建 + 进度行解析 |
| `probe` | `detail/ffmpeg_probe.hpp` | ffprobe 媒体信息探测 |

设计要点（与实现一致）：
1. **返回值混用两套**：媒体探测类 `get_media_info` 返回 `ffmpeg_result_t<MediaInfo>`（即 `comm::comm_result`）；任务执行类（`convert_video` 等）返回 `TaskResult` 结构体（含 `success/exit_code/error_message/...`），**不抛也不返回 result**。
2. **进程执行方式**：`execute_with_progress` 在 Windows 用 `CreateProcessA`+匿名管道读输出，逐行喂进度解析；ffprobe 探测用 `_popen`（见 ffmpeg_probe.md）。

## 2. 引入方式与依赖

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
```
依赖 `file/path.hpp`（程序目录解析）、`../process_pipe.hpp`、`../shared_detail.hpp`、`../communication_error.hpp`、三个 detail 头。

## 3. 类型定义

### 3.1 ProgressInfo（对外）

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `progress_percent` | `double` | 0 | 0–100 |
| `current_time` | `double` | 0 | 已处理秒 |
| `total_time` | `double` | 0 | 总时长秒 |
| `bitrate` | `double` | 0 | kb/s |
| `speed` | `double` | 0 | 倍速 |
| `frame` / `total_frames` | `uint64_t` | 0 | 帧数 |
| `status` | `string` | "" | 状态 |

### 3.2 MediaInfo（对外）

`filename/format/duration/bitrate/has_video/video_codec/video_width/video_height/video_fps/video_aspect_ratio/has_audio/audio_codec/audio_sample_rate/audio_channels/audio_channel_layout`，默认 0/空/false。

### 3.3 TaskResult（对外）

| 字段 | 默认 | 说明 |
|---|---|---|
| `success` | false | 是否成功 |
| `exit_code` | -1 | 退出码 |
| `error_message` | "" | 错误信息 |
| `output` / `error_output` | "" | stdout / stderr |
| `output_file` | "" | 输出路径 |
| `command_line` | "" | 实际命令行 |
| `elapsed_time` | 0.0 | 耗时秒 |

## 4. API 参考

```cpp
explicit FFmpegWrapper(const std::string& ffmpeg_path = "");
bool is_available() const;                       // ffmpeg 与 ffprobe 都找到才 true
std::string get_ffmpeg_path() const;  void set_ffmpeg_path(const std::string& path);
std::string get_ffprobe_path() const; std::string get_version();
void set_progress_callback(ProgressCallback); void set_output_callback(OutputCallback); void set_error_callback(OutputCallback);

TaskResult convert_video(input, output, options = {});
TaskResult extract_audio(input, output, codec = "", bitrate = "");
TaskResult compress_video(input, output, crf = 23, preset = "medium");
TaskResult trim_video(input, output, start_time, duration);
TaskResult scale_video(input, output, width, height);          // -1 表示保持宽高比
TaskResult take_screenshot(input, output, time = 0.0);
TaskResult merge_audio_video(video, audio, output);
TaskResult execute(const std::vector<std::string>& args);      // 自定义参数

ffmpeg_result_t<MediaInfo> get_media_info(file_path);          // 失败→ffmpeg_not_found / media_probe_failed
double get_duration(file_path);
bool is_video_file(file_path); bool is_audio_file(file_path);
static std::string version() { return "1.0.0"; }
```

| API | 失败语义（与实现一致） |
|---|---|
| `get_media_info` | `is_available()` 假→`ffmpeg_not_found`；probe 异常→`media_probe_failed`（catch `std::exception`） |
| 任务类（convert/compress/...） | 返回 `TaskResult`，`success=false` 时看 `error_message`/`exit_code`；**ffmpeg 未找到**会在 `execute_with_progress` 中以错误返回 |

## 5. 行为详解

### 5.1 进度回调触发

`execute_with_progress` 在 `total_duration>0`（已 probe 到时长）时才解析进度；`progress_percent` 变化（整数级）才回调一次，避免每行刷屏（见 ffmpeg_encoder.md §parse_progress）。`output_callback` 每行触发。

### 5.2 路径与可用性

`is_available()` 要求 ffmpeg **且** ffprobe 都解析到（见 ffmpeg_path_manager.md）。媒体探测/总时长依赖 ffprobe；若 ffprobe 缺失，`total_duration` 取不到，进度回调不触发但仍执行任务。

### 5.3 平台

Windows 任务执行用 `CreateProcessA`+管道；ffprobe 探测用 `_popen`（`ffmpeg 2>&1` 合并）。POSIX 用 `popen`。

> ⚠️ **路径转义**：`build_base_args` 用 `path_manager::escape_path` 给含空格/特殊字符的路径加双引号（见 ffmpeg_path_manager.md §escape_path）；`execute(args)` 自定义参数路径需调用方自行处理空格。

## 6. 完整示例

### 6.1 压缩 + 进度

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <iostream>

int main() {
    ffmpeg::FFmpegWrapper ff;
    if (!ff.is_available()) { std::cerr << "FFmpeg 不可用\n"; return 1; }
    ff.set_progress_callback([](const ffmpeg::ProgressInfo& p){
        std::cout << p.progress_percent << "% speed=" << p.speed << "\n";
    });
    auto r = ff.compress_video("in.mp4", "out.mp4", 23, "medium");
    if (!r.success) { std::cerr << "失败: " << r.error_message << "\n"; return 1; }
    return 0;
}
```

### 6.2 探测媒体信息（错误处理范式）

```cpp
auto info = ff.get_media_info("video.mp4");
if (!info.ok()) {
    std::cerr << info.error_string() << "\n";   // "FFmpeg 未找到" / "媒体文件探测失败"
} else {
    std::cout << info->duration << "s " << info->video_width << "x" << info->video_height << "\n";
}
```

### 6.3 自定义命令

```cpp
auto r = ff.execute({"-i","in.mp4","-vf","scale=1280:-1","-c:a","copy","out.mp4"});
std::cout << (r.success ? "ok " : "fail ") << r.command_line << "\n";
```

## 7. 常见问题

- **进度不回调**：ffprobe 没拿到 `total_duration`（ffprobe 缺失/文件无法探测），或编码瞬时完成。先确认 `get_ffprobe_path()` 非空且 `get_duration()>0`。
- **中文/空格路径失败**：`escape_path` 已处理；但 `execute()` 自定义参数需自己加引号。
- **`get_media_info` 返回 `media_probe_failed`**：ffprobe 非零退出（文件损坏/不存在），看 `message()` 里的退出码与输出。
- **`is_available()` false 但已装 ffmpeg**：ffprobe 未在同一目录/PATH。`deduce_ffprobe_path` 从 ffmpeg 路径推导，失败再各自找 PATH/程序目录。

## 待确认清单

- [ ] `execute_with_progress` 的 Windows 分支用 `CreateProcessA`，与 `ProcessPipe::start()` 的 `CreateProcessW` 不同编码路径；非 ASCII 路径在 `CreateProcessA`（ANSI）下的行为未单独验证。
- [ ] `cancel_flag_`/`mutex_` 成员存在但公开 API 未见取消任务的入口，是否可中途取消列入待确认。
