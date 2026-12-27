# communication / whisper detail/whisper_config 开发手册

> 模块文件：声明 `include/communication/whisper/detail/whisper_config.hpp`，实现 `src/communication/whisper/detail/whisper_config.cpp`
> 命名空间：`whisper::detail`　依赖：`file`（`get_executable_path`/`where`/`sf`）、`message`
> 职责：发现 whisper 运行时（`whisper_worker.exe`）路径与模型/临时目录布局。
> 交叉：调用方 [../whisper_wrapper.md](../whisper_wrapper.md)、子进程 [whisper_worker.md](./whisper_worker.md)。

## 1. 模块定位

全静态方法，内部用 `static std::string s_exe_dir_cache` 缓存可执行文件目录（进程内首次访问后复用）。

## 2. API 参考

```cpp
static std::string exe_dir();        // file::get_executable_path().parent_path()，带缓存
static std::string worker_path();    // = resolve_worker()
static std::string models_dir();     // exe_dir() + "/res/models/whisper"
static std::string temp_dir();       // exe_dir() + "/res/tmp"
static bool        is_available();   // !resolve_worker().empty()
static std::string version();        // "1.0.0"
static std::string resolve_worker();
static std::string resolve_model(const std::string& name);
```

### 2.1 resolve_worker 查找顺序（与实现一致）

| 步骤 | 规则 |
|---|---|
| 1 | `exe_dir()/res/bin/whisper-runtime/whisper_worker.exe` 存在 → 返回 |
| 2 | `file::where("whisper_worker.exe", exe_dir()+"/res", where_options(...))` 命中 → 返回首个 |
| 3 | 环境变量 `DSWY_WHISPER_RUNTIME_PATH`（经 `dswy::debug::env_on` 读取，自动回退旧键 `MYLIB_WHISPER_RUNTIME_PATH`；另显式回退无前缀旧键 `WHISPER_RUNTIME_PATH`）含 `whisper_worker` → 返回 |
| 4 | 全部失败 → 返回 `""` |

### 2.2 resolve_model

`models_dir() + "/" + name + ".pt"` 存在则返回该路径，否则返回 `""`。

> ⚠️ **路径基于 `exe_dir()`（程序所在目录），与当前工作目录无关**：运行时/模型/临时目录均相对可执行文件位置。部署时 `res/bin/whisper-runtime/`、`res/models/whisper/`、`res/tmp/` 需随 exe 同级放置，或用 `DSWY_WHISPER_RUNTIME_PATH`（兼容旧键 `WHISPER_RUNTIME_PATH`）兜底。
>
> ⚠️ **`is_model_downloaded`/`model_path` 依赖 `.pt` 命名**：`resolve_model` 固定 `name + ".pt"`；whisper_worker 若以别的文件名/目录落盘，会判为"未下载"。

## 3. 完整示例

```cpp
#include <communication/whisper/detail/whisper_config.hpp>
int main() {
    bool ok = whisper::detail::whisper_config::is_available();
    std::string models = whisper::detail::whisper_config::models_dir();
    std::string base = whisper::detail::whisper_config::resolve_model("base"); // 已下载则非空
    (void)ok; (void)models; (void)base;
    return 0;
}
```
