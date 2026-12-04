# communication / shared_detail 开发手册

> 模块文件：声明 `include/communication/shared_detail.hpp`，实现 `src/communication/shared_detail.cpp`
> 命名空间：`comm::detail`　CMake 目标：`mylib_communication`
> 职责：从 aria2_rpc 与 ffmpeg_wrapper 的 detail 命名空间提取的跨子模块公共工具。
> 交叉：被 [aria2_rpc.md](./aria2/aria2_rpc.md)、[ffmpeg_wrapper.md](./ffmpeg/ffmpeg_wrapper.md) 复用。

## 1. 模块定位

`comm::detail` 提供四个小工具，避免 aria2 与 ffmpeg 各自重复实现。它们被各自的 `detail` 命名空间以 `using comm::detail::xxx` 重新导出，保持向后兼容。

## 2. 引入方式与依赖

```cpp
#include <communication/shared_detail.hpp>
```
依赖：`config.hpp`（`MYLIB_API`）、`<string>`、`<filesystem>`、`<stdexcept>`；实现含 `message/print.hpp`。

## 3. API 参考

```cpp
namespace comm::detail {
MYLIB_API char get_path_separator();
MYLIB_API bool is_executable_exists(const std::filesystem::path& path);
[[noreturn]] MYLIB_API void throw_error(const std::string& message);
MYLIB_API std::string base64_encode(const std::string& data);
}
```

| 函数 | 返回 | 行为（与实现一致） |
|---|---|---|
| `get_path_separator()` | Windows `';'`，其他 `':'` | 返回 PATH 环境变量分隔符 |
| `is_executable_exists(path)` | `bool` | `exists(path,ec) && is_regular_file(path,ec)`，用 `error_code` 重载，不抛异常 |
| `throw_error(message)` | `[[noreturn]]` | 先 `print(MES::_err, message)`，再 `throw std::runtime_error(message)`；aria2 用它报告 RPC/进程错误 |
| `base64_encode(data)` | `std::string` | 标准 Base64（表 `A–Za–z0–9+/`，`=` 填充）；空串返回空 |

> ⚠️ **`is_executable_exists` 不校验执行权限**：仅判"存在且为普通文件"。POSIX 下不可执行的文件也返回 `true`；命名沿用历史，调用方需自行保证可执行性。
>
> ⚠️ **`base64_encode` 是编码不是解码**，且对 `data` 按 `unsigned char` 处理（高位字节安全）。

## 4. 完整示例

```cpp
#include <communication/shared_detail.hpp>
#include <iostream>

int main() {
    char sep = comm::detail::get_path_separator();   // Windows: ';'
    std::cout << sep << "\n";
    bool ok = comm::detail::is_executable_exists("C:/Windows/System32/cmd.exe");
    std::cout << ok << "\n";                          // 1
    std::cout << comm::detail::base64_encode("hi") << "\n";   // "aGk="
    return 0;
}
```

## 5. 常见问题

- **aria2/ffmpeg 里能用同名函数吗**：可以。两者的 `detail` 命名空间已 `using comm::detail::...` 重新导出，见各自手册。
