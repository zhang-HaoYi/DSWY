# communication / whisper whisper_wrapper 开发手册

> 模块文件：声明 `include/communication/whisper/whisper_wrapper.hpp`，实现 `src/communication/whisper/whisper_wrapper.cpp`
> 命名空间：`whisper`　CMake 目标：whisper 子模块（依赖 communication + file + thread）
> 职责：经 `whisper_worker.exe`（PyInstaller 打包的 OpenAI Whisper 运行时）做语音转写与模型管理。
> 交叉：类型 [whisper_types.md](./whisper_types.md)、路径 [detail/whisper_config.md](./detail/whisper_config.md)、子进程 [detail/whisper_worker.md](./detail/whisper_worker.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`whisper::whisper_wrapper` 是面向外部的转写门面：把音频路径 + 选项拼成 `whisper_worker.exe` 的 argv，执行后从输出目录读取最大 `.json` 并解析。

设计要点（与实现一致）：
1. **不内嵌模型**：运行时为外部 `whisper_worker.exe`，模型为 `<models_dir>/<name>.pt`；库仅做进程调用与结果解析。
2. **transcribe 返回结构体（非 result）**：`whisper_result` 含 `success/error_msg`，失败置 `success=false` 并填 `error_msg`，不抛不返回 result。模型/可用性 API 才用 `whisper_result_t<void>`（= `comm_result`）。
3. **异步走 thread_pool**：`transcribe_async` 经 `thread::thread_pool::get_instance().submit(...)` 返回 `task_token<whisper_result>`。

## 2. 引入方式与依赖

```cpp
#include <communication/whisper/whisper_wrapper.hpp>
```
头依赖：`whisper_types.hpp`、`config.hpp`、`../communication_error.hpp`、`<thread/task_token.hpp>`；实现含 `file/path.hpp`、`message/print.hpp`、`thread/pool.hpp`。

## 3. 类型定义

`whisper_result`、`whisper_options`、`whisper_segment`、`model_entry` 见 [whisper_types.md](./whisper_types.md)。别名 `whisper::whisper_result_t<T>` = `comm::comm_result<T>`。

## 4. API 参考

```cpp
whisper_wrapper();  ~whisper_wrapper();          // 禁拷贝
whisper_result transcribe(const std::string& audio_path, const whisper_options& opts = {});
thread::task_token<whisper_result> transcribe_async(const std::string& audio_path, const whisper_options& opts = {});
static std::vector<model_entry> list_models();
static whisper_result_t<void> download_model(const std::string& model_name);
static bool is_model_downloaded(const std::string& model_name);
static std::string model_path(const std::string& model_name);
static bool is_available();
static std::string runtime_path();
static std::string temp_dir();
static std::string models_dir();
```

| API | 返回/行为（与实现一致） |
|---|---|
| `transcribe` | 见 §5.1 流程；`worker` 空→`error_msg="whisper runtime not found"`；建临时输出目录失败→错误；worker 失败→`error_msg=worker.error`；无输出 JSON→`error_msg="no output JSON found"`；成功 `success=true` 并填 `full_text/language/raw_json/output_path/processing_time_ms` |
| `transcribe_async` | 提交 lambda 到线程池，返回 `task_token`；`.get()` 拿 `whisper_result` |
| `list_models` | 固定集合 `{tiny,base,small,medium,large,turbo}`，对每个查 `<models_dir>/<name>.pt` 是否存在，填 `model_entry{name,exists_local,path}` |
| `download_model(name)` | 已存在→success；worker 空→`whisper_not_available`；跑 `worker --download-model <name> --model-dir <models_dir>`（timeout 600s，带进度回调日志）；成功 success，失败 `download_failed` |
| `is_model_downloaded` | `!resolve_model(name).empty()` |
| `model_path` | `resolve_model(name)` |
| `is_available` | `whisper_config::is_available()` |
| `runtime_path/temp_dir/models_dir` | 转 `whisper_config::` 对应方法 |

> ⚠️ **`transcribe` 硬编码 timeout=300s、`download_model` 600s**：worker 超时被记为失败（`error_msg="timeout after ...s"`），见 whisper_worker.md。长音频/大模型下载需留意上限。

## 5. 行为详解

### 5.1 transcribe 流程（与实现一致）

```text
transcribe(audio_path, opts)
1. resolve_worker()；空 → 返回错误结果
2. temp_dir() 建目录（file::mkdir，已存在 ok）
3. 生成子目录 whisper_<ms>_<rand4>，mkdir；失败 → 错误结果
4. 组 args：audio_path --model <m> --task <t> [--language <l>]
            --output_format <f> --output_dir <sub> --verbose <True|False>
            [temperature>0 时 --temperature <x>]
5. whisper_worker::exec(worker, args, 300)；计 processing_time_ms
6. worker.success 假 → error_msg=worker.error
7. 在 sub 目录中找「最大」的 .json 文件；无 → error_msg="no output JSON found"
8. 读 JSON 文本入 raw_json/output_path
9. 朴素字符串查找提取 "text"→full_text，"language"→language
10. success=true 返回
```

> ⚠️ **结果解析是朴素子串查找，不是 JSON 解析**：`full_text`/`language` 用 `find("\"text\"")`→取后续引号内文本（见实现）。**不处理转义字符**（如文本内含 `\"`、`\n` 会被原样截断或含反斜杠）；`segments` 仅在 `enable_segments` 时由上层另行填充，transcribe 本身不解析分段。需要完整结构化结果应自行用 `raw_json` 再解析。

### 5.2 输出文件选择

取输出目录里**体积最大**的 `.json`（多文件时倾向完整结果文件）。

## 6. 完整示例

```cpp
#include <communication/whisper/whisper_wrapper.hpp>
#include <iostream>

int main() {
    if (!whisper::whisper_wrapper::is_available()) { std::cerr << "runtime 不可用\n"; return 1; }
    if (!whisper::whisper_wrapper::is_model_downloaded("base")) {
        auto d = whisper::whisper_wrapper::download_model("base");
        if (!d.ok()) { std::cerr << "下载失败: " << d.error_string() << "\n"; return 1; }
    }
    whisper::whisper_wrapper w;
    whisper::whisper_options opts; opts.model = "base"; opts.language = "zh";
    auto r = w.transcribe("audio.wav", opts);
    if (r.success) std::cout << r.full_text << "\n";
    else std::cerr << "转写失败: " << r.error_msg << "\n";
    return 0;
}
```

## 7. 常见问题

- **`error_msg="whisper runtime not found"`**：`resolve_worker()` 空，即未找到 `whisper_worker.exe`。检查运行时目录布局（见 whisper_config.md）。
- **`no output JSON found`**：worker 成功退出但输出目录无 `.json`（`--output_format` 不符或 worker 写到他处）。确认 `opts.output_format`（默认 `json`）。
- **full_text 含 `\n` 字面量**：朴素解析不解 JSON 转义（见 §5.1 警告）；需要干净文本用 `raw_json` 自行 `nlohmann::json::parse`。
- **异步任务**：`transcribe_async(...).get()` 阻塞取结果；线程池需已初始化（见 thread 模块）。

## 待确认清单

- [ ] `whisper_options::enable_segments` 在 transcribe 实现中未见对应处理分支（args 未拼分段选项、segments 不填充），该字段实际效果待核。
- [ ] 模型集合硬编码 `{tiny,base,small,medium,large,turbo}`，新增模型需改 `list_models`；`resolve_model` 命名规则见 whisper_config.md。
