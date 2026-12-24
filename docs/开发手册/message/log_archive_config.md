# log_archive_config 模块手册

> 模块文件：`include/message/log_archive_config.hpp`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：日志归档配置（大小阈值、归档周期、压缩方式、保留期限）的结构体、触发位枚举与四套预设。
> 相关：[README.md](./README.md) · [print.md](./print.md)（`LogFileManager` 是唯一消费方）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只定义"配置数据"，不含任何 IO/线程；归档执行逻辑在 [print.md](./print.md) 的 `LogFileManager`。
- 设计要点：
  1. `archive_trigger` 是可按位组合的标志枚举（`|`/`&` 重载 + `has_flag`）。
  2. 四个静态预设工厂（`default_config`/`high_performance`/`minimal`/`debug_mode`）覆盖常见场景。

## 2. 引入方式与依赖

```cpp
#include "message/log_archive_config.hpp"
```

内部引入：`<string>`、`<cstdint>`、`<chrono>`。header-only，无链接目标。

## 3. 类型定义

### 3.1 `enum class archive_trigger`

| 取值 | 数值 | 含义 | 典型触发场景 |
|---|---|---|---|
| `none` | 0 | 不触发归档 | 只写当前日志文件 |
| `on_startup` | 1 | 启动时归档上一会话日志 | 每次程序启动滚动 |
| `on_size` | 2 | 文件达到 `max_file_size` 时归档 | 长跑服务 |
| `on_time` | 4 | 按时间归档 | **当前实现未消费**（`LogFileManager` 只检查 `on_startup`/`on_size` 两个位） |
| `all` | `on_startup\|on_size\|on_time` | 全部位 | — |

运算符：`operator|`、`operator&`（返回 `archive_trigger`）；`bool has_flag(value, flag)` 判断 `(value & flag) == flag`。

### 3.2 `enum class compression_type`

| 取值 | 归档文件后缀 | 实际行为 |
|---|---|---|
| `none` | `.log` | `std::filesystem::rename` 原文件 |
| `gzip` | `.log.gz` | 调 `compress_file`，⚠️ 当前实现只是流复制（见 §5） |
| `zlib` | `.log.gz` | 同上 |

### 3.3 `struct log_archive_config`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `log_dir` | `std::string` | `"log"` | 日志目录（相对可执行文件所在目录） |
| `max_file_size` | `size_t` | `10*1024*1024`（10 MB） | 触发 `on_size` 归档的阈值 |
| `max_archive_count` | `size_t` | `10` | 每类型保留归档数上限；`0` = 不按数量清理 |
| `retention_days` | `int` | `30` | 归档保留天数；`0` = 不按时间清理 |
| `trigger` | `archive_trigger` | `on_startup \| on_size` | 归档触发位 |
| `compression` | `compression_type` | `none` | 归档压缩方式 |
| `enable_async_write` | `bool` | `true` | 异步写线程开关 |
| `enable_timestamp_in_filename` | `bool` | `true` | 文件名带 `YYYY-MM-DD` |
| `enable_startup_count` | `bool` | `true` | 归档名带启动序号 |
| `check_interval_ms` | `size_t` | `5000` | size 监控线程检查周期 |
| `flush_interval_ms` | `size_t` | `1000` | 异步写线程批量刷盘周期 |
| `max_queue_size` | `size_t` | `10000` | 日志队列上限，满则丢最旧 |

## 4. API 参考

### 4.1 预设工厂（全部 `static log_archive_config`，无参数）

| 函数 | 与默认值的差异 |
|---|---|
| `default_config()` | 就是默认构造 |
| `high_performance()` | `max_file_size=50MB`、`max_archive_count=5`、`flush_interval_ms=2000`、`check_interval_ms=10000` |
| `minimal()` | `max_file_size=5MB`、`max_archive_count=3`、`retention_days=7`、`compression=none` |
| `debug_mode()` | `max_file_size=100MB`、`max_archive_count=20`、`retention_days=0`、`trigger=on_startup`、`compression=none` |

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| `on_time` 位 | ⚠️ 仅定义，`LogFileManager` 实现里没有任何按时间归档的代码路径；置位无效果 |
| `compression_type::gzip/zlib` | ⚠️ `LogFileManager::compress_file` 实现是 `output << input.rdbuf()`（原样复制），**没有真正压缩**；只是文件名带 `.log.gz` |
| 双清理条件 | `max_archive_count == 0 && retention_days == 0` 时 `clean_old_archives` 直接返回；否则任一条件命中即删 |
| 配置热更新 | `LogFileManager::set_config` 只替换配置值；已打开的文件句柄/线程参数按后续操作逐步生效 |

## 6. 完整示例

```cpp
#include "message/print.hpp"   // ① 经 print.hpp 引入 log_archive_config

int main() {
    // ② 选预设并修改字段
    auto cfg = MES::log_archive_config::high_performance();
    cfg.log_dir = "run_log";
    cfg.retention_days = 7;
    // ③ 应用到日志管理器
    MES::init_log_manager(cfg);
}
```

## 7. 常见问题

**`retention_days = 0` 是保留 0 天（全删）吗？**
结论：不是。`0` 表示"不按时间清理"（`clean_old_archives` 中 `retention_days > 0` 才做超龄判断），删除只由 `max_archive_count` 控制。同理 `max_archive_count = 0` 表示不按数量清理。
