# vk_backend

> 模块文件：`include/rhi/vulkan/vk_backend.h`（声明） / 实现单元 `src/rhi_vulkan/vk_backend_register.cpp`
> 职责：定义 `vk_features` 特性表（T4 起运行时按真实设备能力填充 + 进程缓存）与 Vulkan 后端显式注册入口 `register_vulkan_backend()`；**T4 起工厂返回真实 `vk_context`**（经 `detail::create_vk_context_instance()` 声明+转发，本头保持不含 Vulkan SDK 头）。
> 交叉链接：[rhi 分支总览](../README.md)、[backend_registry](../backend_registry.md)、[force_register_all](../force_register_all.md)、[context](../context.md)、[vk_context](vk_context.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/vulkan/vk_backend.h` 的职责是：提供 Vulkan 后端的特性表与显式注册入口，并以编译期宏区分「本构建包含 Vulkan 后端」与「不包含」两种形态。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `vk_features` + `get_vk_features()/set_vk_features_cache()` | 类型定义与**进程级运行时缓存**（T4 起由 `vk_context::initialize` 写入真实查询结果；未初始化/不带 vk 构建恒全 false） | `supports_feature` 与本表逐项一致（C14） |
| `register_vulkan_backend()` | 向 `backend_registry` 登记 `backend_type::vulkan` 工厂（**T4 起工厂返回真实 vk_context，未 initialize**） | 由 `force_register_all()` / `backend_registry::instance()` 首用防御触发 |
| `detail::create_vk_context_instance()` | 真实工厂入口（本头只声明，实现在 `src/rhi_vulkan/vk_backend_register.cpp`） | 保持本头「不含 Vulkan SDK 头」不变量，既有包含方零连带 |
| `vk_backend_not_implemented_message` | T3 骨架期信号文案（**保留但工厂不再抛出**；跨构建可用） | 历史语义记录 |
| `MYLIB_RHI_HAS_VULKAN` | 全局构建期存在性宏（开关 + 依赖门禁） | 顶层 CMake 定义；条件与 `mylib_rhi_vulkan` 目标存在条件严格一致 |

设计要点：

- **显式注册、无静态自动注册实例**：与 `dx12_backend.h` / `opengl_backend.h` 同款——静态对象可能被链接器剥离，且"启动即注册"与"先调用后可用"语义冲突；统一入口 `rhi::force_register_all()`，未显式调用时由 `backend_registry::instance()` 首用防御补齐。
- **注册 ≠ 可用（C9）**：T3 骨架期工厂抛 `backend_not_implemented`；**T4 起工厂返回真实 `vk_context`（未 initialize）**，创建/初始化失败按 C9 开发期口径直接抛错、不回退（`context.h` 的 `vk_no_fallback` 分支）。
- **宏全局定义、禁止按目标传播**：保证全部 TU 中同一 inline 函数定义一致（无 ODR 分裂）；宏只进目录级 `COMPILE_DEFINITIONS`，不进任何目标的 `INTERFACE_COMPILE_DEFINITIONS` / `INTERFACE_LINK_LIBRARIES`（Q 门禁）。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/vulkan/vk_backend.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../backend_registry.h` | 注册表与前向声明（带 vk / 不带 vk 分支均引入） |
| `#include` | `../context.h` | `context` / `context_factory` / `rhi_error`（经 types.h） |
| `#include` | `<memory>` | `std::unique_ptr` |

该模块为头文件声明；同批实现单元为 `src/rhi_vulkan/vk_backend_register.cpp`（提供 `rhi::vulkan::register_backend()` / `force_register()` 纯函数，转发到本头的 inline 入口）。**不包含任何 Vulkan SDK 头**（T3 骨架不调用 Vk API，故带 vk 构建也只需 vulkan-loader/headers 通过 `find_package(Vulkan)` 门禁即可编译）。

链接目标：`mylib_rhi_vulkan`（静态库，依赖 `mylib_rhi`；门禁通过时另 PRIVATE 链接 `Vulkan::Vulkan` loader）。

## 3. 类型定义

### `struct vk_features`

带 Vulkan 后端构建（`MYLIB_RHI_HAS_VULKAN` 已定义）：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `compute_shader` | `bool` | `false` | 默认值 = 未初始化（不虚报）；`vk_context::initialize` 后由真实查询填充（字段口径表见 [vk_utils](vk_utils.md) §5.4） |
| `tessellation` … `dynamic_rendering` | `bool` | `false` | 同上（14 字段全集） |

不带 Vulkan 后端构建（`#else` 空实现分支）：字段集合与上表**完全相同**，恒全 `false`（两分支字段同构，调用方代码无需 `#ifdef`）。

### 常量 / 缓存

| 对象 | 类型 | 说明 |
|---|---|---|
| `vulkan_backend_version_major/minor/patch` | `int` | 带 vk：`0.1.0`；不带 vk：`0.0.0` |
| `vk_backend_not_implemented_message` | `const char*` | T3 骨架期信号文案，**T4 起工厂不再抛出**；常量保留（跨构建可用 + 历史语义记录） |
| `vk_features_cache_storage()` / `set_vk_features_cache(f)` / `get_vk_features()` | inline | 进程级特性表缓存（函数局部静态，跨 TU 同址无 ODR 分裂）；`vk_context::initialize` 写入、查询方读取；context shutdown 后保留最后一次结果（设备能力不随上下文开关变化） |

## 4. API 参考

### 自由函数（namespace `rhi::vulkan`）

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `vk_features get_vk_features()` | 无 | `vk_features` | 读进程级缓存（未初始化 = 全 false，诚实口径） |
| `void set_vk_features_cache(const vk_features&)` | 特性表 | `void` | 写缓存（`vk_context::initialize` 调用；头文件侧单一事实源） |
| `void register_vulkan_backend()` | 无 | `void` | 显式注册入口（inline 版）：把 `backend_type::vulkan` 工厂登记到 `backend_registry`；幂等（emplace）；**T4 起工厂经 `detail::create_vk_context_instance()` 返回真实 vk_context（未 initialize）** |
| `std::unique_ptr<context> detail::create_vk_context_instance()` | 无 | `vk_context` | 真实工厂（**声明在本头、实现在 `src/rhi_vulkan/vk_backend_register.cpp`**，保持本头不含 Vulkan SDK 头） |
| `void register_backend()` | 无 | `void` | 库侧纯函数（`src/rhi_vulkan/vk_backend_register.cpp`），转发到 `register_vulkan_backend()`；由 `force_register_all()` / `ensure_backends_registered()` 调用 |
| `void force_register()` | 无 | `void` | 兼容旧名称，等价于 `register_backend()` |

### 自由函数（namespace `rhi`）

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::unique_ptr<context> create_vulkan_context()` | 无 | `std::unique_ptr<context>` | 带 vk 构建：返回真实 `vk_context`（未 initialize）；不带 vk 构建：返回 `nullptr` |

## 5. 行为详解

### 5.1 宏与目标的门禁一致性

```
MYLIB_RHI_WITH_VULKAN（选项，默认 ON）
        └─ AND find_package(Vulkan) 成功（vulkan-loader + vulkan-headers）
                └─ MYLIB_RHI_VULKAN_ENABLED = ON   ← 根 CMakeLists 唯一计算点
                        ├─ add_compile_definitions(MYLIB_RHI_HAS_VULKAN=1)   （宏）
                        └─ src/rhi_vulkan/CMakeLists.txt 不 return()          （目标）
```

- 宏与目标**同源同值**：不靠两处表达式各自求值，因此「宏定义条件 ≡ 目标存在条件」严格成立。
- 开关 OFF：不执行 `find_package(Vulkan)`、不定义宏、不建目标 —— 「不带 vk」配置完全不需要 Vulkan 存在。
- 依赖缺失（Linux 无 Vulkan SDK 等）：自动跳过，既有测试与构建不受影响（C8）。
- 门禁是**开关 + 依赖**，不是 WIN32/平台门禁（与 `src/rhi_dx12` 的 `if(NOT WIN32) return()` 不同）。

### 5.2 注册 ≠ 可用（C9）

| 场景 | `is_backend_registered(vulkan)` | `context_factory::create(vulkan)` |
|---|---|---|
| 带 vk 构建（T4 起） | `true` | 返回真实 `vk_context`（**未 initialize**，`is_valid()==false`）；初始化失败按 C9 开发期口径由 `create_with_fallback` 直接抛错（文案含「Vulkan 后端已注册」） |
| 带 vk 构建（T3 骨架期，历史） | `true` | 抛 `vk_backend_not_implemented_message`（常量保留，工厂已不再抛出） |
| 不带 vk 构建 | `false` | 抛 `rhi_error`，文案含"未注册" |

`context_factory::create_with_fallback` 中的开发期语义：候选循环里 `backend_type::vulkan` 已注册但 `create`/`initialize` 失败 ⇒ **不回退、原样抛错**（仅 vulkan 分支；DX12/GL 既有回退行为不变），T10 验收前评审回退策略。

### 5.3 注册触发路径

```
rhi::force_register_all()                    ← 唯一显式入口
    └─ vulkan::register_backend()            （MYLIB_RHI_HAS_VULKAN 分支）
backend_registry::instance() 首用
    └─ ensure_backends_registered()          ← 防御兜底（同宏分支）
            └─ vulkan::register_backend()
                    └─ register_vulkan_backend()   （头文件 inline，单一事实源）
```

「声明在头（`backend_registry.h` 前向声明）、实现随库（`mylib_rhi_vulkan`）、最终 exe 解析」：`mylib_rhi` 不新增对后端库的 CMake 链接依赖；触达 `instance()`/`force_register_all()` 的 exe 须链接本构建全部已构建后端（tests/rhi 补链 foreach 与伞状目标 `mylib` 已覆盖）。

### 5.4 不带 Vulkan 构建的空实现分支

`#else` 分支（模式同 `directx12/dx12_backend.h:60-101`）：版本常量 `0.0.0`、特性表同构全 false、`register_vulkan_backend()` 为空函数、`create_vulkan_context()` 返回 `nullptr`；且 `backend_registry.h` / `force_register_all.h` 的 vk 分支被宏裁掉 ⇒ **不产生任何 `rhi::vulkan` 外部符号引用**，不带 vk 构建无需链接 `mylib_rhi_vulkan`。

### 5.5 边界与并发约定

| 项目 | 约定 |
|---|---|
| 线程 | 注册经 `backend_registry` 既有三重保护（atomic 快路径 / thread_local 重入放行 / mutex 串行）；本头无额外共享状态 |
| 资源 | 本头不持有任何 GPU/Vulkan 对象；工厂返回的 `vk_context` 在 `initialize()` 前亦不创建任何 Vk 对象 |
| 幂等 | `register_backend` 为 emplace，重复调用不重复插入、无告警 |

## 6. 常见问题

**Q：T4 起工厂为什么返回未 initialize 的上下文而不是直接初始化好的？**
A：与 `context.h` 工厂语义一致（创建与初始化分离，`create_with_fallback` 统一触发 `initialize()` 并执行「vk 失败不回退直接抛错」口径）；调用方也可先拿到对象再按需配置。`detail::create_vk_context_instance()` 以「声明在本头、实现在 `src/rhi_vulkan`」的转发方式落地，保持本头不含 Vulkan SDK 头的不变量。

**Q：为什么特性表骨架期全 false 而不是预填 vk 能力？**
A：注册≠可用，未实现的能力不得虚报（C14 要求 `supports_feature` 与 `vkPhysicalDeviceFeatures` 一致）；T4 起按设备查询结果诚实填充。

**Q：开关 ON 但没装 Vulkan SDK 会怎样？**
A：`find_package(Vulkan)` 失败 ⇒ 不定义宏、不建目标、日志打印「Vulkan 未找到…跳过」，构建照常（C8 依赖缺失自动跳过）。

## 待确认清单

- ~~`vk_features` 字段集为 T3 骨架初稿~~——T4 已按 `vkGetPhysicalDeviceFeatures2` + 设备扩展枚举逐字段落地（口径表见 [vk_utils](vk_utils.md) §5.4；`compute_shader`/`uniform_buffer`/`shader_storage_buffer` 为 Vulkan 核心保证无 feature bit，恒 true），`test_rhi_vk_device_info` 以独立重查三方断言。
- 回退策略（已注册 vk 创建失败是否回退）按 C9 在 T10 验收前评审，本手册 5.2 节届时更新。
