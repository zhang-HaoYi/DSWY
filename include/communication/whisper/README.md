# Whisper 语音识别模块

## 概述

封装 OpenAI Whisper 语音识别模型（通过 `whisper_worker.exe` 运行时），提供 C++ 调用接口。

## 依赖

- 运行时：`res/bin/whisper-runtime/whisper_worker.exe`（PyInstaller 打包的 OpenAI Whisper 发行版）
- 外部依赖：无（运行时自包含 Python 3.11 + PyTorch + Whisper）

## 使用示例

```cpp
#include <communication/whisper/whisper_wrapper.hpp>

// 检查是否可用
if (!whisper::whisper_wrapper::is_available()) {
    return;
}

// 同步转录
whisper::whisper_wrapper wrapper;
whisper::whisper_options opts;
opts.model = "base";
opts.language = "zh";

auto result = wrapper.transcribe("audio.wav", opts);
if (result.success) {
    // result.full_text 包含转录文本
}

// 异步转录
auto token = wrapper.transcribe_async("audio.wav", opts);
auto async_result = token.get();

// 模型管理
auto models = whisper::whisper_wrapper::list_models();
whisper::whisper_wrapper::download_model("base");
```

## 文件结构

```
whisper/
├── whisper_wrapper.hpp       # 主 API 类
├── whisper_types.hpp         # 类型定义
├── detail/
│   ├── whisper_config.hpp    # 路径发现
│   └── whisper_worker.hpp    # 子进程封装
```

## 构建条件

CMake 会在 `${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/` 目录查找 `whisper_worker.exe`：
- 找到 → `mylib_whisper` STATIC 库
- 未找到 → 空 INTERFACE 目标
