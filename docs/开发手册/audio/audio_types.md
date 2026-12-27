# audio_types 开发手册

> 模块文件：include/audio/audio_types.h（声明与内联小工具）+ src/audio/audio_types.cpp（audio_spec / audio_config / audio_data 的非内联方法）。
> 职责：audio 分支的类型基座——后端/采样格式/文件格式/播放状态/窗口框架枚举，audio_spec、audio_config、audio_data、audio_device_info 结构体，audio_error 异常与枚举字符串转换。
> 交叉链接：[audio/README.md](README.md)（分支总览）、[audio_interface.md](audio_interface.md)、[audio_factory.md](audio_factory.md)、验收测试 tests/audio/test_audio_types.cpp。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 完整示例](#6-完整示例)
- [7 易错点](#7-易错点)
- [8 测试清单](#8-测试清单)

## 1 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| include/audio/audio_interface.h | 抽象接口 | 使用本文件的 audio_spec、audio_backend_type、window_framework、audio_data 等类型 |
| include/audio/audio_factory.h | 注册中心/工厂/管理器 | 使用 audio_config、audio_backend_type、audio_error |
| include/audio/sdl2/sdl2_audio.h | SDL2 后端 | 实现接口并消耗本文件类型 |

设计要点：

1. 类型可独立包含；内联字符串转换无状态，可在任意 TU 使用。
2. 规格计算与配置静态工厂落在 src/audio/audio_types.cpp，使用方需链接 dswy_audio（不再是纯 header-only）。
3. 公开结构体字段名保持历史 API（如 audio_spec::sample_rate、audio_data::samples），不改为尾下划线，避免破坏既有调用方。
4. 安全边界：声道数为 0 时字节帧计算与采样帧数计算均返回 0，不发生除零。

## 2 引入方式与依赖

```cpp
#include <audio/audio_types.h>
```

| 依赖 | 来源 | 用途 |
|---|---|---|
| include/config.hpp | 仓库根配置头 | DSWY_API 导出宏 |
| <string> <vector> <cstdint> <cstddef> <stdexcept> | 标准库 | 字符串、采样字节、异常基类 |

链接目标：dswy_audio（PUBLIC include 路径；历史别名 mylib_audio）。

## 3 类型定义

### 3.1 enum class audio_backend_type

| 枚举值 | 字符串 | 含义 |
|---|---|---|
| none | none | 未指定或未知；工厂不为它提供默认回退 |
| sdl2 | sdl2 | SDL2 音频后端（当前唯一内置实现） |
| openal | openal | 预留 |
| wasapi | wasapi | Windows WASAPI 预留 |
| coreaudio | coreaudio | macOS CoreAudio 预留 |
| pulseaudio | pulseaudio | Linux PulseAudio 预留 |

`to_string` 对未登记值统一返回 "none"；`backend_from_string` 区分大小写，未登记字符串返回 none。

### 3.2 enum class audio_format 与采样字节

| 枚举值 | 字节/采样 |
|---|---|
| unknown | 2（缺省回退） |
| u8、s8 | 1 |
| u16、s16、u16_be、s16_be | 2 |
| s32、s32_be、f32、f32_be | 4 |

### 3.3 enum class audio_file_format

unknown、wav、mp3、ogg、flac、aac、pcm。

### 3.4 enum class audio_state 与 window_framework

| 枚举 | 取值 |
|---|---|
| audio_state | stopped、playing、paused |
| window_framework | none（无窗口/独立运行）、sdl2、glfw、native |

### 3.5 struct audio_spec

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| sample_rate | int | 44100 | 采样率 Hz |
| channels | int | 2 | 声道数（1 单声道，2 立体声） |
| format | audio_format | s16 | 采样格式 |
| buffer_size | int | 4096 | 缓冲区字节数 |

### 3.6 struct audio_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| backend | audio_backend_type | sdl2 | 音频后端类型 |
| framework | window_framework | none | 关联窗口框架 |
| output_spec | audio_spec | 默认规格 | 输出规格 |
| input_spec | audio_spec | 默认规格（create_default 改为单声道） | 输入规格 |
| enable_input | bool | false | 是否启用录音 |
| device_name | std::string | 空 | 指定设备名（空为默认设备） |

### 3.7 struct audio_data

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| samples | std::vector<uint8_t> | 空 | 原始音频字节 |
| spec | audio_spec | 默认规格 | 音频规格 |
| duration | double | 0.0 | 时长（秒） |
| format | audio_file_format | unknown | 原始文件格式 |

### 3.8 struct audio_device_info

| 字段 | 类型 | 默认值 |
|---|---|---|
| name | std::string | 空 |
| is_default | bool | false |
| is_input | bool | false |
| spec | audio_spec | 默认规格 |

### 3.9 class audio_error

继承 std::runtime_error，导出宏 DSWY_API。

| 构造 | 结果 |
|---|---|
| audio_error(message) | what() 为 message |
| audio_error(message, backend) | what() 为 "[<backend>] <message>" |

## 4 API 参考

| 函数 | 签名要点 | 说明 |
|---|---|---|
| to_string | inline std::string to_string(audio_backend_type) | 枚举转字符串 |
| backend_from_string | inline audio_backend_type backend_from_string(const std::string&) | 字符串转枚举，未知返回 none |
| audio_spec::bytes_per_frame | int () const | 每帧字节数 = 每采样字节数 × channels |
| audio_spec::samples_in_buffer | int () const | buffer_size / bytes_per_frame；帧字节 ≤ 0 返回 0 |
| audio_config::create_default | static audio_config () | 默认输出规格；输入改为 44100 Hz/1 声道/s16 |
| audio_config::for_sdl2_window | static audio_config () | backend=sdl2，framework=sdl2 |
| audio_config::for_glfw_window | static audio_config () | backend=sdl2，framework=glfw |
| audio_data::is_valid | bool () const | samples 非空且采样率、声道数均 > 0 |
| audio_data::total_samples | size_t () const | samples.size() / bytes_per_frame；帧字节 ≤ 0 返回 0 |
| audio_data::clear | void () | 清空 samples 并将 duration 置 0，不清 spec/format |

## 5 行为详解

| 场景 | 行为 |
|---|---|
| 格式未知或枚举值非法 | audio_spec::bytes_per_frame 按 2 字节/采样回退 |
| channels = 0 | bytes_per_frame 返回 0；samples_in_buffer 返回 0（无除零） |
| samples 为空 | audio_data::is_valid 返回 false |
| sample_rate = 0 | audio_data::is_valid 返回 false |
| create_default 的输入规格 | 44100 Hz、1 声道、s16，buffer_size 保持 4096 |
| audio_config 默认构造的输入规格 | 沿用 audio_spec 默认值（44100 Hz、2 声道、s16） |
| 异常文本 | 带后端构造时前缀为 [sdl2]、[openal] 等 to_string 结果 |

线程安全：本文件类型为值对象，无共享状态；并发读写同一对象由调用方负责。

## 6 完整示例

```cpp
#include <audio/audio_types.h>
#include <iostream>

int main() {
    audio::audio_spec spec;
    std::cout << spec.bytes_per_frame() << ' ' << spec.samples_in_buffer() << '\n';

    audio::audio_config cfg = audio::audio_config::for_glfw_window();
    std::cout << audio::to_string(cfg.backend) << ' '
              << (cfg.framework == audio::window_framework::glfw ? 1 : 0) << '\n';

    audio::audio_data data;
    data.samples = {1, 2, 3, 4, 5, 6, 7, 8};
    data.spec.sample_rate = 44100;
    data.spec.channels = 2;
    std::cout << data.is_valid() << ' ' << data.total_samples() << '\n';
    return 0;
}
```

预期输出（链接 dswy_audio 后编译运行）：

```text
4 1024
sdl2 1
1 2
```

## 7 易错点

- 非内联方法在 src/audio/audio_types.cpp：只包含头而不链接 dswy_audio 会得到未解析外部符号。
- audio_config::create_default 的输入声道数为 1，而默认构造的 input_spec 为 2，不要混用预期。
- audio_data::clear 不清空 spec 与 format。
- backend_from_string 大小写敏感，"SDL2" 返回 none。
- buffer_size 是字节数而非采样帧数；帧数用 samples_in_buffer 计算。
- 声道数为 0 属于非法规格，相关计算返回 0 而非异常。

## 8 测试清单

| 用例（tests/audio/test_audio_types.cpp） | 覆盖 |
|---|---|
| audio_types.backend_string_roundtrip | 全部后端枚举与字符串往返、大小写与未知值 |
| audio_types.spec_defaults_and_frame_size | 默认值、格式字节宽度、立体声换算、声道数 0 防护 |
| audio_types.config_defaults_and_factories | 默认配置、create_default、for_sdl2_window、for_glfw_window |
| audio_types.data_container | is_valid、total_samples、clear、非法规格、设备信息默认值 |
| audio_types.error_messages | 两种构造的 what() 文本与按 std::runtime_error 捕获 |
