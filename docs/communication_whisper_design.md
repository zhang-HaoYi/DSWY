# Communication Whisper 子封装设计方案

## 1. 概述

为 `communication` 模块新增 `whisper` 子模块，封装 OpenAI Whisper 语音识别模型（通过 `whisper_worker.exe` 运行时），提供 C++ 调用接口。

- **运行时**: `res/bin/whisper-runtime/whisper_worker.exe`（PyInstaller 打包的 OpenAI Whisper 发行版）
- **外部依赖**: 无（运行时自包含 Python 3.11 + PyTorch + Whisper）
- **构建条件**: `find_program` 发现 `whisper_worker.exe` → STATIC 库，未发现 → INTERFACE 空目标
- **链接**: `mylib_communication`(process_pipe) + `mylib_message`(日志) + `mylib_thread`(线程池) + `mylib_file`(路径)

## 2. 文件结构

```
include/communication/whisper/
├── whisper_wrapper.hpp           # 主 API 类
├── whisper_types.hpp             # 选项 / 结果 / 模型信息
├── README.md
└── detail/
    ├── whisper_config.hpp        # 运行时路径发现（基于 file::path）
    └── whisper_worker.hpp        # whisper_worker.exe 子进程封装

src/communication/whisper/
├── whisper_wrapper.cpp
├── CMakeLists.txt
└── detail/
    ├── whisper_config.cpp
    └── whisper_worker.cpp
```

## 3. 构建集成

| 项 | 方案 |
|---|---|
| **CMake 条件** | `find_program(whisper_worker.exe)` 在 `${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/` |
| **库目标** | 找到 → `mylib_whisper` STATIC；未找到 → 空 INTERFACE |
| **链接** | `mylib_communication` + `mylib_message` + `mylib_thread` + `mylib_file` |
| **注册** | `src/communication/CMakeLists.txt` → `add_subdirectory(whisper)` |
| **聚合头** | `communication_module.hpp` → `#include "whisper/whisper_wrapper.hpp"` |

## 4. 命名空间 & 数据结构

**命名空间**: `whisper`（flat namespace，遵循 `aria2_rpc` 风格）

### whisper_types.hpp

```cpp
namespace whisper {

struct whisper_options {
    std::string  model            = "base";       // tiny/base/small/medium/large/turbo
    std::string  language         = "";           // 空=自动检测
    std::string  task             = "transcribe"; // transcribe | translate
    std::string  output_format    = "json";
    float        temperature      = 0.0f;
    bool         verbose          = false;
    bool         enable_segments  = false;        // 是否解析逐句时间戳
};

struct whisper_segment {
    double start_sec;
    double end_sec;
    std::string text;
};

struct whisper_result {
    bool        success              = false;
    std::string full_text;
    std::string language;
    double      audio_duration_sec   = 0.0;
    double      processing_time_ms   = 0.0;
    std::vector<whisper_segment> segments;   // enable_segments=true 时填充
    std::string raw_json;
    std::string output_path;                  // 保存在 res/tmp/ 的 JSON 路径
    std::string error_msg;
};

struct model_entry {
    std::string  name;
    bool         exists_local;
    std::string  path;
};

} // namespace whisper
```

## 5. 路径规划（基于 file::path）

```
<exe_dir>/                            ← file::get_executable_path()
├── res/
│   ├── bin/whisper-runtime/
│   │   └── whisper_worker.exe        ← 运行时（由 CMake 发现）
│   ├── models/whisper/
│   │   ├── base.pt                   ← whisper_worker 自动下载后 C++ 拷贝至此
│   │   ├── small.pt
│   │   └── ...
│   └── tmp/                          ← 转录输出 JSON 保存目录（自动创建）
```

### whisper_config 职责

```cpp
namespace whisper::detail {

class whisper_config {
public:
    static std::string exe_dir();           // file::get_executable_path()
    static std::string worker_path();       // 定位 whisper_worker.exe（多级 fallback）
    static std::string models_dir();        // <exe_dir>/res/models/whisper/
    static std::string temp_dir();          // <exe_dir>/res/tmp/

    static bool     is_available();
    static std::string version();
    static std::string resolve_worker();
    static std::string resolve_model(const std::string& name);

private:
    static std::string s_exe_dir_cache;
};

} // namespace whisper::detail
```

路径发现优先级：
1. `<exe_dir>/res/bin/whisper-runtime/whisper_worker.exe`
2. `file::where("whisper_worker.exe")` 全盘搜索
3. 环境变量 `WHISPER_RUNTIME_PATH`

## 6. 主 API

### whisper_wrapper.hpp

```cpp
namespace whisper {

class MYLIB_API whisper_wrapper {
public:
    whisper_wrapper();
    ~whisper_wrapper();

    // ========== 一次调用 (One-shot) ==========

    /// 同步转录，输出 JSON 保存至 res/tmp/
    whisper_result transcribe(
        const std::string& audio_path,
        const whisper_options& opts = {});

    /// 异步转录（mylib_thread 线程池提交）
    task_token<whisper_result> transcribe_async(
        const std::string& audio_path,
        const whisper_options& opts = {});

    // ========== 模型管理 ==========

    /// 获取所有模型状态（已下载/未下载）
    static std::vector<model_entry> list_models();

    /// 下载指定模型
    static bool download_model(const std::string& model_name);

    /// 检查模型文件是否已存在
    static bool is_model_downloaded(const std::string& model_name);

    /// 获取模型文件完整路径（如未下载则返回空）
    static std::string model_path(const std::string& model_name);

    // ========== 工具 ==========

    static bool is_available();
    static std::string runtime_path();
    static std::string temp_dir();
    static std::string models_dir();

private:
    struct impl;
    std::unique_ptr<impl> pimpl_;
};

} // namespace whisper
```

### 后台保活模式（v2.0 预留，本次不实现）

方案 B：利用 bundled Python 运行时启动常驻 daemon 脚本，通过 stdin/stdout JSON 通信。

```cpp
// 以下接口 v2.0 再添加:
// bool start_background(const whisper_options& opts);
// void stop_background();
// bool is_background_running() const;
// void feed_audio(const std::vector<float>& pcm_f32);
// std::string get_partial_result();
// std::string get_final_result();
// void on_partial(std::function<void(const std::string&)> cb);
// void on_final(std::function<void(const std::string&)> cb);
```

## 7. 一次调用实现流程

```
transcribe("audio.wav", opts)
  │
  ├─ [1] whisper_config::resolve_worker()
  │     失败 → print(MES::_err, "whisper: runtime not found")
  │          → result{success=false}
  │
  ├─ [2] 确保输出目录:
  │     file::mkdir(whisper_config::temp_dir())
  │     创建子目录: <temp_dir>/whisper_<timestamp>_<rand4>/
  │
  ├─ [3] 组装命令:
  │     "<worker_path>" "<audio_path>"
  │       --model <opts.model>
  │       --task <opts.task>
  │       --language <opts.language>
  │       --output_format json
  │       --output_dir "<out_dir>"
  │       --verbose <opts.verbose ? "True" : "False">
  │
  ├─ [4] ProcessPipe::exec(command, timeout=300s)
  │     失败 → print(MES::_err, "whisper: exec failed: {}", msg)
  │     超时 → print(MES::_war, "whisper: timeout after {}s, retrying...", t)
  │
  ├─ [5] 在 out_dir 中找到最大的 .json 文件
  │
  ├─ [6] 解析 JSON:
  │     opts.enable_segments?
  │       → 完整解析 segments + full_text
  │       : → 只取 full_text
  │
  ├─ [7] result.output_path = <out_dir>/<file.json>
  │
  └─ [8] 返回 result
```

异步版本直接包装同步版本，通过 `thread::thread_pool::get_instance().submit()` 提交。

## 8. 模型管理实现

### download_model

```
download_model("base")
  │
  ├─ [1] 检查是否已存在:
  │     if (is_model_downloaded("base"))
  │         print(MES::_inf, "whisper: model '{}' already exists", name);
  │         return true;
  │
  ├─ [2] print(MES::_inf, "whisper: downloading model '{}', this may take a while...", name);
  │
  ├─ [3] ProcessPipe::exec(["<worker>", "--download-model", name, "--model-dir", models_dir()])
  │     输出流转发: print(MES::_log, "whisper: download: {}/{}", bytes, total);
  │
  ├─ [4] 检查结果:
  │     成功 → print(MES::_inf, "whisper: model '{}' downloaded to {}", name, path)
  │     失败 → print(MES::_err, "whisper: failed to download model '{}': {}", name, msg)
  │
  └─ 返回 true/false
```

### list_models

遍历 `res/models/whisper/` 目录，与内置已知模型名表（tiny/base/small/medium/large/turbo）比对，标记每个模型的 `exists_local` 状态。

## 9. 日志等级规范

| 等级 | 调用 | 终端可见 | 写入文件 | 适用场景 |
|------|------|---------|---------|---------|
| LOG | `print(MES::_log, ...)` | ❌ 默认过滤 | ✅ | 内部流转：子进程参数、目录创建、JSON 解析进度、下载字节数 |
| INFO | `print(MES::_inf, ...)` | ✅ | ✅ | 用户必须知道：转录成功（含耗时）、模型下载完成、模型不存在 |
| WARN | `print(MES::_war, ...)` | ✅ | ✅ | 可恢复异常：超时重试、临时文件清理失败、子进程非零退出 |
| ERROR | `print(MES::_err, ...)` | ✅ | ✅ | 不可恢复：运行时找不到、模型下载失败、子进程崩溃 |

### 各流程日志点

**transcribe**:
- `print(MES::_log, "whisper: transcribe start, audio={}, model={}", path, model)`
- `print(MES::_log, "whisper: worker path resolved to {}", path)`
- `print(MES::_log, "whisper: created temp dir {}", dir)`
- `print(MES::_log, "whisper: executing: {}", cmd)`
- 成功 → `print(MES::_inf, "whisper: transcribe done in {}ms", t)`
- 失败 → `print(MES::_err, "whisper: exec failed: {}", msg)`
- 超时 → `print(MES::_war, "whisper: timeout after {}s, retrying...", t)`
- `print(MES::_log, "whisper: parsing output: {}", path)`
- `print(MES::_log, "whisper: returning result, segments={}", n)`

**download_model**:
- 已存在 → `print(MES::_inf, "whisper: model '{}' already exists", name)`
- 开始 → `print(MES::_inf, "whisper: downloading model '{}', this may take a while...", name)`
- 进度 → `print(MES::_log, "whisper: download: {}/{} ({}%)", bytes, total, pct)`
- 完成 → `print(MES::_inf, "whisper: model '{}' downloaded to {}", name, path)`
- 失败 → `print(MES::_err, "whisper: failed to download model '{}': {}", name, msg)`

**list_models**:
- `print(MES::_log, "whisper: scanning models dir {}", path)`
- `print(MES::_log, "whisper: found {} models, {} downloaded", n, m)`

## 10. 实现步骤（执行顺序）

| # | 内容 | 文件 |
|---|------|------|
| 1 | `whisper_types.hpp` — 数据结构定义 | `include/communication/whisper/whisper_types.hpp` |
| 2 | `whisper_config.hpp/cpp` — 路径发现 | `include/.../detail/whisper_config.hpp` + `src/.../detail/whisper_config.cpp` |
| 3 | `whisper_worker.hpp/cpp` — 子进程封装 | `include/.../detail/whisper_worker.hpp` + `src/.../detail/whisper_worker.cpp` |
| 4 | `whisper_wrapper.hpp/cpp` — 主 API | `include/.../whisper_wrapper.hpp` + `src/.../whisper_wrapper.cpp` |
| 5 | `CMakeLists.txt` — 条件构建 | `src/communication/whisper/CMakeLists.txt` |
| 6 | 修改 `src/communication/CMakeLists.txt` | 添加 `add_subdirectory(whisper)` |
| 7 | 修改 `communication_module.hpp` | 添加 `#include "whisper/whisper_wrapper.hpp"` |
| 8 | `README.md` — 文档 | `include/communication/whisper/README.md` |

## 11. 不纳入 v1.0

- 后台保活模式（v2.0 实现）
- 更新检查与自动更新
- 实时麦克风流式输入
- VAD 语音活动检测
