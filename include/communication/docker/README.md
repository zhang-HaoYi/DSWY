# Docker IPC 子模块

> **所属模块**：communication 模块的子功能

## 模块概述

Docker IPC 子模块提供一套仿 aria2c 进程间通信架构的 Docker 命令执行接口。它支持：

- **原始命令透传**：接收用户输入的字符串格式 Docker 命令并执行；
- **常用命令封装**：容器管理、镜像操作、网络配置等高层 API；
- **跨平台 API 一致**：Linux 平台完整实现，Windows 平台保留相同接口但内部为空桩；
- **统一错误处理**：所有公共 API 返回 `mylib::result<T, docker_error>`。

## 核心类/函数

| 类名/函数 | 说明 |
|-----------|------|
| `docker_client` | Docker IPC 客户端外观类 |
| `command_request` / `command_response` | 命令请求/响应结构体 |
| `container_info` / `image_info` / `network_info` | 容器/镜像/网络信息结构体 |
| `docker_error` | 领域错误枚举 |
| `docker_result<T>` | 统一结果类型别名 |

## 文件结构

```
docker/
├── docker_ipc.hpp              # 外观类 docker_client
├── docker_error.hpp            # 错误枚举与 ADL 描述
├── docker_result.hpp           # 结果类型别名
├── docker_types.hpp            # 公共类型定义
├── detail/
│   ├── docker_transport.hpp    # 传输层
│   └── docker_command_builder.hpp # 命令构造器
└── README.md                   # 本文档
```

## 使用示例

### 检查 Docker 可用性

```cpp
#include <communication/docker/docker_ipc.hpp>
#include <iostream>

int main() {
    if (!docker_ipc::docker_client::is_docker_available()) {
        std::cerr << "Docker 不可用" << std::endl;
        return 1;
    }

    docker_ipc::docker_client client;
    auto result = client.execute_raw("docker --version");
    if (result.ok()) {
        std::cout << result.value().stdout_text << std::endl;
    } else {
        std::cerr << result.error_string() << std::endl;
    }
    return 0;
}
```

### 容器管理

```cpp
docker_ipc::docker_client client;

// 列出所有容器
auto ps_result = client.container_ps(true);
if (ps_result.ok()) {
    for (const auto& c : ps_result.value()) {
        std::cout << c.id << "\t" << c.names << "\t" << c.status << "\n";
    }
}

// 运行新容器
docker_ipc::run_options opts;
opts.name = "my-hello";
opts.remove = true;
auto run_result = client.container_run("hello-world", {}, opts);
if (run_result.ok()) {
    std::cout << "容器 ID: " << run_result.value() << std::endl;
}

// 停止并删除容器
client.container_stop("my-hello");
client.container_rm("my-hello");
```

### 镜像与网络

```cpp
docker_ipc::docker_client client;

// 拉取镜像
client.image_pull("alpine", "latest");

// 列出镜像
auto images = client.image_list();

// 创建网络
client.network_create("my-network", "bridge");
```

## 平台差异

| 平台 | 行为 |
|------|------|
| Linux | 真实执行 `docker` 命令，通过 `popen` 捕获输出与退出码 |
| Windows | 保留完整 API 签名，所有实现返回 `docker_error::unsupported_platform` |

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| Docker | 命令行客户端与 daemon（Linux 运行时需要） |
| nlohmann_json | JSON 解析库（vcpkg: `nlohmann-json`） |

### 内部依赖

```
docker_ipc.hpp
    ├── docker_error.hpp
    ├── docker_types.hpp
    ├── detail/docker_transport.hpp
    └── detail/docker_command_builder.hpp
```

## 注意事项

1. **安全性**：`execute_raw` 会对输入做基础校验，仅允许以 `docker ` 开头的命令，并禁止 `;`、`&`、`|`、`$`、反引号等多命令拼接字符。
2. **超时**：封装接口默认超时 30~300 秒，`execute_raw` 默认 60 秒。
3. **Windows 兼容性**：Windows 编译通过，但运行时所有操作返回 `unsupported_platform`，确保跨平台代码可共用同一套 API。
4. **错误处理**：所有 API 返回 `docker_result<T>`，调用方应先检查 `ok()` 再调用 `value()`。