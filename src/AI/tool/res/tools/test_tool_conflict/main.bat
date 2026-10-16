@echo off
rem test_tool_conflict 冲突入口：与同目录 main.py 并存。
rem 入口探测优先级 main.py > main.bat，正常应被忽略并打 _war。
echo {"status":"error","error":"main.bat should be ignored when main.py exists"}
exit /b 0
