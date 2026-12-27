# Audio 音频模块

工厂模式的音频模块：类型与规格、抽象接口、后端注册中心与工厂、全局管理器，以及基于 SDL2 + SDL2_mixer 的默认后端。业务侧只依赖 `audio::audio_system` 等抽象接口与 `audio_factory`，不直接接触 SDL_mixer。

## 模块结构

```text
include/audio/
├── audio_types.h          # 枚举、audio_spec、audio_config、audio_data、audio_error
├── audio_interface.h      # audio_clip / audio_device / audio_mixer / audio_system 抽象接口
├── audio_factory.h        # 注册中心、工厂、全局管理器、内置后端登记
├── sdl2/
│   └── sdl2_audio.h       # SDL2 后端类声明（需 SDL2 与 SDL2_mixer 头文件）
└── README.md              # 本文件

src/audio/
├── audio_types.cpp        # 类型方法实现（规格计算、默认配置、数据容器）
├── audio_factory.cpp      # 注册中心/工厂/管理器实现
├── sdl2/
│   └── sdl2_audio.cpp     # SDL2 后端实现（条件编入）
└── CMakeLists.txt         # dswy_audio 目标与 SDL2 条件探测

tests/audio/
├── test_audio_types.cpp
├── test_audio_factory.cpp
├── test_audio_sdl2.cpp    # 仅当 SDL2 后端编入时创建
└── CMakeLists.txt         # test_audio 聚合目标

docs/开发手册/audio/       # 分支手册（engine 样式）
└── README.md + audio_types.md / audio_interface.md / audio_factory.md / sdl2/sdl2_audio.md
```

## 构建目标

| 目标 | 说明 |
|---|---|
| `dswy_audio` | 静态库（STATIC），模块规范目标名；PUBLIC include（BUILD_INTERFACE 仓库 include、INSTALL_INTERFACE include），依赖 `dswy_message` |
| `mylib_audio` | `dswy_audio` 的历史别名（ALIAS） |

链接示例：

```cmake
add_executable(audio_demo main.cpp)
target_link_libraries(audio_demo PRIVATE dswy_audio)
```

编译标准 C++20（`DSWY_CXX_STANDARD`）。MSVC 下 `dswy_audio` PUBLIC 传播 `/EHsc`（audio 以 audio_error 跨接口报告失败）。安装目标列表已收录 `dswy_audio`（cmake/InstallRules.cmake）。

## 依赖与缺失降级

| 依赖 | 探测 | 用途 | 缺失时 |
|---|---|---|---|
| message | 仓库模块 `dswy_message` | SDL2 后端日志输出 | 不可缺失，PUBLIC 依赖 |
| SDL2 | `find_package(SDL2 QUIET)`，目标 `SDL2::SDL2` | SDL 音频子系统 | 告警并跳过 SDL2 后端 |
| SDL2_mixer | `find_package(SDL2_mixer QUIET)`，目标 `SDL2_mixer::SDL2_mixer` | 解码与播放 | 告警并跳过 SDL2 后端 |

判定与传播：

- 仅当 `SDL2::SDL2` 与 `SDL2_mixer::SDL2_mixer` 同时存在时，把 `sdl2/sdl2_audio.cpp` 编入 `dswy_audio`，并 PUBLIC 定义 `DSWY_AUDIO_HAS_SDL2=1 MYLIB_AUDIO_HAS_SDL2=1`、PUBLIC 链接两个 SDL 目标（`sdl2_audio.h` 暴露 SDL_mixer 类型，头路径需传播）。
- 缺失时配置不阻断、目标仍创建；`dswy_audio` 只包含类型、接口、注册中心与工厂。此时 `audio_factory::is_backend_available(sdl2)` 为 false，`audio_factory::create_default()` 与 `create(sdl2)` 抛 `audio_error`，`audio_manager::initialize_default()` 返回 false。
- `include/audio/sdl2/sdl2_audio.h` 依赖 SDL2/SDL2_mixer 头文件，只在后端编入时包含；缺 SDL2 的构建不要把该头加入编译。
- 头文件别名区接受旧名 `MYLIB_AUDIO_HAS_SDL2` 反向启用 `DSWY_AUDIO_HAS_SDL2`；`MYLIB_API` 为 `DSWY_API` 兼容别名。

## 快速开始

### 只查询与创建（不打开真实音频设备）

```cpp
#include <audio/audio_factory.h>
#include <iostream>

int main() {
    audio::register_builtin_backends();  // 幂等；可在 clear() 后恢复内置后端
    const bool has_sdl2 = audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2);
    std::cout << "sdl2 backend available: " << (has_sdl2 ? 1 : 0) << '\n';
    if (has_sdl2) {
        auto system = audio::audio_factory::create(audio::audio_backend_type::sdl2);  // 只构造，不初始化
        std::cout << "backend: " << audio::to_string(system->get_backend_type()) << '\n';
    }
    return 0;
}
```

### 初始化并播放（需要可用设备或先安装虚拟音频驱动）

```cpp
#include <audio/audio_factory.h>

int main() {
    audio::audio_config config = audio::audio_config::create_default();
    config.backend = audio::audio_backend_type::sdl2;
    try {
        auto system = audio::audio_factory::create(config);  // 创建并初始化
        const int clip_id = system->play_sound("sound.wav");
        if (clip_id >= 0) {
            system->stop_sound(clip_id);
        }
        system->shutdown();
    } catch (const audio::audio_error& e) {
        // 无音频设备、后端未编入或初始化失败时在此得到可读错误
        (void)e;
        return 1;
    }
    return 0;
}
```

### 全局管理器

```cpp
#include <audio/audio_factory.h>

bool ok = audio::audio_manager::instance().initialize_default();
if (ok) {
    int clip_id = audio::audio_manager::instance().play_sound("sound.wav");
    audio::audio_manager::instance().set_master_volume(0.5f);
    audio::audio_manager::instance().stop_sound(clip_id);
    audio::audio_manager::instance().shutdown();
}
```

`audio_manager::initialize` 捕获 `audio_error` 并返回 false；`initialize_default` 等价于使用默认配置（SDL2 后端）初始化。`audio_manager` 自身不加锁，多线程复用需调用方串行化。

## 设计原则

- 高内聚低耦合：类型、接口、工厂、后端分层，业务侧依赖抽象。
- 工厂模式：`audio_factory` 按后端类型或 `audio_config` 创建系统；`audio_factory::create(config)` 负责创建并初始化。
- 注册中心：`audio_backend_registry` 单例按后端类型保存创建器；同一类型重复登记被忽略；创建器在锁外调用。
- 登记方式：后端可用 `audio_backend_auto_register` 静态实例在启动时自动登记；SDL2 后端另提供 `register_sdl2_audio_backend()`，`register_builtin_backends()` 可登记全部内置后端。
- 头源分离：非内联实现位于 src/audio；公共类/结构体标注 `DSWY_API`。

## 支持的后端

| 后端 | 状态 | 说明 |
|---|---|---|
| SDL2 | 已实现（条件编入） | 基于 SDL2_mixer，支持 WAV、MP3、OGG、FLAC 等；需 SDL2 与 SDL2_mixer |
| OpenAL | 预留 | 枚举值与文档预留，未实现 |
| WASAPI | 预留 | Windows 原生音频 API，未实现 |
| CoreAudio | 预留 | macOS，未实现 |
| PulseAudio | 预留 | Linux，未实现 |

## 窗口框架兼容性

| 窗口框架 | 兼容性 | 说明 |
|---|---|---|
| SDL2 | 支持 | 若音频子系统已由 SDL_Init 初始化则复用，否则 SDL_InitSubSystem(SDL_INIT_AUDIO) |
| GLFW | 支持 | 单独初始化 SDL 音频子系统（GLFW 只管窗口） |
| 无窗口 / native | 支持 | 独立用 SDL_Init(SDL_INIT_AUDIO) 初始化，并在关闭时释放 |

以上三种路径只决定 SDL 音频子系统的初始化与归属；详见 docs/开发手册/audio/sdl2/sdl2_audio.md。

## 主要 API 摘要

### audio_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| backend | audio_backend_type | sdl2 | 音频后端类型 |
| framework | window_framework | none | 关联窗口框架 |
| output_spec | audio_spec | 44100 Hz / 2 声道 / s16 / buffer_size 4096 | 输出规格 |
| input_spec | audio_spec | create_default 后为 44100 Hz / 1 声道 / s16 | 输入规格 |
| enable_input | bool | false | 是否启用录音 |
| device_name | std::string | 空 | 指定设备名（空为默认设备） |

### 接口要点

| 接口 | 常用方法 |
|---|---|
| audio_clip | load_from_file / load_from_data / play / pause / stop / set_volume / set_loop / set_complete_callback |
| audio_device | initialize(config) / shutdown / create_clip / create_clip_from_file / set_master_volume / pause_all / resume_all / stop_all / is_spec_supported |
| audio_mixer | create_track / remove_track / play_on_track / set_track_volume / set_global_volume / pause_all / resume_all / stop_all |
| audio_system | initialize(config) / shutdown / get_device / get_mixer / play_sound / stop_sound / set_master_volume / get_master_volume / get_backend_type |

完整签名与行为见 [docs/开发手册/audio/README.md](../../docs/开发手册/audio/README.md)。

## 注意事项

1. 初始化顺序：SDL2 窗口模式下音频子系统可能已由窗口初始化；本后端用 SDL_WasInit 判断后复用，所有权只在自行初始化时成立。
2. 资源释放：SDL2 片段析构会停止播放并释放 Mix_Chunk/Mix_Music；系统析构会停止全部活动片段并关闭设备。
3. 线程：SDL2 混音器与系统内部有互斥量保护；audio_clip、audio_device、audio_manager 自身不加锁，由调用方串行使用；注册中心内部有互斥量且创建器在锁外调用。
4. 未初始化：audio_factory::create(type) 返回的系统未初始化；系统未初始化时 play_sound 返回 -1，SDL2 设备的音量/暂停/停止/规格查询不会调用 SDL_mixer。
5. 调试变量：audio 没有模块级调试/诊断变量与环境键，无需向 debug 联合调试层统合。
6. SDL2 后端当前限制：不支持流式回调播放、不支持动态切换输出设备、不枚举输入设备、音乐时长未查询（为 0）、播放位置恒为 0。

## 测试

| 目标 | 内容 | 输出 |
|---|---|---|
| test_audio_types | 枚举转换、audio_spec 计算、默认配置、audio_data、audio_error | build/tests/<Release\|Debug>/audio/test_audio_types.exe |
| test_audio_factory | 注册/创建/重复登记/未知与无后端错误/配置解析与后端选择/管理器生命周期 | build/tests/<Release\|Debug>/audio/test_audio_factory.exe |
| test_audio_sdl2（条件） | 不打开设备的 SDL2 片段、设备、混音器、系统行为 | build/tests/<Release\|Debug>/audio/test_audio_sdl2.exe |
| test_audio（聚合） | 以上全部产物（自定义目标） | — |

命令：

```bash
cmake --build build --config Release --target test_audio
ctest -C Release --test-dir build -R audio --output-on-failure
cmake --build build --config Debug --target test_audio
ctest -C Debug --test-dir build -R audio --output-on-failure
```

自动化测试不打开真实音频设备，因此不设 SKIP_RETURN_CODE 用例；真实设备验证请按手册示例手工执行并处理初始化失败。

## 扩展新后端

1. 在 include/audio/ 下新增后端头（声明类），在 src/audio/ 下放置同构实现文件，实现 audio_system（及需要时 audio_interface.h 中其他接口）。
2. 登记方式二选一或同时使用：
   - 在实现文件中定义 `audio::audio_backend_auto_register` 静态实例（启动时登记）；
   - 提供显式登记函数，并由需要的地方调用 `audio_backend_registry::instance().register_backend(type, creator)`（重复登记被忽略）。
3. 在 src/audio/CMakeLists.txt 中按依赖条件把源文件加入 `DSWY_AUDIO_SOURCES`，并传播所需条件宏；工厂与注册中心代码无需改动。
4. 同步更新本 README、docs/开发手册/audio/ 对应分册与 tests/audio 用例。
