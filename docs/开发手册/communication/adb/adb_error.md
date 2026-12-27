# communication / adb adb_error 开发手册

> 模块文件：`include/communication/adb/adb_error.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`comm::adb`
> 职责：定义 adb 子模块领域错误枚举 `adb_error`、结果别名 `adb_result<T>`、ADL 中文描述、`operator<<` 与 `to_dswy_error`（旧名 `to_mylib_error` 别名转发）。
> 交叉：adb 全模块公共返回类型；分支总览 [../README.md](../README.md)。

## 1. 模块定位

adb 子模块所有公共 API 统一返回 `adb_result<T> = dswy::result<T, adb_error>`。第一项必须 `success = 0`（源码注释明确）。T5/T6 枚举值均为尾部追加，既有取值不变。

## 2. 类型定义

### 2.1 adb_error 枚举（全 24 项）

| 枚举值 | 中文描述（`error_message`） | `to_dswy_error` | 典型触发 |
|---|---|---|---|
| `success` | 成功 | `success` | 正常 |
| `adb_not_found` | 未找到 adb 可执行文件 | `not_found` | 路径解析全失败 |
| `adb_path_invalid` | adb 路径无效（不存在或不是文件） | `invalid_argument` | 显式路径非法（不回退） |
| `serial_invalid` | 设备序列号非法 | `invalid_argument` | serial 白名单不过 |
| `invalid_argument` | 参数非法 | `invalid_argument` | 空参数/控制字符/NUL/CR/LF |
| `process_start_failed` | 子进程创建失败 | `io_error` | ProcessPipe 启动失败 |
| `process_io_failed` | 管道读写失败 | `io_error` | 管道错误 |
| `timeout` | 命令执行超时 | `timeout` | exec 超时 / next_frame 空 |
| `nonzero_exit` | 子进程返回非零退出码 | `io_error` | 设备命令失败 |
| `output_limit_exceeded` | 输出超过上限 | `io_error` | 命令输出 > `max_output_bytes`；encode payload 超限 |
| `unsafe_raw_forbidden` | raw 字符串入口未开启 allow_unsafe | `invalid_argument` | shell_raw 双开关未全开 |
| `shell_not_running` | 持久 shell 会话未运行 | `unavailable` | shell 进程已退出 |
| `shell_ack_timeout` | 持久 shell 等待 ack 超时 | `timeout` | ack 哨兵未回 |
| `shell_restart_failed` | 持久 shell 自动重启失败 | `io_error` | 重启后仍不可用 |
| `device_not_found` | 设备未找到 | `not_found` | 解析 devices 无该设备 |
| `internal_error` | 内部错误 | `internal_error` | 兜底 |
| `invalid_state` | 当前状态不允许该操作 | `unavailable` | 状态机非法转移；未 dump 就 find |
| `capability_unsupported` | 设备无可用屏幕采集能力 | `unsupported` | H.265/H.264/PNG 均不可用 |
| `ui_dump_failed` | UI 布局树采集失败 | `io_error` | uiautomator 无输出/空/非 XML/命令失败 |
| `parse_error` | 内容解析失败（非法 XML/布局树属性） | `parse_error` | XML 语法错、bounds 非法、节点/深度超限 |
| `node_not_found` | 未找到匹配的 UI 节点 | `not_found` | find_by_* 未命中 |
| `device_offline` | 设备离线（offline） | `unavailable` | 设备 state=offline |
| `device_unauthorized` | 设备未授权（unauthorized） | `unavailable` | 设备 state=unauthorized |

> 💡 提供 `operator<<(ostream&, adb_error)`，输出"中文 (整数)"，便于日志/测试。

## 3. adb_result<T>

`dswy::result<T, adb_error>`，方法 `ok/value/error/message/error_string`（`error_string` 经 ADL 调本文件 `error_message`）。

## 4. 常见问题

- **`adb_path_invalid` vs `adb_not_found`**：前者是"显式/环境变量给了路径但非法"（不回退）；后者是"完全没找到 adb"。
- **`nonzero_exit` vs `process_start_failed`**：前者进程起来了但退出码非 0；后者进程根本没创建成功。
