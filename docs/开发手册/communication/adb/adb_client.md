# communication / adb adb_client 开发手册

> 模块文件：声明 `include/communication/adb/adb_client.hpp`，实现 `src/communication/adb/adb_client.cpp`
> 命名空间：`comm::adb`　CMake 目标：`mylib_communication_adb`
> 职责：进程级 adb 管理器——设备发现（`adb devices -l`）、connect/disconnect、会话创建；不绑定具体设备。
> 交叉：路径/serial 校验 [adb_config.md](./adb_config.md)；会话 [adb_session.md](./adb_session.md)；错误 [adb_error.md](./adb_error.md)；分支总览 [../README.md](../README.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`adb_client` 是 T6 上层入口之一（"进程级"），设备相关操作通过 `create_session(serial)` 得到 `adb_session`。能力边界（本模块不做）：logcat 流、forward/reverse、reboot、fastboot、无线配对、多设备聚合/映射表。

设计要点（与实现一致）：
1. **PIMPL，禁拷贝可移动**；公共头不暴露进程管道/线程池（C2）。
2. **`list_devices` 为静态**：可不依赖 client 实例调用。
3. **`device_entry` 是原始解析条目**，与传输层 `device_info`（[adb_types.md](./adb_types.md)）不同。

## 2. 引入方式与依赖

```cpp
#include <communication/adb/adb_client.hpp>
```
依赖 `adb_config.hpp`、`adb_error.hpp`、`adb_session.hpp`（→ 间接 umbrella screen_stream/touch_input/ui_inspector）。链接 `mylib_communication_adb`（PUBLIC `communication`+`runtime`）。

## 3. 类型定义

### 3.1 device_entry

| 字段 | 说明 |
|---|---|
| `serial` | 设备序列号（TCP 设备即 host:port） |
| `state` | `device/offline/unauthorized/bootloader/recovery`… |
| `product/model/device/transport_id` | 对应 `adb devices -l` 的 `key:value` |
| `online()` | `state == "device"` |

### 3.2 adb_client 构造

`explicit adb_client(session_options options = {})`：`options.serial` 仅作 `create_session` 的默认序列号；`options.adb_path` 决定 adb 解析（空=环境变量/PATH）。

## 4. API 参考

```cpp
static adb_result<std::vector<device_entry>> list_devices(const std::string& adb_path = "", int timeout_ms = 10000);
adb_result<void> connect(const std::string& host_port);
adb_result<void> disconnect(const std::string& host_port = "");
adb_result<std::shared_ptr<adb_session>> create_session(const std::string& serial);
adb_result<std::shared_ptr<adb_session>> create_session(const std::string& serial, const session_options& options);
std::string adb_path() const;
adb_result<void> set_adb_path(const std::string& path);
adb_result<std::string> version();
```

| API | 说明（与实现一致） |
|---|---|
| `list_devices(adb_path, timeout_ms)` | `adb devices -l` 一次性快照；`adb_path` 空=按「MYLIB_ADB_PATH > PATH」解析（不做 client 级缓存）；`timeout_ms<=0` 用 10000 |
| `connect(host_port)` | `adb connect`；host:port 需过 serial 白名单；成功/已连接=success，失败=`device_not_found`（message 含 adb 输出摘要） |
| `disconnect(host_port)` | `adb disconnect`；空=断开全部 TCP 设备 |
| `create_session(serial[, options])` | 创建（默认 auto_connect+verify_device）；serial 必过白名单；options 的 adb_path/serial 空时继承 client 配置 |
| `set_adb_path(path)` | 绑定 adb 可执行（必须存在且普通文件） |
| `version()` | `adb version` 的 stdout |

## 5. 行为详解

### 5.1 `adb devices -l` 解析（parse_devices_l，与实现一致）

按行解析：首列 serial、次列 state，其后 `key:value` 填 product/model/device/transport_id（未知字段忽略）。跳过：空行、`List of devices attached` 表头、`* daemon ...`、`adb server ...` 兼容提示行；字段不足两列的行视为异常**跳过**（不让整次查询失败）。adb 进程失败（启动/超时/非零）返回明确错误，stderr 摘要进 message（截断）。

### 5.2 auto_connect 语义（与 session_options::auto_connect 配合）

`serial` 含 `:` 且设备列表里不是 `device` 状态时，先 `adb connect <serial>`，再重试一次列表（只重试一次，避免连接风暴）。`offline`/`unauthorized` 分别映射 `device_offline`/`device_unauthorized`。

> ⚠️ **`create_session` 不自动 bind**：返回会话对象后，调用方需显式 `session->bind()` 才执行 get-state 校验。auto_connect 只影响"设备是否先 connect"，不等于会话已 ready。

## 6. 完整示例

```cpp
#include <communication/adb/adb_client.hpp>
#include <iostream>

int main() {
    comm::adb::session_options opt; opt.adb_path = "E:/ADB/adb.exe";
    comm::adb::adb_client client(opt);
    for (const auto& d : client.list_devices().value())
        std::cout << d.serial << " " << d.state << "\n";
    client.connect("127.0.0.1:16480");
    if (auto s = client.create_session("127.0.0.1:16480"); s.ok()) {
        if (auto b = (*s)->bind(); b.ok())
            std::cout << "ready\n";
    }
    return 0;
}
```

## 7. 常见问题

- **列表里设备 state=unauthorized**：需在设备端确认 adb 调试授权；client 会把它映射成 `device_unauthorized`（bind 时）。
- **`connect` 后立刻用仍报 device_not_found**：adb server 可能随上一进程回收，须同一进程内 connect + 使用（见分支 README 易错点）。
