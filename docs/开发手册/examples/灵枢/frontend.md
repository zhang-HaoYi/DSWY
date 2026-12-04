# examples / 灵枢 · frontend —— 前端路径分册

> **定位**：非 `--server` 的全部前端路径：入口分发（main.cpp）、无参启动器、业务命令转发、--stop 本地停机。前端是临时进程，只做协议搬运与展示。
> 模块文件：`examples/灵枢/src/main.cpp`、`roles/role_launcher.cpp`、`role_forward.cpp`、`role_stop.cpp`、`frontend_protocol.*`、`reply_format.*`、`ui/ui_placeholder.*`
> 职责：argv UTF-8 归一、角色分发、探活/拉起/就绪轮询、转发与人读排版、停机、UI 分支占位。
> 交叉：协议纯函数 [roles.md](./roles.md)、后端 [server.md](./server.md)、解析 [cli.md](./cli.md)。

## 目录

- [1 入口 main.cpp](#1-入口-maincpp)
- [2 无参启动器](#2-无参启动器)
- [3 业务命令转发与 --stop](#3-业务命令转发与---stop)
- [4 UI 分支（C4）](#4-ui-分支c4)
- [5 C1 边界与易错点](#5-c1-边界与易错点)

## 1 入口 main.cpp

- Windows argv 经 `CommandLineToArgvW` 转全 UTF-8 再解析（窄 argv 走系统 ANSI，中文路径/操作数会失真）；argv[0]（exe 路径）剔除后才交给 `parse_cli`。
- 控制台先 `SetConsoleCP`/`SetConsoleOutputCP(CP_UTF8)`（/utf-8 编译 + 退出路径只用 std::cout/cerr，不切页中文乱码）。
- 顶层 catch：任何未捕获异常只打印并返回 3，绝不让异常逃出 main（逃逸触发 std::terminate → 0xC0000409）。
- 分发表：`none` → run_launcher；`server` → run_server；`cmd_stop` → run_stop；其余 → run_business_command。

## 2 无参启动器

`run_launcher`（方案 0.1 #1，T7）：

1. 探活：读 exe 旁 lingshu.ctl（取 port/token）→ GET /health（`service=lingshu` 契约校验）；ctl 缺失按 config port 尝试（端口三档见 [roles.md](./roles.md) §2）。
2. 探活命中：不重复拉起后端（重复启动语义）。
3. 均失败：ProcessPipe 重入自身 `--server --port N` + detach + 50×100ms 就绪轮询。
4. 就绪后：LINGSHU_BUILD_UI=ON 进 UI 占位接口；OFF 打印后端地址退出 0。

## 3 业务命令转发与 --stop

- `run_business_command`（#3-#8）：读 ctl 取 port/token → `forward_command`（POST /api/command，Bearer 原始令牌）→ `format_command_data` 人读排版打印 → `command_reply_exit_code` 映射退出（非 200/非法 → 3；code==0 → 0；code>0 透传；code<0 → 3）。
- `run_stop`（--stop，用户裁定追加、推翻原方案 §3「不加 --stop」）：读 ctl → 探活命中 → POST /admin/shutdown → 退 0；探活失败（无 ctl / 后端未起）打印明确提示退 3，不拉起后端。

## 4 UI 分支（C4）

- `LINGSHU_BUILD_UI` 默认 OFF；ON 时 `examples/灵枢/src/ui/ui_placeholder.cpp` 收进源列表并加编译定义。
- UI 分支只可能落在无参路径：带命令（#3-#8）与 --server 启动一律不进 UI。
- 本阶段为占位接口（`stage_placeholder`），本体待下阶段声明式 UI 接入；两配置均须编译绿。

## 5 C1 边界与易错点

**前端禁止**（C1 检查面）：写 config.json、扫描模型目录、访问魔搭/GitHub、clone/构建 llama、任何文件系统业务操作——前端源文件 grep 不得出现上述调用。

易错点：

- `parse_cli` 只收 argv[1..]，exe 路径不剔除会被当成位置操作数污染角色判定。
- 转发请求的令牌原样进 headers（不做 URL 编码、不额外校验）。
- `--stop` 后端未起退 3 而非 2（停机目标不可达 ≠ 参数矛盾）；--stop 永不拉起后端。
- 退出路径不走 MES（0xC0000409 规避）；探活失败 detail 是人读原因，直接进 std::cout。
