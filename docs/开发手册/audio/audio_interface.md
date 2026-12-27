# audio_interface 开发手册

> 模块文件：include/audio/audio_interface.h（纯声明，头文件内全部为虚函数声明与类型别名，无独立实现 TU）。
> 职责：定义 audio_clip、audio_device、audio_mixer、audio_system 四个抽象接口与播放完成/流式数据回调类型，是业务侧与后端实现的契约。
> 交叉链接：[audio/README.md](README.md)（分支总览）、[audio_types.md](audio_types.md)、[audio_factory.md](audio_factory.md)、[sdl2/sdl2_audio.md](sdl2/sdl2_audio.md)、验收测试 tests/audio/test_audio_factory.cpp。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型与接口总览](#3-类型与接口总览)
- [4 API 参考](#4-api-参考)
- [5 实现约定](#5-实现约定)
- [6 完整示例](#6-完整示例)
- [7 易错点](#7-易错点)
- [8 测试清单](#8-测试清单)

## 1 模块定位

| 接口 | 职责 | 对应实现 |
|---|---|---|
| audio_clip | 一段可播放音频：加载、属性、播放控制、循环与完成回调 | sdl2_audio_clip |
| audio_device | 音频输出/输入设备：初始化、设备信息、片段创建、全局控制、规格查询 | sdl2_audio_device |
| audio_mixer | 多轨道混音：轨道管理与轨道/全局控制 | sdl2_audio_mixer |
| audio_system | 顶层系统：初始化、设备/混音器访问、播放快捷入口、后端信息 | sdl2_audio_system |

四个接口均为纯虚基类，析构函数虚默认；类本身标注 DSWY_API，便于动态库构建时导出 vtable/typeinfo。

## 2 引入方式与依赖

```cpp
#include <audio/audio_interface.h>
```

| 依赖 | 用途 |
|---|---|
| include/config.hpp | DSWY_API 与平台宏 |
| include/audio/audio_types.h | 枚举、规格、配置、异常等类型 |
| <memory> <functional> <string> <vector> <cstddef> <cstdint> | 接口签名使用 |

链接目标：dswy_audio（纯接口无实现的 TU，但类型方法在 dswy_audio 中）。

## 3 类型与接口总览

### 3.1 回调类型

| 别名 | 签名 | 用途 |
|---|---|---|
| playback_complete_callback | std::function<void(int clip_id)> | 片段播放完成时回传片段 ID |
| audio_data_callback | std::function<size_t(uint8_t* buffer, size_t requested_bytes)> | 流式播放请求数据，返回实际写入字节数 |

### 3.2 audio_clip

| 分组 | 方法 |
|---|---|
| 加载与创建 | load_from_file(file_path)、load_from_data(data)、load_from_callback(callback, spec) |
| 属性 | get_duration()、get_position()、set_position(position)、get_spec()、get_volume()、set_volume(volume)、get_id()、is_valid() |
| 播放控制 | play()、pause()、stop()、get_state()、is_playing()、set_loop(loop)、is_looping()、set_complete_callback(callback) |

### 3.3 audio_device

| 分组 | 方法 |
|---|---|
| 初始化 | initialize(config)、shutdown()、is_initialized()、get_backend_type()、get_window_framework() |
| 设备信息 | get_output_devices()、get_input_devices()、get_current_output_device()、set_output_device(device_name) |
| 片段管理 | create_clip()、create_clip_from_file(file_path) |
| 全局控制 | get_master_volume()、set_master_volume(volume)、pause_all()、resume_all()、stop_all() |
| 规格 | get_output_spec()、is_spec_supported(spec) |

### 3.4 audio_mixer

| 分组 | 方法 |
|---|---|
| 轨道管理 | create_track()、remove_track(track_id)、get_track_count() |
| 轨道控制 | play_on_track(track_id, clip)、pause_track(track_id)、resume_track(track_id)、stop_track(track_id)、set_track_volume(track_id, volume)、get_track_volume(track_id)、is_track_playing(track_id) |
| 全局控制 | set_global_volume(volume)、get_global_volume()、pause_all()、resume_all()、stop_all() |

### 3.5 audio_system

| 分组 | 方法 |
|---|---|
| 生命周期 | initialize(config)、shutdown()、is_initialized() |
| 访问 | get_device()、get_mixer() |
| 便捷方法 | play_sound(file_path, volume = 1.0f, loop = false)、stop_sound(clip_id)、set_master_volume(volume)、get_master_volume() |
| 后端信息 | get_backend_type()、get_window_framework() |

## 4 API 参考

- 返回值语义：初始化、加载、播放、设置设备等失败时返回 false；play_sound 失败返回 -1；get_track_volume 对不存在的轨道返回 0.0f；get_master_volume 在无设备时返回 0.0f（管理器层）。
- const 方法：audio_clip 的 get_duration/get_position/get_spec/get_volume/get_id/is_valid/get_state/is_playing/is_looping；audio_device 的 is_initialized/get_backend_type/get_window_framework/get_current_output_device/get_master_volume/get_output_spec/is_spec_supported；audio_mixer 的 get_track_count/get_track_volume/is_track_playing/get_global_volume；audio_system 的 is_initialized/get_master_volume/get_backend_type/get_window_framework。
- 非 const 方法：audio_device 的 get_output_devices/get_input_devices 等修改或枚举设备的调用。
- 所有权：create_clip / create_clip_from_file 返回 std::unique_ptr<audio_clip>，调用方拥有；混音器 play_on_track 只保存非拥有指针，调用方须保证片段生命周期覆盖播放期。
- 回调：set_complete_callback 的 std::function 可为空；audio_clip::set_complete_callback 可替换或清空回调。

## 5 实现约定

| 约定 | 说明 |
|---|---|
| 纯虚契约 | 新增后端必须实现四个接口的全部纯虚方法（audio_system 可按后端能力返回空设备/空混音器，但接口不提供默认实现） |
| 初始化 | audio_system::initialize 成功后才允许依赖设备的操作；未初始化时 play_sound 应返回 -1 等失败值而不是崩溃（SDL2 后端已按此实现） |
| 线程 | 接口本身不作线程安全承诺；SDL2 后端的混音器与系统内部加锁，片段不加锁；自定义实现需自行说明并发口径 |
| 不抛异常 | 接口方法以返回值报告可预期失败；工厂层才以 audio_error 抛异常 |
| 流式接口 | audio_clip::load_from_callback 是预留能力；SDL2 当前如实返回 false |

## 6 完整示例

自定义一个最小后端并接入工厂：

```cpp
#include <audio/audio_factory.h>
#include <iostream>

class NullSystem : public audio::audio_system {
public:
    bool initialize(const audio::audio_config&) override { initialized_ = true; return true; }
    void shutdown() override { initialized_ = false; }
    bool is_initialized() const override { return initialized_; }
    audio::audio_device* get_device() override { return nullptr; }
    audio::audio_mixer* get_mixer() override { return nullptr; }
    int play_sound(const std::string&, float, bool) override { return initialized_ ? 1 : -1; }
    void stop_sound(int) override {}
    void set_master_volume(float v) override { volume_ = v; }
    float get_master_volume() const override { return volume_; }
    audio::audio_backend_type get_backend_type() const override { return audio::audio_backend_type::openal; }
    audio::window_framework get_window_framework() const override { return audio::window_framework::none; }
private:
    bool initialized_ = false;
    float volume_ = 1.0f;
};

int main() {
    audio::audio_backend_auto_register reg(
        audio::audio_backend_type::openal,
        []() -> std::unique_ptr<audio::audio_system> { return std::make_unique<NullSystem>(); });

    audio::audio_config config = audio::audio_config::create_default();
    config.backend = audio::audio_backend_type::openal;
    auto system = audio::audio_factory::create(config);
    std::cout << system->is_initialized() << ' ' << system->play_sound("x.wav") << '\n';
    return 0;
}
```

预期输出：

```text
1 1
```

```cpp
// 只有接口头也可直接用工厂创建未初始化系统（以 SDL2 后端为例）
#include <audio/audio_factory.h>
auto system = audio::audio_factory::create(audio::audio_backend_type::sdl2);
if (system) {
    audio::audio_device* device = system->get_device();
    (void)device;  // 后端在场时非空；不要在此前假定已初始化
}
```

## 7 易错点

- audio_device::get_output_devices / get_input_devices 不是 const 方法，调用需非 const 对象。
- play_on_track 接收的是裸指针 audio_clip*，片段先销毁会留下悬空引用。
- 接口未初始化时调用设备相关方法属于调用方错误；SDL2 后端做了安全守卫，但自定义实现应自行处理。
- get_master_volume 在 audio_manager 层未初始化时返回 0.0f，而不是 1.0f。
- 接口类均不可实例化，必须继承并实现全部纯虚函数。

## 8 测试清单

接口为纯虚声明，行为由各后端实现验收。当前覆盖路径：

| 测试 | 覆盖 |
|---|---|
| tests/audio/test_audio_factory.cpp | 用自定义 FakeSystem 实现完整 audio_system 接口，验证工厂创建、初始化失败、管理器转发；SDK 级接口签名可编译 |
| tests/audio/test_audio_sdl2.cpp | SDL2 实现满足 audio_clip/audio_device/audio_mixer/audio_system 契约（不打开设备路径） |
