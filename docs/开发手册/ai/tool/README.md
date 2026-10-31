# AI Tool 模块 — 开发者手册

> 最后更新：2026-10-28

## 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|------|----------|----------|
| 1 | [架构与设计](./01_architecture.md) | 模块分层、数据流、依赖关系 | 所有开发者 |
| 2 | [工具编写规则](./02_tool_writing_rules.md) | 如何编写一个符合 tool 协议的 Python 工具 | 工具开发者 |
| 3 | [内嵌工具通道](./03_embedded_tools.md) | C++ 回调注册、结果契约、失败路径、并发策略 | 库/宿主开发者 |

## 快速开始

```cpp
#include <AI/tool/tool_executor.hpp>

int main() {
    // 构造时自动扫描 res/tools/ 并初始化所有工具
    AI::tool::ToolExecutor executor;

    // 构造 LLM 输出的 JSON
    auto args = std::make_shared<parser::json::json_value>(
        parser::json::json_value::object_type{
            {"name", parser::json::json_value("my_tool")},
            {"args", parser::json::json_value(
                parser::json::json_value::object_type{
                    {"query", parser::json::json_value("hello")}
                }
            )}
        });

    // 执行
    auto result = executor.execute(args);
    if (result.ok()) {
        auto& data = result.value();
        // data 是 JSON：{"status": "success", "data": {...}}
    }
}
```

## 模块结构

```
AI/tool/
├── include/AI/tool/
│   ├── tool_list.hpp       # 工具列表定义
│   ├── tool_executor.hpp   # 执行器接口
│   ├── embedded_tool.hpp   # 内嵌工具定义（C++ 回调通道）
│   ├── tool_error.hpp      # 错误码
│   └── venv.hpp            # 虚拟环境管理层
├── src/AI/tool/
│   ├── tool_list.cpp       # 工具发现与初始化
│   ├── tool_executor.cpp   # 工具执行（双通道分发）
│   └── venv.cpp            # 虚拟环境管理实现
└── res/tools/              # 工具目录（运行时）
    ├── uv                  # uv 包管理器
    ├── venv/               # 虚拟环境（按 python 版本分目录）
    └── <tool_name>/        # 各工具目录
        └── main.py         # 工具入口脚本
```

内嵌工具不需要 `res/tools/` 下的任何文件，注册方式见 [内嵌工具通道](./03_embedded_tools.md)。
