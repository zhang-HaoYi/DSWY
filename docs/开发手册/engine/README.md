# engine 分支开发手册

> 适用范围：My_lib/include/engine/ + src/engine/（r1 坐标层 header-only；r2 上下文宿主层起建静态库 target `mylib_engine`）
> 模块总数：2 个头文件（coordinate.h / context_host.h）、2 本模块手册，承担世界坐标、旋转与裁剪空间深度口径的统一约定，以及 RHI 上下文物理共享的宿主与透明接入。
> 手册拆分方案：手册树与 include/engine/ 目录同构，一个头文件对应一本同名 .md，导航见 §2.3。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 文件引入方式](#3-文件引入方式)
- [4 公共约定](#4-公共约定)
- [5 最小开始](#5-最小开始)
- [6 模块分工速查](#6-模块分工速查)
- [7 依赖与平台](#7-依赖与平台)
- [8 手册使用建议](#8-手册使用建议)

## 1 这个分支是什么

engine 分支是游戏引擎基建的坐标与变换口径层，把散落在各模块的坐标约定收敛到一处；r2 起追加上下文宿主层（物理共享与透明接入）：

1. 世界坐标轴向：右手系，`+X` 向右、`+Y` 向上、`+Z` 朝屏幕外，单位米。
2. 旋转口径：正方向按右手定则，欧拉角顺序固定 YXZ，换算只走 `euler_yxz_to_matrix`。
3. 裁剪空间深度口径：OpenGL 系 `[-1, +1]`、DX12 系 `[0, +1]`，差异收敛在投影矩阵深度行与一个换算函数里。
4. 逆变换与拾取：窗口深度到 NDC 的换算、NDC 到世界坐标、屏幕像素到世界射线。
5. 上下文物理共享（r2）：多逻辑上下文归并到一份物理 GPU 资源（GL share group / DX12 单 device 按 LUID 归并），入口唯一为 `engine::core::contextHost`，经 `rhi/context.h` 提供器槽**透明接入**（外部创建路径一行不改）。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 口径唯一 | 轴向、欧拉顺序、深度范围以 include/engine/core/coordinate.h 为唯一权威，其他模块引用，不各自定义 |
| 禁用全局宏 | 禁止 GLM_FORCE_DEPTH_ZERO_TO_ONE、GLM_FORCE_LEFT_HANDED 一类改口径的宏，它们污染所有包含 glm 的编译单元 |
| 单位 | 世界单位米；角度接口在调用处注明度/弧度，内部计算一律弧度 |
| header-only（仅 r1） | coordinate.h 全部实现内联、无运行时状态；r2 的 context_host 有物理池全局状态，收敛为静态库 `mylib_engine`（暴露头仍为 include/engine/core/context_host.h） |
| 目录同构 | 手册树镜像 include/engine/，子目录手册进同名子目录 |
| 路径自仓库根 | 手册内路径写作 include/engine/... 形式 |
| 透明接入 + 可回滚 | 上下文归并只经宿主提供器（rhi 工厂 4 行空判钩子），槽未激活 = 旧路径逐位一致；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0` |

## 2 文件清单与归属

### 2.1 对外头文件

core/（include/engine/core/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| core/coordinate.h | [core/coordinate.md](core/coordinate.md) | 世界坐标、旋转、裁剪空间深度口径的唯一权威，含投影/视图矩阵与屏幕拾取换算 |
| core/context_host.h | [core/context_host.md](core/context_host.md) | RHI 上下文宿主 `engine::core::contextHost`：物理上下文池、逻辑引用计数、透明接入开关、GL 线程纪律 |

分支内没有散落的根层头文件，也没有聚合入口头文件。

### 2.2 实现与构建

| 相对路径 | 性质 | 说明 |
|---|---|---|
| src/engine/context_host.cpp | r2 实现 | 宿主门面实现（物理池、宿主上下文类、提供器 `host_provide`、共存/违规计数），编译进静态库 `mylib_engine` |
| src/engine/CMakeLists.txt | 构建脚本 | `mylib_add_library(NAME engine ... DEPENDS rhi message)`；按符号面补链口径逐个补链已存在的 rhi 后端，`glfw3` 找到才定义 `USE_GLFW`（与 `mylib_rhi_opengl` 条件严格一致） |
| tests/engine/CMakeLists.txt | 衍生构建脚本 | find_package(glm CONFIG)，建 test_coordinate 测试目标并 add_test；glm 缺失时告警跳过，不阻断全仓配置。r2 另建 test_context_spike（原始 API 探针）与 test_context_host（按符号面补链全部已构建后端） |
| tests/engine/test_coordinate.cpp | 衍生验收测试 | 5 组验收项：叉积口径、两后端投影与 glm 对照、投影往返、相机默认轴、rhi 场景层符合性 |
| tests/engine/test_context_spike.cpp | r2 实测探针 | 5 用例：GL 独立不共享 / share group 共享 / 线程独占；DX12 双 device 同适配器 / 单 device 双交换链 |
| tests/engine/test_context_host.cpp | r2 验收测试 | 9 用例：DX12/GL 归并、引用计数与乱序析构、并发提交压测、回滚两态与环境变量回滚、GL 线程独占、槽并发回归、DX12 双交换链工厂补齐 |

r1 坐标层仍为 header-only（不建 target、编译不产生链接产物）；r2 起本分支产出静态库 `mylib_engine`。

### 2.3 本手册文件

| 相对链接 | 内容 |
|---|---|
| [README.md](README.md) | 分支总览、公共约定与最小开始 |
| [core/coordinate.md](core/coordinate.md) | coordinate.h 全部类型与 API |
| [core/context_host.md](core/context_host.md) | contextHost 全部 API、透明接入与回滚、GL 线程与共存约束、spike 实测结论、测试清单 |

## 3 文件引入方式

头文件内部相对引入：

```text
coordinate.h
├── glm/glm.hpp → glm::vec3 / glm::vec4 / glm::mat4 基础类型
├── glm/gtc/matrix_transform.hpp → glm::rotate（euler_yxz_to_matrix 使用）
└── <cmath> → std::tan（perspective 使用）

context_host.h
├── mylib/result.hpp → mylib::result（activate / deactivate / release_gl_claim）
├── <cstdint> / <cstddef> → uint64_t / size_t（查询谓词）
└── namespace rhi { class context; } → 前置声明（指针参数）
```

用户侧只需一行：

```cpp
#include <engine/core/coordinate.h>   // r1 坐标层（header-only）
#include <engine/core/context_host.h> // r2 上下文宿主层（需链接 mylib_engine）
```

## 4 公共约定

以下约定定义位置为 include/engine/core/coordinate.h（4.1–4.4）与 include/engine/core/context_host.h（4.5），细节与推导分别见 [core/coordinate.md](core/coordinate.md) 与 [core/context_host.md](core/context_host.md)。

### 4.1 坐标系与单位

| 取值 | 含义 |
|---|---|
| `kUpAxis = (0, 1, 0)` | 世界上方向，重力反方向 |
| `kForwardAxis = (0, 0, -1)` | 相机/物体默认前向，面向屏幕内 |
| `kRightAxis = (1, 0, 0)` | 世界右方向，`kRightAxis × kUpAxis = +Z` |
| 单位米 | 世界坐标一律米 |

### 4.2 旋转

| 取值 | 含义 |
|---|---|
| 正方向 | 右手定则，从轴正方向看向原点逆时针为正 |
| 欧拉角顺序 | YXZ 内禀：`R = R_y(yaw) · R_x(pitch) · R_z(roll)` |
| 角度单位 | `yaw` / `pitch` / `roll` 为弧度 |
| 相机语义 | 正偏航把朝 `-Z` 的视线转向 `-X`，正俯仰向上看 |

### 4.3 裁剪空间深度

| `clip_space` | NDC z | 窗口深度 0 / 1 | 状态 |
|---|---|---|---|
| `opengl` | `[-1, +1]` | -1 / +1 | 启用，与 glm 默认一致 |
| `directx12` | `[0, +1]` | 0 / 1 | 启用 |
| Vulkan | `[0, +1]`，NDC y 向下 | 0 / 1 | 预留未启用，接入时新增枚举值 |

投影与反投影函数必须显式传入 `cs`，没有默认值。

### 4.4 屏幕与视口口径

| 取值 | 含义 |
|---|---|
| 屏幕原点 | 左上 |
| 屏幕 y | 向下，与窗口系统和 sw_framebuffer 像素口径一致 |
| 视口 | `(x, y, width, height)`，与屏幕像素同口径，全屏视口 `(0, 0, w, h)` |
| GL 窗口坐标 | 原点左下、y 向上，传入拾取函数前翻转 `y' = fb_height - 1 - y` |

### 4.5 上下文宿主（r2）

| 约定 | 说明 |
|---|---|
| 透明接入 | 外部创建路径（`rhi::create_context` / `context_factory::create`）一行不改；归并只经宿主提供的 `context_provider` 槽 |
| 默认未激活 | 未 `activate()` = 旧路径逐位一致；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0/off/false/no` 拒绝激活 |
| 物理共享 | GL 同适配器单 share group；DX12 按 `GetAdapterLuid` 归并单 device；物理条目按引用计数在最后一个逻辑上下文析构时销毁 |
| GL 线程独占 | 一个 GL 上下文同一时刻只绑一个线程；他线程抢占被拒并计数，交接走 `release_gl_claim()` |
| GL 共存约束 | 宿主激活期禁建/销毁未走宿主的无窗口 GL 上下文（旧路径析构 `glfwTerminate` 连坐销毁 share group），须错峰在 `activate()` 之前或 `deactivate()` 之后 |

## 5 最小开始

### 5.1 构建与链接

r1 坐标层是 header-only，把 include/ 与 glm 的头文件路径放进编译器可见范围即可，不需要链接任何 engine 库目标。CMake 里的写法（与 tests/engine/CMakeLists.txt 一致）：

```cmake
find_package(glm CONFIG REQUIRED)
add_executable(demo demo.cpp)
target_link_libraries(demo PRIVATE glm::glm)   # 拿 glm 的 include 路径
target_include_directories(demo PRIVATE <仓库根>/include)
```

r2 上下文宿主层有物理池全局状态，编译在静态库 `mylib_engine` 内，使用方需链接该 target（连带 rhi / message 与已构建后端）：

```cmake
target_link_libraries(demo PRIVATE mylib_engine)
```

编译标准 C++20（仓库变量 MYLIB_CXX_STANDARD）；coordinate.h 自身至少要求 C++17。glm 由 vcpkg 提供，缺失时 tests/engine 会告警并跳过测试配置（不影响 r2 目标）。

### 5.2 最小示例

```cpp
#include <engine/core/coordinate.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

int main() {
    using engine::core::clip_space;

    // ① 同一组相机参数，分别按 opengl / directx12 建投影
    const glm::mat4 proj_gl =
        engine::core::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f,
                                  clip_space::opengl);
    const glm::mat4 proj_dx =
        engine::core::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f,
                                  clip_space::directx12);

    // ② 相机站在 (0, 0, 5) 朝原点看
    const glm::mat4 view = engine::core::look_at(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f));

    // ③ 同一个世界点，两后端下的 NDC 深度不同
    const glm::vec4 v{0.0f, 0.0f, 0.0f, 1.0f};
    const glm::vec4 clip_gl = proj_gl * view * v;
    const glm::vec4 clip_dx = proj_dx * view * v;
    std::cout << "opengl ndc.z    = " << clip_gl.z / clip_gl.w << "\n";
    std::cout << "directx12 ndc.z = " << clip_dx.z / clip_dx.w << "\n";
    std::cout << "clip.w > 0      = " << (clip_gl.w > 0.0f ? "true" : "false") << "\n";
    return 0;
}
```

预期输出（已编译运行）：

```text
opengl ndc.z    = 0.961962
directx12 ndc.z = 0.980981
clip.w > 0      = true
```

### 5.3 易错点

> ⚠️ 不要用 GLM_FORCE_DEPTH_ZERO_TO_ONE 之类宏改深度口径，改用 `perspective(..., clip_space::directx12)`。

> ⚠️ 全部函数不校验参数、不返回错误码、不抛异常。`znear ≤ 0`、`aspect = 0`、`eye == target` 一类输入直接产出 inf / NaN，前置条件在调用处保证。

> ⚠️ GL 后端的窗口坐标原点在左下，传给 `unproject_screen` / `screen_to_ray` 前翻转 y：`y' = fb_height - 1 - y`。

> ⚠️ 欧拉角到矩阵的换算只走 `euler_yxz_to_matrix`，业务代码散写 `glm::rotate` 连乘会丢掉 YXZ 顺序约束。

> ⚠️ 宿主激活期间禁止创建/销毁未走宿主的无窗口 GL 上下文（旧路径 `gl_context` 析构会 `glfwTerminate()` 连坐销毁宿主 share group 全部窗口），须错峰在 `activate()` 之前或 `deactivate()` 之后；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0`。

## 6 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 轴向常量 | core/coordinate.h | `kUpAxis` / `kForwardAxis` / `kRightAxis` | [core/coordinate.md §3.1](core/coordinate.md) |
| 透视投影 | core/coordinate.h | `perspective` | [core/coordinate.md §4.1.1](core/coordinate.md) |
| 正交投影 | core/coordinate.h | `ortho` | [core/coordinate.md §4.1.2](core/coordinate.md) |
| 相机视图矩阵 | core/coordinate.h | `look_at` | [core/coordinate.md §4.2.1](core/coordinate.md) |
| 欧拉角换算 | core/coordinate.h | `euler_yxz_to_matrix` | [core/coordinate.md §4.2.2](core/coordinate.md) |
| 窗口深度换算 | core/coordinate.h | `ndc_z_from_window_depth` | [core/coordinate.md §4.3.1](core/coordinate.md) |
| NDC / 屏幕反投影 | core/coordinate.h | `unproject` / `unproject_screen` | [core/coordinate.md §4.3.2](core/coordinate.md) |
| 屏幕拾取射线 | core/coordinate.h | `screen_to_ray` | [core/coordinate.md §4.3.4](core/coordinate.md) |
| 宿主激活 / 回滚 | core/context_host.h | `activate` / `deactivate` / `is_active` | [core/context_host.md §4.1](core/context_host.md) |
| 归并记账查询 | core/context_host.h | `logical_count` / `physical_count` / `physical_id_of` / `is_hosted` / `ref_count_of` | [core/context_host.md §4.2](core/context_host.md) |
| GL 线程纪律 | core/context_host.h | `is_thread_owner` / `gl_thread_violation_count` / `release_gl_claim` | [core/context_host.md §4.3](core/context_host.md) |
| 共存观测 | core/context_host.h | `coexist_warning_count` | [core/context_host.md §4.4](core/context_host.md) |

## 7 依赖与平台

依赖树：

```text
使用方源码
├── include/engine/core/coordinate.h        （r1，header-only）
│   ├── glm（vec3 / vec4 / mat4 / rotate）
│   └── <cmath>（std::tan）
└── include/engine/core/context_host.h      （r2，需链接 mylib_engine）
    ├── mylib/result.hpp
    ├── rhi（context.h 提供器槽 / backend_registry / 具体后端上下文）
    ├── message（_inf / _war 日志）
    └── GLFW + GL/D3D12（经 rhi 后端，USE_GLFW / MYLIB_RHI_HAS_* 门控）
```

坐标层没有平台专属头文件，没有 `#ifdef` 平台分支，后端差异全部走 `clip_space` 参数；r2 宿主实现（src/engine/context_host.cpp）按构建条件分支（`MYLIB_RHI_HAS_OPENGL`/`MYLIB_RHI_HAS_DX12`/`USE_GLFW`，条件与 rhi 后端目标存在性严格一致）。

| 后端 | NDC z | NDC y | 实现方式 |
|---|---|---|---|
| OpenGL 系 | `[-1, +1]` | 向上 | `perspective` / `ortho` 的 `opengl` 分支，深度换算 `2d - 1` |
| DirectX12 系 | `[0, +1]` | 向上 | 对应 `directx12` 分支，深度换算 `d` |
| Vulkan（预留） | `[0, +1]` | 向下 | 未启用；接入时新增枚举值，在矩阵里做 Y 翻转或负视口，不得复用 `directx12` |

宿主侧后端差异：GL 归并到同适配器 share group、DX12 归并到同 LUID 单 device（判据 `GetAdapterLuid`）；宿主不接管的后端（vulkan/webui/未构建后端）经提供器回退 registry 旧路径。

## 8 手册使用建议

1. 第一次接入看本页 §4 公共约定和 §5 最小开始，先把坐标与深度口径对上。
2. 查参数、返回值与边界行为看 [core/coordinate.md](core/coordinate.md) 的 §4 API 参考和 §5.5 边界行为。
3. 排查深度、拾取或旋转方向不对，看 [core/coordinate.md](core/coordinate.md) 的 §5.1 深度口径对照、§5.3 旋转语义与 §8 常见问题。
4. 接入/排查上下文物理共享看 [core/context_host.md](core/context_host.md)：透明接入与回滚三态见 §5.1，GL 线程独占与共存约束见 §5.3/§5.4，spike 实测依据见 §6，验收覆盖见 §7，常见问题见 §8。
