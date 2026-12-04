# communication / docker docker_result 开发手册

> 模块文件：`include/communication/docker/docker_result.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`docker_ipc`
> 职责：仅暴露 `docker_result<T>` 别名，便于调用方按需最小包含。
> 交叉：定义本体见 [docker_error.md](./docker_error.md)。

## 1. 模块定位

```cpp
#pragma once
#include "docker_error.hpp"
namespace docker_ipc {
template<typename T>
using docker_result = mylib::result<T, docker_error>;
}
```

这是 `docker_error.hpp` 中同一别名的再导出薄封装，使只关心结果类型（不关心枚举细节）的代码可直接包含本头。

## 2. 常见问题

- **与 docker_error.hpp 的别名重复？** 两者定义等价（同一模板别名）。本头只 `#include docker_error.hpp` 不引入 `docker_types.hpp`，包含更轻。
- **何时包含本头**：仅在自定义函数返回 `docker_result<T>` 且不需要枚举值/类型结构体时。多数场景直接包含 `docker_ipc.hpp` 即可。
