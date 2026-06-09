# 音视频工具箱

基于 `my-lib` 库构建的音视频处理工具，提供格式转换与下载功能。

## 功能特性

- **视频转换**：支持 MP4、AVI、MKV、MOV、WebM 等格式互转
- **音频提取**：从视频中提取音频，支持 MP3、AAC、FLAC 等格式
- **视频压缩**：使用 H.264/H.265 编码压缩视频
- **视频裁剪**：裁剪视频片段
- **视频缩放**：调整视频分辨率
- **资源下载**：支持 HTTP/HTTPS/FTP/磁力链接下载
- **任务链**：支持批量操作和任务编排

## 依赖

- **FFmpeg**：音视频编解码（必需）
- **aria2**：下载引擎（可选，用于下载功能）

## 使用方法

### 交互模式

直接运行程序进入交互模式：

```bash
av_toolbox
```

### 命令行模式

```bash
# 视频转换
av_toolbox convert input.mp4 output.avi

# 音频提取
av_toolbox extract video.mp4 audio.mp3

# 视频压缩
av_toolbox compress input.mp4 output.mp4 28

# 下载资源
av_toolbox download https://example.com/video.mp4

# 查看媒体信息
av_toolbox info video.mp4
```

## 配置

配置文件位于 `res/config.json`，可自定义：

- 输出目录
- FFmpeg/aria2 路径
- 默认编码参数
- 并发下载数

## 构建

```bash
mkdir build && cd build
cmake .. -DMYLIB_BUILD_EXAMPLES=ON
cmake --build .
```

## 目录结构

```
音视频工具箱/
├── CMakeLists.txt      # 构建配置
├── main.cpp            # 主程序
├── task_manager.h      # 任务管理器
├── config_manager.h    # 配置管理
├── convert_cmd.h       # 转换命令
├── download_cmd.h      # 下载命令
├── task_chain.h        # 任务链
├── ui_renderer.h       # UI 渲染
└── res/
    ├── config.default.json  # 默认配置
    └── bin/                 # 外部工具
```

## 已知问题

作为 my-lib 库的示例程序，以下问题将反馈至库仓库：

- [ ] 待测试发现

## 版本

v1.0.0
