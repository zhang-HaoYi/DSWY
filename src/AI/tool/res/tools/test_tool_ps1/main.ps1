﻿# test_tool_ps1 - PowerShell 格式测试工具
# 协议：--requirements / --help / 参数文件路径（UTF-8）
# PowerShell -File 传参：普通路径绑定到 $Arg1，"--xxx" 形式无法绑定而落入 $args，两处合并取值
param([string]$Arg1)
if (-not $Arg1 -and $args.Count -gt 0) { $Arg1 = [string]$args[0] }

$enc = New-Object System.Text.UTF8Encoding($false)

if ($Arg1 -eq "--requirements") {
    [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
    Write-Output '{"dependencies":[],"resident":false}'
    exit 0
}

if ($Arg1 -eq "--help") {
    [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
    Write-Output '{"name":"test_tool_ps1","description":"ps1 format test tool","parameters":{"query":{"type":"string","description":"input query text"}}}'
    exit 0
}

# 执行模式：$Arg1 为参数 JSON 文件路径（UTF-8），原样透传
if (-not (Test-Path -LiteralPath $Arg1)) {
    [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
    Write-Output '{"status":"error","error":"参数文件不存在"}'
    exit 1
}

$content = [System.IO.File]::ReadAllText($Arg1, $enc)
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
Write-Output ('{"status":"success","data":{"received":' + $content + '}}')
exit 0
