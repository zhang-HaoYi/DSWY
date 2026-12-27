# communication / adb adb_config 开发手册

> 模块文件：声明 `include/communication/adb/adb_config.hpp`，实现 `src/communication/adb/adb_config.cpp`
> 命名空间：`comm::adb`
> 职责：adb 可执行路径绑定与设备序列号白名单校验。
> 交叉：路径解析被 adb_client/session/screen_stream/touch 共用；类型 [adb_types.md](./adb_types.md)。

## 1. 模块定位

提供路径解析三件套与 `k_adb_path_env_var` 常量，是整个 adb 子模块"用哪个 adb.exe"的唯一裁决点。

## 2. 常量

```cpp
inline constexpr const char* k_adb_path_env_var = "DSWY_ADB_PATH";
```

> 环境变量经 `dswy::debug::env_on`（`include/debug/env.hpp`）读取，旧键 `MYLIB_ADB_PATH` 自动回退兼容。

## 3. API 参考

```cpp
DSWY_API adb_result<void>    validate_adb_executable(const std::string& path);
DSWY_API adb_result<std::string> resolve_adb_path(const std::string& explicit_path = "");
DSWY_API adb_result<void>    validate_serial(const std::string& serial);
```

| API | 成功 | 失败 | 行为（与实现一致） |
|---|---|---|---|
| `validate_adb_executable(path)` | void | `adb_path_invalid` | path 存在且为普通文件，否则失败 |
| `resolve_adb_path(explicit)` | 解析路径 | 见下 | ① `explicit` 非空→必须有效，否则 `adb_path_invalid`（**不回退**）；② `DSWY_ADB_PATH` 非空→同样必须有效否则 `adb_path_invalid`；③ 遍历 PATH（Windows `;` 分隔找 `adb.exe`，POSIX `:` 找 `adb`）取首个普通文件；④ 全失败→`adb_not_found` |
| `validate_serial(serial)` | void | `serial_invalid` | 白名单：首字符 ASCII 字母/数字，其后仅 `[A-Za-z0-9._:-]`，总长 1..64 |

> ⚠️ **显式/环境变量路径非法时不回退到 PATH**：`resolve_adb_path` 在 `explicit` 或 `DSWY_ADB_PATH` 给出但无效时直接返回 `adb_path_invalid`，不继续 PATH 搜索。这是"显式优先且严格"的设计——避免 PATH 里另一个 adb 被静默使用（与 `adb_session`/`touch_config` 的 C8 约定一致）。
>
> ⚠️ **serial 白名单拒绝前导 `-`**：防止被 adb 当成选项（如 `-s -device`）。`emulator-5554`、`127.0.0.1:7555`、16 位十六进制序列号均通过；空串/含空格/含 shell 元字符/控制字符被拒。

## 4. 完整示例

```cpp
auto p = comm::adb::resolve_adb_path("");           // 走 DSWY_ADB_PATH > PATH
if (p.ok()) std::cout << p.value();                  // adb.exe 绝对路径
auto bad = comm::adb::resolve_adb_path("D:/没有/adb.exe");
// bad.error()==adb_path_invalid，不回退

comm::adb::validate_serial("127.0.0.1:16480");       // ok
comm::adb::validate_serial("--help");                // serial_invalid（前导 '-'）
```

## 待确认清单

- [ ] Windows PATH 搜索是否同时接受 `adb`（无后缀）未单独验证；源码以 `adb.exe` 为 Windows 目标名。
