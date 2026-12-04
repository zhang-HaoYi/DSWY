# communication / ffmpeg detail/ffmpeg_path_manager 开发手册

> 模块文件：声明 `include/communication/ffmpeg/detail/ffmpeg_path_manager.hpp`，实现 `src/communication/ffmpeg/detail/ffmpeg_path_manager.cpp`
> 命名空间：`ffmpeg::detail`
> 职责：查找、验证、管理 ffmpeg/ffprobe 可执行文件路径，并提供路径转义。
> 交叉：调用方 [../ffmpeg_wrapper.md](../ffmpeg_wrapper.md)；工具 [../../shared_detail.md](../../shared_detail.md)。

## 1. 模块定位

`path_manager` 在构造时 `detect_paths()` 解析 ffmpeg 与 ffprobe 路径；`is_available()` 要求两者皆非空。

## 2. API 参考

```cpp
path_manager();
explicit path_manager(const std::string& user_ffmpeg_path);
void detect_paths(const std::string& user_ffmpeg_path = "");
bool is_available() const;                       // ffmpeg 与 ffprobe 都非空
std::string get_ffmpeg_path() const; void set_ffmpeg_path(const std::string& path);
std::string get_ffprobe_path() const;
std::string get_version() const;
static std::string escape_path(const std::string& path);
static bool has_problematic_chars(const std::string& path);
```

## 3. 路径查找优先级（与实现一致）

`detect_paths(user_ffmpeg_path)`：

| 情况 | 行为 |
|---|---|
| `user_ffmpeg_path` 非空 | 直接采用为 ffmpeg 路径，`deduce_ffprobe_path()` 推 ffprobe；校验失败仅打 `_war` 日志**不回退** |
| 空 | ① `find_in_path("ffmpeg"/"ffmpeg.exe")`；② `find_in_program_dir("ffmpeg"/"ffmpeg.exe")` |

ffprobe：先 `deduce_ffprobe_path()`（从 ffmpeg 同目录推导）；若无效再按 PATH → 程序目录找 `ffprobe`/`ffprobe.exe`。

`find_in_program_dir`（Windows）搜索目录含（与源码一致）：`C:/Program Files/ffmpeg/bin`、`C:/Program Files (x86)/ffmpeg/bin`、`C:/ffmpeg/bin`、`%LOCALAPPDATA%/ffmpeg/bin`、`%APPDATA%/ffmpeg/bin`（POSIX 分支不同）。

> ⚠️ **显式路径无效不回退**：传入 `user_ffmpeg_path` 但文件不存在时，ffmpeg 路径仍保留该无效值（仅告警），`is_available()` 可能为 false。这与 adb 的"显式非法直接失败"策略类似——显式优先且不被自动发现覆盖。

## 4. escape_path / has_problematic_chars

`has_problematic_chars(path)`：含 `空格 \t \n \r " ' ! @ # $ % ^ & * ( ) + = , ; < > ? [ ] { } | \` 任一为真（`find_first_of`）。

`escape_path(path)`：`has_problematic_chars` 为真时返回 `"\"" + path + "\""`（首尾加双引号），否则原样。

> 💡 这是"整串加引号"，不做内部转义；路径本身含双引号的极端情况不在处理范围。

## 5. 完整示例

```cpp
ffmpeg::detail::path_manager pm;                 // 自动检测
if (pm.is_available()) {
    std::cout << pm.get_ffmpeg_path() << "\n";
    std::cout << ffmpeg::detail::path_manager::escape_path("D:/我的 视频/a.mp4") << "\n";
    // "D:/我的 视频/a.mp4"（含空格/非 ASCII → 被引号包裹）
}
```
