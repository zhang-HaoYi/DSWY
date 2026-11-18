# check_anchors.ps1 - 手册 file:line 锚点回核（T6 postprocess.md；强化版，T12 可直接复用）
#
# 用法（仓库根目录）：
#   pwsh -File t6_v3_logs/check_anchors.ps1
#   pwsh -File t6_v3_logs/check_anchors.ps1 -Md <md 路径> -Root <仓库根>
#
# 覆盖形态：
#   1) 任何 `path.ext:NNN`（.h/.cpp/.hpp/.cc/.md/.txt/.ps1/.json/.yaml/.py/.cmake 等）；
#   2) 同一行内的「裸行号续写」形态（如 `tests/.../CMakeLists.txt:2561 / :2580 / :2599`
#      里第二、三处只写行号）—— 解析为同一文件的行号并同样核对。
#
# 每个锚点必须同时满足：
#   A. 文件存在；B. 行号在文件范围内；C. 被引行非空；
#   D. 主 token 命中：锚点上下文（md 该行，剔除路径与锚点本身）里的
#      主标识符 / 错误码 / 函数名 / 字段名，出现在被引行附近：
#        - 单符号表格行（表格行首格恰含 1 个反引号符号，且整行只有 1 个锚点）：
#          标识符 window=±1，错误码 window=±5（严格口径）；
#        - 多符号行或散文：任一 token 命中即可，标识符 ±3，错误码 ±8。
#      说明：多符号行/散文按手册口径「任一 token 命中即可」，不要求命中全部。
#      token 优先级：错误码 > 反引号强符号 > 其余拉丁标识符；构建系统前缀归一
#      （CMake target 是 mylib_*/test_*，源码/用例名通常去掉前缀，匹配时两种形态都试）。
#
# D 的兜底（按顺序尝试，命中即记 OK 并在明细里标注来源，便于 T12 复核）：
#   [block]    被引行是函数/结构体/枚举/用例定义（本行或紧随 1..5 行以 `{` 收尾）
#              ⇒ 扫到块尾（行首 `}`）范围内找 token；覆盖大括号块内的证据字段；
#   [defsym]   被引行是 CMake `NAME <符号>` 定义 ⇒ 该符号在 md 全文出现（专门覆盖
#              用例目标行的裸行号续写：md 该行没有目标名，但目标名在手册别处出现）；
#   [no-token] md 上下文没有任何拉丁 token（纯中文 + 锚点路径，如「七个入口」）
#              ⇒ 被引行必须是代码行（非注释/非空），否则 MISMATCH。
#
# 输出（第一行固定格式，其后逐条明细；MISMATCH 明细含 文件:行 + 期望 token + 实际行）：
#   SCALE=<总锚点数> OK=<命中数> MISMATCH=<语义不符数> NOTFOUND=<文件或行不存在数> EMPTY=<空行数> VERDICT=PASS|FAIL
#
# 退出码：VERDICT=PASS ⇒ 0，否则 1。

param(
    [string]$Md = "docs\开发手册\ai\neural_network\v3\postprocess.md",
    [string]$Root = (Get-Location).Path
)

$ErrorActionPreference = 'Stop'

$script:Root = (Resolve-Path -LiteralPath $Root).Path
$mdPath = (Resolve-Path -LiteralPath $Md).Path
$script:mdLines = @(Get-Content -LiteralPath $mdPath -Encoding UTF8)
$script:mdText = ($script:mdLines -join "`n")

$extList = 'h|cpp|hpp|cc|md|txt|ps1|psm1|json|yaml|yml|cmake|py|in|out|cfg|ini|toml'
$script:anchorRe = [regex]::new('(?<path>[A-Za-z0-9_\./\-]+\.(?:' + $extList + ')):(?<num>\d+)')
$script:bareRe = [regex]::new('(?<![A-Za-z0-9_\./\-]):(?<num>\d{2,})')
$script:cache = @{}

# 弱 token 噪声词（代码骨架词/通用词；标题、路径分量等不构成「主标识符」）
$script:stop = @(
    'class', 'struct', 'const', 'void', 'auto', 'return', 'result', 'string',
    'std', 'bool', 'int', 'double', 'true', 'false', 'nullopt', 'include',
    'using', 'namespace', 'static', 'inline', 'define', 'stdout', 'http',
    'https', 'json', 'yaml', 'yml', 'txt', 'cpp', 'hpp', 'md', 'ps1', 'cmake',
    'src', 'tests', 'docs', 'line', 'file', 'path', 'null', 'void', 'char'
)

function Get-RelFileLines([string]$rel) {
    if (-not $script:cache.ContainsKey($rel)) {
        $path = Join-Path $script:Root $rel
        $script:cache[$rel] = @(Get-Content -LiteralPath $path -Encoding UTF8)
    }
    return ,$script:cache[$rel]
}

function Get-AnchorTokens([string]$rawLine) {
    $tokens = @{}   # token -> kind: 'code' | 'strong'（反引号符号）| 'weak'
    $noAnchors = $script:anchorRe.Replace($rawLine, ' ')
    $noAnchors = $script:bareRe.Replace($noAnchors, ' ')
    # 错误码（V3Pxxxx）
    foreach ($m in [regex]::Matches($rawLine, 'V3P\d{4}')) { $tokens[$m.Value] = 'code' }
    # 反引号符号（强 token：字段名/函数名/类型名/枚举值）
    foreach ($m in [regex]::Matches($noAnchors, '`([^`]+)`')) {
        foreach ($tm in [regex]::Matches($m.Groups[1].Value, '[A-Za-z_][A-Za-z0-9_\.]*')) {
            $t = $tm.Value.TrimEnd('.')
            if ($t.Length -ge 2 -and -not $tokens.ContainsKey($t)) { $tokens[$t] = 'strong' }
        }
    }
    # 其余拉丁标识符（弱 token）
    foreach ($m in [regex]::Matches($noAnchors, '[A-Za-z_][A-Za-z0-9_]{2,}')) {
        $t = $m.Value
        if ($script:stop -contains $t.ToLowerInvariant()) { continue }
        if (-not $tokens.ContainsKey($t)) { $tokens[$t] = 'weak' }
    }
    return $tokens
}

function Test-OneToken([string]$text, [string]$t, [string]$kind) {
    $cands = @($t)
    # 构建系统前缀归一：CMake target 是 mylib_*/test_*，源码里的名字通常去掉前缀
    if ($t.StartsWith('mylib_')) { $cands += $t.Substring(6) }
    if ($t.StartsWith('test_')) { $cands += $t.Substring(5) }
    foreach ($c in $cands) {
        if ($kind -eq 'code') {
            if ($text.IndexOf($c, [System.StringComparison]::Ordinal) -ge 0) { return $true }
        } else {
            if ($text.IndexOf($c, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) { return $true }
        }
    }
    return $false
}

function Test-TokensInText([string]$text, $tokens) {
    $hit = $null
    foreach ($t in ($tokens.Keys | Sort-Object)) {
        if (Test-OneToken $text $t $tokens[$t]) { $hit = $t; break }
    }
    return $hit
}

function Get-WindowText($lines, [int]$num, [int]$w) {
    $lo = [Math]::Max(1, $num - $w)
    $hi = [Math]::Min($lines.Count, $num + $w)
    if ($lo -gt $hi) { return '' }
    return (($lines[($lo - 1)..($hi - 1)]) -join "`n")
}

function Get-BlockText($lines, [int]$num) {
    $max = [Math]::Min($lines.Count, $num + 400)
    $end = $max
    for ($i = $num; $i -lt $max; $i++) {
        if ($lines[$i] -match '^\}[;,\)]*\s*$') { $end = $i + 1; break }
    }
    return (($lines[($num - 1)..($end - 1)]) -join "`n")
}

function Test-BlockStart([string]$cited, $lines, [int]$num) {
    if ($cited -match '\{\s*$') { return $true }
    # 多行函数签名：本行是定义起点（含 '(' 或 DEBUG_TEST），且紧随 1..5 行以 '{' 收尾
    if ($cited -notmatch '\(|DEBUG_TEST') { return $false }
    $last = [Math]::Min($lines.Count - 1, $num - 1 + 5)   # 0 基下标
    for ($i = $num - 1; $i -le $last; $i++) {
        if ($lines[$i] -match '\{\s*$') { return $true }
    }
    return $false
}

$scale = 0; $ok = 0; $mismatch = 0; $notfound = 0; $empty = 0
$details = [System.Collections.Generic.List[string]]::new()
$via = @{ window = 0; block = 0; defsym = 0; 'no-token' = 0 }

for ($li = 0; $li -lt $script:mdLines.Count; $li++) {
    $line = $script:mdLines[$li]
    $mdLineNo = $li + 1

    $anchorMatches = $script:anchorRe.Matches($line)
    if ($anchorMatches.Count -eq 0) { continue }

    # 收集本行锚点（含裸行号续写），按出现顺序解析裸行号到最近的同文件
    $occ = [System.Collections.Generic.List[object]]::new()
    foreach ($m in $anchorMatches) {
        $occ.Add([pscustomobject]@{
            idx = $m.Index
            rel = $m.Groups['path'].Value
            num = [int]$m.Groups['num'].Value
            bare = $false
        })
    }
    $covered = New-Object 'bool[]' $line.Length
    foreach ($m in $anchorMatches) {
        for ($k = $m.Index; $k -lt $m.Index + $m.Length -and $k -lt $line.Length; $k++) { $covered[$k] = $true }
    }
    foreach ($bm in $script:bareRe.Matches($line)) {
        if ($covered[$bm.Index]) { continue }
        $occ.Add([pscustomobject]@{
            idx = $bm.Index
            rel = $null
            num = [int]$bm.Groups['num'].Value
            bare = $true
        })
    }
    $occ = @($occ | Sort-Object idx)
    $lastRel = $null
    foreach ($o in $occ) {
        if ($null -eq $o.rel) { $o.rel = $lastRel } else { $lastRel = $o.rel }
    }

    $trim = $line.TrimStart()
    $isTable = $trim.StartsWith('|')
    $firstCell = ''
    if ($isTable) {
        $cells = $line.Split('|')
        if ($cells.Count -gt 1) { $firstCell = $cells[1] }
    }
    $firstCellTicks = [regex]::Matches($firstCell, '`[^`]+`').Count
    $strict = $isTable -and ($occ.Count -eq 1) -and ($firstCellTicks -eq 1)
    $idW = if ($strict) { 1 } else { 3 }
    $codeW = if ($strict) { 5 } else { 8 }

    $tokens = Get-AnchorTokens $line
    # 命中优先级：错误码 > 反引号强 token > 弱 token（显示与判定都按这个顺序）
    $tokenList = @(
        @($tokens.Keys | Where-Object { $tokens[$_] -eq 'code' } | Sort-Object) +
        @($tokens.Keys | Where-Object { $tokens[$_] -eq 'strong' } | Sort-Object) +
        @($tokens.Keys | Where-Object { $tokens[$_] -eq 'weak' } | Sort-Object)
    )
    $tokenDisp = (($tokenList | Select-Object -First 8) -join ',')
    if ($tokenList.Count -gt 8) { $tokenDisp += ',...' }

    foreach ($o in $occ) {
        $scale++
        if ($null -eq $o.rel) {
            $mismatch++
            $details.Add("MISMATCH (md:$mdLineNo) 裸行号无法解析到同文件 | :$($o.num) | expected: $tokenDisp | cited: <none>")
            continue
        }
        $rel = $o.rel
        $num = $o.num
        $path = Join-Path $script:Root $rel
        if (-not (Test-Path -LiteralPath $path)) {
            $notfound++
            $details.Add("NOTFOUND ${rel}:$num (md:$mdLineNo) 文件不存在")
            continue
        }
        $lines = Get-RelFileLines $rel
        if ($num -lt 1 -or $num -gt $lines.Count) {
            $notfound++
            $details.Add("NOTFOUND ${rel}:$num (md:$mdLineNo) 行号越界 1..$($lines.Count)")
            continue
        }
        $cited = $lines[$num - 1].Trim()
        if ([string]::IsNullOrWhiteSpace($cited)) {
            $empty++
            $details.Add("EMPTY ${rel}:$num (md:$mdLineNo)")
            continue
        }

        $how = $null
        $hit = $null

        # 1) window 口径：错误码与标识符分别用各自窗口
        foreach ($t in $tokenList) {
            $w = if ($tokens[$t] -eq 'code') { $codeW } else { $idW }
            $windowText = Get-WindowText $lines $num $w
            if (Test-OneToken $windowText $t $tokens[$t]) {
                $hit = $t
                $how = $(if ($tokens[$t] -eq 'code') { "window±$codeW" } else { "window±$idW" })
                $via['window']++
                break
            }
        }

        # 2) 定义块回证
        if (-not $hit -and (Test-BlockStart $cited $lines $num)) {
            $blockText = Get-BlockText $lines $num
            $h = Test-TokensInText $blockText $tokens
            if ($h) { $hit = $h; $how = 'block'; $via['block']++ }
        }

        # 3) CMake NAME 定义符号回证（裸行号续写的用例目标行）
        if (-not $hit -and $cited -match '^\s*NAME\s+([A-Za-z0-9_]+)') {
            $sym = $Matches[1]
            if ($script:mdText.IndexOf($sym, [System.StringComparison]::Ordinal) -ge 0) {
                $hit = $sym; $how = 'defsym'; $via['defsym']++
            }
        }

        # 4) 无 token 上下文 ⇒ 至少要是指到代码行（不是注释）
        if (-not $hit -and $tokenList.Count -eq 0) {
            if ($cited -notmatch '^\s*(//|/\*|\*|#)') { $hit = '<code-line>'; $how = 'no-token'; $via['no-token']++ }
        }

        if ($hit) {
            $ok++
            $short = if ($cited.Length -gt 100) { $cited.Substring(0, 100) } else { $cited }
            $details.Add("OK ${rel}:$num [$how] (md:$mdLineNo) hit=$hit | $short")
        } else {
            $mismatch++
            $short = if ($cited.Length -gt 100) { $cited.Substring(0, 100) } else { $cited }
            $details.Add("MISMATCH ${rel}:$num (md:$mdLineNo) | expected: $tokenDisp | cited: $short")
        }
    }
}

$verdict = if (($mismatch + $notfound + $empty) -eq 0) { 'PASS' } else { 'FAIL' }
Write-Output ("SCALE={0} OK={1} MISMATCH={2} NOTFOUND={3} EMPTY={4} VERDICT={5}" -f $scale, $ok, $mismatch, $notfound, $empty, $verdict)
Write-Output ("via window={0} block={1} defsym={2} no-token={3}" -f $via.window, $via.block, $via.defsym, $via['no-token'])
$details | ForEach-Object { Write-Output $_ }

if ($verdict -ne 'PASS') { exit 1 }
exit 0
