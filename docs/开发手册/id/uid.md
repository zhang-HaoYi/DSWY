# uid 模块开发手册

> 模块文件：[include/id/uid.hpp](../../../include/id/uid.hpp)（声明） + [src/id/uid.cpp](../../../src/id/uid.cpp)（实现）
> 职责：UUID 字符串到 `long long` 数值 ID 的分配、引用计数与空闲 ID 复用，以及 sk-32 安全随机 token 的生成、纯格式校验与恒定时间比较。
> 分支总览见 [README.md](README.md)；验收测试见 [tests/id/test_id.cpp](../../../tests/id/test_id.cpp)；头文件目录历史说明见 [include/id/README.md](../../../include/id/README.md)。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型与常量](#3-类型与常量)
- [4 接口表](#4-接口表)
- [5 线程安全与 ID 复用口径](#5-线程安全与-id-复用口径)
- [6 最小可编译示例与预期输出](#6-最小可编译示例与预期输出)
- [7 验收测试清单](#7-验收测试清单)
- [8 易错点](#8-易错点)

## 1 模块定位

`uid` 模块只负责进程内「UUID 字符串 ↔ 数值 ID」映射与 sk-32 token，全部声明在 `namespace uid`，对外仅一个头文件 `include/id/uid.hpp`。它不关心文件系统与网络；`ui::window_id`（`src/id/window_id.cpp`）是 UI 侧对 `uid::UID` 的封装，声明在 `include/UI/Window/window_id.h`，不属于本页接口面。

三条设计要点：

1. 同 UUID 共享同一数值 ID：`uid_manager` 维护 `std::unordered_map<std::string, uid_basic*>`，重复构造同一 UUID 只增引用计数。
2. 数值 ID 复用：引用计数归零时，数值 ID 归还 `std::set<long long> free_uids`，后续新 UUID 优先取最小空闲值。
3. 导出宏：`DSWY_API` 定义于 [include/config.hpp](../../../include/config.hpp)（保留 `MYLIB_API` 向后兼容别名）；静态构建由 `DSWY_STATIC` / `MYLIB_STATIC` 判定，导出方向由 `DSWY_EXPORTS` / `MYLIB_EXPORTS` 判定；`DSWY_ID_COMPILE_DEFS` 登记 `DSWY_EXPORTS`（规范）与 `MYLIB_EXPORTS`（兼容），命名空间保持 `uid::`。

## 2 引入方式与依赖

```cpp
#include "id/uid.hpp"
```

头文件内部相对引入（只读源码，供理解依赖）：

```text
include/id/uid.hpp
  ├── "../config.hpp"  → DSWY_API 导出宏、平台宏
  └── <string> <cstdint> <cstddef> <set> <unordered_map> <mutex> <ostream>
```

实现侧 [src/id/uid.cpp](../../../src/id/uid.cpp) 额外引入 `message/print.hpp`、`<chrono>`、`<random>`，Windows 下引入 `windows.h` 与 `bcrypt.h`（MSVC 以 `#pragma comment(lib, "bcrypt.lib")` 引入链接依赖）。链接目标：`dswy_id`（别名 `mylib_id`），其 `PUBLIC` 链接 `dswy_message` 并导出 `include/` 头路径；构建与兼容口径见 [README.md §6](README.md)。

## 3 类型与常量

### 3.1 `struct uid_basic`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `uid` | `long long` | 无（由 `uid_manager::get_uid` 赋值） | 分配的数值 ID，从 0 起 |
| `uuid` | `std::string` | 默认空串 | 业务唯一标识符 |
| `num` | `int` | `0` | 引用计数 |

### 3.2 sk-32 规格常量

| 常量（规范名） | 值 | 说明 |
|---|---|---|
| `kSkTokenPrintableLen` | `32` | `"sk-"` 之后的可打印随机体位数 |
| `kSkTokenTotalLen` | `35` | token 总长度（`"sk-"` 3 + 随机体 32） |

兼容别名：`sk_token_printable_len` 与 `sk_token_total_len` 为历史常量名，在头文件内等价转发到上述规范名，新代码一律使用 k 前缀规范名。

规格定案（父裁定 2026-11-24）：总长 35 = 固定前缀 `sk-`（下标 0..2）+ 下标 3..34 共 32 个 0x21-0x7E 可打印字符（CSPRNG 全区间均匀取样，含大小写与特殊字符），大小写敏感。`src/id/uid.cpp` 含 `static_assert(kSkTokenPrintableLen + 3 == kSkTokenTotalLen)`；回退总长 34 须同时改两个常量（31 与 34），单改一个直接编译失败，生成与校验函数体逻辑零改动。

## 4 接口表

### 4.1 `class DSWY_API uid_manager`

| 接口 | 签名 | 说明 |
|---|---|---|
| `getInstance` | `static uid_manager& getInstance()` | 函数局部静态单例（C++11 起线程安全初始化）；构造私有，拷贝构造与拷贝赋值删除 |
| `get_uid` | `uid_basic* get_uid(std::string uuid)` | 已存在则 `num++` 复用并返回；否则优先取 `free_uids` 最小空闲值，空则 `quantity++`；`num = 1`；全程持 `mtx` |
| `delete_uid` | `void delete_uid(uid_basic* uid)` | 持 `mtx` 执行 `num--`；归零时把 `uid` 数值插入 `free_uids`、从 `uids` 移除并 `delete`；`running == false` 时打 `MES::_war` 直接返回 |
| `~uid_manager` | `~uid_manager()` | 遍历释放全部 `uid_basic`、清空 `uids`、置 `running = false` 并打印 `MES::_inf` |

私有成员：

| 成员 | 类型 | 初值 | 用途 |
|---|---|---|---|
| `running` | `bool` | `true` | 析构后标记为已回收，阻断 `delete_uid` |
| `quantity` | `long long` | `0` | 单调分配游标，无空闲值时 `quantity++` |
| `free_uids` | `std::set<long long>` | 空 | 已释放的数值 ID 集合，按最小空闲值复用 |
| `uids` | `std::unordered_map<std::string, uid_basic*>` | 空 | UUID 到 `uid_basic` 的映射 |
| `mtx` | `std::mutex` | 默认 | 保护 `get_uid` / `delete_uid` |

### 4.2 `class DSWY_API UID`

| 接口 | 签名 | 说明 |
|---|---|---|
| 显式 UUID 构造 | `explicit UID(std::string uuid)` | 以 `uuid` 调 `uid_manager::getInstance().get_uid` |
| 拷贝构造 | `UID(const UID& other)` | 按 `other.basic_uid->uuid` 重新走 `get_uid`，引用计数加一 |
| 默认构造 | `UID()` | 使用特殊 UUID `"empty"`（`basic_uid` 非空） |
| 析构 | `~UID()` | 调 `delete_uid(basic_uid)` 并置 `basic_uid = nullptr` |
| `generate` | `void generate()` | 先释放旧引用，再以 `system_clock::now().time_since_epoch().count()` 字符串为 UUID 获取新 UID |
| `set` | `void set(std::string uuid)` | 先释放旧引用，再以新 `uuid` 获取 UID |
| `get_uid` | `long long get_uid() const` | 返回 `basic_uid->uid`；`basic_uid` 为空时返回 `-1` |
| `get_uuid` | `std::string get_uuid() const` | 返回 `basic_uid->uuid`；空时返回 `"empty"` |
| `to_string` | `std::string to_string() const` | 格式 `"uid:<数值> uuid:<字符串>"`；空时返回 `"empty"` |
| `operator==(const UID&)` | `bool operator==(const UID& other) const` | 按数值 `uid` 比较；任一 `basic_uid` 为空返回 `false` |
| `operator<(const UID&)` | `bool operator<(const UID& other) const` | 按 `uuid` 字符串字典序比较；任一为空返回 `false` |
| `operator==(const std::string&)` | `bool operator==(const std::string& str) const` | 按 `uuid` 字符串比较 |
| `operator=(const std::string)` | `void operator=(const std::string uuid)` | 释放旧引用后按字符串获取；返回 `void`，不可链式赋值 |
| `operator=(const UID&)` | `void operator=(const UID& other)` | 释放旧引用后按 `other.basic_uid->uuid` 获取；返回 `void` |
| `operator<<` | `friend std::ostream& operator<<(std::ostream& os, const UID& uid)` | 输出 `"uid:<数值> uuid:<字符串>"`，与 `to_string()` 一致 |

私有成员：`uid_basic* basic_uid = nullptr;`。

### 4.3 sk-32 自由函数

| 接口 | 签名 | 参数与返回值 |
|---|---|---|
| `generate_sk_token` | `DSWY_API std::string generate_sk_token()` | 无参；返回 `"sk-"` + 32 位 0x21-0x7E 随机字符（总长 35）；拒绝采样消除取模偏差；大小写敏感、不做归一化、库内不去重；熵源全失败返回空串并打印 `MES::_war` |
| `is_valid_sk_token` | `DSWY_API bool is_valid_sk_token(const std::string& token)` | `token`：待校验串；仅判格式（长度 35、前缀 `sk-`、下标 3..34 字符按无符号比较落在 0x21-0x7E），不比对台账，大小写敏感 |
| `sk_token_equal` | `DSWY_API bool sk_token_equal(const std::string& lhs, const std::string& rhs)` | `lhs` / `rhs`：待比较 token；长度不等直接 `false`（长度非秘密信息）；等长时逐字节异或累积、全程无提前退出（`volatile` 中转避免编译器优化出早退），相等返回 `true` |

## 5 线程安全与 ID 复用口径

| 层面 | 口径 |
|---|---|
| 单例初始化 | `uid_manager::getInstance()` 使用函数局部静态变量，C++11 起初始化线程安全 |
| 管理器并发 | `get_uid` / `delete_uid` 全程 `std::lock_guard<std::mutex>` 保护 `mtx`；不同 `UID` 对象可并发创建、复制、读取、析构 |
| 单实例并发 | `UID` 对象自身无锁；同一实例的 `set` / `generate` / 赋值 / 析构并发属数据竞争，须调用方串行 |
| 数值分配 | `quantity` 从 0 起单调递增；`free_uids` 为空时分配 `quantity++` |
| 空闲复用 | `free_uids` 是 `std::set<long long>`，分配取 `*free_uids.begin()` 即最小空闲值；`delete_uid` 在 `num == 0` 时插入数值 ID，立即可复用 |
| 引用计数 | 同 UUID 的多个 `UID` 共享同一 `uid_basic`；构造/复制/赋值 `num++`，析构/重设 `num--`；仅 `num == 0` 回收并释放数值 ID |
| token 并发 | 三函数无共享状态；`src/id/uid.cpp` 的 `fill_secure_random` 使用 `thread_local std::random_device`，可并发调用 |
| 日志副作用 | 每次分配/复用/回收均经 `message/print.hpp` 写 `MES::_log`，高并发 UID 变更会带来日志量 |

## 6 最小可编译示例与预期输出

CMake（`dswy_id` 已 `PUBLIC` 导出 `include/` 头路径并链接 `dswy_message`）：

```cmake
add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE dswy_id)
```

```cpp
#include "id/uid.hpp"
#include <iostream>
#include <string>

int main() {
    uid::UID first("player_001");      // 分配新数值 ID
    uid::UID second(first);            // 同 UUID，共享数值 ID，引用计数 +1
    std::cout << "same_num: " << (first.get_uid() == second.get_uid() ? "true" : "false") << "\n";
    std::cout << "uuid: " << first.get_uuid() << "\n";
    std::cout << "to_string_has_uuid: "
              << (first.to_string().find("player_001") != std::string::npos ? "true" : "false") << "\n";

    const std::string token = uid::generate_sk_token();
    if (token.empty()) return 1;       // 熵源不可用，告警已由库内输出
    std::cout << "token_len: " << token.size() << "\n";
    std::cout << "prefix_sk: " << (token.compare(0, 3, "sk-") == 0 ? "true" : "false") << "\n";
    std::cout << "valid: " << (uid::is_valid_sk_token(token) ? "true" : "false") << "\n";
    std::cout << "constant_time_equal: " << (uid::sk_token_equal(token, token) ? "true" : "false") << "\n";
    return 0;
}
```

预期输出（熵源正常时，不打印随机 token 本体）：

```text
same_num: true
uuid: player_001
to_string_has_uuid: true
token_len: 35
prefix_sk: true
valid: true
constant_time_equal: true
```

## 7 验收测试清单

验收测试源文件：[tests/id/test_id.cpp](../../../tests/id/test_id.cpp)（`debug::test` 框架，`main` 以 `debug::test::init(&argc, argv)` + `debug::test::run_all_tests(config)` 驱动）。构建注册见 [tests/id/CMakeLists.txt](../../../tests/id/CMakeLists.txt)：以 `dswy_add_simple_test(test_id id debug_test)` 注册，`test_id` 是唯一单测兼 id 模块总编译目标（不存在 `test_uid` / `test_core`），输出 `build/tests/<配置>/id/test_id.exe`，退出码 0 全过、1 失败。

| # | 套件.用例 | 覆盖点 |
|---|---|---|
| 1 | `uid.basic_creation` | 不同 UUID 数值 ID 严格递增；`get_uuid` / `to_string` 含 UUID；`get_uid() >= 0` |
| 2 | `uid.reference_counting` | 拷贝构造、`UID` 赋值与同 UUID 重建共享同一数值 ID |
| 3 | `uid.uid_reuse` | 3 个 UID 析构后，新建 UID 至少复用一个已释放数值 ID |
| 4 | `uid.auto_generate_and_set` | 默认构造 UUID 为 `"empty"`；`generate()` 产生非 `"empty"` 且间隔 2ms 后二次生成不同；`set()` 生效 |
| 5 | `uid.comparison_and_assignment` | `UID` 相等/不等、与 `std::string` 相等、`<` 字典序、字符串赋值与 `UID` 赋值 |
| 6 | `uid.thread_safety` | 4 线程 × 100 次并发创建与读取，逐次校验 `uuid` / `get_uid() >= 0` / `to_string` 非空 |
| 7 | `uid.stream_output` | `operator<<` 输出与 `to_string()` 逐字一致 |
| 8 | `uid.sk_token_format` | 生成 token 长度 35、`sk-` 前缀、`is_valid_sk_token` 为真；错误前缀/短串/空格体/空串均为假 |
| 9 | `uid.sk_token_equal` | 同 token 与同字面量相等；大小写差异、长度差异不等 |

## 8 易错点

> ⚠️ 数值 ID 可被复用：`UID` 析构后数值 ID 回到 `free_uids` 并按最小空闲值分配给新 UUID，不要把数值 ID 当作跨生命周期的永久唯一标识。

> ⚠️ 比较口径不同：`operator==(const UID&)` 比数值 `uid`，`operator<(const UID&)` 与 `operator==(const std::string&)` 比 `uuid` 字符串；`operator=` 返回 `void` 不可链式赋值。

> ⚠️ 默认构造的 UUID 是 `"empty"` 而非空指针；`get_uid()` 返回 `-1` 仅在 `basic_uid == nullptr` 时发生，正常构造路径不会出现。

> ⚠️ `generate()` 以系统时钟滴答数为 UUID，极短时间内连续调用可能得到相同 UUID；需要严格不同时由调用方保证间隔或使用业务 UUID。

> ⚠️ 线程安全只覆盖 `uid_manager` 内部互斥锁保护的不同 `UID` 对象并发；同一 `UID` 对象的 `set` / `generate` / 赋值 / 析构须调用方串行。

> ⚠️ `DSWY_API` 定义于 `include/config.hpp`，`MYLIB_API` 为其向后兼容别名；静态构建由 `DSWY_STATIC` / `MYLIB_STATIC` 判定，导出方向由 `DSWY_EXPORTS`（规范）/ `MYLIB_EXPORTS`（兼容）判定；命名空间仍为 `uid::`，正文无 `mylib::` 符号。

> ⚠️ sk-32 token 大小写敏感、不做归一化；`is_valid_sk_token` 只做格式判定，验证提交令牌必须用 `sk_token_equal` 恒定时间比较，不要用 `operator==`。

> ⚠️ `generate_sk_token()` 在熵源全失败时返回空串并打印 `MES::_war`；库内不做 token 去重（取值空间 94^32 ≈ 10^63），绝对唯一须业务层台账比对。

> ⚠️ 规格常量受 `src/id/uid.cpp` 的 `static_assert(kSkTokenPrintableLen + 3 == kSkTokenTotalLen)` 守卫：回退总长 34 必须同时改 `kSkTokenPrintableLen = 31` 与 `kSkTokenTotalLen = 34`，单改一个编译失败；生成与校验逻辑零改动。历史名 `sk_token_printable_len` / `sk_token_total_len` 仅为兼容别名。
