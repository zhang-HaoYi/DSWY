# vcpkg Linux 构建配置说明

## 修改概述

针对 Linux 平台的 vcpkg 依赖配置进行了以下改进：

### 1. SDL2 系列库

- **SDL2**: 为 Linux 添加了 `x11` 和 `wayland` features，确保同时支持两种显示服务器
- **SDL2_image**: 添加了 `libjpeg-turbo`、`libpng`、`libwebp`、`tiff` features，支持多种图片格式加载
- **SDL2_ttf**: 添加了 `harfbuzz` features，支持高级文本渲染

### 2. OpenCV

- 为 Linux 添加了 `gtk` feature，使 `highgui` 模块能够使用 GTK+ 作为 GUI 后端显示窗口
- Windows 上保持原有配置

### 3. GLFW3

- 为 Linux 添加了 `x11` 和 `wayland` features
- Windows 上保持默认配置

### 4. 其他库

为以下库添加了 `linux | windows` 平台条件：
- OpenSSL
- OpenGL
- GLEW
- OpenCL
- zlib, bzip2, liblzma

## vcpkg 代理配置

### 方法一：使用环境变量脚本

**Linux/macOS:**
```bash
source vcpkg-proxy-env.sh
```

**Windows:**
```cmd
vcpkg-proxy-env.bat
```

### 方法二：手动设置环境变量

**Linux/macOS:**
```bash
export HTTP_PROXY="http://127.0.0.1:26561"
export HTTPS_PROXY="http://127.0.0.1:26561"
export ALL_PROXY="http://127.0.0.1:26561"
export NO_PROXY="localhost,127.0.0.1,::1"
```

**Windows (PowerShell):**
```powershell
$env:HTTP_PROXY="http://127.0.0.1:26561"
$env:HTTPS_PROXY="http://127.0.0.1:26561"
$env:ALL_PROXY="http://127.0.0.1:26561"
$env:NO_PROXY="localhost,127.0.0.1,::1"
```

**Windows (CMD):**
```cmd
set HTTP_PROXY=http://127.0.0.1:26561
set HTTPS_PROXY=http://127.0.0.1:26561
set ALL_PROXY=http://127.0.0.1:26561
set NO_PROXY=localhost,127.0.0.1,::1
```

## Linux 构建步骤

### 1. 安装系统依赖

```bash
# Ubuntu/Debian
sudo apt-get update
sudo apt-get install -y \
    build-essential \
    cmake \
    pkg-config \
    libx11-dev \
    libxext-dev \
    libxrandr-dev \
    libxcursor-dev \
    libxi-dev \
    libxinerama-dev \
    libwayland-dev \
    libxkbcommon-dev \
    libgtk-3-dev \
    libgl1-mesa-dev \
    libglu1-mesa-dev

# Fedora
sudo dnf install -y \
    gcc-c++ \
    cmake \
    pkg-config \
    libX11-devel \
    libXext-devel \
    libXrandr-devel \
    libXcursor-devel \
    libXi-devel \
    libXinerama-devel \
    wayland-devel \
    libxkbcommon-devel \
    gtk3-devel \
    mesa-libGL-devel \
    mesa-libGLU-devel
```

### 2. 设置代理（可选）

```bash
source vcpkg-proxy-env.sh
```

### 3. 构建项目

```bash
# 创建构建目录
mkdir -p build-linux
cd build-linux

# 配置（使用 vcpkg 工具链）
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DCMAKE_BUILD_TYPE=Release

# 编译
cmake --build . -j$(nproc)
```

## 常见问题

### Q: SDL2 窗口无法显示

A: 确保安装了 X11 或 Wayland 开发库，并且 SDL2 的 `x11` 和 `wayland` features 已启用。

### Q: OpenCV 窗口无法显示

A: 确保安装了 GTK3 开发库，并且 OpenCV 的 `gtk` feature 已启用。

### Q: vcpkg 下载失败

A: 检查代理配置是否正确，确保代理服务器正在运行。

### Q: GLFW3 无法初始化

A: 确保安装了相应的显示服务器开发库，并且 GLFW3 的 `x11` 和 `wayland` features 已启用。
