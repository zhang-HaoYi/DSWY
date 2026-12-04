# communication / ffmpeg detail/ffmpeg_probe 开发手册

> 模块文件：声明 `include/communication/ffmpeg/detail/ffmpeg_probe.hpp`，实现 `src/communication/ffmpeg/detail/ffmpeg_probe.cpp`
> 命名空间：`ffmpeg::detail`
> 职责：用 ffprobe 探测音视频文件的封装格式与流信息。
> 交叉：调用方 [../ffmpeg_wrapper.md](../ffmpeg_wrapper.md)；路径转义 [ffmpeg_path_manager.md](./ffmpeg_path_manager.md)。

## 1. 模块定位

`probe` 通过 `ffprobe -v quiet -print_format json -show_format -show_streams <file>` 获取 JSON 并解析为 `MediaInfo`（detail 版，含 `streams` 列表）。

## 2. 类型定义（detail）

### 2.1 StreamInfo

`index/codec_type/codec_name/codec_long_name/profile/bitrate/pixel_format/width/height/sample_fmt/sample_rate/channels/channel_layout/duration`，默认 -1/0/空。

### 2.2 MediaInfo

| 字段 | 说明 |
|---|---|
| `file_path/format_name/format_long_name` | 封装信息 |
| `duration/bitrate/file_size` | 时长(秒)/总比特率/字节 |
| `streams` (`vector<StreamInfo>`) | 全部流 |
| `get_video_stream()/get_audio_stream()` | 首个对应类型流（`std::optional`） |
| `has_video()/has_audio()` | 是否存在对应流 |

## 3. API 参考

```cpp
MediaInfo get_media_info(const std::string& ffprobe_path, const std::string& file_path);
double get_duration(const std::string& ffprobe_path, const std::string& file_path);
bool is_video_file(const std::string& ffprobe_path, const std::string& file_path);
bool is_audio_file(const std::string& ffprobe_path, const std::string& file_path);
```

`execute_ffprobe`（私有，与实现一致）：拼 `"<ffprobe>" arg... 2>&1`，`_popen`/`popen` 读全部输出；`!pipe`→`comm::detail::throw_error("无法启动 ffprobe 进程")`；`pclose` 退出码非 0→`throw_error("ffprobe 执行失败，退出码: N\n输出: ...")`。

> ⚠️ **probe 层用异常报错**：`execute_ffprobe` 失败抛 `std::runtime_error`，不返回错误码。对外 `FFmpegWrapper::get_media_info` 才把它 catch 成 `comm_result` 的 `media_probe_failed`。直接调 detail `probe::get_media_info` 需自行 `try/catch`。

## 4. 完整示例

```cpp
#include <communication/ffmpeg/detail/ffmpeg_probe.hpp>
#include <iostream>

int main() {
    ffmpeg::detail::probe pr;
    try {
        auto mi = pr.get_media_info("ffprobe", "video.mp4");
        std::cout << mi.format_name << " " << mi.duration << "\n";
        if (auto v = mi.get_video_stream())
            std::cout << v->width << "x" << v->height << " " << v->codec_name << "\n";
    } catch (const std::exception& e) {
        std::cerr << "探测失败: " << e.what() << "\n";
    }
    return 0;
}
```
