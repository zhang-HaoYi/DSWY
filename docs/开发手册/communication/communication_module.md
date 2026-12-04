# communication / communication_module 开发手册

> 模块文件：`include/communication/communication_module.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`comm`　CMake 目标：`mylib_communication`
> 职责：聚合入口头，一次包含核心通信 + whisper + docker。
> 交叉：分支总览 [README.md](./README.md)。

## 1. 模块定位

本头不做任何逻辑，只是把常用入口打包：

```cpp
#pragma once
#include "communication.hpp"
#include "process_pipe.hpp"
#include "shell.hpp"
#include "whisper/whisper_wrapper.hpp"
#include "docker/docker_ipc.hpp"

namespace comm {
using Communication = Communication;   // 头注释称"类型别名，方便使用"
using ProcessPipe   = ProcessPipe;
}
```

设计要点（与实现一致）：
1. **聚合范围**：仅核心三件套 + whisper + docker，**不含** adb / aria2 / ffmpeg / python（这些需各自单独 include）。
2. **自引用别名**：`using Communication = Communication;`、`using ProcessPipe = ProcessPipe;` 是同义重声明（自赋值），无实际效果，属历史遗留写法。

## 2. 引入方式与依赖

```cpp
#include <communication/communication_module.hpp>
```

```text
communication_module.hpp
├── communication.hpp        → comm::Communication
├── process_pipe.hpp         → comm::ProcessPipe
├── shell.hpp                → comm::shell / comm::shell_w
├── whisper/whisper_wrapper.hpp  → whisper::whisper_wrapper（含 thread/task_token.hpp）
└── docker/docker_ipc.hpp    → docker_ipc::docker_client（含 nlohmann/json.hpp）
```

> ⚠️ **本头会间接拉入 `nlohmann/json`**：`docker_ipc.hpp` 经 `docker_types.hpp` 包含 `nlohmann/json.hpp`。因此 core 目标 `mylib_communication` 在 CMake 里 PUBLIC 传递 `nlohmann_json::nlohmann_json`，否则消费者找不到 json 头（见 `src/communication/core/CMakeLists.txt` 注释）。不想引入 json 时，请直接 include `communication.hpp`/`process_pipe.hpp`/`shell.hpp`，不要用本伞头。

## 3. API 参考

本头无自有 API，仅转发。可用符号 = 被包含各头之并集。

## 4. 完整示例

```cpp
#include <communication/communication_module.hpp>

int main() {
    comm::ProcessPipe pipe("ping.exe", {"-n","1","127.0.0.1"});   // 核心
    (void)pipe.start();
    pipe.stop();
    std::string out = comm::shell("echo ok");                     // 核心
    (void)out;
    // 也可在此文件中直接用 whisper::whisper_wrapper / docker_ipc::docker_client
    return 0;
}
```

## 5. 常见问题

- **adb/aria2 包含不进来**：本伞头不含它们，需单独 include（见 [adb/](./adb/adb_session.md)、[aria2_rpc.md](./aria2/aria2_rpc.md)）。
- **`using X = X` 是干嘛的**：无功能，历史遗留；删之不影响编译。
