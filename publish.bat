@echo off
setlocal enabledelayedexpansion

REM ==============================================================================
REM My_lib Automated Release Script
REM 1. Source package - source code + headers + docs
REM 2. Prebuilt package - libs + DLLs + headers + docs
REM ==============================================================================

set "PROJECT_ROOT=%~dp0"
set "PROJECT_ROOT=%PROJECT_ROOT:~0,-1%"

REM --- Parse library name and version using PowerShell ---
set "PS_SCRIPT=%TEMP%\mylib_parse.ps1"
echo $content = Get-Content '%PROJECT_ROOT%\cmake\Variables.cmake' -Raw > "!PS_SCRIPT!"
echo if ($content -match 'MYLIB_PROJECT_NAME\s+"([^"]+)"') { Write-Host $Matches[1] } >> "!PS_SCRIPT!"
for /f "delims=" %%a in ('powershell -ExecutionPolicy Bypass -File "!PS_SCRIPT!"') do set "LIB_NAME=%%a"

echo $content = Get-Content '%PROJECT_ROOT%\cmake\Variables.cmake' -Raw > "!PS_SCRIPT!"
echo if ($content -match 'MYLIB_VERSION_MAJOR\s+(\d+)') { Write-Host $Matches[1] } >> "!PS_SCRIPT!"
for /f "delims=" %%a in ('powershell -ExecutionPolicy Bypass -File "!PS_SCRIPT!"') do set "VER_MAJOR=%%a"

echo $content = Get-Content '%PROJECT_ROOT%\cmake\Variables.cmake' -Raw > "!PS_SCRIPT!"
echo if ($content -match 'MYLIB_VERSION_MINOR\s+(\d+)') { Write-Host $Matches[1] } >> "!PS_SCRIPT!"
for /f "delims=" %%a in ('powershell -ExecutionPolicy Bypass -File "!PS_SCRIPT!"') do set "VER_MINOR=%%a"

echo $content = Get-Content '%PROJECT_ROOT%\cmake\Variables.cmake' -Raw > "!PS_SCRIPT!"
echo if ($content -match 'MYLIB_VERSION_PATCH\s+(\d+)') { Write-Host $Matches[1] } >> "!PS_SCRIPT!"
for /f "delims=" %%a in ('powershell -ExecutionPolicy Bypass -File "!PS_SCRIPT!"') do set "VER_PATCH=%%a"

del "!PS_SCRIPT!" 2>nul

set "LIB_VERSION=!VER_MAJOR!.!VER_MINOR!.!VER_PATCH!"

REM Fallback defaults
if "!LIB_NAME!"=="" set "LIB_NAME=mylib"
if "!LIB_VERSION!"==".." set "LIB_VERSION=0.0.0"

set "OUTPUT_DIR=%PROJECT_ROOT%\.."
for %%i in ("!OUTPUT_DIR!") do set "OUTPUT_DIR=%%~fi"

set "BUILD_DIR=%PROJECT_ROOT%\build"
set "STAGE_DIR=%BUILD_DIR%\_publish_stage"

echo ========================================
echo   My_lib Release Script
echo ========================================
echo.
echo Library:  !LIB_NAME!
echo Version:  !LIB_VERSION!
echo Output:   !OUTPUT_DIR!\
echo.

REM --- Step 1: Build Release ---
echo [1/2] Building Release...
cmake --build "%BUILD_DIR%" --config Release >nul 2>&1
if errorlevel 1 (
    echo ERROR: Release build failed
    exit /b 1
)

REM --- Step 2: Build Debug ---
echo [2/2] Building Debug...
cmake --build "%BUILD_DIR%" --config Debug >nul 2>&1
if errorlevel 1 (
    echo ERROR: Debug build failed
    exit /b 1
)

REM --- Step 3: Create source package ---
echo.
echo [3/4] Creating source package...

if exist "%STAGE_DIR%" rmdir /s /q "%STAGE_DIR%"
mkdir "%STAGE_DIR%"

REM Copy source code
xcopy "%PROJECT_ROOT%\src" "%STAGE_DIR%\src\" /E /I /Q >nul 2>&1
xcopy "%PROJECT_ROOT%\include" "%STAGE_DIR%\include\" /E /I /Q >nul 2>&1
xcopy "%PROJECT_ROOT%\cmake" "%STAGE_DIR%\cmake\" /E /I /Q >nul 2>&1
xcopy "%PROJECT_ROOT%\docs" "%STAGE_DIR%\docs\" /E /I /Q >nul 2>&1
copy "%PROJECT_ROOT%\CMakeLists.txt" "%STAGE_DIR%\" >nul 2>&1
copy "%PROJECT_ROOT%\CMakePresets.json" "%STAGE_DIR%\" >nul 2>&1
copy "%PROJECT_ROOT%\vcpkg.json" "%STAGE_DIR%\" >nul 2>&1
copy "%PROJECT_ROOT%\vcpkg-configuration.json" "%STAGE_DIR%\" >nul 2>&1
for %%f in (README.md CHANGELOG.md LICENSE) do (
    if exist "%PROJECT_ROOT%\%%f" copy "%PROJECT_ROOT%\%%f" "%STAGE_DIR%\" >nul 2>&1
)

set "SOURCE_ZIP=!OUTPUT_DIR!\!LIB_NAME!-!LIB_VERSION!.zip"
if exist "!SOURCE_ZIP!" del /f /q "!SOURCE_ZIP!"
pushd "%STAGE_DIR%"
tar -a -cf "!SOURCE_ZIP!" *
popd
rmdir /s /q "%STAGE_DIR%"

REM --- Step 4: Create prebuilt package ---
echo [4/4] Creating prebuilt package...

mkdir "%STAGE_DIR%"

REM Collect Release libs
for /r "%BUILD_DIR%" %%f in (*.lib) do (
    echo %%f | findstr /i "Release" >nul
    if !errorlevel! equ 0 (
        if not exist "%STAGE_DIR%\lib\Release" mkdir "%STAGE_DIR%\lib\Release"
        copy "%%f" "%STAGE_DIR%\lib\Release\" >nul 2>&1
    )
)

REM Collect Release DLLs
for /r "%BUILD_DIR%" %%f in (*.dll) do (
    echo %%f | findstr /i "Release" >nul
    if !errorlevel! equ 0 (
        if not exist "%STAGE_DIR%\bin\Release" mkdir "%STAGE_DIR%\bin\Release"
        copy "%%f" "%STAGE_DIR%\bin\Release\" >nul 2>&1
    )
)

REM Collect Debug libs
for /r "%BUILD_DIR%" %%f in (*.lib) do (
    echo %%f | findstr /i "Debug" >nul
    if !errorlevel! equ 0 (
        if not exist "%STAGE_DIR%\lib\Debug" mkdir "%STAGE_DIR%\lib\Debug"
        copy "%%f" "%STAGE_DIR%\lib\Debug\" >nul 2>&1
    )
)

REM Collect Debug DLLs
for /r "%BUILD_DIR%" %%f in (*.dll) do (
    echo %%f | findstr /i "Debug" >nul
    if !errorlevel! equ 0 (
        if not exist "%STAGE_DIR%\bin\Debug" mkdir "%STAGE_DIR%\bin\Debug"
        copy "%%f" "%STAGE_DIR%\bin\Debug\" >nul 2>&1
    )
)

REM Copy headers
xcopy "%PROJECT_ROOT%\include" "%STAGE_DIR%\include\" /E /I /Q >nul 2>&1
REM Copy docs
xcopy "%PROJECT_ROOT%\docs" "%STAGE_DIR%\docs\" /E /I /Q >nul 2>&1
REM Copy cmake config
if not exist "%STAGE_DIR%\cmake" mkdir "%STAGE_DIR%\cmake"
copy "%PROJECT_ROOT%\cmake\mylib-config.cmake.in" "%STAGE_DIR%\cmake\" >nul 2>&1
REM Copy root files
for %%f in (README.md CHANGELOG.md LICENSE) do (
    if exist "%PROJECT_ROOT%\%%f" copy "%PROJECT_ROOT%\%%f" "%STAGE_DIR%\" >nul 2>&1
)

set "PREBUILT_ZIP=!OUTPUT_DIR!\!LIB_NAME!-!LIB_VERSION!-prebuilt.zip"
if exist "!PREBUILT_ZIP!" del /f /q "!PREBUILT_ZIP!"
pushd "%STAGE_DIR%"
tar -a -cf "!PREBUILT_ZIP!" *
popd
rmdir /s /q "%STAGE_DIR%"

REM --- Done ---
echo.
echo ========================================
echo   Packaging Complete!
echo ========================================
echo.
echo Source:   !SOURCE_ZIP!
echo Prebuilt: !PREBUILT_ZIP!
echo.

REM Show zip sizes
for %%a in ("!SOURCE_ZIP!") do set "SRC_SIZE=%%~za"
for %%a in ("!PREBUILT_ZIP!") do set "BIN_SIZE=%%~za"
set /a "SRC_MB=!SRC_SIZE! / 1048576"
set /a "BIN_MB=!BIN_SIZE! / 1048576"
echo Source package:   !SRC_MB! MB
echo Prebuilt package: !BIN_MB! MB
echo.

endlocal
