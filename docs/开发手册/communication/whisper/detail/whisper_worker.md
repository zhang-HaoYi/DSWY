# communication / whisper detail/whisper_worker 开发手册

> 模块文件：声明 `include/communication/whisper/detail/whisper_worker.hpp`，实现 `src/communication/whisper/detail/whisper_worker.cpp`
> 命名空间：`whisper::detail`
> 职责：`whisper_worker.exe` 子进程封装——拼命令行、经 popen 执行、按时长超时、收集输出。
> 交叉：调用方 [../whisper_wrapper.md](../whisper_wrapper.md)、路径 [whisper_config.md](./whisper_config.md)。

## 1. 模块定位

把 `whisper_worker.exe <args>` 经 `_popen`/`popen` 执行，逐行读 stdout（可选回调），按 `timeout_sec` 控制时长，返回 `worker_result`。

## 2. 类型定义

### 2.1 worker_result

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `success` | `bool` | false | `exit_code == 0` |
| `output` | `string` | "" | 全部 stdout（含逐行回调累积） |
| `error` | `string` | "" | 失败原因（popen 失败/超时/非零退出） |
| `exit_code` | `int` | 0 | `_pclose`/`pclose` 返回值 |

## 3. API 参考

```cpp
using OutputCallback = std::function<void(const std::string&)>;
static worker_result exec(const std::string& worker_path,
                          const std::vector<std::string>& args,
                          int timeout_sec = 300,
                          OutputCallback output_cb = nullptr);
static worker_result exec_command(const std::string& command,
                                  int timeout_sec = 300,
                                  OutputCallback output_cb = nullptr);
```

| API | 行为（与实现一致） |
|---|---|
| `exec(worker_path, args, ...)` | 拼 `"<worker_path>" "arg1" "arg2" ...`（每段双引号包裹）→ 转调 `exec_command` |
| `exec_command(command, ...)` | ① `_popen`/`popen(command,"r")`；② `!pipe`→`error="popen() failed"`；③ `fgets` 循环，每行入 `output` 并触发 `output_cb`；④ 每行检查累计秒数 > `timeout_sec` → `_pclose`/`pclose` 后 `success=false`、`error="timeout after Ns"` 返回；⑤ 读完 `_pclose` 取 `exit_code`；⑥ `success=(exit_code==0)`，失败时 `error="process exited with code N"` |

## 4. 行为详解

> ⚠️ **超时检查在 fgets 循环内**：`exec_command` 仅在"读到新一行"时才比对耗时；若子进程长时间**无任何输出**但仍在运行，`fgets` 阻塞，超时不会被触发。即超时是"输出驱动"的，不是硬墙钟。对静默长时间运行的 worker 不适用此超时。
>
> ⚠️ **stderr 未被单独捕获**：`popen` 只接 stdout；whisper_worker 若把进度/错误写 stderr，`exec_command` 拿不到（`output` 仅 stdout，`error` 仅在超时/非零/启动失败时填）。这与 docker_transport 的 `2>&1` 不同——本模块命令**未**加 `2>&1`。
>
> ⚠️ **每段参数双引号包裹**：`exec` 给每个 arg 加 `"..."`；含双引号的参数会破坏命令结构，调用方需保证 args 不含裸双引号。

## 5. 完整示例

```cpp
#include <communication/whisper/detail/whisper_worker.hpp>
int main() {
    std::string worker = whisper::detail::whisper_config::resolve_worker();
    auto r = whisper::detail::whisper_worker::exec(
        worker, {"audio.wav","--model","base","--task","transcribe"}, 300);
    if (r.success) {
        // r.output 含 worker stdout；真正结果文件在 --output_dir 下
    } else {
        // r.error 为原因
    }
    return 0;
}
```

## 待确认清单

- [ ] `_pclose` 在 Windows 返回的是进程退出码原值还是被 `<<8`/编码，未单独验证；本手册按"exit_code==0 即成功"的实现语义描述。
