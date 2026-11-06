# error_recovery

> 模块文件：`include/rhi/error_recovery.h`（声明） / 无独立 `.cpp`
> 职责：定义 error_context、recovery_result、error_recovery_manager、error_statistics 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/error_recovery.h` 的职责是：定义 error_context、recovery_result、error_recovery_manager、error_statistics 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `error_context` | 错误上下文信息 | 具体后端或调用方按接口使用 |
| `recovery_result` | 错误恢复结果 | 具体后端或调用方按接口使用 |
| `error_recovery_manager` | 支持自定义错误处理器注册 | 具体后端或调用方按接口使用 |
| `error_statistics` | 获取错误统计 | 具体后端或调用方按接口使用 |

设计要点：

- `error_context`：错误上下文信息
- `recovery_result`：错误恢复结果
- `error_recovery_manager`：支持自定义错误处理器注册
- `error_statistics`：获取错误统计

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/error_recovery.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `asset/material_data.h` | 由源码声明引入 |
| `#include` | `asset/mesh_data.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `error_severity`

错误严重程度

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `info` | `0` | 信息（记录但继续） |
| `warning` | `1` | 警告（使用降级方案） |
| `error` | `2` | 错误（尝试恢复） |
| `fatal` | `3` | 致命错误（终止操作） |

### `recovery_action`

错误恢复操作类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 不执行恢复 |
| `use_default` | `1` | 使用默认值 |
| `use_fallback` | `2` | 使用备用资源 |
| `retry` | `3` | 重试操作 |
| `skip` | `4` | 跳过当前项 |
| `recreate` | `5` | 重新创建资源 |
| `disable_feature` | `6` | 禁用功能 |

### `struct error_context`

错误上下文信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `operation` | `std::string` | `见定义` | 操作名称 |
| `resource_name` | `std::string` | `见定义` | 涉及资源名 |
| `detail` | `std::string` | `见定义` | 详细信息 |
| `severity` | `error_severity` | `见定义` | 严重程度 |
| `recovery` | `recovery_action` | `见定义` | 恢复操作 |
| `recovered` | `bool` | `false` | 是否已恢复 |

### `struct recovery_result`

错误恢复结果

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `false` | 未提供说明 |
| `message` | `std::string` | `见定义` | 未提供说明 |
| `action_taken` | `recovery_action` | `见定义` | 未提供说明 |

### `class error_recovery_manager`

支持自定义错误处理器注册

无公开字段。

### `struct error_statistics`

获取错误统计

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_errors` | `size_t` | `0` | 未提供说明 |
| `recovered_errors` | `size_t` | `0` | 未提供说明 |
| `fatal_errors` | `size_t` | `0` | 未提供说明 |
| `recent_errors` | `std::vector<std::string>` | `见定义` | 最近10条错误 |

## 4. API 参考

### `error_context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `error_context() : severity(error_severity::info), recovery(recovery_action::none)` | none: ) : severity(error_severity::info), recovery(recovery_action:: | `构造` | 未提供说明 |

### `error_recovery_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void set_error_handler(error_handler_callback handler)` | handler: error_handler_callback | `void` | 注册全局错误处理器 |
| `void set_max_retries(int max_retries)` | max_retries: int | `void` | 设置最大重试次数 |
| `stats_.recent_errors.push_back( "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx.detail ); switch (ctx.severity)` | severity: "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx.detail ); switch (ctx. | `stats_.recent_errors.` | 未提供说明 |
| `public: static error_recovery_manager& instance() { static error_recovery_manager mgr; return mgr; }` | 无 | `public: static error_recovery_manager&` | 未提供说明 |
| `recovery_result handle_error(const error_context& ctx) { log_error(ctx); if (global_handler_) { auto result = global_handler_(ctx); if (result.success) { print(MES::_log, "<ErrorRecovery> 已恢复: " + result.message); return result; } } return apply_default_recovery(ctx); }` | result: const error_context& ctx) { log_error(ctx); if (global_handler_) { auto = global_handler_(ctx); if (result.success) { print(MES::_log, ctx: "<ErrorRecovery> 已恢复: " + result.message); return result; } } return apply_default_recovery( | `recovery_result` | 处理错误（返回恢复结果） |
| `log_error(ctx)` | ctx: ctx | `构造` | 记录错误 |
| `auto result = global_handler_(ctx)` | ctx: ctx | `auto result =` | 未提供说明 |
| `print(MES::_log, "<ErrorRecovery> 已恢复: " + result.message)` | _log: MES::, message: "<ErrorRecovery> 已恢复: " + result. | `构造` | 未提供说明 |
| `return apply_default_recovery(ctx)` | ctx: ctx | `return` | 使用默认恢复策略 |
| `bool try_recover(const std::string& operation, const std::string& resource, const std::string& detail, error_severity severity) { error_context ctx; ctx.operation = operation; ctx.resource_name = resource; ctx.detail = detail; ctx.severity = severity; auto result = handle_error(ctx); return result.success; }` | operation: const std::string&, resource: const std::string&, detail: const std::string&, result: error_severity severity) { error_context ctx; ctx.operation = operation; ctx.resource_name = resource; ctx.detail = detail; ctx.severity = severity; auto = handle_error(ctx | `bool` | 处理错误（便捷版本，结果返回bool） |
| `auto result = handle_error(ctx)` | ctx: ctx | `auto result =` | 未提供说明 |
| `static asset::material_data get_default_material_data() { return asset::material_data::create_default(); }` | ) { return asset::material_data::create_default(: ) { return asset::material_data::create_default( | `asset::material_data` | 获取默认材质数据 |
| `return asset::material_data::create_default()` | 无 | `return` | 未提供说明 |
| `static std::vector<uint8_t> get_default_texture_data() { return {255, 255, 255, 255}; }` | 无 | `std::vector<uint8_t>` | 获取默认纹理数据（1x1白色像素） |
| `static texture_format get_fallback_texture_format() { return texture_format::r8g8b8a8_unorm; }` | 无 | `texture_format` | 获取回退纹理格式 |
| `static extents3d get_fallback_texture_size() { return {1, 1, 1}; }` | 无 | `extents3d` | 获取回退纹理尺寸 |
| `static bool is_texture_format_supported(device* dev, texture_format format) { if (!dev) return false; return dev->supports_texture_format(format); }` | dev: device*, format: texture_format format) { if (!dev) return false; return dev->supports_texture_format( | `bool` | 验证纹理格式是否支持（使用设备抽象接口） |
| `return dev->supports_texture_format(format)` | format: format | `return dev->` | 未提供说明 |
| `static texture_format get_fallback_format(device* dev, texture_format requested) { if (is_texture_format_supported(dev, requested)) { return requested; } print(MES::_war, "<ErrorRecovery> 纹理格式不支持，使用回退格式"); return texture_format::r8g8b8a8_unorm; }` | dev: device*, _war: texture_format requested) { if (is_texture_format_supported(dev, requested)) { return requested; } print(MES::, "<ErrorRecovery> 纹理格式不支持，使用回退格式": "<ErrorRecovery> 纹理格式不支持，使用回退格式" | `texture_format` | 尝试回退纹理格式 |
| `print(MES::_war, "<ErrorRecovery> 纹理格式不支持，使用回退格式")` | _war: MES::, "<ErrorRecovery> 纹理格式不支持，使用回退格式": "<ErrorRecovery> 纹理格式不支持，使用回退格式" | `构造` | 未提供说明 |
| `error_statistics get_statistics() const { return stats_; }` | 无 | `error_statistics` | 未提供说明 |
| `void reset_statistics() { stats_ = error_statistics{}; }` | 无 | `void` | 重置统计 |
| `std::vector<error_context> get_error_history(size_t max_count = 10) const { std::vector<error_context> result; size_t start = error_history_.size() > max_count ? error_history_.size() - max_count : 0; for (size_t i = start; i < error_history_.size(); ++i) { result.push_back(error_history_[i]); } return result; }` | i: size_t max_count = 10) const { std::vector<error_context> result; size_t start = error_history_.size() > max_count ? error_history_.size() - max_count : 0; for (size_t = start; i < error_history_.size(); ++i) { result.push_back(error_history_[i] | `std::vector<error_context>` | 获取错误历史（最多保留指定条数） |
| `i < error_history_.size()` | 无 | `i < error_history_.` | 未提供说明 |
| `result.push_back(error_history_[i])` | error_history_: error_history_[i] | `result.` | 未提供说明 |
| `private: error_recovery_manager() : max_retries_(3) {}` | ) : max_retries_(3: ) : max_retries_(3 | `private:` | 未提供说明 |
| `void log_error(const error_context& ctx) { stats_.total_errors++; if (ctx.severity == error_severity::fatal) { stats_.fatal_errors++; } if (ctx.recovered) { stats_.recovered_errors++; } error_history_.push_back(ctx); if (error_history_.size() > 100) { error_history_.erase(error_history_.begin()); } if (stats_.recent_errors.size() >= 10) { stats_.recent_errors.erase(stats_.recent_errors.begin()); } stats_.recent_errors.push_back( "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx.detail ); switch (ctx.severity) { case error_severity::fatal: print(MES::_err, "<ErrorRecovery:FATAL> " + ctx.operation + " - " + ctx.detail); break; case error_severity::error: print(MES::_err, "<ErrorRecovery:ERROR> " + ctx.operation + " - " + ctx.detail); break; case error_severity::warning: print(MES::_war, "<ErrorRecovery:WARN> " + ctx.operation + " - " + ctx.detail); break; default: print(MES::_log, "<ErrorRecovery:INFO> " + ctx.operation + " - " + ctx.detail); break; } }` | const error_context& ctx) { stats_.total_errors++; if (ctx.severity == error_severity::fatal) { stats_.fatal_errors++; } if (ctx.recovered) { stats_.recovered_errors++; } error_history_.push_back(ctx); if (error_history_.size() > 100) { error_history_.erase(error_history_.begin()); } if (stats_.recent_errors.size() >: const error_context& ctx) { stats_.total_errors++; if (ctx.severity == error_severity::fatal) { stats_.fatal_errors++; } if (ctx.recovered) { stats_.recovered_errors++; } error_history_.push_back(ctx); if (error_history_.size() > 100) { error_history_.erase(error_history_.begin()); } if (stats_.recent_errors.size() > = 10) { stats_.recent_errors.erase(stats_.recent_errors.begin()); } stats_.recent_errors.push_back( "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx.detail ); switch (ctx.severity) { case error_severity::fatal: print(MES::_err, "<ErrorRecovery:FATAL> " + ctx.operation + " - " + ctx.detail); break; case error_severity::error: print(MES::_err, "<ErrorRecovery:ERROR> " + ctx.operation + " - " + ctx.detail); break; case error_severity::warning: print(MES::_war, "<ErrorRecovery:WARN> " + ctx.operation + " - " + ctx.detail); break; default: print(MES::_log, "<ErrorRecovery:INFO> " + ctx.operation + " - " + ctx.detail | `void` | 未提供说明 |
| `error_history_.push_back(ctx)` | ctx: ctx | `error_history_.` | 未提供说明 |
| `error_history_.erase(error_history_.begin())` | error_history_.begin(): error_history_.begin() | `error_history_.` | 未提供说明 |
| `stats_.recent_errors.erase(stats_.recent_errors.begin())` | stats_.recent_errors.begin(): stats_.recent_errors.begin() | `stats_.recent_errors.` | 未提供说明 |
| `stats_.recent_errors.push_back( "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx.detail )` | detail: "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " + ctx.operation + ": " + ctx. | `stats_.recent_errors.` | 未提供说明 |
| `case error_severity::fatal: print(MES::_err, "<ErrorRecovery:FATAL> " + ctx.operation + " - " + ctx.detail)` | _err: MES::, detail: "<ErrorRecovery:FATAL> " + ctx.operation + " - " + ctx. | `case error_severity::fatal:` | 未提供说明 |
| `case error_severity::error: print(MES::_err, "<ErrorRecovery:ERROR> " + ctx.operation + " - " + ctx.detail)` | _err: MES::, detail: "<ErrorRecovery:ERROR> " + ctx.operation + " - " + ctx. | `case error_severity::error:` | 未提供说明 |
| `case error_severity::warning: print(MES::_war, "<ErrorRecovery:WARN> " + ctx.operation + " - " + ctx.detail)` | _war: MES::, detail: "<ErrorRecovery:WARN> " + ctx.operation + " - " + ctx. | `case error_severity::warning:` | 未提供说明 |
| `default: print(MES::_log, "<ErrorRecovery:INFO> " + ctx.operation + " - " + ctx.detail)` | _log: MES::, detail: "<ErrorRecovery:INFO> " + ctx.operation + " - " + ctx. | `default:` | 未提供说明 |
| `recovery_result apply_default_recovery(const error_context& ctx) { recovery_result result; result.action_taken = recovery_action::none; switch (ctx.severity) { case error_severity::fatal: { result.success = false; result.message = "致命错误，无法恢复: " + ctx.detail; break; } case error_severity::error: { result.action_taken = recovery_action::use_default; result.success = true; result.message = "使用默认值恢复: " + ctx.operation; break; } case error_severity::warning: { result.action_taken = recovery_action::use_fallback; result.success = true; result.message = "使用回退方案: " + ctx.operation; break; } case error_severity::info: default: { result.action_taken = recovery_action::none; result.success = true; result.message = "记录信息: " + ctx.operation; break; } } return result; }` | action_taken: const error_context& ctx) { recovery_result result; result. = recovery_action::none; switch (ctx.severity | `recovery_result` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

