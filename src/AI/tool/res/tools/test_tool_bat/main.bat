@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem test_tool_bat - bat format test tool (ASCII-only script body for safe cmd parsing)
rem Protocol: --requirements / --help / arg-file-path (UTF-8)
rem Note: echo JSON lines must stay at top level (")" inside a paren block truncates it)

if "%~1"=="--requirements" goto requirements
if "%~1"=="--help" goto help

rem execute mode: %~1 is UTF-8 arg JSON file path, read single line via set /p
if not exist "%~1" goto missing
set "ARGS="
<"%~1" set /p ARGS=
chcp 65001 >nul
echo {"status":"success","data":{"received":%ARGS%}}
exit /b 0

:requirements
echo {"dependencies":[],"resident":false}
exit /b 0

:help
echo {"name":"test_tool_bat","description":"bat format test tool","parameters":{"query":{"type":"string","description":"input query text"}}}
exit /b 0

:missing
echo {"status":"error","error":"missing arg file"}
exit /b 1
