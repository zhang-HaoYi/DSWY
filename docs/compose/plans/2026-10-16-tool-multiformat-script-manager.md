# tool 多格式补全 + 脚本管理器 · 实施指导文档

日期：2026-10-16。当前阶段：**指导文档（实现未开始）**。

## 0. 任务与已确认决策

| # | 任务 | 范围 |
|---|------|------|
| 1 | tool 功能补全：在 py 之外支持 **bat / ps1 / exe** 三种脚本格式 | `include/AI/tool`、`src/AI/tool`、`docs/开发手册/ai/tool` |
| 2 | `examples/脚本管理器`：终端 UI 程序；`--server` 无 UI 启动并以 MCP 格式对外暴露所管理脚本功能；无参数启动三区客户端界面 | `examples/脚本管理器` |

已与用户确认的决策：

1. **脚本来源：复用 `AI::tool` 扫描**。脚本管理器作为 `ToolExecutor` / `init_tool_list` 的 UI 与 MCP 前端，不自建扫描；任务 1 补全格式后管理器自动受益。
2. **MCP 传输：stdio**。`--server` 模式为 newline-delimited JSON-RPC 2.0，从 stdin 读、向 stdout 写，可被标准 MCP 客户端直接拉起。
3. **文档组织**：本指导文档放 `docs/compose/plans/`；**tool 功能的正式文档写进 `docs/开发手册/ai/tool`**（新增一章，实现完成后同步）；脚本管理器不建独立开发手册分支。

> 用户原始路径笔误说明：工作目录中 `include/ai/tool`、`src/ai/tool` 实为 `include/AI/tool`、`src/AI/tool`；`docs/开发手册/tool` 实为 `docs/开发手册/ai/tool`。本文一律用实际路径。

## 1. 现状盘点（事实来源）

### 1.1 tool 模块

| 文件 | 关键现状 |
|---|---|
| [tool_list.hpp](file:///e:/文档/work_space/C++/My_lib/include/AI/tool/tool_list.hpp) | `ToolList{name, tool_dir, python_env, resident, venv, call_word}`，**无格式/入口文件字段** |
| [tool_list.cpp](file:///e:/文档/work_space/C++/My_lib/src/AI/tool/tool_list.cpp#L48-L64) | 硬编码探测 `main.py`，无则跳过；用系统 python 跑 `--requirements`；非空才继续 |
| [tool_list.cpp](file:///e:/文档/work_space/C++/My_lib/src/AI/tool/tool_list.cpp#L76-L88) | 一律 `ensure_venv` + 安装依赖，失败即跳过——非 py 格式无 python 概念，必须分流 |
| [tool_list.cpp](file:///e:/文档/work_space/C++/My_lib/src/AI/tool/tool_list.cpp#L91-L95) | `--help` 经 `venv_run` 获取后 `json_value::parse` 存 `call_word` |
| [tool_executor.cpp](file:///e:/文档/work_space/C++/My_lib/src/AI/tool/tool_executor.cpp#L39-L40) | 执行硬编码 `main.py` + `python::venv_run`；结果必须是合法 JSON |
| [venv.hpp](file:///e:/文档/work_space/C++/My_lib/include/AI/tool/venv.hpp) | venv 层仅服务 python |
| [tool_error.hpp](file:///e:/文档/work_space/C++/My_lib/include/AI/tool/tool_error.hpp) | `ToolResult = mylib::result<T, error>`，已有 `not_found/fail/timeout/resident` |
| CMake | [src/AI/tool/CMakeLists.txt](file:///e:/文档/work_space/C++/My_lib/src/AI/tool/CMakeLists.txt) 静态库 `mylib_ai_tool`，POST_BUILD 复制 `res/`；测试在 [tests/ai/tool/CMakeLists.txt](file:///e:/文档/work_space/C++/My_lib/tests/ai/tool/CMakeLists.txt)（`test_ai_tool_init` / `test_ai_tool`，含 test_tool fixture 复制） |

协议（现行，见 [02_tool_writing_rules.md](file:///e:/文档/work_space/C++/My_lib/docs/开发手册/ai/tool/02_tool_writing_rules.md)）三入口点：`--requirements`（JSON：python/dependencies/resident）、`--help`（JSON：name/description/parameters）、执行（argv[1] 传 JSON 参数，stdout 回 JSON 结果）。

### 1.2 脚本管理器可用基建

| 需求 | 现成能力 | 依据 |
|---|---|---|
| 扫描/协议/执行 | `AI::tool::ToolExecutor` + `init_tool_list`，直接复用 | 0 节决策 1 |
| 终端 UI 三区布局 | `mylib_UI` + `mylib_ui_terminal`：`canvas` 差异渲染、`list_view`、`text_input`、`scroll_view`、`container`、`split_panel`、`primitives`（表格）、`code_renderer`、`console_output` | [Terminal 手册](file:///e:/文档/work_space/C++/My_lib/docs/开发手册/ui/Terminal/README.md) |
| 子进程执行 | `comm::shell` / `comm::shell_w`（`_wpopen`+`cmd /c`，读 stdout，UTF-8） | [shell.hpp](file:///e:/文档/work_space/C++/My_lib/include/communication/shell.hpp) |
| JSON | `parser::json::json_value::parse/serialize` | tool 模块既有依赖 |
| 示例程序 CMake 范式 | `add_executable` + `RUNTIME_OUTPUT_DIRECTORY` 落 `bin/<配置>/<名字>/` + MSVC runtime 复制 | [examples/大庚剑阵/CMakeLists.txt](file:///e:/文档/work_space/C++/My_lib/examples/大庚剑阵/CMakeLists.txt) |
| 传输层 JSON-RPC 先例 | aria2_rpc（JSON-RPC over stdio 不适用，仅作编码风格参考） | `include/communication/aria2/` |

### 1.3 两个已确认的关键坑

1. **`print()` 无条件写 `std::cout`**（[print.cpp#L796-L802](file:///e:/文档/work_space/C++/My_lib/src/message/print.cpp#L796-L802)）：`set_output_callback` 只是**附加**回调，不阻止 stdout 写出。`--server` 模式下 `ToolExecutor` 构造期的 `_inf/_war` 日志会直接污染 MCP 协议流。必须在协议应答前做 **fd 级 stdout 改道**（见 4.2）。
2. **cmd/bat 的引号地狱**：JSON 字符串含双引号，作为 argv 经 `cmd /c` 传给 bat 无法可靠转义（cmd 不认 `\"`）。ps1/exe 按标准 argv 规则可转义，但为四格式统一，执行传参须避开"argv 直传 JSON"（见 3.4 拍板）。

## 2. 任务 1：tool 多格式补全（r1）

### 2.1 目标

`res/tools/<name>/` 目录的入口由唯一 `main.py` 扩展为四格式之一，`--requirements` / `--help` / 执行三协议对四种格式一致，上层 `ToolExecutor::execute` 与脚本管理器**无感知差异**。

### 2.2 数据结构（tool_list.hpp）

```cpp
enum class tool_format { py, bat, ps1, exe };

struct ToolList {
    std::string name;
    file::dir_entry tool_dir;
    tool_format format = tool_format::py;  // 新增：入口格式
    std::filesystem::path entry;           // 新增：入口文件绝对路径（原硬编码 main.py）
    std::string python_env;                // 仅 format==py 有意义，其余置空
    bool resident = false;
    python::venv_env venv;                 // 仅 format==py 有效（valid() 检查天然兜底）
    std::shared_ptr<parser::json::json_value> call_word;
};
```

命名遵循项目约定：类型 `tool_format` 为类型名用 camelCase，字段/函数 snake_case。

### 2.3 入口探测（tool_list.cpp）

探测优先级（同目录多入口时按此取第一个存在的，日志 `_war` 提示冲突）：

```
main.py > main.bat > main.ps1 > main.exe
```

- 目录名即工具名不变；`venv/` 目录仍跳过。
- 无任何入口 → 沿用现行"跳过 + `_log`"行为。
- 非 py：**不调用** `ensure_venv`、不装依赖（2.4）；`python_env` 置空。

### 2.4 协议适配

| 入口点 | py（不动） | bat / ps1 / exe |
|---|---|---|
| `--requirements` | 现行：venv 外系统 python 跑，解析 python/dependencies/resident | argv 直传 `--requirements`（无引号内容，无转义问题）；输出只需 `{"dependencies": [], "resident": false}`，**`python` 字段被忽略**，不建 venv。输出为空/非 JSON → 跳过该工具（与 py 同规则） |
| `--help` | 现行：venv_run | argv 直传 `--help`，stdout 第一段合法 JSON 存 `call_word`，schema 与 py 完全一致 |
| 执行 | 现行：argv[1] 传 JSON | **JSON 经临时文件传递**（见 2.5），stdout 回结果 JSON，`status/data/error` 格式与 py 一致 |

执行命令构造（全部经 `comm::shell_w`，中文路径安全；路径一律双引号包裹）：

```
py  : （不变）venv python main.py <json>          ← 现有协议，绝不改动
bat : cmd /c ""<entry>" "<tmp.json>""             ← 实现轮需实测嵌套引号写法
ps1 : powershell -NoProfile -ExecutionPolicy Bypass -File "<entry>" "<tmp.json>"
exe : "<entry>" "<tmp.json>"
```

### 2.5 执行传参拍板：临时文件方案

三选一对比：

| 方案 | 说明 | 结论 |
|---|---|---|
| A. argv 直传 JSON | py/exe/ps1 可转义，**bat 不可行**（cmd 不认 `\"`，`%1` 引号规则破碎） | 否 |
| B. stdin 传 JSON | 无引号问题，但 `shell_w` 是 `_wpopen` 单向读 stdout，**无法写 stdin**；双向管道（CreateProcess/pipe）属 communication 模块——**不在可写目录** | 备选（仅当 C 实测失败才升级到在 `src/AI/tool` 内自建进程 helper） |
| C. **临时文件传 JSON**（拍板） | 宿主写 `std::filesystem::temp_directory_path()/<pid>_<rand>.json`（UTF-8 内容即参数 JSON），argv 只传**路径**（无引号敏感字符）；脚本读文件解析；宿主 RAII 删除 | **采用**：复用现有单向 `shell_w`，零新基础设施，命令行仅固定模板+路径，注入面最小 |

执行流程（`tool_executor.cpp` 内按 `tool.format` 分发，封装为私有/自由函数，`execute()` 对外签名不变）：

1. 序列化 `args["args"]` → 写临时文件（RAII，析构删除，异常路径也删）。
2. 按 2.4 命令表 `shell_w` 执行，捕获 stdout。
3. 空输出/非 JSON → `ToolResult::failure(error::fail, ...)`（现行语义不变）。
4. 成功 → `{"status":...}` JSON 返回。

`error::timeout`：现有 `shell_w` 无超时能力，**本轮不引入**（避免越界改 communication），文档中标注为后续增强；工具超时行为保持现状。

### 2.6 venv 层

venv 相关改动**全部限于 `tool_list.cpp` 的分支**（format==py 才走 `ensure_venv`/`venv_install_deps`），`venv.hpp/cpp` 与 `communication/python` 接口零改动。

### 2.7 测试（tests/ai/tool）

- fixture 新增：`src/AI/tool/res/tools/test_tool_bat/main.bat`、`test_tool_ps1/main.ps1`（`build/tests` 侧 copy 规则同步 test_tool 现行方式）；`test_tool_exe` 用 CMake `add_executable` 编一个最小 console exe 作为 fixture，POST_BUILD 拷入 `res/tools/test_tool_exe/`（源码放 fixture 目录，不污染 teest）。
- 断言：四格式各验证三协议（requirements 解析、call_word 非空、execute 返回 success JSON）；**py 原有用例全量回归**（`test_ai_tool_init` 不变红）。
- 多入口冲突：临时造 `main.py+main.bat` 同目录，断言取 py 且有 `_war`。

### 2.8 开发手册同步（r3 收尾执行，见 0 节决策 3）

- 新增 `docs/开发手册/ai/tool/03_multiformat_tools.md`：四格式入口约定、执行传参（临时文件）协议、各格式 `--requirements` 最小输出、bat/ps1 编写模板（含 `%~1` 读文件示例）、exe 编写约定（argv[1] 为临时文件路径）。
- `README.md` 文档导航表加行；`01_architecture.md` 分层图注"venv 层仅 py"；`02_tool_writing_rules.md` 开头加"本章为 py 协议，多格式见 03"。

## 3. 任务 2：脚本管理器（r2）

### 3.1 目录与构建

```
examples/脚本管理器/
├── CMakeLists.txt      # add_executable + bin/<配置>/脚本管理器/ + POST_BUILD 复制 res（照大庚剑阵/mylib_ai_tool 范式）
├── main.cpp            # argv 解析：--server → server 模式；否则客户端 UI
├── mcp_server.cpp      # stdio MCP 服务（见 3.2）
└── ui_app.cpp          # 终端三区客户端（见 3.3）
```

- 链接：`mylib_ai_tool`（扫描/执行）、`mylib_UI`、`mylib_ui_terminal`、`mylib_message`、`mylib_parser`。
- **res 关键**：`init_tool_list` 扫描的是 `exe 旁 res/tools/`，而示例 exe 落 `bin/<配置>/脚本管理器/`，CMake 必须 POST_BUILD 把 `src/AI/tool/res`（含 tools 与后续 venv）复制到 `$<TARGET_FILE_DIR:...>/res`，否则启动即"工具目录不存在"。
- `examples/CMakeLists.txt` 需加 `add_subdirectory(脚本管理器)` ——**该文件不在授权写目录**，见 6 节授权清单。

### 3.2 `--server`：MCP stdio 模式（无 UI）

**启动顺序（stdout 纪律，关键）**：

1. 最先做 fd 级 stdout 改道，**之后**才构造 `ToolExecutor`（其构造期大量 `print` 才不会进协议流）：
   - Windows：`#include <io.h>`，`int saved = _dup(STDOUT_FILENO); _dup2(_dup(STDERR_FILENO), STDOUT_FILENO);` 协议应答 `_write(saved, ...)`。
   - POSIX：`dup2(2, 1)`，应答写 `saved`。
   - （1.3 坑 1：`set_output_callback` 不够，print 无条件写 cout，必须改道 fd。）
2. 构造 `ToolExecutor`（复用扫描；日志现走 stderr，符合 MCP 惯例）。
3. 循环：`getline(stdin)` 一行 → `json_value::parse` → JSON-RPC 分发 → `_write(saved, one_line_json + "\n")`。EOF 退出。

**协议（newline-delimited JSON-RPC 2.0）**：

| 方法 | 行为 |
|---|---|
| `initialize` | 返回 `protocolVersion`（取请求回显协商）、`capabilities: {"tools": {}}`、`serverInfo: {name:"script-manager", version}` |
| `notifications/initialized` | 忽略（无 id，不回） |
| `ping` | 回 `{"jsonrpc":"2.0","id":..,"result":{}}` |
| `tools/list` | 见下：`ToolList` → MCP tools 数组 |
| `tools/call` | `params.name` + `params.arguments` → 组装 `{"name":..,"args":..}` → `ToolExecutor::execute` → `result: {content:[{type:"text", text:<结果JSON序列化>}], isError}`（`status=="error"` 或执行失败 → `isError:true`，错误文本放 content） |
| 其他已知 id 方法 | `-32601 Method not found`；参数非法 `-32602`；内部失败 `-32603` |

**`tools/list` 映射**（`call_word` → MCP inputSchema）：

```json
{
  "name": "<call_word.name 或目录名>",
  "description": "<call_word.description>",
  "inputSchema": {
    "type": "object",
    "properties": { "<参数名>": {"type": "<string|integer|number|boolean|array|object>",
                                  "description": "...", "default": <可选>} },
    "required": ["<无 default 且未标 optional 的参数>"]
  }
}
```

`call_word` 缺失/非对象的工具：跳过不暴露（与扫描期跳过一致），`_war` 记录。

### 3.3 客户端 UI（无 `--server`）

终端三区布局（`terminal_ui_manager` + `canvas` 差异渲染；字符格坐标）：

```
┌──────────────┬──────────────────────────────────────┐
│ 脚本列表      │  --help 可读展示区（固定高度，上下滚动） │
│ list_view    │  call_word → 表格/段落渲染             │
│ （扫到的脚本） │  （scroll_view 或 container 包裹）      │
│              ├──────────────────────────────────────┤
│              │ 命令行交互区                            │
│              │ text_input（JSON 或易读格式）+ 执行回显  │
│              │ （console_output / code_renderer）     │
└──────────────┴──────────────────────────────────────┘
```

- **左**：`list_view`（独立类）列 `tool_list` 的 `name`（可加格式徽标 `py/bat/ps1/exe`）。
- **右上**：选中工具即渲染其 `call_word`：`primitives` 表格画参数表（参数名/类型/描述/默认值）或 `code_renderer` 展示格式化 JSON；**固定可视行数**，`scroll_view`/`container` 承接上下滚动。
- **右下**：`text_input` 单行输入命令。格式双支持：
  - 纯 JSON（`{"key":value}` 开头）→ 直接作 `args["args"]`；
  - 易读格式 `key=value ...`（空格分隔）→ 转 JSON。
  回车 → `ToolExecutor::execute` → 结果以 pretty JSON 回显（`status=error` 用 `_err` 配色红）。
- **交互**：Tab/Shift-Tab 焦点在 左/右上/右下 三区间切换；左列表 ↑↓ 选择、回车把焦点送右下并刷右上；Esc 退出。终端 resize 由 `terminal_ui_manager` 处理。
- 扫描阶段（`ToolExecutor` 构造）耗时（venv/依赖）→ 启动先画"加载中"占位（`spinner`），完成后填充列表，避免构造期无输出假死。
- 复用决策：布局分隔用 `split_panel`（手册提示注意其命名方向），滚动用 `scroll_view`，回显用 `console_output`（环形缓冲，天然承载多次执行历史）。

### 3.4 数据流（两模式共用）

```
main(argv)
 ├─ --server → [fd改道] → ToolExecutor 构造 → JSON-RPC 循环（3.2）
 └─ 无参数   → [画加载占位] → ToolExecutor 构造 → 三区 UI（3.3）
                                      ↑
                    所有对脚本的访问都只经 ToolExecutor::execute / call_word
```

## 4. 执行阶段划分（按子代理轮次：实现轮 → 质量门 → 修复轮）

| 轮 | 实现者任务 | 质量门检查点 |
|---|---|---|
| **r1** | 任务 1 全部：tool_format/entry 字段、探测分流、非 py 协议、临时文件执行分发、测试 fixture + 断言 | py 回归不红；四格式三协议用例绿；临时文件异常路径 RAII 清理；`execute()` 对外签名与 JSON 语义零变化；grep 验证多 hunk 未被并行写覆盖 |
| **r1 修复轮** | 按质量门意见修复 | 复验 |
| **r2** | 任务 2 全部：目录+CMake、`--server` MCP stdio、三区 UI | stdout 纪律（协议流无日志污染，`strings`/实测验证）；initialize/tools/list/tools/call 冒烟通过；UI 三区可交互、滚动/焦点正常；res 复制生效；**未改 server 侧代码** |
| **r2 修复轮** | 按质量门意见修复 | 复验 |
| **r3** | 文档收尾：本 plan 标记完成态、`03_multiformat_tools.md` + README/01/02 同步、CHANGELOG/README/CONTEXT、`docs/开发手册/ai/tool` 对应分支 | 手册签名与源码一致；README 导航可达 |

顺序执行 r1 → r2 → r3（任务 2 依赖任务 1 的扫描/执行补全）。每轮改前建 git 恢复点，按项目惯例完成即提交。

## 5. 验收标准

**任务 1**
- [ ] `res/tools/` 下 py/bat/ps1/exe 四类工具均被扫描、三协议可交互、execute 返回合法结果 JSON。
- [ ] `test_ai_tool_init` / `test_ai_tool` 原 py 断言零回归；新增多格式断言全过。
- [ ] 非 py 工具不触发 venv 创建/依赖安装；多入口冲突按 py 优先并有 `_war`。
- [ ] `ToolExecutor::execute` 对外签名、`ToolResult` 语义、模型 JSON 输出规范（0 节协议）不变。
- [ ] `docs/开发手册/ai/tool` 新增 03 章并更新导航（r3）。

**任务 2**
- [ ] `脚本管理器 --server` 可被标准 MCP 客户端按 stdio 完成 initialize → tools/list → tools/call 全链路；stdout 仅协议行，日志全在 stderr。
- [ ] 无参数启动进入三区界面：左列表=扫描结果，右上=选中工具 `--help` 的人读渲染（固定高度可滚动），右下=命令行交互并回显结果。
- [ ] `execute` 路径全部经 `ToolExecutor`，未绕开 tool 模块协议。
- [ ] 构建：`cmake --build build --target example_脚本管理器`（目标名以实现轮 CMake 为准）产出可运行 exe，`res/tools` 自动就位。

## 6. 边界、授权与风险

**可写范围**：`include/AI/tool`、`src/AI/tool`、`examples/脚本管理器`、`docs/开发手册/ai/tool`。**其余只读。**

**需用户授权的越界修改**（实现前逐项请示，未授权则跳过并回报）：

| 文件 | 修改内容 | 所属轮 |
|---|---|---|
| `examples/CMakeLists.txt` | `add_subdirectory(脚本管理器)` 一行 | r2 |
| `tests/ai/tool/CMakeLists.txt` | 新 fixture 目标与 copy 规则 | r1 |
| 根 `CHANGELOG.md` / `README.md` / `CONTEXT.md` | 收尾工序 | r3 |
| `docs/开发手册/ai/tool/01/02/README.md` | 同步更新（该目录已在授权内） | r3 |

**风险表**：

| 风险 | 缓解 |
|---|---|
| MCP stdout 被 `print`/日志污染（1.3 坑 1） | fd 级改道先于一切构造/输出；质量门实测协议流 |
| bat 命令行嵌套引号 `cmd /c` 规则因系统 locale/路径空格而异 | 实现轮以含空格+中文路径的 fixture 实测；失败则升级 2.5 方案 B（`src/AI/tool` 内自建进程 helper，仍不越界） |
| 用户并行构建/并行编辑（cmake 锁、git 漂移） | 每轮前 git 恢复点；构建前确认无用户编译占用；Edit 后 grep 全部关键标记防 hunk 被覆盖 |
| `shell_w` 无超时 → 恶意/死循环脚本挂住 UI 或 server | 本轮接受现状（`error::timeout` 预留不实现）；server 模式 tools/call 同步执行，后续增强项记入 CHANGELOG 备注 |
| 示例 exe 旁 venv 缺失（py 工具在脚本管理器进程内首次建 venv 较慢） | 3.3 加载占位 + `_inf` 日志；POST_BUILD 复制整个 `res` 使 venv/uv 随迁移可复用 |
