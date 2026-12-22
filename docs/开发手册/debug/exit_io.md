# exit_io 退出期安全写共享原语

> 适用范围：`include/debug/exit_io.hpp`（header-only）。职责：基于 `debug::detail::crash_safe_print` 的零堆零锁纪律扩展，向退出期产物提供唯一安全写文件入口；三处旧实现（rhi 退出报告、NN v3 推理 profile、NN v3 训练 profile）已全部改用。交叉链接：[README.md](./README.md)、[stacktrace.md](./stacktrace.md)、[rhi 退出报告手册](../rhi/debug/debug_exit_report.md)。路径自仓库根相对。

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [铁律与易错点](#6-铁律与易错点)
7. [最小示例](#7-最小示例)

## 1 模块定位

退出期静态析构顺序不可控，历史事故（message 静态析构竞态导致 0xC0000409 / 0xC00005）要求退出期写只走直接 I/O。该风险论证曾在同一份仓库复述三遍，T3 收敛到本头一次写清，调用点不再各自复述。

| 旧实现（已改用共享原语） | 现在调用 |
|---|---|
| rhi/debug/debug_exit_report.h | `exit_claim_once` + `exit_write_file_callback(path, writer, true)` |
| src/AI/neural_network/v3/run/profile_layer.cpp | `exit_write_file(path, data, size)` |
| src/AI/neural_network/v3/train/train_profile.cpp | `exit_write_file(path, data, size)` |

## 2 引入方式与依赖

```cpp
#include <debug/exit_io.hpp>
```

仅依赖 `<atomic>`、`<cstddef>`、`<cstdio>`；全部 inline，不产生链接依赖。

## 3 类型定义

无自有类型。

## 4 API 参考

| 符号 | 签名 | 语义 |
|---|---|---|
| `exit_claim_once` | `bool() noexcept` | 进程级一次性闸门，首个调用者得 true |
| `exit_write_file` | `bool(const char*, const void*, std::size_t) noexcept` | 二进制写句柄 + fwrite + fflush + fclose |
| `exit_write_file_callback` | `bool(const char*, Writer, bool append) noexcept` | 回调版：writer 直接写 FILE，避免整份内容的堆分配 |

## 5 行为详解

### 5.1 一次性闸门

函数内 `static std::atomic<bool>` 以常量初始化，无动态初始化、无 guard 变量、无锁。竞技态下只有一个调用者通过，用于 shutdown 与析构双触发的报告。

### 5.2 写文件

数据版以 `wb` 打开；回调版按 append 参数选 `wb` 或 `ab`（退出报告沿用追加写口径）。两者都在返回前 fflush 与 fclose，任一失败返回 false。

### 5.3 产物 schema

共享原语只替换写通道，不触碰字段名、顺序与 JSON 顶层键：`v3_profile.json`、`v3_train_profile.json` 等冻结字段零变化，既有 profile 测试回归口径不变。

## 6 铁律与易错点

- 退出期不走 message、不调用 print、不用 iostream/ofstream、不加锁、不做动态分配。
- 回调版 writer 不得抛异常、不得走 message、不得加锁；报告文本先用栈缓冲格式化再落 FILE。
- 文件打开失败要回退 stderr，不能静默丢报告（rhi 退出报告保留此行为）。
- 不要在退出期构造新的 `std::string` 承载整份报告；用回调版逐段写。

## 7 最小示例

```cpp
#include <debug/exit_io.hpp>

bool ok = debug::detail::exit_write_file("v3_profile.json", data.data(), data.size());
```

验收测试：[test_env_primitives.cpp](../../tests/debug/test_env_primitives.cpp) 覆盖统一 env 与级别映射；退出期写产物由 [test_v3_profile_layer.cpp](../../tests/ai/neural_network/v3/test_v3_profile_layer.cpp) 与 [test_v3_train_profile.cpp](../../tests/ai/neural_network/v3/test_v3_train_profile.cpp) 回归。
