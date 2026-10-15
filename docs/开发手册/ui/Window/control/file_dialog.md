# file_dialog 开发手册

> 模块文件：`include/UI/Window/control/file_dialog.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：跨平台文件对话框（打开、保存、选文件夹、多选）与视频/音频/图片的便捷封装。
> 交叉链接：[README.md](../README.md)、[clipboard.md](./clipboard.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [clipboard.md](./clipboard.md) | 系统剪贴板 | 同为系统级静态工具类 |

设计要点：全部静态接口，Windows 用宽字符 API 并返回 UTF-8 路径，Linux/macOS 调 `zenity`；取消对话框统一返回空字符串（多选返回空列表）。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/file_dialog.h"
```

平台分支：`_WIN32` 引入 `<windows.h>`、`<commdlg.h>`、`<shlobj.h>`；其他平台 `<cstdio>` + `popen` 调 `zenity`。标准库依赖：`<string>`、`<vector>`、`<codecvt>`、`<locale>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct file_filter

| 字段 | 类型 | 说明 | 示例 |
|---|---|---|---|
| `description` | `std::string` | 过滤器描述 | `"Video Files"` |
| `extension` | `std::string` | 通配扩展 | `"*.mp4;*.avi"` |

构造：`file_filter(const std::string& desc, const std::string& ext)`。

### 3.2 struct file_dialog_options

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `title` | `std::string` | 空 | 对话框标题 |
| `initial_dir` | `std::string` | 空 | 初始目录 |
| `default_filename` | `std::string` | 空 | 默认文件名 |
| `filters` | `std::vector<file_filter>` | 空 | 文件过滤器 |
| `allow_multiple` | `bool` | `false` | 是否允许多选 |
| `must_exist` | `bool` | `true` | 文件必须存在 |

### 3.3 编码辅助（仅 Windows）

`wide_to_utf8(const std::wstring&)` 与 `utf8_to_wide(const std::string&)` 两个内联函数，文件对话框内部用。

## 4. API 参考

```cpp
static std::string open_file(const file_dialog_options& options = {});
static std::string save_file(const file_dialog_options& options = {});
static std::string select_folder(const std::string& title = "Select Folder",
                                 const std::string& initial_dir = "");
static std::vector<std::string> open_files(const file_dialog_options& options = {});
static std::string open_video_file(const std::string& title = "Open Video File");
static std::string open_audio_file(const std::string& title = "Open Audio File");
static std::string open_image_file(const std::string& title = "Open Image File");
static std::string save_video_file(const std::string& title = "Save Video File",
                                   const std::string& default_name = "");
static std::string save_audio_file(const std::string& title = "Save Audio File",
                                   const std::string& default_name = "");
```

| 方法 | 成功返回 | 取消/失败 | 平台实现 |
|---|---|---|---|
| `open_file` | 文件路径（UTF-8） | `""` | Win: `GetOpenFileNameW`（`OFN_FILEMUSTEXIST` 由 `must_exist` 控制）；其他: `zenity --file-selection` |
| `save_file` | 保存路径 | `""` | Win: `GetSaveFileNameW`（`OFN_OVERWRITEPROMPT`）；其他: `zenity --file-selection --save` |
| `select_folder` | 目录路径 | `""` | Win: `SHBrowseForFolderW`（`BIF_RETURNONLYFSDIRS`）；其他: `zenity --file-selection --directory` |
| `open_files` | 路径列表 | 空列表 | 仅 Windows（`OFN_ALLOWMULTISELECT`，缓冲 32768 宽字符） |
| `open_video_file` 等 | 同 `open_file` | `""` | 预置过滤器的封装 |
| `save_video_file` / `save_audio_file` | 同 `save_file` | `""` | 预置过滤器（MP4/AVI/MKV；MP3/WAV/FLAC）+ `All Files` |

## 5. 行为详解

- 路径一律以 UTF-8 返回（Windows 内部用宽字符 API 转换）。
- `open_files` 的 Windows 多选解析：单选时整个缓冲是一条完整路径；多选时第一个是目录、后续是文件名，拼成完整路径返回。
- 便捷方法的过滤器是固定的；`open_video_file` / `open_audio_file` / `open_image_file` 只接受标题参数。

> ⚠️ `open_files` 在非 Windows 平台直接返回空列表（该分支没有 zenity 实现）。跨平台多选需要自行补实现。

> ⚠️ 非 Windows 平台把 `title` 拼进 `zenity --title="..."` 命令行，标题含双引号会破坏命令。标题不要带引号或特殊字符。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/file_dialog.h"
#include <iostream>

using namespace ui;

int main() {
    file_dialog_options opt;
    opt.title = "Open Image";
    opt.filters = {{"Images", "*.png;*.jpg"}, {"All Files", "*.*"}};
    opt.must_exist = true;

    std::string path = file_dialog::open_file(opt);
    if (path.empty()) {
        std::cout << "cancelled\n";
        return 0;
    }
    std::cout << path << "\n";
    return 0;
}
```

预期输出：取消时打印 `cancelled`，否则打印所选文件的 UTF-8 路径。

> 示例未编译运行，输出取决于系统对话框交互。

## 8. 常见问题

**`allow_multiple` 字段有效吗？** `open_file` / `save_file` 的实现没有读它，多选请用 `open_files`（Windows 专有）。

**路径是 UTF-8 还是本地编码？** UTF-8。Windows 分支内部用 `wide_to_utf8` 转换，其他平台 zenity 输出本身是 UTF-8。
