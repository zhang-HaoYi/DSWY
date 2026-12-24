# notification 模块手册

> 模块文件：`include/message/notification.hpp`（声明）+ `src/message/notification.cpp`（实现）
> 职责：跨平台桌面通知（Windows 托盘气泡 / Linux notify-send / macOS osascript），单例 + 静默开关。
> 相关：[README.md](./README.md) · [console.md](./console.md)（同为 `MES` 命名空间单例风格）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只发"系统桌面通知"，与日志/控制台输出无关；平台实现完全隔离在 `notification.cpp` 的条件编译块中。
- 设计要点：
  1. 与 `console_manager` 同风格：单例 `notification_manager::instance()` + `MYLIB_API` 导出。
  2. 触发即忘（fire-and-forget）：Windows 在 detach 的后台线程跑消息循环；Linux/macOS 走 `std::system` 子进程。
  3. 静默模式一键取消全部通知（`set_silent(true)`）。

## 2. 引入方式与依赖

```cpp
#include "message/notification.hpp"
```

内部引入：`<string>`、`<string_view>`、`../config.hpp`。实现文件按平台引入 Windows `<windows.h>/<shellapi.h>`、Linux/macOS `<cstdlib>`，并以 `MYLIB_PLATFORM_WINDOWS/LINUX/MACOS` 宏区分后端。链接目标：`message` 基础库。

## 3. 类型定义

### 3.1 `struct MES::notification_config`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `title` | `std::string` | 空 | 通知标题 |
| `body` | `std::string` | 空 | 通知正文 |
| `app_name` | `std::string` | `"My_lib"` | 应用名（Windows 悬停 tip / Linux `-a`） |
| `icon_path` | `std::string` | 空 | 图标路径，**仅 Linux 生效** |
| `level` | `enum class urgency { low, normal, critical }` | `urgency::normal` | 紧急程度，仅 Linux `-u` 生效 |
| `timeout_ms` | `unsigned` | `5000` | 显示时长（毫秒） |

## 4. API 参考

### 4.1 `class MES::notification_manager`（单例）

```cpp
static notification_manager& instance();
bool notify(const notification_config& config);
bool notify(std::string_view title, std::string_view body,
            notification_config::urgency urgency = notification_config::urgency::normal);
[[nodiscard]] static bool is_available() noexcept;
[[nodiscard]] static std::string_view backend_name() noexcept;
void set_silent(bool silent) noexcept;
[[nodiscard]] bool is_silent() const noexcept;
```

`notify(const notification_config&)` 处理流程（与实现一致）：
1. `silent_ == true` → 直接返回 `false`。
2. Windows：`std::thread(show_notification_windows, config).detach()`，**恒返回 `true`**（实际成败在后台线程，不可知）。
3. Linux：拼 `notify-send -u <urgency> -t <timeout> -a <app> [-i <icon>] <title> <body>`（各参数经 `shell_escape` 单引号转义），`std::system` 返回值 `==0` 即成功。
4. macOS：拼 `osascript -e 'display notification "body" with title "title"'`（`applescript_escape` 转义 `"` 与 `\`），返回值 `==0` 即成功。⚠️ `urgency`/`timeout_ms`/`icon_path` 均不参与 macOS 命令。
5. 其他平台：返回 `false`。

`is_available()`：Windows/macOS 恒 `true`；Linux 用 `which notify-send` 探测；其他平台 `false`。
`backend_name()`：`"Shell_NotifyIconW"` / `"notify-send"` / `"osascript"` / `"unsupported"`。

### 4.2 全局便捷函数

```cpp
inline bool notify(std::string_view title, std::string_view body);
```

等价 `notification_manager::instance().notify(title, body)`（`urgency=normal`）。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| Windows 成功语义 | ⚠️ `notify()` 返回 `true` 只代表"已派后台线程"；`Shell_NotifyIconW(NIM_ADD)` 失败时后台静默 `DestroyWindow` 返回 false，调用方拿不到 |
| Windows 驻留时长 | 后台线程消息循环跑 `timeout_ms + 2000` 毫秒后 `NIM_DELETE` 清理 |
| Linux 转义 | `shell_escape` 用单引号包裹，内部 `'` 转义为 `'\''`，防 shell 注入 |
| 静默模式 | `set_silent(true)` 后所有 `notify` 返回 `false`；`is_available` 不受影响 |
| 平台宏 | 后端选择依赖 `MYLIB_PLATFORM_*`（由构建系统定义），不是 `_WIN32` 等编译器宏 |

## 6. 完整示例

```cpp
#include "message/notification.hpp"

int main() {
    if (!MES::notification_manager::is_available()) return 1;   // ① 探测后端
    MES::notification_config cfg;                               // ② 完整配置
    cfg.title = "任务完成";
    cfg.body  = "数据处理结束";
    cfg.level = MES::notification_config::urgency::critical;
    cfg.timeout_ms = 3000;
    bool ok = MES::notification_manager::instance().notify(cfg);
    MES::notify("简版", "便捷接口");                            // ③ 便捷接口
    return ok ? 0 : 2;
}
```

## 7. 常见问题

**为什么 Windows 上 `notify()` 总是返回 true 但有时看不到通知？**
结论：Windows 后端是触发即忘——`notify()` 把显示丢给 detach 的后台线程就返回 `true`，托盘气泡是否显示由系统决定（勿扰模式、`Shell_NotifyIconW` 失败都不可知）。需要可靠送达请改用日志通道（[print.md](./print.md)）。
