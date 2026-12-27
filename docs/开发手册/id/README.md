# id 分支开发手册

> 适用范围：My_lib/include/id/ + My_lib/src/id/（UID 分配与复用、sk-32 安全随机 token；当前公开头文件仅 [include/id/uid.hpp](../../../include/id/uid.hpp)，[src/id/window_id.cpp](../../../src/id/window_id.cpp) 为 UI 侧 window_id 的实现 TU）
> 模块文件路径：include/id/uid.hpp、src/id/uid.cpp、src/id/window_id.cpp、src/id/CMakeLists.txt、tests/id/CMakeLists.txt、tests/id/test_id.cpp（路径一律自仓库根写作）
> 职责：为 UUID 字符串分配唯一的 `long long` 数值 ID，支持引用计数与释放后数值 ID 复用；提供 sk-32 安全随机 token 的生成、纯格式校验与恒定时间比较。
> 交叉链接：分册 [uid.md](uid.md)；头文件目录历史说明 [include/id/README.md](../../../include/id/README.md)；样式母本 [docs/开发手册/engine/README.md](../engine/README.md)；近邻样例 [docs/开发手册/file/README.md](../file/README.md)；编写规范 [STANDARDS.md](../../../STANDARDS.md)。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 分册索引](#3-分册索引)
- [4 公共约定](#4-公共约定)
- [5 最小开始](#5-最小开始)
- [6 构建与测试](#6-构建与测试)
- [7 依赖与平台](#7-依赖与平台)
- [8 易错点](#8-易错点)

## 1 这个分支是什么

id 分支提供进程内的「UUID 字符串 ↔ 数值 ID」映射与 sk-32 安全随机 token 能力，全部对外声明集中在 `namespace uid`：

1. 数值 ID 分配：`uid_manager` 单例为每个 UUID 字符串分配一个 `long long` 数值 ID；同 UUID 共享同一数值 ID 并按引用计数管理。
2. ID 复用：最后一个引用释放后，数值 ID 回到空闲集合 `free_uids`，后续新 UUID 优先取用最小空闲值，不无限单调递增。
3. 线程安全：`uid_manager::get_uid` 与 `uid_manager::delete_uid` 全程互斥锁保护；单例以函数局部静态变量实现线程安全初始化。
4. sk-32 安全随机 token：CSPRNG 取熵生成固定前缀 `sk-` + 32 位可打印字符（总长 35），附纯格式校验 `is_valid_sk_token` 与恒定时间比较 `sk_token_equal`。
5. 实现归属边界：`src/id/window_id.cpp` 实现的是 `ui::window_id`（声明在 `include/UI/Window/window_id.h`），内部复用 `uid::UID` 并随 `dswy_id` 编入；它不是 id 分支的对外头文件，不另立 id 分册。

本分支与源码同轮口径：

| 约定 | 说明 |
|---|---|
| 命名空间 | 保持 `uid::`（UID / uid_manager / sk token 三函数）与 `ui::`（window_id）；未迁移命名空间，无 `dswy::` 新命名空间 |
| 导出宏 | `DSWY_API` 为规范导出宏，定义于 [include/config.hpp](../../../include/config.hpp)（保留 `MYLIB_API` 兼容别名）；静态构建由 `DSWY_STATIC` / `MYLIB_STATIC` 判定，导出方向由 `DSWY_EXPORTS` / `MYLIB_EXPORTS` 判定 |
| 路径写法 | 手册中一律自仓库根写作 include/...、src/...、tests/...；相对链接指向实际存在的文件 |
| 手册树 | 镜像源码树：一个对外头文件对应一本同名 .md；本分支当前 1 个对外头文件 ⇒ 1 本分册 |

## 2 文件清单与归属

### 2.1 对外头文件

| 相对路径（自仓库根） | 归属模块 | 作用 | 手册 |
|---|---|---|---|
| [include/id/uid.hpp](../../../include/id/uid.hpp) | uid | `uid_basic`、`uid_manager`、`UID`、sk-32 规格常量（`kSkTokenPrintableLen` / `kSkTokenTotalLen`）与三函数声明 | [uid.md](uid.md) |

> [include/id/README.md](../../../include/id/README.md) 为头文件目录内的历史说明文件，本手册树（docs/开发手册/id/）为准；其规格口径与本页一致（token 总长 35 = 3 + 32）。

### 2.2 实现与构建

| 相对路径（自仓库根） | 性质 | 说明 |
|---|---|---|
| [src/id/uid.cpp](../../../src/id/uid.cpp) | uid 实现 | 单例 `uid_manager`、引用计数与空闲 ID 复用、`UID` 全部方法、sk-32 token 生成/格式校验/恒定时间比较；含 `static_assert(kSkTokenPrintableLen + 3 == kSkTokenTotalLen)` |
| [src/id/window_id.cpp](../../../src/id/window_id.cpp) | UI 侧实现 TU | `ui::window_id` 实现，声明在 `include/UI/Window/window_id.h`，内部持有 `uid::UID`；随 `dswy_id` 编入 |
| [src/id/CMakeLists.txt](../../../src/id/CMakeLists.txt) | 构建脚本 | 定义 `dswy_id`（源 `uid.cpp` + `window_id.cpp`）与别名 `mylib_id`；引入 `cmake/DSWYDebugConfig.cmake`；PUBLIC 链接 `dswy_message` |
| [tests/id/CMakeLists.txt](../../../tests/id/CMakeLists.txt) | 测试构建脚本 | 设置 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 到 `build/tests/$<CONFIG>/id`，以 `dswy_add_simple_test(test_id id debug_test)` 注册唯一测试目标 |
| [tests/id/test_id.cpp](../../../tests/id/test_id.cpp) | 验收测试 | 9 个 `debug::test` 用例，覆盖 UID 分配/复用/并发与 sk-32 token |

### 2.3 本手册文件

| 相对链接 | 内容 |
|---|---|
| [README.md](README.md) | 分支总览：公共约定、分册索引、最小开始、构建与测试、依赖与平台、易错点 |
| [uid.md](uid.md) | `include/id/uid.hpp` 全接口表、线程安全与 ID 复用口径、最小示例、9 用例验收清单 |

## 3 分册索引

| 分册 | 对应头文件 | 覆盖内容 | 验收测试 |
|---|---|---|---|
| [uid.md](uid.md) | `include/id/uid.hpp` | `uid_basic` / `uid_manager` / `UID` / `kSkTokenPrintableLen` / `kSkTokenTotalLen` / `generate_sk_token` / `is_valid_sk_token` / `sk_token_equal` | [tests/id/test_id.cpp](../../../tests/id/test_id.cpp)（9 个 `debug::test` 用例） |

当前 id 分支仅 1 个对外头文件，故分册索引为 1 项；`src/id/window_id.cpp` 的声明位于 `include/UI/Window/window_id.h`，归属 ui 分支。

## 4 公共约定

| 约定 | 口径 |
|---|---|
| 命名空间 | `uid::` 为 id 分支对外命名空间；`ui::window_id` 为 UI 侧封装，未做命名空间迁移 |
| 导出宏边界 | `DSWY_API` 由 `include/config.hpp` 定义，消费 `DSWY_STATIC` / `MYLIB_STATIC` 与 `DSWY_EXPORTS` / `MYLIB_EXPORTS`；`MYLIB_API` 作为向后兼容别名保留，未迁移 `uid::` / `ui::` 命名空间 |
| 数值 ID | `long long`，从 0 起分配；释放后进入 `std::set<long long> free_uids`，按最小空闲值复用 |
| 引用计数 | `uid_basic::num`；同 UUID 构造/复制/赋值加计数，析构/重设减计数；归零才回收并释放数值 ID |
| sk-32 规格 | 总长 35 = 固定小写前缀 `sk-`（下标 0..2）+ 32 个 0x21-0x7E 可打印字符（下标 3..34）；常量规范名 `kSkTokenPrintableLen` / `kSkTokenTotalLen`（历史名 `sk_token_printable_len` / `sk_token_total_len` 为兼容别名）；大小写敏感，不做归一化 |
| 日志 | 实现侧经 `message/print.hpp` 输出 `MES::_log` / `MES::_war`，故频繁 UID 变更会产生日志量；`dswy_id` PUBLIC 链接 `dswy_message` |

## 5 最小开始

### 5.1 构建与链接

`src/id/CMakeLists.txt` 定义库目标 `dswy_id`（库类型随 `DSWY_BUILD_SHARED`，缺省静态），以 `PUBLIC` 导出 `include/` 头路径并 `PUBLIC` 链接 `dswy_message`。消费方只需链接一次：

```cmake
add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE dswy_id)
```

编译标准 C++20（仓库变量 `DSWY_CXX_STANDARD`）。实现侧 `PRIVATE` 定义 `DSWY_ID_COMPILE_DEFS`（`DSWY_EXPORTS` 规范名 + `MYLIB_EXPORTS` 兼容），消费方无需额外宏；`DSWY_API` 定义于 `include/config.hpp`（兼容别名 `MYLIB_API`）。构建脚本采用三段结构，统合入口为 [cmake/DSWYDebugConfig.cmake](../../../cmake/DSWYDebugConfig.cmake)，C++ 侧条件变量见 [include/debug/debug_config.hpp](../../../include/debug/debug_config.hpp)。

### 5.2 最小示例

```cpp
#include "id/uid.hpp"
#include <iostream>
#include <string>

int main() {
    uid::UID a("player_001");
    uid::UID b("player_001");
    uid::UID c("player_002");

    std::cout << "same_uuid_same_uid: " << (a == b ? "true" : "false") << "\n";
    std::cout << "same_uuid_equal_num: " << (a.get_uid() == b.get_uid() ? "true" : "false") << "\n";
    std::cout << "a_lt_c_by_uuid: " << (a < c ? "true" : "false") << "\n";
    std::cout << "uuid: " << a.get_uuid() << "\n";

    const std::string token = uid::generate_sk_token();
    std::cout << "token_len: " << token.size() << "\n";
    std::cout << "token_valid: " << (uid::is_valid_sk_token(token) ? "true" : "false") << "\n";
    std::cout << "token_equal: " << (uid::sk_token_equal(token, token) ? "true" : "false") << "\n";
    return 0;
}
```

预期输出（熵源正常时；`sk_token_equal` 与 `is_valid_sk_token` 的布尔值固定，token 内容随机故不打印）：

```text
same_uuid_same_uid: true
same_uuid_equal_num: true
a_lt_c_by_uuid: true
uuid: player_001
token_len: 35
token_valid: true
token_equal: true
```

完整接口与另一版示例见 [uid.md](uid.md)。

### 5.3 易错点速览

> 先看 §8 易错点：数值 ID 会在释放后被复用、`operator<` 按 UUID 而非数值排序、同一 `UID` 实例无锁、token 熵源失败返回空串、`DSWY_API` 为规范导出宏（`MYLIB_API` 兼容别名），`MYLIB_EXPORTS` 与 `MYLIB_STATIC` 兼容保留。

## 6 构建与测试

| 项 | 口径 |
|---|---|
| 库目标 | `dswy_id`（`src/id/CMakeLists.txt`，源 `uid.cpp` + `window_id.cpp`） |
| 统合入口 | [cmake/DSWYDebugConfig.cmake](../../../cmake/DSWYDebugConfig.cmake)（三段结构：CMake 变量声明区 → 变量别名向后兼容区 → 正文要求合规区）；C++ 侧条件变量见 [include/debug/debug_config.hpp](../../../include/debug/debug_config.hpp) |
| 编译定义兼容 | `DSWY_ID_COMPILE_DEFS` = `DSWY_EXPORTS`（规范名）+ `MYLIB_EXPORTS`（兼容），`PRIVATE` 施加于 `dswy_id`；`MYLIB_ID_COMPILE_DEFS` 为 `DSWY_ID_COMPILE_DEFS` 的向后兼容别名；`include/config.hpp` 同时消费 `DSWY_EXPORTS` 与 `MYLIB_EXPORTS`（静态构建看 `DSWY_STATIC` / `MYLIB_STATIC`），两者兼容保留 |
| 导出宏 | `DSWY_API` 定义于 `include/config.hpp`（`MYLIB_API` 为向后兼容别名）；命名空间保持 `uid::` / `ui::`，正文无 `mylib::` 符号 |
| 目标属性 | `PUBLIC` 头路径 `include/`、`PUBLIC` 链接 `dswy_message`；`POSITION_INDEPENDENT_CODE ON`、`CXX_VISIBILITY_PRESET hidden`、`VISIBILITY_INLINES_HIDDEN ON` |
| 测试目标 | `test_id`（`tests/id/CMakeLists.txt` 中 `dswy_add_simple_test(test_id id debug_test)`）——**唯一单测兼 id 模块总编译目标**；不存在 `test_uid` / `test_core` |
| 测试框架 | `debug/test.hpp`；`debug::test::init(&argc, argv)` 取 runner_config，`debug::test::run_all_tests(config)` 执行；退出码 0 = 全过，1 = 存在失败或崩溃 |
| 用例数 | 9 个 `debug::test` 用例（清单见 [uid.md §7](uid.md) 与 [tests/id/test_id.cpp](../../../tests/id/test_id.cpp)） |
| 输出路径 | `build/tests/<配置>/id/test_id.exe`（Windows；`tests/id/CMakeLists.txt` 固定 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 到 `build/tests/$<CONFIG>/id`） |

## 7 依赖与平台

依赖树：

```text
使用方源码
├── include/id/uid.hpp
│   ├── ../config.hpp  → DSWY_API 导出宏（MYLIB_API 兼容别名）、平台宏
│   └── <string> <cstdint> <cstddef> <set> <unordered_map> <mutex> <ostream>
├── src/id/uid.cpp
│   ├── id/uid.hpp + message/print.hpp（MES::_log / MES::_war 日志）
│   ├── <chrono> <random>（std::random_device 兜底熵源）
│   └── Windows：windows.h + bcrypt.h（BCryptGenRandom；MSVC 以 #pragma comment(lib, "bcrypt.lib") 引入）
└── src/id/window_id.cpp
    └── UI/Window/window_id.h（ui::window_id，内部持有 uid::UID）
```

`dswy_id` 的链接依赖为 `PUBLIC dswy_message`，无 SDL2 / GUI / GPU 门禁，纯 CPU 路径。

| 平台 | CSPRNG 首选 | 兜底熵源 | 链接说明 |
|---|---|---|---|
| Windows | `BCryptGenRandom(nullptr, buf, len, BCRYPT_USE_SYSTEM_PREFERRED_RNG)` | `thread_local std::random_device` | MSVC 下 `#pragma comment(lib, "bcrypt.lib")` 自动引入，无需改 CMakeLists |
| Linux / macOS | 无平台 CSPRNG 分支，直接用 `std::random_device`（常见实现读 /dev/urandom，但 C++ 标准不保证 CSPRNG） | 同左 | 无额外库依赖 |

## 8 易错点

> ⚠️ 导出宏与命名空间现状：`DSWY_API` 定义于 `include/config.hpp`，`MYLIB_API` 为其向后兼容别名；`DSWY_ID_COMPILE_DEFS` 同时登记 `DSWY_EXPORTS`（规范）与 `MYLIB_EXPORTS`（兼容）；命名空间保持 `uid::` / `ui::`，正文无 `mylib::` 符号。

> ⚠️ `DSWY_ID_COMPILE_DEFS` 与 `MYLIB_ID_COMPILE_DEFS` 同值兼容；`test_id` 是唯一单测兼模块总编译目标，不存在 `test_uid` / `test_core`，新增用例请直接追加到 `tests/id/test_id.cpp`。

> ⚠️ `uid::UID` 默认构造使用特殊 UUID `"empty"`，并非空指针；`get_uid()` 返回 -1 仅发生在 `basic_uid == nullptr`，正常公开 API 路径下不会触发。

> ⚠️ 数值 ID 不是永久唯一句柄：相同 UUID 共享同一 `uid_basic` 与数值 ID；最后一个 `UID` 析构后，数值 ID 进入 `free_uids` 并被后续新 UUID 按最小空闲值复用。跨生命周期缓存数值 ID 会指向别的 UUID。

> ⚠️ 比较口径不对称：`operator==(const UID&)` 按数值 `uid` 比较，`operator==(const std::string&)` 与 `operator<(const UID&)` 按 `uuid` 字符串比较；`a < c` 是字典序而非数值序。

> ⚠️ `UID::operator=` 两个重载均返回 `void`，不支持链式赋值；`generate()` 用系统时钟滴答数作 UUID，同一时钟滴答内连续调用可能得到相同 UUID（`tests/id/test_id.cpp` 用 2ms 睡眠规避）。

> ⚠️ 线程安全粒度是 `uid_manager` 内部互斥锁：不同 `UID` 对象可并发构造/复制/读取/析构；但同一个 `UID` 实例的 `set` / `generate` / 赋值 / 析构无锁，需调用方串行。

> ⚠️ sk-32 token 总长 `35 = sk-` + 32 位随机体，大小写敏感；`src/id/uid.cpp` 的 `static_assert(kSkTokenPrintableLen + 3 == kSkTokenTotalLen)` 守卫规格自洽，回退总长 34 必须同时把 `kSkTokenPrintableLen` 改为 31 与 `kSkTokenTotalLen` 改为 34，单改一个直接编译失败；生成与校验的函数体逻辑零改动。

> ⚠️ `is_valid_sk_token` 仅做纯格式校验（长度 + 前缀 + 0x21-0x7E 字符集），不比对台账；校验提交令牌要用 `sk_token_equal` 的恒定时间比较，不要用 `operator==` 直比，以免时序侧信道。

> ⚠️ 熵源全部不可用时 `generate_sk_token()` 返回空串并打印 `MES::_war` 告警；调用方须判空，不可假定必得 35 字符 token。库内不做 token 去重，绝对唯一需业务层登记台账比对。

> ⚠️ 单例析构顺序：进程收尾时 `uid_manager` 析构会释放全部 `uid_basic` 并置 `running = false`，此后 `delete_uid` 打告警直接返回；不要跨静态对象析构期长期持有 `UID`。
