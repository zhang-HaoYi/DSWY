<#
.SYNOPSIS
    My_lib Automated Release Script
.DESCRIPTION
    Package project core files into My_lib.zip, excluding unnecessary files
#>

param(
    [string]$OutputName = "My_lib.zip",
    [string]$OutputDir = ".."
)

# Get script directory (project root)
$ProjectRoot = $PSScriptRoot

# Define files and directories to exclude
$ExcludePatterns = @(
    "CHANGELOG.md",
    "CONTEXT.md",
    "old",
    ".mimocode",
    ".git",
    ".gitignore",
    "publish.ps1",
    "release.ps1"
)

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "  My_lib Automated Release Script" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
Write-Host ""

# Check if output directory exists
$FullOutputDir = Join-Path $ProjectRoot $OutputDir

if (-not (Test-Path $FullOutputDir)) {
    Write-Host "Creating output directory: $FullOutputDir" -ForegroundColor Yellow
    New-Item -ItemType Directory -Path $FullOutputDir -Force | Out-Null
}

# Remove old archive if exists
$FullOutputPath = Join-Path $FullOutputDir $OutputName
if (Test-Path $FullOutputPath) {
    Write-Host "Removing old archive: $FullOutputPath" -ForegroundColor Yellow
    Remove-Item $FullOutputPath -Force
}

Write-Host "Project root: $ProjectRoot" -ForegroundColor Green
Write-Host "Output path: $FullOutputPath" -ForegroundColor Green
Write-Host ""
Write-Host "Excluded items:" -ForegroundColor Yellow
foreach ($pattern in $ExcludePatterns) {
    Write-Host "  - $pattern" -ForegroundColor DarkGray
}
Write-Host ""

# Create temp directory for collecting files
$TempDir = Join-Path $env:TEMP "My_lib_publish_$(Get-Date -Format 'yyyyMMdd_HHmmss')"
Write-Host "Creating temp directory: $TempDir" -ForegroundColor DarkGray
New-Item -ItemType Directory -Path $TempDir -Force | Out-Null

$ErrorActionPreference = "Stop"

try {
    # Get all files to include
    $AllFiles = Get-ChildItem -Path $ProjectRoot -Recurse -File

    $FilesToInclude = New-Object System.Collections.ArrayList
    $ExcludedCount = 0

    foreach ($file in $AllFiles) {
        $relativePath = $file.FullName.Substring($ProjectRoot.Length + 1)

        # Check if should be excluded
        $shouldExclude = $false
        foreach ($pattern in $ExcludePatterns) {
            $patternCheck = $relativePath -like "*$pattern*"
            $startCheck = $relativePath -like "$pattern*"
            $dirCheck = $relativePath -like "*\$pattern\*"
            $nameCheck = $file.Name -eq $pattern
            
            if ($patternCheck -or $startCheck -or $dirCheck -or $nameCheck) {
                $shouldExclude = $true
                break
            }
        }

        if (-not $shouldExclude) {
            [void]$FilesToInclude.Add($file)
        } else {
            $ExcludedCount++
        }
    }

    Write-Host "File statistics:" -ForegroundColor Green
    Write-Host "  Total files: $($AllFiles.Count)" -ForegroundColor White
    Write-Host "  Excluded files: $ExcludedCount" -ForegroundColor DarkGray
    Write-Host "  Included files: $($FilesToInclude.Count)" -ForegroundColor White
    Write-Host ""

    # Copy files to temp directory
    Write-Host "Copying files..." -ForegroundColor Yellow
    $copiedCount = 0
    $totalCount = $FilesToInclude.Count

    foreach ($file in $FilesToInclude) {
        $relativePath = $file.FullName.Substring($ProjectRoot.Length + 1)
        $destPath = Join-Path $TempDir $relativePath
        $destDir = Split-Path $destPath -Parent

        if (-not (Test-Path $destDir)) {
            New-Item -ItemType Directory -Path $destDir -Force | Out-Null
        }

        Copy-Item -Path $file.FullName -Destination $destPath -Force
        $copiedCount++

        # Show progress every 100 files
        if (($copiedCount % 100) -eq 0) {
            Write-Host "  Copied $copiedCount / $totalCount files..." -ForegroundColor DarkGray
        }
    }

    Write-Host "File copy complete: $copiedCount files" -ForegroundColor Green
    Write-Host ""

    # Create zip archive using Compress-Archive
    Write-Host "Creating archive..." -ForegroundColor Yellow
    Compress-Archive -Path "$TempDir\*" -DestinationPath $FullOutputPath -CompressionLevel Optimal -Force

    # Get archive size
    $ZipItem = Get-Item $FullOutputPath
    $ZipSize = $ZipItem.Length
    $ZipSizeMB = [math]::Round($ZipSize / 1MB, 2)

    Write-Host ""
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "  Packaging complete!" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green
    Write-Host ""
    Write-Host "Output file: $FullOutputPath" -ForegroundColor Cyan
    Write-Host "File size: $ZipSizeMB MB" -ForegroundColor Cyan
    Write-Host ""

} catch {
    Write-Host "Error: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host $_.ScriptStackTrace -ForegroundColor Red
    exit 1
} finally {
    # Cleanup temp directory
    if (Test-Path $TempDir) {
        Write-Host "Cleaning up temp directory..." -ForegroundColor DarkGray
        Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

Write-Host "Release script completed." -ForegroundColor Green