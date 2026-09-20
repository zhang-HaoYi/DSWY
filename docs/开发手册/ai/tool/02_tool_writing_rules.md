# AI Tool — 工具编写规则

> 本文档定义如何编写一个符合 `AI::tool` 协议的 Python 工具脚本。

## 目录结构

```
res/tools/<工具名>/
└── main.py       ← 唯一必须文件
```

工具目录名即工具名（`ToolList.name`），LLM 通过此名称调用。

## 协议：三个入口点

`main.py` 必须支持三个命令行模式：

### 1. `--requirements`（依赖声明）

脚本输出一行 JSON，声明 Python 版本、依赖列表、是否常驻：

```json
{"python": "python3.12", "dependencies": ["requests==2.31", "numpy"], "resident": false}
```

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `python` | string | 否 | 所需 Python 版本，缺省 `python3.12` |
| `dependencies` | string[] | 否 | pip 依赖列表，格式 `包名==版本` 或 `包名` |
| `resident` | bool | 否 | 是否需要常驻后台，缺省 `false` |

**示例（零依赖工具）：**

```python
import json, sys
print(json.dumps({"python": "python3.12", "dependencies": [], "resident": False}))
```

### 2. `--help`（调用提示词）

脚本输出 JSON，描述工具的功能和参数，供 LLM 生成调用参数：

```json
{
  "name": "my_tool",
  "description": "工具功能描述",
  "parameters": {
    "query": {
      "type": "string",
      "description": "输入查询文本"
    },
    "count": {
      "type": "integer",
      "description": "返回结果数量",
      "default": 10
    }
  }
}
```

### 3. 执行模式（JSON 参数）

脚本接收一个 JSON 字符串作为第一个参数，输出 JSON 结果：

```bash
python main.py '{"query": "hello", "count": 5}'
```

**输入：** 第一个命令行参数，为 JSON 字符串。

**输出：** stdout 输出 JSON，格式：

```json
{
  "status": "success",
  "data": { ... }
}
```

或失败时：

```json
{
  "status": "error",
  "error": "错误描述"
}
```

## 完整示例

```python
#!/usr/bin/env python3
"""my_tool - 示例工具"""
import sys
import json

def handle_requirements():
    print(json.dumps({
        "python": "python3.12",
        "dependencies": ["requests"],
        "resident": False
    }))

def handle_help():
    print(json.dumps({
        "name": "my_tool",
        "description": "查询天气信息",
        "parameters": {
            "city": {
                "type": "string",
                "description": "城市名称"
            }
        }
    }))

def handle_execute(args):
    city = args.get("city", "未知")
    result = {
        "status": "success",
        "data": {"city": city, "weather": "晴", "temp": "25°C"}
    }
    print(json.dumps(result, ensure_ascii=False))

def main():
    if len(sys.argv) < 2:
        print(json.dumps({"status": "error", "error": "缺少参数"}))
        sys.exit(1)

    arg = sys.argv[1]
    if arg == "--requirements":
        handle_requirements()
    elif arg == "--help":
        handle_help()
    else:
        try:
            args = json.loads(arg)
        except json.JSONDecodeError:
            args = {"query": arg}
        handle_execute(args)

if __name__ == "__main__":
    main()
```

## 注意事项

1. **纯 Python 标准库优先**：`--requirements` 中声明的依赖会被自动安装，但应尽量减少外部依赖
2. **编码**：输出 JSON 使用 `ensure_ascii=False` 以支持中文
3. **错误处理**：脚本异常不应崩溃，应输出 `{"status": "error", "error": "..."}` 后正常退出
4. **路径**：脚本中的文件路径应使用相对路径或从参数获取，不要硬编码绝对路径
5. **常驻模式**：`"resident": true` 的工具暂不支持，所有工具应为一次性执行
