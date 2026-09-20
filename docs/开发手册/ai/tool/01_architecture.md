# AI Tool — 架构与设计

## 模块定位

AI Tool 模块负责管理外部 Python 工具脚本的**发现、环境准备、执行**，为 LLM 提供工具调用能力。

## 分层架构

```
┌─────────────────────────────────────────────────────┐
│  ToolExecutor（执行层）                                │
│  解析 LLM JSON → 匹配工具 → 调用脚本 → 返回 JSON 结果  │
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
  ├─ 解析 args["name"] 匹配 tool_list
  ├─ 序列化 args["args"] 为 JSON 字符串
  ├─ python::venv_run(tool.venv, script_path, {args_json})
  └─ 解析 stdout JSON → 返回 ToolResult
```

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

## 依赖关系

```
ai_tool
  ├── python（communication/python）  ← venv 多环境 API + uv
  ├── file                            ← 路径工具
  ├── parser                          ← JSON 解析
  └── message                         ← 日志输出
```
