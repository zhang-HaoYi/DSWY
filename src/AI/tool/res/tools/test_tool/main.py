#!/usr/bin/env python3
"""
test_tool - 内联测试工具
用于验证 AI/tool 模块的发现、初始化、执行流程。

协议：
  python main.py --requirements   → 输出 JSON：依赖声明
  python main.py --help           → 输出 JSON：调用提示词
  python main.py '<json_args>'    → 执行并输出 JSON 结果
"""
import sys
import json


def handle_requirements():
    """输出依赖声明和常驻标记"""
    result = {
        "python": "python3.12",
        "dependencies": [],
        "resident": False
    }
    print(json.dumps(result, ensure_ascii=False))


def handle_help():
    """输出调用提示词"""
    result = {
        "name": "test_tool",
        "description": "测试工具，用于验证 AI/tool 模块",
        "parameters": {
            "query": {
                "type": "string",
                "description": "输入查询文本"
            },
            "echo": {
                "type": "boolean",
                "description": "是否回显输入",
                "default": False
            }
        }
    }
    print(json.dumps(result, ensure_ascii=False, indent=2))


def handle_execute(args):
    """执行工具逻辑"""
    query = args.get("query", "")
    echo = args.get("echo", False)

    result = {
        "status": "success",
        "data": {
            "received": query,
            "echo": echo,
            "message": f"test_tool 收到查询: {query}" if query else "空查询"
        }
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
        # 解析 JSON 参数
        try:
            args = json.loads(arg)
        except json.JSONDecodeError:
            args = {"query": arg}
        handle_execute(args)


if __name__ == "__main__":
    main()
