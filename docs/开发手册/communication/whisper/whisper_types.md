# communication / whisper whisper_types 开发手册

> 模块文件：`include/communication/whisper/whisper_types.hpp`（header-only 纯类型，无对应 `.cpp`）
> 命名空间：`whisper`
> 职责：定义转写选项、分段、结果与模型条目结构。
> 交叉：使用方 [whisper_wrapper.md](./whisper_wrapper.md)。

## 1. 模块定位

纯结构体定义，无函数、无依赖（仅 `<string> <vector>`）。

## 2. 类型定义

### 2.1 whisper_options

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `model` | `string` | `"base"` | 模型名（tiny/base/small/medium/large/turbo） |
| `language` | `string` | `""` | 语言；空则 worker 自动检测（命令行仅在非空时追加 `--language`） |
| `task` | `string` | `"transcribe"` | 任务类型（transcribe/translate） |
| `output_format` | `string` | `"json"` | 输出格式 |
| `temperature` | `float` | `0.0f` | 采样温度；**仅 >0 时才拼 `--temperature`** |
| `verbose` | `bool` | `false` | 是否详细（`--verbose True/False`） |
| `enable_segments` | `bool` | `false` | 分段（transcribe 实现当前未据此处理，见 whisper_wrapper.md 待确认） |

### 2.2 whisper_segment

| 字段 | 类型 | 说明 |
|---|---|---|
| `start_sec` | `double` | 起始秒 |
| `end_sec` | `double` | 结束秒 |
| `text` | `string` | 分段文本 |

> 注意：`whisper_segment` 字段**无默认初值**；构造未初始化时值不确定，使用前置入 vectors 时建议显式赋值。

### 2.3 whisper_result

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `success` | `bool` | false | 是否成功 |
| `full_text` | `string` | "" | 完整文本（朴素解析，见 wrapper §5.1 警告） |
| `language` | `string` | "" | 语言 |
| `audio_duration_sec` | `double` | 0.0 | 音频时长（wrapper 未填充，恒 0） |
| `processing_time_ms` | `double` | 0.0 | 处理耗时 |
| `segments` | `vector<whisper_segment>` | 空 | 分段（当前实现不填充） |
| `raw_json` | `string` | "" | 原始 JSON 文本 |
| `output_path` | `string` | "" | 输出 JSON 文件路径 |
| `error_msg` | `string` | "" | 失败原因 |

### 2.4 model_entry

| 字段 | 说明 |
|---|---|
| `name` | 模型名 |
| `exists_local` | 本地是否已存在 `<models_dir>/<name>.pt` |
| `path` | 期望路径 |

> ⚠️ `model_entry` 的 `exists_local`（bool）**无默认初值**，由 `list_models` 填充时赋值；单独构造该结构体时需自行初始化。

## 3. 常见问题

- **`audio_duration_sec`/`segments` 总是空/0**：当前 `transcribe` 实现未填充这两项（见 whisper_wrapper.md §5.1 流程，只填 full_text/language/raw_json/output_path/processing_time_ms）。需要分段请解析 `raw_json`。
