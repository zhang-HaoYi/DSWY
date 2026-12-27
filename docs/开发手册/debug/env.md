# env 统一环境变量解析

> 适用范围：`include/debug/env.hpp`（header-only，零链接依赖）。职责：收编 rhi 侧四份布尔解析、vk 原始值读取、runtime 归一化读取六份平行实现，向全仓提供唯一 env 解析入口 `dswy::debug::env_on`（`mylib::debug` 旧命名空间由别名区转发）。交叉链接：[README.md](./README.md)、[debug.md](./debug.md)、[rhi/debug 统一映射表](../rhi/debug/README.md)。路径自仓库根相对。

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [易错点](#6-易错点)
7. [最小示例](#7-最小示例)

## 1 模块定位

历史上六份 env 解析各自实现，真值表与求值时机不一致：rhi 侧四份只认首字符 `1`；vk 侧读原始串；runtime 侧做去空白加小写后自行比较。T3 把它们收敛到本头一个入口，调用点只保留语义，不再复制解析逻辑。

| 旧实现（已移除） | 所在位置 | 收敛后调用 |
|---|---|---|
| rhi 侧四份布尔解析 | compute_shader.h / dx12_command.h / gl_command.h / fp16_env.h | `dswy::debug::env_on(name)` |
| vk 原始值读取 | vulkan/vk_utils.h | `dswy::debug::env_on(name, out)` |
| runtime 归一化读取 | src/runtime/thread_pool.cpp | `dswy::debug::env_canonical(name)` |

## 2 引入方式与依赖

```cpp
#include <debug/env.hpp>
```

仅依赖 `<algorithm>`、`<cctype>`、`<cstdlib>`、`<string>`；全部函数为 inline，不产生链接依赖，可直接在任意头中包含。

## 3 类型定义

无自有类型。

## 4 API 参考

| 符号 | 签名 | 语义 |
|---|---|---|
| `env_on` | `bool(const char* name)` | 统一真值判定 |
| `env_on` | `bool(const char* name, std::string& out)` | 原始值读取，供路径类 env |
| `env_canonical` | `std::string(const char* name)` | 去首尾空白并转小写后的值 |
| `detail::canonical_value` | `std::string(const char* raw)` | 规范化内部实现，不改动入参 |

## 5 行为详解

### 5.1 统一真值表

| 取值（大小写不敏感、去首尾空白） | 结果 |
|---|---|
| `1`、`on`、`enable`、`true`、`yes` | 真 |
| `0`、`off`、`disable`、`false`、`no` | 假 |
| 未设置、空串、其它值（如 `10`） | 假 |

### 5.2 求值时机

每次调用即时读取进程环境。进程级开关在静态初始化期调用一次并缓存到 bool 变量，此后运行期改环境变量不影响该变量（与旧实现一致）；需要运行期重新求值的场景（如日志级别）显式调用刷新函数。

### 5.3 原始值读取

`VK_LAYER_PATH` 一类路径 env 不做大小写折叠，走双参 `env_on(name, out)`：已设置且非空返回 true 并写入 out，未设置或空值返回 false 且 out 不变。

### 5.4 CV 诊断环境键

| 规范键 | 旧键回退 | 读取点 | 说明 |
|---|---|---|---|
| `DSWY_CENSUS_DIAG` | `MYLIB_CENSUS_DIAG` | `src/CV/camera/stereo_camera.cpp` | 首个字符为 `1` 打开 Census 诊断 |
| `DSWY_CENSUS_DIAG_EVERY` | `MYLIB_CENSUS_DIAG_EVERY` | `src/CV/camera/stereo_camera.cpp` | 打点间隔，正整数 N，默认 30 |
| `DSWY_SCREENSHOT_TEST_OUTPUT` | `MYLIB_SCREENSHOT_TEST_OUTPUT` | `tests/cv/capture/test_cv_screenshot.cpp` | 截图测试产物目录（CTest 下发） |

三个键在 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake` 统合登记；读取经本头 `env_on`，规范键未设置或为空时自动回退同名 `MYLIB_` 旧键。

## 6 易错点

- `10` 不再按首字符判真：旧 `fp16_env_on` 的首字符口径已废除，测试按统一真值表断言其为假。
- 路径类 env 不要用 `env_canonical`：会把盘符和大小写折叠破坏路径。
- 运行期改环境变量后，静态初始化的 bool 开关不会自动跟随；这是刻意的求值时机约定。

## 7 最小示例

```cpp
#include <debug/env.hpp>
#include <string>

bool legacy = dswy::debug::env_on("RHI_FP16_LEGACY_FP32");
std::string layer_path;
if (dswy::debug::env_on("VK_LAYER_PATH", layer_path)) {
    // 使用原始路径值
}
```

验收测试：[test_env_primitives.cpp](../../tests/debug/test_env_primitives.cpp)。
