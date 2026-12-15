# communication / shell 开发手册

> 模块文件：声明 `include/communication/shell.hpp`，实现 `src/communication/core/shell.cpp`
> 命名空间：`comm`　CMake 目标：`mylib_communication`
> 职责：执行一次性 Shell 命令并返回全部输出，提供窄字符与宽字符两个入口。
> 交叉：分支约定见 [README.md](./README.md)；adb 子模块**禁用**本模块的文本拼接方式（见 adb.md 命令安全节）。

## 1. 模块定位

`comm::shell` 是"命令字符串 → 输出字符串"的一次性封装，内部走 `popen`。适合无交互、取结果的场景；需要双向交互、实时输出或 argv 安全隔离时请用 [process_pipe.md](./process_pipe.md)。

| 维度 | `shell` / `shell_w` | `ProcessPipe` |
|---|---|---|
| 调用方式 | `popen`/`_popen`/`_wpopen`，整串交给 shell | `CreateProcessW`/`execvp`，argv 数组 |
| 交互 | 单向：执行→收集全部 stdout | 双向、流式、回调 |
| 注入风险 | 命令字符串原样进 shell，调用方负责转义 | argv 隔离，无 shell 解释 |
| stderr | 不单独捕获（`popen` 只读 stdout） | 单独一条管道 |

## 2. 引入方式与依赖

```cpp
#include <communication/shell.hpp>
```
依赖：`config.hpp`（`MYLIB_API`）、`<stdexcept>`；实现含 `message/print.hpp`、`<cstdio>`、`<cstdlib>`（`std::getenv("SystemRoot")`），Windows 用 `_popen/_wpopen/_pclose` 与 `WideCharToMultiByte`。

## 3. API 参考

```cpp
MYLIB_API std::string shell(const std::string& cmd);
MYLIB_API std::string shell_w(const std::wstring& cmd);
```

| 函数 | 平台/解释器 | 编码 | 返回 | 异常 |
|---|---|---|---|---|
| `shell(cmd)` | Windows：`""<powershell.exe>" /c "<cmd>""`（最外层再包一对引号，见「处理流程」①）；Linux/macOS：`/bin/bash -c "<cmd>"` | 窄字符（按当前代码页） | 命令 stdout 全量 | `popen` 失败或 `pclose` 返回 -1 → `std::runtime_error` |
| `shell_w(cmd)` | Windows：`cmd.exe /c "<cmd>"`（用 `_wpopen`） | 宽字符输入，返回 **UTF-8** | 命令 stdout（UTF-8） | `_wpopen` 失败 → `std::runtime_error` |

处理流程（与实现一致）：

`shell`：① 拼命令串——Windows 为 `""<powershell.exe>" /c "<cmd>""`，即在旧形态 `"<powershell.exe>" /c "<cmd>"`（以引号开头）的最外层**再包一对引号**（原因：`_popen` 把整串交给 `cmd.exe /c` 执行，cmd 的 `/c` 首引号剥除规则在整串以引号开头时会剥掉首尾引号并破坏内层结构，旧形态命令根本不执行、stdout 恒空、stderr 报 `The directory name is invalid.`，Windows 上所有调用方取不到数据）；Linux/macOS 为 `/bin/bash -c "<cmd>"`；② 打 `<shell>收到命令` 日志；③ `_popen`/`popen` 打开，失败 `print(MES::_err)` 后抛 `runtime_error("popen() failed!")`；④ `fgets` 1024 字节循环累加；⑤ `_pclose`/`pclose`，返回 -1 抛 `runtime_error`；⑥ 返回累计串。

`shell_w`（Windows）：① 用 `cmd.exe`（**非** PowerShell，避免引号嵌套）；② `_wpopen`；③ `fgetws` 读宽字符；④ `_pclose`（不检查返回值）；⑤ `WideCharToMultiByte(CP_UTF8)` 转 UTF-8 返回。空结果直接返回 `""`。

`shell_w`（非 Windows）：`cmd.begin()..end()` 逐字符截断转窄串后调 `shell()`（依赖 locale 为 UTF-8）。

> ⚠️ **`shell` 用 PowerShell，`shell_w` 用 cmd.exe**：同一命令在两个入口下解释器不同，PowerShell 与 cmd.exe 的引号/管道/语法行为并不一致；迁移时不要假设两者等价。
>
> ⚠️ **`shell` 不检查退出码**：`_pclose` 返回值只在 `==-1` 时抛异常，非零退出码被忽略；判断成败需自行解析输出内容。
>
> ⚠️ **路径含中文优先 `shell_w`**：窄字符 `shell` 在 Windows 受代码页影响，非 ASCII 路径可能乱码；`shell_w` 用宽字符进 `_wpopen` 并以 UTF-8 回传。

## 4. 完整示例

```cpp
#include <communication/shell.hpp>
#include <iostream>

int main() {
    try {
        // Windows: ""<powershell.exe>" /c "echo hi""（最外层再包一对引号）; Linux: /bin/bash -c "echo hi"
        std::string out = comm::shell("echo hi");
        std::cout << out;                       // "hi\n"
    } catch (const std::runtime_error& e) {
        std::cerr << "shell 失败: " << e.what() << "\n";
    }

    // 含中文路径：用宽字符入口，返回 UTF-8
    std::string listing = comm::shell_w(L"dir \"E:\\文档\\报告\"");
    std::cout << listing;                        // 目录列表（UTF-8）
    return 0;
}
```

## 5. 常见问题

- **中文乱码**：窄 `shell` 走当前代码页，Windows 默认 GBK。非 ASCII 路径/输出改用 `shell_w`。
- **想要 stderr**：`shell` 只捕获 stdout。需合并时自行加 `2>&1`（Windows PowerShell 语法不同，建议 `cmd`/`shell_w` 或改用 `ProcessPipe` 的独立 stderr）。
- **命令很长或含特殊字符**：整串交给 shell 解释，存在注入与引号冲突风险；外部程序调用优先 `ProcessPipe`。
- **Windows 下命令不执行、输出恒空**：`shell()` 在 Windows 把整串交给 `_popen` → `cmd.exe /c` 执行，命令串必须在最外层再包一对引号（`""<powershell.exe>" /c "<cmd>""`）；否则 cmd 的 `/c` 首引号剥除规则会静默吞掉整个命令——stdout 恒空、stderr 报 `The directory name is invalid.`（灵枢显存探测曾因此 `device_count=0`）。改动 `src/communication/core/shell.cpp` 的拼接逻辑时必须保留最外层那对引号。
- **退出码拿不到**：见上文警告，`shell` 不暴露非零退出码。

## 待确认清单

- [ ] `shell` 的 `print(MES::_log, "<shell>...")` 与 `print(MES::_err,...)` 受 message 模块的 `MES::get_log_enable()` 门控；默认日志关闭时不打控制台，仅 `LogFileManager` 落盘。
