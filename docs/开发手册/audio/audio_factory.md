# audio_factory 开发手册

> 模块文件：include/audio/audio_factory.h（声明）+ src/audio/audio_factory.cpp（实现）。
> 职责：音频后端注册中心（audio_backend_registry）、自动登记辅助（audio_backend_auto_register）、创建工厂（audio_factory）、全局管理器（audio_manager）以及内置后端登记入口 register_builtin_backends。
> 交叉链接：[audio/README.md](README.md)（分支总览）、[audio_types.md](audio_types.md)、[audio_interface.md](audio_interface.md)、[sdl2/sdl2_audio.md](sdl2/sdl2_audio.md)、验收测试 tests/audio/test_audio_factory.cpp。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 注册、创建与生命周期](#5-注册创建与生命周期)
- [6 条件编译与错误路径](#6-条件编译与错误路径)
- [7 完整示例](#7-完整示例)
- [8 易错点](#8-易错点)
- [9 测试清单](#9-测试清单)

## 1 模块定位

| 组件 | 职责 |
|---|---|
| register_builtin_backends | 登记随 dswy_audio 编入的内置后端（当前仅 SDL2），幂等，可用于 clear() 后恢复 |
| audio_backend_registry | 单例注册中心：注册工厂、判断已注册、按类型创建 audio_system、列出已注册类型、清空 |
| audio_backend_auto_register | 构造即登记；静态全局实例在程序启动时完成自动登记 |
| audio_factory | 统一创建入口：按类型/配置/默认配置/窗口框架创建，查询可用后端 |
| audio_manager | 全局单例音频系统管理器，转发便捷方法 |

设计要点：

1. 注册与创建分离：注册簿只保存创建器，创建阶段不初始化设备；初始化只在 audio_factory::create(const audio_config&) 及相关便捷入口发生。
2. 内置后端惰性登记：audio_backend_registry::instance() 第一次构造单例后登记内置后端（SDL2 在场时），使静态库链接下同样可靠，并让 clear() 后不再自动恢复。
3. 工厂函数在锁外调用：create_system 复制创建器后释放注册中心互斥量，避免创建过程回调注册中心导致死锁。
4. 失败统一走 audio_error：未知/空后端、初始化失败均抛 audio_error（std::runtime_error 派生）。

## 2 引入方式与依赖

```cpp
#include <audio/audio_factory.h>
```

| 依赖 | 用途 |
|---|---|
| include/audio/audio_types.h、include/audio/audio_interface.h | 类型与接口 |
| <functional> <memory> <mutex> <unordered_map> <vector> | 创建器、互斥量、容器 |
| dswy_message | 通过 SDL2 后端日志间接使用（dswy_audio 的 PUBLIC 依赖） |
| SDL2 / SDL2_mixer | 仅在 DSWY_AUDIO_HAS_SDL2=1 时由 dswy_audio PUBLIC 传播 |

链接目标：dswy_audio。

## 3 类型定义

| 类型 | 说明 |
|---|---|
| audio_backend_registry::audio_system_creator | std::function<std::unique_ptr<audio_system>()>，返回未初始化的系统 |
| audio_backend_registry（单例） | 不可拷贝；instance() 返回引用；成员为互斥量与类型到创建器的映射 |
| audio_backend_auto_register | 构造时调用 register_backend；无成员状态 |
| audio_factory | 全静态方法，无状态 |
| audio_manager（单例） | 持有 std::unique_ptr<audio_system>；不可拷贝；方法非线程安全 |

## 4 API 参考

### 4.1 内置后端登记

| 函数 | 说明 |
|---|---|
| DSWY_API void register_builtin_backends() | 将内置后端登记到注册中心；重复调用幂等；无内置后端时为空操作 |

### 4.2 audio_backend_registry

| 方法 | 返回 | 说明 |
|---|---|---|
| static instance() | audio_backend_registry& | 单例；首次调用时登记内置后端 |
| register_backend(type, creator) | void | 同一类型只登记一次，重复登记忽略；creator 可为任意可调用对象 |
| is_backend_registered(type) const | bool | 是否已登记 |
| create_system(type) | std::unique_ptr<audio_system> | 未登记或创建器为空抛 audio_error；返回的系统未初始化；创建器在锁外调用 |
| get_registered_types() const | std::vector<audio_backend_type> | 已登记类型列表，顺序未作保证 |
| clear() | void | 清空全部创建器；之后创建抛 audio_error，内置后端需调用 register_builtin_backends() 恢复 |

### 4.3 audio_backend_auto_register

| 构造 | 说明 |
|---|---|
| audio_backend_auto_register(type, creator) | 立即登记；静态全局实例可在启动阶段完成自动登记 |

### 4.4 audio_factory

| 方法 | 返回 | 说明 |
|---|---|---|
| static create(type) | std::unique_ptr<audio_system> | 创建但不初始化；抛 audio_error 条件同 create_system |
| static create(const audio_config&) | std::unique_ptr<audio_system> | 以 config.backend 创建并调用 initialize；初始化返回 false 时抛 audio_error("音频系统初始化失败", backend) |
| static create_default() | std::unique_ptr<audio_system> | create(audio_config::create_default())，即 SDL2 后端初始化 |
| static create_for_sdl2_window() | std::unique_ptr<audio_system> | 使用 for_sdl2_window 配置创建并初始化 |
| static create_for_glfw_window() | std::unique_ptr<audio_system> | 使用 for_glfw_window 配置创建并初始化 |
| static is_backend_available(type) | bool | 委托 is_backend_registered |
| static get_available_backends() | std::vector<audio_backend_type> | 委托 get_registered_types |

### 4.5 audio_manager

| 方法 | 返回 | 说明 |
|---|---|---|
| static instance() | audio_manager& | 单例 |
| initialize(config) | bool | 已初始化直接 true；否则 audio_factory::create(config)，捕获 audio_error 返回 false |
| initialize_default() | bool | initialize(audio_config::create_default()) |
| shutdown() | void | 调用系统 shutdown 并释放系统 |
| get_system() | audio_system* | 可能为 nullptr |
| is_initialized() const | bool | 系统存在且 is_initialized() 为真 |
| play_sound / stop_sound / set_master_volume / get_master_volume | 转发 | 无系统时分别返回 -1 / 空操作 / 空操作 / 0.0f |

## 5 注册、创建与生命周期

| 阶段 | 行为 |
|---|---|
| 进程启动 | 随后端源文件编入的 audio_backend_auto_register 静态实例登记（SDL2 后端）；注册中心单例首次构造时再惰性登记内置后端（重复登记被忽略） |
| 首次访问注册中心 | instance() 构造单例并登记内置后端；此后 clear() 不会被自动登记撤销 |
| 创建后未初始化 | create(type) 返回的系统 is_initialized() 为 false、backend/window framework 可查；不得假定设备已打开 |
| create(config) | 创建后立即 initialize；失败抛 audio_error，已创建对象随异常路径析构 |
| 管理器 | initialize 成功后可转发 play_sound 等；shutdown 后 get_system() 为 nullptr，play_sound 返回 -1 |
| 清空 | clear() 之后 get_registered_types() 为空、create_system 抛 audio_error；调用 register_builtin_backends() 可恢复内置后端 |

线程安全：

- audio_backend_registry 的映射表由成员互斥量保护；register_backend / is_backend_registered / get_registered_types / clear 在锁内；create_system 复制创建器后锁外调用。
- audio_backend_auto_register 构造可在静态初始化阶段或运行期调用，线程安全边界由注册中心保证。
- audio_manager 不加锁：多线程复用全局管理器需由调用方串行化。
- 自定义创建器应避免在自身构造期间再次调用会等待同一注册中心锁的路径（创建器已在锁外调用，普通查询/注册是安全的）。

## 6 条件编译与错误路径

| 场景 | 结果 |
|---|---|
| SDL2 与 SDL2_mixer 编入（DSWY_AUDIO_HAS_SDL2=1） | 内置登记 sdl2 后端；create(sdl2) 可创建 sdl2_audio_system；create_default 尝试初始化真实设备 |
| 未编入 SDL2 | register_builtin_backends 为空操作；is_backend_available(sdl2) 为 false；create(sdl2)/create_default 抛 audio_error |
| 创建未登记类型（如 pulseaudio、none） | audio_error，what() 含未注册后端类型字符串 |
| 已登记但初始化失败 | create(config) 抛 audio_error("音频系统初始化失败", backend) |
| 创建器为空 | create_system 抛 audio_error（不会调用空 std::function） |
| 重复登记同类型 | 保留首次创建器，后续忽略 |

## 7 完整示例

```cpp
#include <audio/audio_factory.h>
#include <iostream>

int main() {
    audio::audio_backend_registry& registry = audio::audio_backend_registry::instance();
    audio::register_builtin_backends();

    const bool has_sdl2 = registry.is_backend_registered(audio::audio_backend_type::sdl2);
    std::cout << "sdl2: " << has_sdl2 << '\n';

    try {
        auto system = audio::audio_factory::create(audio::audio_backend_type::pulseaudio);
        (void)system;
    } catch (const audio::audio_error& e) {
        std::cout << "error has name: " << (std::string(e.what()).find("pulseaudio") != std::string::npos) << '\n';
    }

    registry.clear();
    std::cout << "after clear: " << registry.get_registered_types().size() << '\n';
    audio::register_builtin_backends();
    std::cout << "restored: " << registry.is_backend_registered(audio::audio_backend_type::sdl2) << '\n';
    return 0;
}
```

在编入 SDL2 后端的环境中预期输出（未编入时 sdl2 行为 0，restored 为 0）：

```text
sdl2: 1
error has name: 1
after clear: 0
restored: 1
```

## 8 易错点

- create(type) 不初始化设备；需要播放必须先 create(config) 或手动调用 initialize。
- clear() 后不会自动恢复内置后端；须显式调用 register_builtin_backends() 或重新登记。
- 未编入 SDL2 时 create_default 会抛 audio_error，调用方应捕获或先用 is_backend_available 判断。
- audio_manager 不是线程安全容器；它的 initialize 只捕获 audio_error，其他异常会向上传播。
- 注册中心首次 instance() 调用即登记内置后端；在首次访问前 clear() 不会阻止内置登记（clear 发生在登记之后才会清空）。
- 测试或业务代码应在用完 clear() 后恢复后端，避免影响同进程其他使用者。

## 9 测试清单

| 用例（tests/audio/test_audio_factory.cpp） | 覆盖 |
|---|---|
| audio_factory.builtin_backend_registration | 内置登记；SDL2 在场时创建未初始化系统可查设备/混音器；不在场时默认创建抛错 |
| audio_factory.register_and_create | 显式登记、可用性查询、create(type) 不初始化 |
| audio_factory.auto_register_helper | audio_backend_auto_register 构造即登记并可创建 |
| audio_factory.duplicate_registration_ignored | 同类型重复登记被忽略 |
| audio_factory.unknown_backend_errors | 未登记类型的创建错误与错误文本 |
| audio_factory.config_parsing_and_backend_selection | backend_from_string 驱动配置选择；未知后端与初始化失败错误路径 |
| audio_factory.manager_lifecycle_and_forwarding | initialize/initialize_default 前置、转发、shutdown、失败返回 false |
| audio_factory.clear_and_restore_backends | 无后端错误路径与 register_builtin_backends 恢复 |
