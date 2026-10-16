#!/usr/bin/env python3
"""
test_tool_conflict - 多入口冲突测试工具
同目录同时存在 main.py 与 main.bat，入口探测应按优先级取 main.py（format==py）。
协议：
  python main.py --requirements   → 输出 JSON：依赖声明
  python main.py --help           → 输出 JSON：调用提示词
  python main.py '<json_args>'    → 执行并输出 JSON 结果
"""
import sys
import json


def main():
    if len(sys.argv) < 2:
        print(json.dumps({"status": "error", "error": "missing argument"}))
        sys.exit(1)

    arg = sys.argv[1]

    if arg == "--requirements":
        print(json.dumps({"python": "python3.12", "dependencies": [], "resident": False}))
    elif arg == "--help":
        print(json.dumps({
            "name": "test_tool_conflict",
            "description": "multi-entry conflict test tool",
            "parameters": {
                "query": {"type": "string", "description": "input query text"}
            }
        }, ensure_ascii=False, indent=2))
    else:
        try:
            args = json.loads(arg)
        except json.JSONDecodeError:
            args = {}
        print(json.dumps({
            "status": "success",
            "data": {"received": args.get("query", "")}
        }, ensure_ascii=False))


if __name__ == "__main__":
    main()
