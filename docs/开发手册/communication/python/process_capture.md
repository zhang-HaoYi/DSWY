# communication / python process_capture 开发手册

> 适用范围：include/communication/python/process_capture.hpp（header-only，python 子模块共享的单次命令捕获辅助）
> 命名空间：python::detail
> 职责：复用 comm::ProcessPipe 同步执行一条外部命令，捕获 stdout、stderr 与真实退出码，供 uv 调用与关键依赖实测导入取证。
> 交叉：[uv.md](./uv.md)、[../process_pipe.md](../process_pipe.md)、[tests/communication/test_robot_package_deps.cpp](../../../../tests/communication/test_robot_package_deps.cpp)。

## 目录

- [1 这个模块是什么](#1-这个模块是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 API 参考](#3-api-参考)
- [4 行为约定](#4-行为约定)
- [5 最小开始](#5-最小开始)
- [6 易错点](#6-易错点)
- [7 验收测试](#7-验收测试)

## 1. 这个模块是什么

CRT 的 popen/fgetws 捕获链在 ACP=936 下会把 UTF-8 中文路径按窄字节误解，导致子进程找不到目标或输出捕获为空。本头把 uv.cpp 早已稳定使用的 comm::ProcessPipe 等待、flush、drain 时序定为公共实现，供 python 子模块各调用点与 examples/Robot Control/src/package_manager.h 统一复用，不再新增第二套 Win32 进程/管道代码。

2026-12-25 T2 起新增 CaptureResult 与 run_capture_detailed，同时收 stdout、stderr 与退出码；原 run_capture 保留签名并委托新实现，旧调用点零回归。

## 2. 文件清单与归属

| 路径 | 归属 | 说明 |
|---|---|---|
| include/communication/python/process_capture.hpp | 头文件（本册） | CaptureResult、run_capture_detailed、run_capture |
| include/communication/process_pipe.hpp | 公共管道类 | ProcessPipe 声明，read_output/read_error/get_exit_code |
| src/communication/core/process_pipe.cpp | 公共管道实现 | Win32 与 POSIX 双分支后台读线程 |
| src/communication/python/uv.cpp | 调用点 | uv_run 经本头捕获 uv stderr 与 $LASTEXITCODE |

## 3. API 参考

| API | 参数 | 返回 |
|---|---|---|
| `python::detail::run_capture_detailed` | `executable_utf8`、`args`、`timeout_ms = 120000` | `CaptureResult`（stdout_text / stderr_text / exit_code） |
| `python::detail::run_capture` | 同上 | `std::string`（仅 stdout_text，兼容旧调用） |

| CaptureResult 字段 | 含义 |
|---|---|
| `stdout_text` | 标准输出原文 |
| `stderr_text` | 标准错误原文（uv 报错、Python Traceback） |
| `exit_code` | 进程退出码；启动失败或超时为 -1 |

## 4. 行为约定

| 约定 | 说明 |
|---|---|
| 句柄白名单 | ProcessPipe 经 PROC_THREAD_ATTRIBUTE_HANDLE_LIST 只让子进程继承标准 IO 三端，不继承父侧捕获管道写端 |
| 编码 | executable_utf8 由 ProcessPipe 内部转宽字符启动，中文路径不被 ACP 误解；Python 探测脚本另传 -X utf8 保证输出 UTF-8 |
| 时序 | read_output / read_error 为消费型接口；等进程退出 + 50ms flush 窗口后再循环取两路输出，读阶段单独给 2000ms 上限 |
| 超时 | 等待阶段超过 timeout_ms 时标记 exit_code=-1，由 ProcessPipe::stop 终止残留进程 |
| 异常 | 全部路径不抛异常；start 失败返回 exit_code=-1 与空文本 |

## 5. 最小开始

```cpp
#include "communication/python/process_capture.hpp"
#include <iostream>

int main() {
    auto r = python::detail::run_capture_detailed(
        "python", {"-c", "import sys; print('OUT'); print('ERR', file=sys.stderr); sys.exit(7)"},
        15000);
    std::cout << "exit=" << r.exit_code << " out=" << r.stdout_text << " err=" << r.stderr_text;
    return 0;
}
```

预期输出：`exit=7`，`OUT` 出现在 stdout_text，`ERR` 出现在 stderr_text。

## 6. 易错点

- 不要在进程退出前调用 read_output/read_error：读线程尚未 flush 管道，结果可能为空或截断。
- 超时与退出码 0 要区分：超时返回 -1，调用方不可当作成功。
- 需要 stderr 或退出码时必须用 run_capture_detailed；run_capture 仅返回 stdout。

## 7. 验收测试

| 测试文件 | 用例 |
|---|---|
| [tests/communication/test_robot_package_deps.cpp](../../../../tests/communication/test_robot_package_deps.cpp) | run_capture_detailed_captures_stderr_and_exit_code、probe_key_modules_detects_missing_module |
