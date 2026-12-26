# docker-helper

Docker 容器管理平台示例程序，采用**前端 + 后端**分离架构：

- **默认模式（前端）**：检测后端进程、启动后端、发送关闭指令。
- **`server` 模式（后端）**：启动本地 HTTP 服务器，返回 `docker-web.html` 管理页面。

## 目录结构

```
docker-helper/
├── CMakeLists.txt      # 构建配置
├── main.cpp            # 主程序入口
├── README.md           # 本文件
└── res/
    └── docker-web.html # Web 管理界面资源
```

## 依赖

docker-helper 依赖 mylib 的以下模块：

- `mylib_parser`：命令行参数解析（`parser::argparse`）。
- `mylib_file`：文件路径与读取（`file::get_executable_path`、`file::read_text`）。
- `mylib_network`：HTTP 服务器与客户端（`network::api::http_server/http_client`）。
- `mylib_message`：日志输出（`LOG_INFO` 等）。
- `mylib_communication`：子进程管理（`comm::ProcessPipe`）。
- `mylib_runtime`：线程池初始化（`thread::get_pool`）。

## 构建

### Windows（MSVC）

```powershell
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=<vcpkg_root>/scripts/buildsystems/vcpkg.cmake
cmake --build build --target docker-helper --config Release
```

构建完成后，可执行文件位于 `build/bin/Release/docker-helper/docker-helper.exe`（Debug 为 `build/bin/Debug/docker-helper/docker-helper.exe`），资源文件 `res/docker-web.html` 会通过 `POST_BUILD` 自动复制到 exe 同级的 `res/`；平台部署的 D3D12/DXC 运行时与 app-local 运行时 DLL 同样随 exe 目录落位。

### Linux（GCC/Clang）

```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --target docker-helper
```

构建完成后，可执行文件位于 `build/bin/Release/docker-helper/docker-helper`（单配置生成器按 `CMAKE_BUILD_TYPE` 取 Release 或 Debug；Debug 为 `build/bin/Debug/docker-helper/docker-helper`），资源文件 `res/docker-web.html` 会通过 `POST_BUILD` 自动复制到 `build/bin/Release/docker-helper/res/`。

#### Linux 依赖要求

- CMake 3.20+
- GCC 11+ 或 Clang 14+
- C++20 支持
- POSIX 环境（`pthread`、`dl`、`rt`）

> 当前实现使用 `fork()` + `execvp()` + `poll()` 实现子进程管理；`ProcessPipe::detach()` 后子进程将独立运行。

## 运行

### 启动后端（服务器模式）

```bash
./docker-helper server --port 8080
```

访问：

- 管理页面：`http://127.0.0.1:8080/docker-web`
- 健康检查：`http://127.0.0.1:8080/health`
- 关闭接口：`POST http://127.0.0.1:8080/shutdown`

> 后端默认绑定 `0.0.0.0:port`，兼容 `localhost` 在部分系统上优先解析为 IPv6（`::1`）的情况。推荐直接使用 `127.0.0.1` 访问。

### 启动前端（默认模式）

```bash
./docker-helper --port 8080
```

前端会自动检测后端是否运行，若未运行则启动后端并脱离，随后进入交互式命令行：

- `quit` / `exit` / `q`：发送关闭指令并退出。
- `open`：在系统默认浏览器中打开管理页面。
- `status`：查看后端运行状态。
- `help`：显示帮助信息。

## Web 前端 API 约定

`docker-web.html` 已重构为**API 优先、本地演示数据兜底**的架构。页面加载时会依次尝试调用以下 REST API，若后端尚未实现或请求失败，则自动使用 `FALLBACK_DATA` 中的本地数据，保证页面始终可渲染。

| 方法 | 路径 | 说明 |
|------|------|------|
| GET | `/api/containers` | 获取容器列表 |
| GET | `/api/images` | 获取镜像列表 |
| GET | `/api/volumes` | 获取数据卷列表 |
| GET | `/api/networks` | 获取网络列表 |
| GET | `/api/metrics` | 获取 CPU/内存历史指标 |
| GET | `/api/logs/{container}` | 获取指定容器日志 |
| POST | `/api/containers/{id}/start` | 启动容器 |
| POST | `/api/containers/{id}/stop` | 停止容器 |
| POST | `/api/containers/{id}/restart` | 重启容器 |
| POST | `/api/containers/{id}/pause` | 暂停容器 |
| POST | `/api/containers/{id}/unpause` | 恢复容器 |
| DELETE | `/api/containers/{id}` | 删除容器 |
| POST | `/api/containers` | 创建容器（请求体：`{name, image}`） |
| POST | `/api/images/pull` | 拉取镜像（请求体：`{name, tag}`） |
| POST | `/api/terminal` | 执行容器命令（请求体：`{container, cmd}`） |

> **注意**：当前阶段后端仅提供 `/health`、`/docker-web`、`/shutdown` 等基础接口，上述 `/api/*` 端点由后续开发实现。前端已预留好数据交互逻辑，后端实现后页面会自动切换到真实数据。

## 跨平台兼容性说明

| 平台 | 状态 | 说明 |
|------|------|------|
| Windows | ✅ 已验证 | MSVC 构建、前后端分离启动、HTTP 接口测试通过。 |
| Linux | ✅ 代码已适配 | `ProcessPipe` 已实现 Linux 分支（`fork`/`execvp`/`poll`），信号处理使用 `sigaction`，构建系统已链接 `pthread`/`dl`/`rt`。 |

### 已修复的兼容性问题

1. **`--port` 参数未生效**：`args.get_or("port", 8080)` 未匹配 argparse 存储的 `--port` 键，已修正为 `args.get_or("--port", 8080)`。
2. **前端启动后端时未传递端口**：`pipe.init(..., {"server"}, ...)` 未将 `--port` 传给后端，导致后端始终监听默认端口；已修正为 `{"server", "--port", std::to_string(port)}`。
3. **Linux `ProcessPipe` 未实现**：原 Linux 分支仅返回“未实现”错误，导致前端无法启动后端；已在 `src/communication/core/process_pipe.cpp` 中实现完整的 Linux 进程管道（创建、停止、脱离、读写、退出码获取）。
4. **Linux 系统库未链接**：`cmake/ModuleHelpers.cmake` 未调用 `mylib_link_platform_libs`，导致 Linux 下 `pthread`/`dl`/`rt` 缺失；已修复并将 Linux 系统库链接作用域设为 `PUBLIC`，确保静态库消费者正确继承。
5. **信号处理可靠性**：Linux 下改用 `sigaction` 替代 `signal` 注册 `SIGINT`/`SIGTERM`。
6. **显式包含 `<cstdlib>` 与 `<cstring>`**：为 `std::system` 和 `std::memset` 提供标准头文件保证。
7. **Windows `socklen_t` 类型缺失**：Linux 编译修复引入的 POSIX 类型 `socklen_t` 在 Windows 上未定义；已在 `include/network/platform.hpp` 中为 Windows 平台添加 `typedef int socklen_t`，修复 `udp_socket.cpp` 与 `tcp_server.cpp` 编译错误。
8. **MSVC GCC pragma 警告噪音**：`#pragma GCC diagnostic` 在 MSVC 下产生大量「未知的杂注"GCC"」警告；已在 `result.hpp` 与 `parser_error.hpp` 中使用 `#pragma warning(disable: 4068)` 包裹，消除警告输出。

### 大小写敏感路径检查

docker-helper 项目内所有 `#include` 路径、资源文件引用和运行时文件操作均已核对，与磁盘实际文件名大小写一致，可在 Linux 大小写敏感文件系统上正常工作。
