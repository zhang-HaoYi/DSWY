# communication / docker detail/docker_command_builder 开发手册

> 模块文件：声明 `include/communication/docker/detail/docker_command_builder.hpp`，实现 `src/communication/docker/detail/docker_command_builder.cpp`
> 命名空间：`docker_ipc::detail`
> 职责：把 `command_request` 及高层选项序列化为可执行的 Docker 命令字符串，并做安全转义。
> 交叉：调用方 [../docker_ipc.md](../docker_ipc.md)、传输 [docker_transport.md](./docker_transport.md)、类型 [../docker_types.md](../docker_types.md)。

## 1. 模块定位

纯函数式命令构造器，全静态方法，不持状态。`docker_ipc.cpp` 的封装方法据此生成 `docker ...` 串再交 `docker_transport::execute`。

## 2. API 参考

```cpp
static std::string build(const command_request& req);
static std::string build_run(const std::string& image, const std::vector<std::string>& command, const run_options& opts);
static std::string build_exec(const std::string& container, const std::vector<std::string>& command, const exec_options& opts);
static std::string build_build(const std::string& path, const std::string& tag, const std::map<std::string,std::string>& options);
static std::string build_network_create(const std::string& name, const std::string& driver, const std::map<std::string,std::string>& options);
static std::string escape_arg(const std::string& arg);
```

| 方法 | 输出规则（与实现一致） |
|---|---|
| `build` | `docker` + `method`（`.`→空格）+ `options`（键长 1→`-k`，否则 `--key`，值非空追加转义值）+ `positional`（转义）。**不读 `req.env`** |
| `build_run` | `docker run` [-d][--rm][--name][--network][--memory][--cpus][-p …][-v …][-e …][-l …]<image><command…>`；`detach` 默认 true→带 `-d` |
| `build_exec` | `docker exec`[-i][-t][-d][--user][--workdir][-e K=V …]<container><command…>` |
| `build_build` | `docker build`[-t <tag>][--key val …]<path>` |
| `build_network_create` | `docker network create`[-d <driver>][--key val …]<name>` |
| `escape_arg` | 见 §3 |

## 3. escape_arg 转义规则（与实现一致）

1. 仅当参数含 **空格 或 `" ' & | ; < > $ ` \`** 之一时才加引号；否则原样返回。
2. 需引号时：包 `"..."`，并把内部的 `"` 与 `\` 前各插一个 `\`。

> ⚠️ **转义较弱，不是完整 POSIX 转义**：只在"含特殊字符"时加双引号。构造器输出的命令最终交 `popen`（经 `/bin/sh` 解释），调用方不应把**完全不可信**的外部输入直接塞进 positional。真正的安全兜底在 `docker_transport::execute_raw` 的危险字符/白名单校验（见 docker_transport.md §2.3/§3），封装方法则依赖构造器生成的命令相对可信。

## 4. 完整示例

```cpp
docker_ipc::run_options o; o.detach=true; o.ports={"8080:80"}; o.name="web";
std::string c = docker_ipc::detail::command_builder::build_run("nginx:1.25", {}, o);
// c == "docker run -d --name web -p 8080:80 nginx:1.25"

docker_ipc::exec_options eo; eo.interactive=true; eo.tty=true;
std::string e = docker_ipc::detail::command_builder::build_exec("web", {"/bin/sh"}, eo);
// e == "docker exec -i -t web /bin/sh"
```

## 待确认清单

- [ ] `build()` 中 `method` 仅做 `.`→空格替换，不做白名单；非法 method 名（含空格/分号）会原样进入命令——属调用方（docker_client）保证，封装方法只填固定 method。
