# communication / ffmpeg detail/ffmpeg_encoder 开发手册

> 模块文件：声明 `include/communication/ffmpeg/detail/ffmpeg_encoder.hpp`，实现 `src/communication/ffmpeg/detail/ffmpeg_encoder.cpp`
> 命名空间：`ffmpeg::detail`
> 职责：构建 ffmpeg 命令行参数（转换/压缩/裁剪/缩放/截图/合并），并解析进度行/时间串。
> 交叉：调用方 [../ffmpeg_wrapper.md](../ffmpeg_wrapper.md)；路径转义 [ffmpeg_path_manager.md](./ffmpeg_path_manager.md)。

## 1. 模块定位

`encoder` 全静态方法（除私有 `build_base_args`），不持状态。注意它内部另有一套 `ProgressInfo`/`TaskResult`（与对外 `ffmpeg::ProgressInfo`/`ffmpeg::TaskResult` 字段不同），仅 detail 层用于解析与回传。

## 2. 类型定义（detail）

| 结构 | 字段 |
|---|---|
| `detail::ProgressInfo` | `percent(int)`、`speed(double)`、`frame(string)`、`time(string)`、`bitrate(string)`、`processed_duration(double)` |
| `detail::TaskResult` | `success/exit_code/output_file/error_message/command_line` |

## 3. API 参考

```cpp
static std::vector<std::string> build_convert_args(input, output, options);
static std::vector<std::string> build_extract_audio_args(input, output, options);
static std::vector<std::string> build_compress_args(input, output, options);
static std::vector<std::string> build_trim_args(input, output, start_time, duration, options);
static std::vector<std::string> build_scale_args(input, output, width, height, options);
static std::vector<std::string> build_screenshot_args(input, output, time_stamp, options);
static std::vector<std::string> build_merge_args(video_input, audio_input, output, options);
static std::optional<ProgressInfo> parse_progress(const std::string& line, double total_duration);
static double parse_time(const std::string& time_str);
```

### 3.1 build_base_args 选项键映射（与实现一致）

`options` map 的键到 ffmpeg 参数：

| 键 | 参数 |
|---|---|
| `codec:v` / `codec:a` / `codec:s` | `-c:v` / `-c:a` / `-c:s`（取 `key.substr(7)`） |
| `preset` | `-preset` |
| `crf` | `-crf` |
| `bitrate:v` | `-b:v` |
| `bitrate:a` | `-b:a` |
| `pixel_format` / `pix_fmt` | `-pix_fmt` |
| `frame_rate` / `fps` | `-r` |

基础参数始终以 `-i escape_path(input)` 起头。

### 3.2 parse_progress

仅当行含 `frame=` 或 `time=` 才解析，否则返回 `std::nullopt`。正则提取：`frame=(\d+)`、`time=([\d:.]+)`、`speed=([\d.]+)x`、`bitrate=([\d.]+)\s*kbits/s`。`percent = processed_duration / total_duration * 100`，钳到 `[0,100]`（仅 `total_duration>0 && processed_duration>0` 时）。

### 3.3 parse_time

匹配 `(\d+):(\d+):(\d+)[.,](\d+)` → `h*3600+m*60+s+ms`（小数部分位数 ≤3 时按 `10^len` 缩放）；不匹配则尝试 `std::stod` 纯秒；再失败返回 0.0。

> ⚠️ **`build_*_args` 的 `options` 与对外 `convert_video(..., vector<string> options)` 不同**：对外方法收的是"已拼好的参数向量"，detail 的 `build_*` 收的是 `map<string,string>`；FFmpegWrapper 在内部把高层参数转成 map 再调 build_*。混用请以对外签名为准。

## 4. 完整示例

```cpp
std::map<std::string,std::string> opt{{"crf","23"},{"preset","medium"}};
auto args = ffmpeg::detail::encoder::build_compress_args("in.mp4","out.mp4",opt);
// args 形如 {"-i","in.mp4","-c:v","libx264","-crf","23","-preset","medium","out.mp4"}（以实现为准）

auto p = ffmpeg::detail::encoder::parse_progress("frame=  120 time=00:00:05.00 speed=2.5x", 10.0);
if (p) std::cout << p->percent;   // 50
```
