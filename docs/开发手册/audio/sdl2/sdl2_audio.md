# sdl2_audio 开发手册

> 模块文件：include/audio/sdl2/sdl2_audio.h（声明）+ src/audio/sdl2/sdl2_audio.cpp（实现，条件编入）。
> 职责：基于 SDL2 与 SDL2_mixer 的音频后端实现——sdl2_audio_clip、sdl2_audio_device、sdl2_audio_mixer、sdl2_audio_system，以及后端登记函数 register_sdl2_audio_backend。
> 交叉链接：[../README.md](../README.md)（分支总览）、[../audio_interface.md](../audio_interface.md)、[../audio_factory.md](../audio_factory.md)、验收测试 tests/audio/test_audio_sdl2.cpp、tests/audio/test_audio_factory.cpp。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 初始化与资源归属](#5-初始化与资源归属)
- [6 行为与限制](#6-行为与限制)
- [7 完整示例](#7-完整示例)
- [8 真机验证与测试口径](#8-真机验证与测试口径)
- [9 易错点](#9-易错点)
- [10 测试清单](#10-测试清单)

## 1 模块定位

| 类 | 职责 | 对应接口 |
|---|---|---|
| sdl2_audio_clip | 用 Mix_Chunk（音效）或 Mix_Music（音乐）承载一个片段；全进程递增 ID；音量、循环、播放状态与完成回调 | audio_clip |
| sdl2_audio_device | 初始化 SDL 音频子系统和 SDL_mixer（32 声道），输出默认设备枚举、全局音量/暂停/停止、片段工厂、规格判断 | audio_device |
| sdl2_audio_mixer | 内存轨道表（不直接驱动 SDL_mixer 通道），管理轨道播放状态、轨道音量与全局音量，用互斥量保护 | audio_mixer |
| sdl2_audio_system | 组合设备与混音器，管理活动片段表，提供顶层初始化/关闭与播放快捷入口 | audio_system |

## 2 引入方式与依赖

```cpp
#include <audio/sdl2/sdl2_audio.h>
```

| 依赖 | 用途 | 条件 |
|---|---|---|
| include/config.hpp、../audio_interface.h、../audio_factory.h | 类型、接口、注册中心 | 始终 |
| <SDL2/SDL.h>、<SDL2/SDL_mixer.h> | SDL 音频子系统与混音/解码 | 包含本头即需 SDL2 头路径 |
| dswy_message（message/print.hpp） | 后端日志（实现 TU 使用） | 始终 |
| SDL2::SDL2、SDL2_mixer::SDL2_mixer | 链接 | 仅当 DSWY_AUDIO_HAS_SDL2=1 |

条件编入：

- src/audio/CMakeLists.txt 用 find_package(SDL2 QUIET) 与 find_package(SDL2_mixer QUIET) 探测，仅在 SDL2::SDL2 与 SDL2_mixer::SDL2_mixer 都存在时编入 sdl2_audio.cpp，并 PUBLIC 定义 DSWY_AUDIO_HAS_SDL2=1 MYLIB_AUDIO_HAS_SDL2=1、PUBLIC 链接两个 SDL 目标。
- 缺失任一时只输出 WARNING/STATUS，dswy_audio 仍构建（无 SDL2 后端），include/audio/sdl2/sdl2_audio.h 此时不能被包含（缺 SDL 头）。
- 头文件别名区允许以旧名 MYLIB_AUDIO_HAS_SDL2 反向启用 DSWY_AUDIO_HAS_SDL2。

## 3 类型定义

| 类型 | 说明 |
|---|---|
| sdl2_audio_clip | 继承 audio_clip。私有成员：id_、chunk_、music_、channel_、is_music_、loop_、volume_、duration_、state_、spec_、complete_callback_ |
| sdl2_audio_device | 继承 audio_device。私有成员：initialized_、owns_sdl_audio_、config_、window_framework_、master_volume_ |
| sdl2_audio_mixer | 继承 audio_mixer。私有嵌套 TrackInfo（clip_、volume_、playing_）；成员 mutex_、tracks_、next_track_id_、global_volume_ |
| sdl2_audio_system | 继承 audio_system。私有成员：initialized_、config_、device_、mixer_、mutex_、active_clips_ |

所有类以 DSWY_API 导出；历史 snake_case 类名保留（STANDARDS §1.4 容忍）。

## 4 API 参考

### 4.1 sdl2_audio_clip

| 方法 | 说明 |
|---|---|
| sdl2_audio_clip() | 分配 ≥ 1 的递增 ID；初始状态 stopped、音量 1.0、无效（未加载） |
| ~sdl2_audio_clip() | stop 后释放 Mix_Chunk/Mix_Music |
| load_from_file(path) | 先 Mix_LoadWAV，失败再 Mix_LoadMUS；均失败返回 false 并输出错误日志 |
| load_from_data(data) | data 无效返回 false；SDL_RWFromMem + Mix_LoadWAV_RW；时长与规格取自 data |
| load_from_callback(callback, spec) | 当前未实现，固定返回 false |
| get_duration() / get_position() | 音效时长为按格式计算的近似值；播放位置恒返回 0.0 |
| set_position(position) | 音乐类型时执行 Mix_RewindMusic；音效不支持（忽略） |
| get_spec() / get_volume() / set_volume() | 音量钳制到 0.0~1.0，并对已加载音效调用 Mix_VolumeChunk |
| get_id() / is_valid() | ID 与"chunk_ 或 music_ 非空" |
| play() / pause() / stop() | 音乐走 Mix_PlayMusic（循环传 -1），音效走 Mix_PlayChannel；未加载的 play 直接返回 |
| get_state() / is_playing() | 状态成员与 Mix_Playing*/Mix_PlayingMusic 查询 |
| set_loop() / is_looping() | 循环标志 |
| set_complete_callback() / on_playback_complete() | 设置并触发播放完成回调（回调参数为片段 ID） |
| get_chunk() / get_music() / get_channel() / is_music() | SDL2 特有访问器，内联在头文件 |

### 4.2 sdl2_audio_device

| 方法 | 说明 |
|---|---|
| initialize(config) | 已初始化返回 true；按 framework 初始化 SDL 音频子系统（见 §5）；Mix_OpenAudio + 32 声道 + 完成回调；失败返回 false |
| shutdown() | 未初始化直接返回；停止通道与音乐，Mix_CloseAudio，释放本设备拥有的 SDL 音频子系统 |
| is_initialized() / get_backend_type() / get_window_framework() | 状态查询；后端恒为 sdl2 |
| get_output_devices() | 始终返回一个名为 Default Audio Device 的默认输出设备；已初始化时用 Mix_QuerySpec 填充规格 |
| get_input_devices() | 返回空（SDL_mixer 不支持录音） |
| get_current_output_device() | 返回默认输出设备信息（规则同上） |
| set_output_device(name) | SDL_mixer 不支持动态切换，告警并返回 false |
| create_clip() / create_clip_from_file(path) | 创建片段；后者加载失败返回 nullptr |
| get_master_volume() / set_master_volume() | 主音量钳制 0.0~1.0；未初始化时只记录数值不调用 SDL_mixer |
| pause_all() / resume_all() / stop_all() | 未初始化时为空操作；否则 Mix_Pause/Mix_Resume/Mix_HaltChannel(-1) 与音乐对应调用 |
| get_output_spec() | 未初始化返回默认 audio_spec；否则按 Mix_QuerySpec 填充 |
| is_spec_supported(spec) | sample_rate > 0 且 channels ∈ [1, 2] |

### 4.3 sdl2_audio_mixer

| 方法 | 说明 |
|---|---|
| create_track() | 返回从 0 递增的轨道 ID 并加入轨道表 |
| remove_track(id) | 存在时先停止轨道片段再删除；不存在为空操作 |
| get_track_count() | 当前轨道数 |
| play_on_track(id, clip) | 轨道不存在返回 false；否则停止旧片段、记录新片段，设置音量 = 轨道音量 × 全局音量并调用 clip->play()（clip 可为 nullptr） |
| pause_track / resume_track / stop_track | 仅对已绑定片段的轨道生效 |
| set_track_volume / get_track_volume | 音量钳制 0.0~1.0；不存在轨道 get 返回 0.0f |
| is_track_playing(id) | 轨道存在且片段 is_playing() |
| set_global_volume / get_global_volume | 全局音量钳制 0.0~1.0，并重算各轨道片段音量；读写均在锁内 |
| pause_all / resume_all / stop_all | 遍历全部轨道；resume_all 只恢复 playing_ 为真的轨道 |

### 4.4 sdl2_audio_system

| 方法 | 说明 |
|---|---|
| sdl2_audio_system() | 构建设备与混音器（不打开音频设备） |
| initialize(config) | 已初始化返回 true；否则 device_->initialize(config)，成功才记录 config 并置 initialized_ |
| shutdown() | 未初始化直接返回；停止活动片段、关闭设备、清 initialized_ |
| is_initialized() | 初始化标志 |
| get_device() / get_mixer() | 返回非拥有指针（始终非空） |
| play_sound(path, volume, loop) | 未初始化返回 -1；加载片段失败返回 -1；否则设置音量/循环、播放并存入活动片段表，返回片段 ID |
| stop_sound(id) | 停止并移除活动片段；不存在为空操作 |
| set_master_volume / get_master_volume | 转发设备；设备存在时 get 返回设备主音量 |
| get_backend_type() / get_window_framework() | 后端恒 sdl2；窗口框架取自最近一次成功初始化的 config |

### 4.5 后端登记

| 函数 | 说明 |
|---|---|
| DSWY_API void register_sdl2_audio_backend() | 向注册中心登记 sdl2 创建器（返回 sdl2_audio_system）；重复登记被忽略 |
| 静态自动登记 | sdl2_audio.cpp 内 audio_backend_auto_register 静态实例在启动阶段登记；注册中心惰性登记内置后端时亦会引用本 TU |

## 5 初始化与资源归属

| config.framework | 初始化方式 | 关闭时 |
|---|---|---|
| sdl2 | 若 SDL_WasInit(SDL_INIT_AUDIO) 为 0 则 SDL_InitSubSystem 并记为本设备拥有 | 拥有则 SDL_QuitSubSystem(SDL_INIT_AUDIO) |
| glfw | 若音频子系统未初始化则 SDL_InitSubSystem 并记为本设备拥有 | 拥有则 SDL_QuitSubSystem(SDL_INIT_AUDIO) |
| none / native | SDL_Init(SDL_INIT_AUDIO)，记为本设备拥有 | 拥有则 SDL_Quit() |

- SDL 音频子系统就绪后调用 Mix_OpenAudio(frequency=config.output_spec.sample_rate, AUDIO_S16, channels=config.output_spec.channels, chunksize=config.output_spec.buffer_size)，再 Mix_AllocateChannels(32)、Mix_ChannelFinished 与 Mix_HookMusicFinished。
- 失败路径：Mix_OpenAudio 失败时，如果本设备拥有 SDL 音频子系统，会立即 Quit/QuitSubSystem 并清除 owns_sdl_audio_，避免析构因 initialized_ 为 false 提前返回而泄漏。
- 若 SDL 音频子系统在他方已初始化（SDL_WasInit 非 0），本设备不会接管关闭。
- 混音器轨道不直接对应 SDL_mixer 通道；轨道播放依赖片段自己的 play。

## 6 行为与限制

| 项 | 现状 |
|---|---|
| 音频位置 | get_position 恒为 0.0；set_position 只对音乐执行 Mix_RewindMusic |
| 音乐时长 | 加载后 duration_ 置 0.0（SDL_mixer 音乐时长需播放后查询，当前未实现） |
| 流式播放 | load_from_callback 不支持，返回 false 并打印警告 |
| 设备枚举 | 不枚举真实设备，只返回默认设备；输入设备为空 |
| 动态切换设备 | 不支持，set_output_device 返回 false |
| 主音量全局化 | 设备 set_master_volume 直接设置全部 SDL 通道与音乐音量 |
| 未初始化安全 | 设备的 set_master_volume/pause_all/resume_all/stop_all/get_output_spec/get_output_devices/get_current_output_device 在未初始化时不调用 SDL_mixer；系统的 play_sound 未初始化返回 -1 |
| 日志 | 经 message 模块 print 输出；加载/初始化失败为错误级，需求警告为警告级，成功与回调为信息级 |
| 线程 | 混音器与系统的活动片段表加锁；设备与片段自身不加锁（调用方串行使用） |

## 7 完整示例

不打开真实设备，验证 SDL2 系统构造与非初始化安全返回：

```cpp
#include <audio/sdl2/sdl2_audio.h>
#include <iostream>

int main() {
    audio::sdl2_audio_system system;
    std::cout << system.is_initialized() << ' '
              << audio::to_string(system.get_backend_type()) << ' '
              << system.play_sound("missing.wav", 1.0f, false) << '\n';

    system.set_master_volume(0.3f);   // 未初始化：只记录数值，不调用 SDL_mixer
    std::cout << system.get_master_volume() << '\n';

    audio::sdl2_audio_mixer mixer;
    const int track = mixer.create_track();
    std::cout << track << ' ' << mixer.get_track_count() << ' ' << mixer.get_track_volume(track) << '\n';
    return 0;
}
```

预期输出（需链接 dswy_audio，且 SDL2 后端已编入）：

```text
0 sdl2 -1
0.3
0 1 1
```

## 8 真机验证与测试口径

- 自动化测试（tests/audio/test_audio_sdl2.cpp）只覆盖不打开音频设备的确定性行为：片段默认态/音量钳制/回调、load_from_callback 返回 false、设备未初始化行为与规格判断、混音器轨道管理、系统未初始化安全返回、内置登记可创建 sdl2 系统。
- 自动化测试不调用 sdl2_audio_device/sdl2_audio_system 的 initialize，避免无声卡环境阻塞或把环境故障误判为代码回归；因此不设 SKIP_RETURN_CODE 用例。按分支 README 第 5.3 节示例做真机验证时，如无音频设备，create(config) 会抛 audio_error，这是预期环境失败而非跳过。
- 如后续新增真实设备测试，必须采用受控跳过（例如探测无设备时退出码 77 并设置 CTest SKIP_RETURN_CODE 77，同时打印明确原因），不得把无法初始化的失败伪装为通过。

## 9 易错点

- SDL2 后端的类方法不初始化设备；未调用 initialize 就 load_from_file/play 可能得到 SDL_mixer 错误（如音频子系统未初始化）。
- sdl2_audio_system::play_sound 在未初始化时返回 -1，不抛出异常。
- 设备初始化失败后 owns_sdl_audio_ 已回收；不要重复 shutdown 期待额外行为。
- set_global_volume 会覆盖各轨道片段的实际音量（乘上全局音量），之后 set_track_volume 也会按全局音量重算。
- 混音器 play_on_track 不接管片段所有权；片段对象必须先于轨道存活。
- 包含 sdl2_audio.h 需要 SDL2/SDL2_mixer 头路径；未编入 SDL2 后端的构建中不要包含它。

## 10 测试清单

| 用例（tests/audio/test_audio_sdl2.cpp） | 覆盖 |
|---|---|
| audio_sdl2.clip_default_state_and_controls | 片段默认态、ID 递增、音量钳制、循环、无效片段 play、规格默认值 |
| audio_sdl2.clip_callback_and_unsupported_stream | 完成回调触发片段 ID、load_from_callback 返回 false |
| audio_sdl2.device_spec_support_without_open | 未初始化设备查询、规格支持判断、关闭空操作 |
| audio_sdl2.mixer_track_management | 轨道创建/删除、音量钳制、全局音量、不存在轨道失败值、挂片段播放 |
| audio_sdl2.system_not_initialized_is_safe | 未初始化系统的设备/混音器访问、play_sound -1、主音量记值、shutdown |
| audio_sdl2.registered_backend_creates_sdl2_system | 后端登记后经工厂创建未初始化的 sdl2 系统 |
