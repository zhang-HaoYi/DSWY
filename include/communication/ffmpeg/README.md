# FFmpeg 子模块

> **所属模块**：communication 模块的子功能

## 模块概述

FFmpeg 子模块提供 FFmpeg 的 C++ 封装，将 FFmpeg 核心功能通过简洁易用的接口暴露为可调用函数。支持任务进度实时检测与反馈机制，自动检测 FFmpeg 可执行文件路径。

### 主要功能

- **自动路径检测**：按优先级自动查找 FFmpeg 可执行文件
- **视频处理**：视频转换、压缩、裁剪、缩放
- **音频处理**：音频提取、格式转换
- **媒体信息**：获取视频/音频元数据
- **进度监控**：实时进度检测与回调通知
- **自定义执行**：支持自定义 FFmpeg 参数

### 路径查找优先级

1. **用户提供的路径**：通过构造函数或 `set_ffmpeg_path()` 指定
2. **系统环境变量 PATH**：在系统 PATH 中查找
3. **程序所在目录**：`程序目录/bin/FFMPEG/ffmpeg.exe`

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `FFmpegWrapper` | FFmpeg 封装器，提供完整的 FFmpeg 功能接口 |
| `ProgressInfo` | 进度信息结构体 |
| `MediaInfo` | 媒体信息结构体 |
| `TaskResult` | 任务执行结果结构体 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `convert_video(input, output, options)` | 视频转换 |
| `extract_audio(input, output, codec, bitrate)` | 音频提取 |
| `compress_video(input, output, crf, preset)` | 视频压缩 |
| `trim_video(input, output, start, duration)` | 视频裁剪 |
| `scale_video(input, output, width, height)` | 视频缩放 |
| `take_screenshot(input, output, time)` | 截图 |
| `merge_audio_video(video, audio, output)` | 合并音视频 |
| `get_media_info(file_path)` | 获取媒体信息 |
| `set_progress_callback(callback)` | 设置进度回调 |

---

## 文件结构

```
ffmpeg/
├── README.md              # 本文档
├── ffmpeg_wrapper.hpp     # FFmpeg 封装器头文件
└── ffmpeg_wrapper.cpp     # FFmpeg 封装器实现
```

---

## 使用示例

### 1. 基础用法

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <iostream>

int main() {
    // 创建 FFmpeg 封装器（自动检测路径）
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 检查是否可用
    if (!ffmpeg.is_available()) {
        std::cerr << "FFmpeg 不可用" << std::endl;
        return 1;
    }
    
    // 获取版本信息
    std::cout << ffmpeg.get_version() << std::endl;
    
    return 0;
}
```

### 2. 视频转换

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <iostream>

void convert_video_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 基础转换
    auto result = ffmpeg.convert_video("input.mp4", "output.avi");
    
    if (result.success) {
        std::cout << "转换成功，耗时: " << result.elapsed_time << " 秒" << std::endl;
    } else {
        std::cerr << "转换失败: " << result.error_message << std::endl;
    }
    
    // 指定编码器转换
    auto result2 = ffmpeg.convert_video("input.mp4", "output.mkv", {
        "-c:v", "libx265",  // 使用 H.265 编码
        "-crf", "28",       // 质量参数
        "-c:a", "copy"      // 音频直接复制
    });
}
```

### 3. 音频提取

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void extract_audio_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 提取为 MP3
    auto result = ffmpeg.extract_audio(
        "video.mp4",        // 输入视频
        "audio.mp3",        // 输出音频
        "libmp3lame",       // MP3 编码器
        "192k"              // 比特率
    );
    
    // 提取为 AAC（不指定编码器，自动选择）
    auto result2 = ffmpeg.extract_audio("video.mp4", "audio.aac");
}
```

### 4. 视频压缩

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void compress_video_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 使用默认参数压缩（CRF=23, preset=medium）
    auto result = ffmpeg.compress_video("input.mp4", "compressed.mp4");
    
    // 高质量压缩（CRF=18, preset=slow）
    auto result2 = ffmpeg.compress_video("input.mp4", "high_quality.mp4", 18, "slow");
    
    // 快速压缩（CRF=28, preset=fast）
    auto result3 = ffmpeg.compress_video("input.mp4", "fast.mp4", 28, "fast");
}
```

### 5. 视频裁剪

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void trim_video_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 裁剪 10-30 秒的内容
    auto result = ffmpeg.trim_video("input.mp4", "trimmed.mp4", 10.0, 20.0);
    
    // 裁剪前 30 秒
    auto result2 = ffmpeg.trim_video("input.mp4", "first_30s.mp4", 0.0, 30.0);
}
```

### 6. 视频缩放

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void scale_video_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 缩放到 1280x720
    auto result = ffmpeg.scale_video("input.mp4", "output.mp4", 1280, 720);
    
    // 保持宽高比，高度设为 720
    auto result2 = ffmpeg.scale_video("input.mp4", "output.mp4", -1, 720);
    
    // 保持宽高比，宽度设为 1920
    auto result3 = ffmpeg.scale_video("input.mp4", "output.mp4", 1920, -1);
}
```

### 7. 进度监控

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <iostream>

void progress_monitor_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 设置进度回调
    ffmpeg.set_progress_callback([](const ffmpeg::ProgressInfo& info) {
        std::cout << "\r进度: " << info.progress_percent << "%";
        std::cout << " | 时间: " << info.current_time << "s";
        std::cout << " | 速度: " << info.speed << "x";
        std::cout << std::flush;
    });
    
    // 设置输出回调
    ffmpeg.set_output_callback([](const std::string& data) {
        // 处理 FFmpeg 输出
    });
    
    // 设置错误回调
    ffmpeg.set_error_callback([](const std::string& data) {
        std::cerr << "[FFmpeg] " << data << std::endl;
    });
    
    // 执行任务
    auto result = ffmpeg.convert_video("input.mp4", "output.avi");
    
    std::cout << std::endl;
    if (result.success) {
        std::cout << "转换完成！" << std::endl;
    }
}
```

### 8. 获取媒体信息

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>
#include <iostream>

void media_info_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    auto info = ffmpeg.get_media_info("video.mp4");
    
    if (info) {
        std::cout << "文件名: " << info->filename << std::endl;
        std::cout << "格式: " << info->format << std::endl;
        std::cout << "时长: " << info->duration << " 秒" << std::endl;
        std::cout << "比特率: " << info->bitrate / 1000 << " kbps" << std::endl;
        
        if (info->has_video) {
            std::cout << "\n视频信息:" << std::endl;
            std::cout << "  编码: " << info->video_codec << std::endl;
            std::cout << "  分辨率: " << info->video_width << "x" << info->video_height << std::endl;
        }
        
        if (info->has_audio) {
            std::cout << "\n音频信息:" << std::endl;
            std::cout << "  编码: " << info->audio_codec << std::endl;
            std::cout << "  采样率: " << info->audio_sample_rate << " Hz" << std::endl;
            std::cout << "  声道数: " << info->audio_channels << std::endl;
        }
    }
}
```

### 9. 自定义 FFmpeg 命令

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void custom_command_example() {
    ffmpeg::FFmpegWrapper ffmpeg;
    
    // 添加水印
    auto result = ffmpeg.execute({
        "-i", "input.mp4",
        "-vf", "drawtext=text='My Watermark':fontsize=24:fontcolor=white:x=10:y=10",
        "-c:a", "copy",
        "output.mp4"
    });
    
    // 拼接视频
    auto result2 = ffmpeg.execute({
        "-i", "concat:part1.mp4|part2.mp4|part3.mp4",
        "-c", "copy",
        "merged.mp4"
    });
}
```

### 10. 指定 FFmpeg 路径

```cpp
#include <communication/ffmpeg/ffmpeg_wrapper.hpp>

void custom_path_example() {
    // 方式 1：构造时指定
    ffmpeg::FFmpegWrapper ffmpeg("C:/ffmpeg/bin/ffmpeg.exe");
    
    // 方式 2：后续设置
    ffmpeg::FFmpegWrapper ffmpeg2;
    ffmpeg2.set_ffmpeg_path("D:/tools/ffmpeg.exe");
    
    // 检查是否可用
    if (ffmpeg.is_available()) {
        std::cout << "FFmpeg 路径: " << ffmpeg.get_ffmpeg_path() << std::endl;
    }
}
```

---

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| **FFmpeg** | FFmpeg 可执行文件（需要在系统中安装或提供路径） |

### 内部依赖

```
ffmpeg_wrapper.hpp
    ├── config.hpp           # 库配置（导出宏定义）
    ├── file/path.hpp        # 路径操作（get_executable_path）
    └── communication/process_pipe.hpp  # 进程管道通信
```

---

## 进度信息说明

`ProgressInfo` 结构体包含以下字段：

| 字段 | 类型 | 说明 |
|------|------|------|
| `progress_percent` | double | 进度百分比（0-100） |
| `current_time` | double | 当前处理时间（秒） |
| `total_time` | double | 总时长（秒） |
| `bitrate` | double | 当前比特率（kb/s） |
| `speed` | double | 处理速度（倍速） |
| `frame` | uint64_t | 当前帧数 |
| `total_frames` | uint64_t | 总帧数（估算） |
| `status` | string | 状态信息 |

---

## 媒体信息说明

`MediaInfo` 结构体包含以下字段：

| 字段 | 类型 | 说明 |
|------|------|------|
| `filename` | string | 文件名 |
| `format` | string | 格式名称 |
| `duration` | double | 时长（秒） |
| `bitrate` | double | 比特率（bit/s） |
| `has_video` | bool | 是否包含视频 |
| `video_codec` | string | 视频编码 |
| `video_width` | int | 视频宽度 |
| `video_height` | int | 视频高度 |
| `video_fps` | double | 视频帧率 |
| `has_audio` | bool | 是否包含音频 |
| `audio_codec` | string | 音频编码 |
| `audio_sample_rate` | int | 音频采样率 |
| `audio_channels` | int | 音频声道数 |

---

## 注意事项

1. **FFmpeg 安装**：需要在系统中安装 FFmpeg，或通过 `set_ffmpeg_path()` 指定路径
2. **FFprobe 依赖**：获取媒体信息需要 FFprobe（通常与 FFmpeg 一起安装）
3. **线程安全**：进度回调在独立线程中执行，需注意线程安全
4. **文件路径**：支持包含空格的路径，内部会自动处理
5. **错误处理**：任务失败时，`TaskResult::error_message` 包含详细错误信息
6. **进度精度**：进度百分比需要 FFprobe 获取总时长才能计算，否则只能获取当前时间

---

## FFmpeg 安装指南

### Windows

1. 从 [FFmpeg 官网](https://ffmpeg.org/download.html) 下载 Windows 版本
2. 解压到任意目录（如 `C:\ffmpeg`）
3. 将 `bin` 目录添加到系统 PATH，或通过 `set_ffmpeg_path()` 指定路径

### Linux

```bash
# Ubuntu/Debian
sudo apt install ffmpeg

# CentOS/RHEL
sudo yum install ffmpeg
```

### macOS

```bash
# Homebrew
brew install ffmpeg
```

---

## 常见问题

### Q: 找不到 FFmpeg？

A: 确保 FFmpeg 已安装，并检查以下位置：
- 系统 PATH 环境变量
- 程序目录下的 `bin/FFMPEG/` 文件夹
- 使用 `set_ffmpeg_path()` 明确指定路径

### Q: 进度百分比始终为 0？

A: 进度百分比需要 FFprobe 获取视频总时长。确保 FFprobe 可用（通常与 FFmpeg 一起安装）。

### Q: 任务执行失败？

A: 检查 `TaskResult::error_output` 获取 FFmpeg 的详细错误输出，通常包含具体的错误原因。
