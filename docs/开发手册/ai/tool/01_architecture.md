# AI Tool — 架构与设计

## 模块定位

AI Tool 模块负责管理工具的**发现、环境准备、执行**，为 LLM 提供工具调用能力。工具分两条并列通道：

- **脚本通道**：外部 Python / bat / ps1 / exe 脚本，自动发现并准备运行环境；
- **内嵌通道**：宿主进程内直接注册的 C++ 回调，无子进程、无外部文件（见 [内嵌工具通道](./03_embedded_tools.md)）。

两条通道共用同一套输入输出协议，上层无需为工具来源写分支。

## 分层架构

```
┌─────────────────────────────────────────────────────┐
│  ToolExecutor（执行层）                                │
│  解析 LLM JSON → 查内嵌表 → 未命中查脚本表 → 返回 JSON  │
├─────────────────────────────────────────────────────┤
│  EmbeddedTool（内嵌通道，与下方脚本通道并列）           │
│  C++ 回调注册 → 进程内执行 → 结果 JSON 字符串           │
├─────────────────────────────────────────────────────┤
│  ToolList（发现层）                                    │
│  扫描 res/tools/ → 执行 --help/--requirements → 填充   │
├─────────────────────────────────────────────────────┤
│  AI::tool::venv（环境层）                              │
│  uv 发现 → venv 创建 → 依赖安装 → 脚本执行              │
├─────────────────────────────────────────────────────┤
│  python::venv_*（库层，communication/python）          │
│  无状态多环境 API：venv_check / venv_create /           │
│  venv_install_deps / venv_run                         │
├─────────────────────────────────────────────────────┤
│  comm::shell_w（基础设施，communication/core）          │
│  宽字符 shell 执行（_wpopen，正确处理中文路径）          │
└─────────────────────────────────────────────────────┘
```

内嵌通道不依赖下三层：它直接从执行层落到函数调用，`EmbeddedTool` 只用到 `parser::json` 与标准库。

## 数据流

### 启动流程

```
ToolExecutor 构造
  └─ init_tool_list()
       ├─ init_venv_list()          ← 防重入，只跑一次
       │    ├─ uv 自动发现（Get-Command）
       │    ├─ 系统 python 检测
       │    └─ 扫描已有 venv
       │
       └─ 遍历 res/tools/ 下各工具目录
            ├─ 执行 main.py --requirements → python 版本 + 依赖
            ├─ ensure_venv() → 创建/复用 venv
            ├─ python::venv_install_deps() → 安装依赖
            ├─ 执行 main.py --help → 调用提示词
            └─ 填充 ToolList
```

### 执行流程

```
ToolExecutor::execute(args)
  ├─ 校验 args 为对象、args["name"] 为字符串
  ├─ 查内嵌表（持锁线性查找，拷贝 handler 后出锁）
  │    ├─ 命中 → 序列化 args["args"] → 校验参数 JSON
  │    │         → handler(args_json) → 校验结果 JSON → ToolResult
  │    └─ 未命中 ↓
  ├─ 遍历 tool_list 按 name 匹配
  ├─ 序列化 args["args"] 为 JSON 字符串
  ├─ python::venv_run(tool.venv, script_path, {args_json})
  └─ 解析 stdout JSON → 返回 ToolResult
```

内嵌表优先于脚本表；同名时执行内嵌并打 `MES::_war` 告警。

## 关键设计决策

### 1. python/venv 库多环境 API

原有 `python::set_venv()` / `python::venv_exist()` 是全局单例，同时只管理一个环境。工具模块需要多环境并存，因此新增无状态 API：

| 函数 | 作用 | 全局状态 |
|------|------|----------|
| `venv_check(path)` | 检测路径是否为有效 venv | 无 |
| `venv_create(path, ver)` | 创建 venv，返回 `venv_env` | 无 |
| `venv_install_deps(env, deps)` | 在指定 env 中安装依赖 | 无 |
| `venv_run(env, script, args)` | 在指定 env 中执行脚本 | 无 |

旧 API 保留向后兼容。

### 2. shell_w 宽字符执行

`comm::shell` 用 PowerShell + 窄字符，中文路径经引号嵌套后编码损坏。新增 `comm::shell_w(wstring)`：

- Windows：`_wpopen` + `cmd.exe /c`，输出 UTF-8
- Linux：直接转窄字符调用 `shell()`

### 3. uv 自动发现

`python::uv()` 在 `g_uv_path` 为空时自动调用 `Get-Command uv`（PowerShell）查找系统 uv，避免手动配置。

### 4. init 防重入

`g_venv.initialized` 标志位确保 `init_venv_list()` 只执行一次，避免多 ToolExecutor 实例重复扫描。

### 5. 双通道分发与清单复用

内嵌工具（C++ 回调）与脚本工具并列执行，内嵌优先。为避免多实例重复执行 `--requirements` / `--help`，新增 `ToolExecutor(std::vector<ToolList>)` 构造重载：接受调用方已扫描好的清单，**只移动、不再扫描**。内嵌表的并发策略是「注册集中在启动期 + 读路径持锁拷贝 handler 后出锁」，因此长耗时回调不占锁，也不会与注册互相死锁。详见 [内嵌工具通道](./03_embedded_tools.md)。

## 依赖关系

```
ai_tool
  ├── python（communication/python）  ← venv 多环境 API + uv
  ├── file                            ← 路径工具
  ├── parser                          ← JSON 解析
  └── message                         ← 日志输出
```

`embedded_tool.hpp` 是纯头文件，只依赖 `parser::json` 与标准库（`<functional>` / `<string>` / `<string_view>` / `<memory>` / `<vector>`），不引入新的第三方依赖，也不改变 `ai_tool` 的链接依赖集合。
