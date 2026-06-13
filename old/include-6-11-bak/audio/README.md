# Audio 音频模块

基于工厂模式的音频模块，支持黑盒调用方式。

## 模块结构

```
audio/
├── audio_types.h      # 音频类型定义（枚举、结构体、异常类）
├── audio_interface.h  # 音频抽象接口（设备、片段、混音器）
├── audio_factory.h    # 音频工厂与注册中心
├── sdl2/
│   └── sdl2_audio.h   # SDL2 音频后端实现
└── README.md          # 本文档
```

## 设计原则

- **高内聚低耦合**：各接口职责单一，通过工厂模式解耦
- **黑盒调用**：用户无需了解具体实现细节
- **工厂模式**：通过工厂创建具体实现实例
- **自动注册**：后端通过静态全局对象自动注册

## 支持的后端

| 后端 | 状态 | 说明 |
|------|------|------|
| SDL2 | ✅ 已实现 | 基于 SDL_mixer，支持 WAV、MP3、OGG、FLAC 等 |
| OpenAL | 🔜 预留 | 待实现 |
| WASAPI | 🔜 预留 | Windows 原生音频 API |

## 窗口框架兼容性

音频模块与以下窗口框架兼容：

| 窗口框架 | 兼容性 | 说明 |
|----------|--------|------|
| SDL2 | ✅ 原生支持 | SDL_Init 已包含 SDL_INIT_AUDIO |
| GLFW | ✅ 支持 | 需单独初始化 SDL 音频子系统 |
| 无窗口 | ✅ 支持 | 独立初始化 SDL 音频 |

## 快速开始

### 方式一：使用全局管理器（推荐）

```cpp
#include <audio/audio_factory.h>

// 初始化（使用默认配置）
audio::audio_manager::instance().initialize_default();

// 播放音频
int clip_id = audio::audio_manager::instance().play_sound("sound.wav");

// 设置音量
audio::audio_manager::instance().set_master_volume(0.5f);

// 停止音频
audio::audio_manager::instance().stop_sound(clip_id);

// 关闭
audio::audio_manager::instance().shutdown();
```

### 方式二：使用工厂创建

```cpp
#include <audio/audio_factory.h>

// 创建 SDL2 音频系统
auto system = audio::audio_factory::create_default();

// 播放音频
int clip_id = system->play_sound("sound.wav");

// 停止音频
system->stop_sound(clip_id);
```

### 方式三：指定窗口框架

```cpp
#include <audio/audio_factory.h>

// 为 SDL2 窗口创建音频系统
auto system = audio::audio_factory::create_for_sdl2_window();

// 或为 GLFW 窗口创建音频系统
auto system = audio::audio_factory::create_for_glfw_window();
```

### 方式四：自定义配置

```cpp
#include <audio/audio_factory.h>

audio::audio_config config;
config.backend = audio::audio_backend_type::sdl2;
config.framework = audio::window_framework::glfw;
config.output_spec.sample_rate = 48000;
config.output_spec.channels = 2;

auto system = audio::audio_factory::create(config);
```

## 高级用法

### 使用音频片段

```cpp
auto device = system->get_device();

// 创建音频片段
auto clip = device->create_clip();
clip->load_from_file("sound.wav");
clip->set_volume(0.8f);
clip->set_loop(true);
clip->play();

// 控制播放
clip->pause();
clip->resume();
clip->stop();
```

### 使用混音器

```cpp
auto mixer = system->get_mixer();

// 创建轨道
int bgm_track = mixer->create_track();
int sfx_track = mixer->create_track();

// 在轨道上播放
mixer->play_on_track(bgm_track, bgm_clip);
mixer->play_on_track(sfx_track, sfx_clip);

// 设置轨道音量
mixer->set_track_volume(bgm_track, 0.5f);
mixer->set_track_volume(sfx_track, 1.0f);
```

## API 参考

### audio_config

| 字段 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| backend | audio_backend_type | sdl2 | 音频后端类型 |
| framework | window_framework | none | 关联的窗口框架 |
| output_spec | audio_spec | 44100Hz, 2ch | 输出音频规格 |
| enable_input | bool | false | 是否启用录音 |

### audio_clip 接口

| 方法 | 说明 |
|------|------|
| load_from_file(path) | 从文件加载音频 |
| load_from_data(data) | 从内存数据创建 |
| play() / pause() / stop() | 播放控制 |
| set_volume(vol) | 设置音量 (0.0~1.0) |
| set_loop(loop) | 设置循环播放 |
| get_duration() | 获取时长（秒） |

### audio_device 接口

| 方法 | 说明 |
|------|------|
| initialize(config) | 初始化设备 |
| shutdown() | 关闭设备 |
| create_clip() | 创建音频片段 |
| set_master_volume(vol) | 设置主音量 |
| pause_all() / resume_all() / stop_all() | 全局控制 |

### audio_mixer 接口

| 方法 | 说明 |
|------|------|
| create_track() | 创建轨道 |
| remove_track(id) | 删除轨道 |
| play_on_track(id, clip) | 在轨道播放 |
| set_track_volume(id, vol) | 设置轨道音量 |

## 依赖

- SDL2
- SDL2_mixer

## 注意事项

1. **初始化顺序**：如果使用 SDL2 窗口，音频子系统会在窗口初始化时自动初始化
2. **GLFW 兼容**：GLFW 窗口模式下，音频模块会单独初始化 SDL 音频子系统
3. **资源释放**：音频片段在析构时会自动停止播放并释放资源
4. **线程安全**：混音器和全局管理器是线程安全的

## 扩展新后端

要添加新的音频后端（如 OpenAL）：

1. 创建新的后端实现文件（如 `openal_audio.h`）
2. 实现所有抽象接口（audio_system、audio_device、audio_clip）
3. 在文件末尾添加自动注册：

```cpp
namespace {
    static audio_backend_auto_register s_openal_audio_reg(
        audio_backend_type::openal,
        []() -> std::unique_ptr<audio_system> {
            return std::make_unique<openal_audio_system>();
        }
    );
}
```
