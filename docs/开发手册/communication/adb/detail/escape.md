# communication / adb detail/escape 开发手册

> 模块文件：声明 `include/communication/adb/detail/escape.hpp`，实现 `src/communication/adb/detail/escape.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：adb 命令的设备侧 POSIX 单引号转义与 argv token 校验。
> 交叉：被 [adb_session.md](../adb_session.md)（shell）、[detail/transport.md](./transport.md) 调用。

## 1. 模块定位

adb 客户端不替调用方转义发给设备 shell 的命令（与 ssh 一致），故进入设备 shell 的参数必须在此转义。**转义与校验分工**：`shell_quote` 只转义不拒绝；`validate_argv_token` 只拒绝不转义。

## 2. API 参考

```cpp
std::string shell_quote(const std::string& token);
adb_result<void> validate_argv_token(const std::string& token);
adb_result<std::string> quote_for_device(const std::string& token);
adb_result<std::string> build_device_command(const std::vector<std::string>& argv);
adb_result<std::string> make_raw_command(const std::string& raw, const adb_auth& auth);
```

| API | 行为（与实现一致） |
|---|---|
| `shell_quote(token)` | POSIX 单引号转义：每个 `'`→`'\''`（结束引用+转义单引号+重新引用），使 `; \| && $()` 反引号 换行 等失去语义；含首尾单引号；空串返回 `''`。**不拒绝任何字符** |
| `validate_argv_token(token)` | 拒绝空串、NUL、CR、LF 及其他控制字符（<0x20、0x7F）→`invalid_argument`；允许 UTF-8 高位字节、空格、shell 元字符 |
| `quote_for_device(token)` | 校验通过返回 `shell_quote(token)`，否则透传错误 |
| `build_device_command(argv)` | 逐参数 `quote_for_device` 后以空格连接成单行命令 |
| `make_raw_command(raw, auth)` | `auth.allow_unsafe_raw=false`→`unsafe_raw_forbidden`；仍拒绝 NUL/CR/LF/控制字符；通过时原样返回 raw（追加换行由调用方负责）并写审计日志 |

> ⚠️ **`shell_quote` 与 `make_raw_command` 是两种相反策略**：前者用于 argv（安全拼接）；后者是 raw 入口（调用方自负其责，必须 `allow_unsafe_raw` 双开关）。
>
> ⚠️ **转义后元字符才"失语义"**：`validate_argv_token` 允许 shell 元字符通过（由转义消除语义），只拦控制字符；不要把"校验通过"当成"无元字符"。

## 3. 完整示例

```cpp
// 输入含分号的文件名，转义后分号失去分隔语义
auto q = comm::adb::detail::shell_quote("a;b");   // 'a;b'
auto cmd = comm::adb::detail::build_device_command({"ls", "a;b"});  // ls 'a;b'
```
