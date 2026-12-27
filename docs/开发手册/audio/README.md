# audio 分支开发手册

> 适用范围：include/audio/ + src/audio/ + tests/audio/（工厂模式音频系统：类型与规格、抽象接口、后端注册中心/工厂/全局管理器、SDL2 后端）。
> 模块路径：头文件 include/audio/audio_types.h、include/audio/audio_interface.h、include/audio/audio_factory.h、include/audio/sdl2/sdl2_audio.h；实现 src/audio/audio_types.cpp、src/audio/audio_factory.cpp、src/audio/sdl2/sdl2_audio.cpp；构建 src/audio/CMakeLists.txt（静态库 dswy_audio，历史别名 mylib_audio）。
> 职责：提供与具体音频 API 解耦的播放/设备/混音抽象，经注册中心与工厂按后端类型创建 audio_system；当前唯一内置后端为 SDL2（SDL2 + SDL2_mixer）。
> 交叉链接：[audio_types.md](audio_types.md)、[audio_interface.md](audio_interface.md)、[audio_factory.md](audio_factory.md)、[sdl2/sdl2_audio.md](sdl2/sdl2_audio.md)、测试 [tests/audio/](../../../tests/audio/test_audio_types.cpp)、模块 README [include/audio/README.md](../../../include/audio/README.md)。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 文件引入方式](#3-文件引入方式)
- [4 公共约定](#4-公共约定)
- [5 最小开始](#5-最小开始)
- [6 模块分工速查](#6-模块分工速查)
- [7 依赖、条件编译与平台](#7-依赖条件编译与平台)
- [8 测试与验收口径](#8-测试与验收口径)
- [9 手册索引](#9-手册索引)

## 1 这个分支是什么

audio 分支把音频能力收敛为四层，业务侧只依赖抽象接口与工厂，不直接接触 SDL_mixer：

1. 类型层（include/audio/audio_types.h）：后端/格式/状态/窗口框架枚举、audio_spec、audio_config、audio_data、audio_device_info 与 audio_error 异常。
2. 接口层（include/audio/audio_interface.h）：audio_clip、audio_device、audio_mixer、audio_system 四个纯虚接口与播放完成/流式数据回调类型。
3. 工厂层（include/audio/audio_factory.h）：audio_backend_registry 单例注册中心、audio_backend_auto_register 自动登记辅助、audio_factory 创建入口、audio_manager 全局管理器、register_builtin_backends 内置后端登记。
4. 后端层（include/audio/sdl2/sdl2_audio.h）：sdl2_audio_clip / sdl2_audio_device / sdl2_audio_mixer / sdl2_audio_system，封装 SDL2 与 SDL2_mixer。

本轮整改后 audio 从只有头文件的半成品变为可构建、可测试、有手册的合规模块：

| 变更 | 内容 |
|---|---|
| 头源分离 | 类型非内联方法迁至 src/audio/audio_types.cpp；注册中心/工厂/管理器实现迁至 src/audio/audio_factory.cpp；SDL2 四类实现迁至 src/audio/sdl2/sdl2_audio.cpp |
| 构建目标 | 新增静态库 dswy_audio（历史别名 mylib_audio），PUBLIC include 路径与 INSTALL_INTERFACE；由 cmake/Variables.cmake 的 DSWY_MODULES_ADVANCED 注册 |
| 条件依赖 | SDL2 与 SDL2_mixer 同时找到才编入 SDL2 后端并定义 DSWY_AUDIO_HAS_SDL2=1（旧名 MYLIB_AUDIO_HAS_SDL2）；缺失时告警降级，基础目标仍可构建 |
| 导出宏 | 公共类/结构体以 DSWY_API 标注（include/config.hpp 定义），MYLIB_API 兼容别名保持 |
| 测试 | tests/audio/ 下 test_audio_types、test_audio_factory、test_audio_sdl2（条件）与聚合目标 test_audio |
| 手册 | 本页与四个头文件同名分册 |

## 2 文件清单与归属

### 2.1 对外头文件

| 仓库内路径 | 归属手册 | 作用 |
|---|---|---|
| include/audio/audio_types.h | [audio_types.md](audio_types.md) | 枚举、audio_spec、audio_config、audio_data、audio_device_info、audio_error；内联字符串转换 |
| include/audio/audio_interface.h | [audio_interface.md](audio_interface.md) | audio_clip / audio_device / audio_mixer / audio_system 纯虚接口与回调类型 |
| include/audio/audio_factory.h | [audio_factory.md](audio_factory.md) | 注册中心、工厂、全局管理器与内置后端登记 |
| include/audio/sdl2/sdl2_audio.h | [sdl2/sdl2_audio.md](sdl2/sdl2_audio.md) | SDL2 后端类声明与 SDL2 后端登记函数 |
| include/audio/README.md | 模块 README | 模块结构、构建目标、测试命令与依赖降级口径 |

### 2.2 实现与构建

| 仓库内路径 | 性质 | 说明 |
|---|---|---|
| src/audio/audio_types.cpp | 实现 | audio_spec、audio_config 静态工厂、audio_data 方法 |
| src/audio/audio_factory.cpp | 实现 | 注册中心单例、内置后端惰性登记、工厂各创建入口、audio_manager |
| src/audio/sdl2/sdl2_audio.cpp | 实现（条件） | SDL2 四类实现、静态自动登记与 register_sdl2_audio_backend |
| src/audio/CMakeLists.txt | 构建脚本 | 创建 dswy_audio，探测 SDL2/SDL2_mixer，条件编入 sdl2_audio.cpp 并传播宏与链接 |
| tests/audio/CMakeLists.txt | 衍生构建脚本 | 注册三个单测目标与聚合目标 test_audio，输出 build/tests/<cfg>/audio |
| tests/audio/test_audio_types.cpp | 单元测试 | 枚举转换、规格计算、默认配置、数据容器、异常文本 |
| tests/audio/test_audio_factory.cpp | 单元测试 | 内置/自动/重复注册、创建、未知与无后端错误、配置解析与后端选择、管理器生命周期 |
| tests/audio/test_audio_sdl2.cpp | 单元测试（条件） | 不打开设备的 SDL2 片段/设备/混音器/系统行为 |
| docs/开发手册/audio/README.md | 分支手册 | 本页 |
| docs/开发手册/audio/audio_types.md | 分册 | audio_types.h |
| docs/开发手册/audio/audio_interface.md | 分册 | audio_interface.h |
| docs/开发手册/audio/audio_factory.md | 分册 | audio_factory.h |
| docs/开发手册/audio/sdl2/sdl2_audio.md | 分册 | sdl2_audio.h |

### 2.3 手册文件

| 相对链接 | 内容 |
|---|---|
| [README.md](README.md) | 分支总览、公共约定、最小开始与验收口径 |
| [audio_types.md](audio_types.md) | 类型、默认值、规格计算与异常 |
| [audio_interface.md](audio_interface.md) | 四个抽象接口与回调约定 |
| [audio_factory.md](audio_factory.md) | 注册中心、工厂、管理器、错误路径与线程语义 |
| [sdl2/sdl2_audio.md](sdl2/sdl2_audio.md) | SDL2 后端初始化、片段/混音器/系统行为与非设备测试 |

## 3 文件引入方式

业务代码只需包含工厂头（其内部引入类型与接口）：

```cpp
#include <audio/audio_factory.h>
```

仅在需要直接使用 SDL2 后端具体类时包含其后端头（该头依赖 SDL2 与 SDL2_mixer 头文件）：

```cpp
#include <audio/sdl2/sdl2_audio.h>
```

头文件内部相对引入：

```text
audio_types.h ── ../config.hpp（DSWY_API）、<string>/<vector>/<cstdint>/<stdexcept>
audio_interface.h ── ../config.hpp、audio_types.h、<memory>/<functional>/<string>/<vector>
audio_factory.h ── ../config.hpp、audio_interface.h、audio_types.h、<memory>/<unordered_map>/<functional>/<mutex>
sdl2/sdl2_audio.h ── ../../config.hpp、../audio_interface.h、../audio_factory.h、<SDL2/SDL.h>、<SDL2/SDL_mixer.h>
```

构建时链接 `dswy_audio`（历史目标名 `mylib_audio` 为 ALIAS）；SDL2 后端在场时该目标会 PUBLIC 传播 SDL2/SDL2_mixer 链接与头路径。

## 4 公共约定

| 约定 | 说明 |
|---|---|
| 命名空间 | 全部位于 namespace audio（与目录同名全小写，STANDARDS §1.3） |
| 历史类名 | audio_clip / audio_device / audio_mixer / audio_system / audio_factory / audio_manager / audio_backend_registry / sdl2_* 等 snake_case 类名因既有公开 API 保留（STANDARDS §1.4），成员变量统一蛇形尾下划线 |
| 后端类型 | audio_backend_type 的 none 表示未指定/未知；工厂不默认回退到其他后端，未登记即抛 audio_error |
| 默认配置 | audio_config 默认 backend=sdl2、framework=none、输出 44100 Hz/2 声道/s16、关闭录音；create_default 将输入规格改为 44100 Hz/1 声道/s16 |
| 错误模型 | 工厂/注册中心以 audio_error（std::runtime_error 派生）报告未注册、空工厂与初始化失败；接口层 bool 返回值表示失败 |
| 线程语义 | 注册中心以互斥量保护映射表，工厂函数在锁外调用；sdl2 混音器/系统内部以互斥量保护容器；audio_manager 与 audio_clip 自身不加锁（由调用方串行使用） |
| 条件宏 | DSWY_AUDIO_HAS_SDL2=1 表示 SDL2 后端被编入；MYLIB_AUDIO_HAS_SDL2 为同值旧名别名；头文件别名区亦接受旧名反向启用 |
| 调试变量 | audio 无模块级调试/诊断变量与环境键，本轮无需向 debug 联合调试层统合 |
| 导出宏 | 头文件包含 config.hpp，公共类/结构体标注 DSWY_API，MYLIB_API 为兼容别名 |
| 目录同构 | 手册树镜像 include/audio/ 与 src/audio/；sdl2_audio.h 的分册在 sdl2/ 子目录 |

## 5 最小开始

### 5.1 构建与链接

```cmake
add_executable(audio_demo demo.cpp)
target_link_libraries(audio_demo PRIVATE dswy_audio)   # 历史名 mylib_audio 亦可
```

- C++20（仓库 DSWY_CXX_STANDARD）。
- dswy_audio 依赖 message（日志输出）。
- SDL2 与 SDL2_mixer 缺失时 dswy_audio 仍可构建，但没有内置后端；此时 audio_factory::create_default() 抛 audio_error，依赖宏 DSWY_AUDIO_HAS_SDL2 的分支以 FALSE 处理。

### 5.2 最小示例（不打开真实音频设备）

```cpp
#include <audio/audio_factory.h>
#include <iostream>

int main() {
    audio::register_builtin_backends();
    const bool has_sdl2 = audio::audio_factory::is_backend_available(audio::audio_backend_type::sdl2);
    std::cout << "sdl2 backend available: " << (has_sdl2 ? 1 : 0) << '\n';
    if (has_sdl2) {
        auto system = audio::audio_factory::create(audio::audio_backend_type::sdl2);  // 只构造，不初始化
        std::cout << "backend: " << audio::to_string(system->get_backend_type()) << '\n';
    }
    return 0;
}
```

预期输出：

```text
sdl2 backend available: 1
backend: sdl2
```

未编入 SDL2 后端时预期输出仅一行 `sdl2 backend available: 0`。

### 5.3 打开真实设备（可选，自行处理环境失败）

```cpp
#include <audio/audio_factory.h>

int main() {
    audio::audio_config config = audio::audio_config::create_default();
    try {
        auto system = audio::audio_factory::create(config);  // 创建并初始化
        const int clip_id = system->play_sound("sound.wav");
        if (clip_id >= 0) {
            system->stop_sound(clip_id);
        }
        system->shutdown();
    } catch (const audio::audio_error& e) {
        // 无音频设备或后端缺失时在这里得到可读错误
        (void)e;
        return 1;
    }
    return 0;
}
```

## 6 模块分工速查

| 场景 | 入口 | 分册 |
|---|---|---|
| 枚举转换、规格计算、配置默认值 | audio::to_string / backend_from_string、audio_spec、audio_config | [audio_types.md](audio_types.md) |
| 实现自定义后端 | 继承 audio_system / audio_device / audio_clip / audio_mixer | [audio_interface.md](audio_interface.md) |
| 注册后端并按类型创建 | audio_backend_registry、audio_backend_auto_register、audio_factory | [audio_factory.md](audio_factory.md) |
| 全局单例音频管理 | audio_manager::instance() | [audio_factory.md](audio_factory.md) |
| 直接使用 SDL2 后端 | sdl2_audio_system 等 | [sdl2/sdl2_audio.md](sdl2/sdl2_audio.md) |

## 7 依赖、条件编译与平台

| 依赖 | 来源 | 用途 | 缺失口径 |
|---|---|---|---|
| message | 仓库模块 dswy_message | SDL2 后端日志输出（print） | 不可缺失，dswy_audio 的 PUBLIC 依赖 |
| SDL2 | vcpkg 包，find_package(SDL2 QUIET)，目标 SDL2::SDL2 | SDL 音频子系统、SDL_mixer 基础 | 告警跳过 SDL2 后端源文件，基础接口/目标仍构建 |
| SDL2_mixer | vcpkg 包，find_package(SDL2_mixer QUIET)，目标 SDL2_mixer::SDL2_mixer | 解码/播放 WAV、MP3、OGG、FLAC 等 | 同上 |

条件与传播：

- src/audio/CMakeLists.txt 仅当 TARGET SDL2::SDL2 与 TARGET SDL2_mixer::SDL2_mixer 同时存在时把 sdl2/sdl2_audio.cpp 加入源列表，并 PUBLIC 定义 DSWY_AUDIO_HAS_SDL2=1 MYLIB_AUDIO_HAS_SDL2=1、PUBLIC 链接两个 SDL 目标。
- 未编入 SDL2 时 sdl2_audio.cpp 不参与编译；include/audio/sdl2/sdl2_audio.h 仍存在于安装头中，但它依赖 SDL2 头文件，仅在后端可用时由使用方包含。
- 平台：Windows/Linux/macOS 通用（取决于 SDL2 可用性）；VS 多配置与单配置生成器均按 CMAKE_BINARY_DIR 与 $<CONFIG> 输出。

## 8 测试与验收口径

| 测试目标 | 覆盖 | 输出 |
|---|---|---|
| test_audio_types | 枚举↔字符串、audio_spec 字节计算、默认配置与工厂、audio_data、audio_error 文本 | build/tests/<Release\|Debug>/audio/test_audio_types.exe |
| test_audio_factory | 内置后端登记、自动登记、重复登记忽略、create(type)/create(config)、未知/无后端错误、配置解析与后端选择、audio_manager 生命周期与转发、clear 后恢复 | build/tests/<Release\|Debug>/audio/test_audio_factory.exe |
| test_audio_sdl2（条件） | SDL2 后端不打开设备的确定性行为：片段默认态/音量钳制/回调、设备规格判断、混音器轨道管理、系统未初始化安全返回 | build/tests/<Release\|Debug>/audio/test_audio_sdl2.exe |
| 聚合 test_audio | 以上全部目标（自定义目标，非可执行测试） | — |

命令（构建需在项目约定的构建锁协议下执行）：

```bash
cmake --build build --config Release --target test_audio
ctest -C Release --test-dir build -R audio --output-on-failure
cmake --build build --config Debug --target test_audio
ctest -C Debug --test-dir build -R audio --output-on-failure
```

- 真实音频设备初始化不在自动测试内：不打开声卡，避免无声卡环境阻塞；如需真机验证，可按 §5.3 手工运行并观察初始化返回值与日志。因此本模块测试不使用 SKIP_RETURN_CODE，也不存在伪造通过。
- 不依赖外部资产，tests/audio 下不设 demo。
- 验收测试文件：tests/audio/test_audio_types.cpp、tests/audio/test_audio_factory.cpp、tests/audio/test_audio_sdl2.cpp。

## 9 手册索引

| 分册 | 对应头文件 | 实现 |
|---|---|---|
| [audio_types.md](audio_types.md) | include/audio/audio_types.h | src/audio/audio_types.cpp |
| [audio_interface.md](audio_interface.md) | include/audio/audio_interface.h | 纯接口，无独立实现 TU |
| [audio_factory.md](audio_factory.md) | include/audio/audio_factory.h | src/audio/audio_factory.cpp |
| [sdl2/sdl2_audio.md](sdl2/sdl2_audio.md) | include/audio/sdl2/sdl2_audio.h | src/audio/sdl2/sdl2_audio.cpp（条件编入） |

路径自仓库根的写作约定见各分册页首；示例中的相对链接仅用于手册树内导航。
