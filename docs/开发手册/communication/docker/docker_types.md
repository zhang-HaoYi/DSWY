# communication / docker docker_types 开发手册

> 模块文件：声明 `include/communication/docker/docker_types.hpp`；其成员函数 `command_request::add_positional/set_option` 与 `*_info::parse_from_json` 实现在 `src/communication/docker/docker_ipc.cpp`
> 命名空间：`docker_ipc`
> 职责：定义命令请求/响应、容器/镜像/网络信息、运行/exec 选项等公共结构。
> 交叉：使用方 [docker_ipc.md](./docker_ipc.md)、构造器 [detail/docker_command_builder.md](./detail/docker_command_builder.md)。

## 1. 模块定位

数据格式参考 aria2c 的请求/响应模式。本头几乎全是结构体定义（含 nlohmann/json 依赖）。

## 2. 类型定义

### 2.1 command_request

| 字段 | 类型 | 说明 |
|---|---|---|
| `method` | `std::string` | 点分方法名（`"container.run"`），`build()` 中 `.`→空格，拼在 `docker` 后 |
| `positional` | `vector<string>` | 位置参数 |
| `options` | `map<string,string>` | 选项；键长 1→`-k`，否则 `--key`，值非空时追加 |
| `env` | `map<string,string>` | **额外环境变量字段——当前 `command_builder::build()` 不读取它（被忽略）** |

成员函数（实现于 docker_ipc.cpp）：

```cpp
command_request& add_positional(std::initializer_list<std::string> args);   // 追加位置参数，链式
command_request& set_option(const std::string& key, const std::string& value); // 设置 options[key]=value，链式
```

> ⚠️ **`command_request::env` 是被忽略字段**：`build()` 仅处理 `method/options/positional`，不读 `env`。需要传环境变量请改用 `exec_options::env`（`build_exec` 会转成 `-e KEY=VALUE`）或显式放进命令。这是最易踩的坑。

### 2.2 command_response

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `success` | `bool` | false | `exit_code == 0` |
| `exit_code` | `int` | 0 | 进程退出码（popen `WEXITSTATUS`；异常时 -1） |
| `stdout_text` | `string` | "" | 捕获的输出（注意 docker_transport 用 `2>&1`，**stderr 合并在此**） |
| `stderr_text` | `string` | "" | 实际不被 popen 路径填充（因 2>&1 合并），保留字段 |
| `parsed` | `nlohmann::json` | null | stdout 尝试按 JSON 解析的结果（失败置空对象 `object()`） |

### 2.3 container_info

| 字段 | 说明 |
|---|---|
| `id` | 短容器 ID |
| `image` | 镜像名 |
| `command` | 启动命令 |
| `created` | 创建时间 |
| `status` | 状态（Up/Exited…） |
| `ports` | 端口映射串 |
| `names` | 容器名 |

`static container_info parse_from_json(const nlohmann::json&)`：逐键取值。`image_info`（id/repository/tag/created/size）、`network_info`（id/name/driver/scope）同理。

### 2.4 exec_options / run_options

`exec_options`：`interactive(-i)`、`tty(-t)`、`detach(-d)`、`user(--user)`、`workdir(--workdir)`、`env(map→-e K=V)`。

`run_options`：`name(--name)`、`ports(-p, vector)`、`volumes(-v, vector)`、`env(-e, vector)`、`labels(-l, vector)`、`network(--network)`、`detach(-d, **默认 true**)`、`remove(--rm, 默认 false)`、`memory(--memory)`、`cpu(--cpus)`。

> ⚠️ **`run_options::detach` 默认 `true`**：`container_run` 默认后台运行（返回容器 ID）；想前台运行需显式置 `detach=false`。

## 3. 完整示例

```cpp
docker_ipc::command_request req;
req.method = "container.run";
req.set_option("name", "web1");           // --name web1
req.add_positional({"nginx"});            // 位置参数
// 注意：req.env 不会被 build() 使用

docker_ipc::run_options opts;
opts.detach = true; opts.ports = {"8080:80"};
// build_run("nginx", {}, opts) → docker run -d -p 8080:80 nginx
```

## 待确认清单

- [ ] `container_info/image_info/network_info::parse_from_json` 的精确 JSON 键名（如 `CreatedAt`/`RunningFor`）随 docker 版本与 `--format` 写法而异，本手册列出字段语义，未逐键穷举解析映射；详见实现 `parse_from_json`。
