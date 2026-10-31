# preset 开发手册

> 模块文件：`include/AI/agent/preset.hpp`（声明）+ `src/AI/agent/preset.cpp`（实现）
> 职责：把「人设 / 规则 / 示例」三份文本从 `<exe目录>/config` 读进内存，缺失时按空串或内置兜底填充，供上下文装配器使用。
> 交叉链接：[README.md](README.md)、[context_builder.md](./context_builder.md)
>
> 注：本页交叉链接目标中 `README.md`、`agent.md` 分别由后续的智能体模块总览与轮转引擎两章产出，当前尚未落盘，链接暂为死链；`context_builder.md` 已落盘，可正常跳转。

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
| [context_builder.md](./context_builder.md) | 把各字段拼成送模型的上下文串 | 消费本模块产出的 `Preset`，把三段文本放进对应段落 |
| [agent.md](./agent.md) | 自流转轮转引擎 | 持有 `Preset`，配置变更时调 `AI::agent::reload_preset` |

设计要点：

1. 本模块被 `agent` 消费，只负责装载不负责渲染：`Preset` 就是三段裸文本加来源信息，段落标签与拼装顺序归 `context_builder`。
2. 路径基准固定为 `<exe目录>/config`，与当前工作目录（CWD）无关——双击启动与终端启动得到同一结果。
3. 缺失容忍优先于报错：文件不存在、无权限、编码异常统一落成空串，装载函数不抛异常、不返回错误码。
4. 三个文件全缺失才启用内置兜底；只要有一个存在就不兜底，缺失段留空由装配器渲染成空占位。

## 2. 引入方式与依赖

```cpp
#include "AI/agent/preset.hpp"
```

头文件内部相对引入：

```text
preset.hpp
├── <filesystem>（std::filesystem::path）
├── <string>（std::string）
├── <vector>（source_paths）
```

实现文件额外依赖：`file/file.hpp`（`read_text` 与 `encoding::auto_detect`）、`file/path.hpp`（`get_executable_path`）、`message/print.hpp`（`print` 日志）、`<system_error>`（`std::error_code` 探测文件是否存在）。平台分支：无——`get_executable_path` 内部按 `_WIN32` / `__APPLE__` / 其他分别取 `GetModuleFileNameW` / `_NSGetExecutablePath` / `/proc/self/exe`，本模块只是调用它。链接目标：`mylib_file`、`mylib_message`（最终归入 `mylib_ai_agent`）。

## 3. 类型定义

### 3.1 struct Preset

| 字段 | 类型 | 说明 |
|---|---|---|
| `character_setting` | `std::string` | `character setting.md` 全文；缺失为空串，兜底时为内置人设 |
| `rule` | `std::string` | `rule.md` 全文；缺失为空串，兜底时为内置规则 |
| `example` | `std::string` | `example.md` 全文；可选文件，缺失为空串，兜底时为内置示例 |
| `source_dir` | `std::filesystem::path` | 实际使用的预设目录，原样保存装载时传入的路径，不做规范化 |
| `source_paths` | `std::vector<std::filesystem::path>` | 三个文件的完整路径，顺序固定为 `[character setting.md, rule.md, example.md]` |
| `used_builtin_fallback` | `bool` | 是否三个文件全缺失、走了内置兜底；默认 `false` |

`source_paths` 无论文件是否存在都会填满三项；判断某个文件在不在磁盘上，看对应字段是否为空串，或对路径调 `std::filesystem::is_regular_file`。

内部常量（实现文件私有）：`k_character_setting_name = "character setting.md"`、`k_rule_name = "rule.md"`、`k_example_name = "example.md"`。

## 4. API 参考

### 4.1 default_preset_dir

```cpp
std::filesystem::path default_preset_dir();
```

| 方法 | 返回值 | 说明 |
|---|---|---|
| `default_preset_dir` | `<exe目录>/config` | 仅拼接路径，不访问磁盘、不创建目录、不抛异常；无失败路径 |

### 4.2 load_preset

```cpp
Preset load_preset(const std::filesystem::path& dir = {});
```

| 参数 | 默认 | 说明 |
|---|---|---|
| `dir` | `{}`（空路径） | 预设目录；为空时取 `default_preset_dir()`。相对路径按调用方 CWD 解析，本函数不做规范化 |

| 情形 | `used_builtin_fallback` | 结果 |
|---|---|---|
| 三个文件都在 | `false` | 三段为文件全文 |
| 部分文件缺失 | `false` | 缺失段为空串，其余为全文 |
| 三个文件全缺失 | `true` | 三段为内置兜底 |
| 文件在但读取失败 | 只看文件是否存在 | 该段为空串并打一条 `MES::_war`（见下方说明：仅部分场景实测） |

不抛异常，不返回错误码——任何 I/O 失败都被收敛成空串。

> 关于「文件在但读取失败」这一行的覆盖度：代码里确实存在该分支（`read_slot` 里只有 `is_regular_file` 为真且 `read_text` 返回失败才打 `MES::_war`，见 `src/AI/agent/preset.cpp:122-125`），但**未经完整实测覆盖**——真正的权限拒绝（ACL 拒绝读）场景没有造过。验证程序只用「文件独占占用（共享模式 0）使 `open` 失败」这一种方式触发过一次，实测该段确实为空串且打出了 `MES::_war`。其余成因（权限、编码转换失败等）的行为按同一条代码路径推断，未逐一验证。

### 4.3 reload_preset

```cpp
void reload_preset(Preset& preset);
```

| 方法 | 结果 | 说明 |
|---|---|---|
| `reload_preset` | 整体重建 `preset` | 复用 `source_dir` 读取；三段文本、`source_paths`、`used_builtin_fallback` 全部刷新。`source_dir` 为空（从未装载过）时改用 `default_preset_dir()`；无失败路径 |

因为实现是整体重建，重载后兜底标志可能从 `true` 翻成 `false`（补上文件了），也可能反过来（文件全被删了）。

## 5. 行为详解

部署目录约定（只读：不创建 `config` 预设目录、不写 `res/`）：

| 文件名 | 是否必需 | 内容用途 |
|---|---|---|
| `character setting.md` | 必需位（缺失则空） | 人设，装配进 `[助手人设]` 段；**文件名含空格** |
| `rule.md` | 必需位（缺失则空） | 核心规则，装配进 `[核心规则]` 段 |
| `example.md` | 可选 | 示例，装配进 `【示例】` 段 |

装载判定顺序（`load_preset` 与 `reload_preset` 共用同一条实现路径）：

| 步骤 | 动作 | 结果 |
|---|---|---|
| 1 | 定目录：`dir` 为空则取 `default_preset_dir()` | 得到 `source_dir` |
| 2 | 拼 `source_paths`：三个固定文件名依次拼到目录后 | 恒为三项 |
| 3 | 逐个读：`file::read_text(path, encoding::auto_detect)` | 成功取全文，失败取空串 |
| 4 | 记存在性：`is_regular_file` 命中任一文件即置 `any_present` | 供步骤 5 判定 |
| 5 | 兜底：`any_present` 为假时填三段内置文本并置 `used_builtin_fallback = true` | 打一条 `MES::_log` |

编码与 BOM：

| 场景 | 处理 | 结果 |
|---|---|---|
| 无 BOM（UTF-8） | `auto_detect` 回落 UTF-8，原样返回 | 中文正常 |
| UTF-8 BOM | 识别为 UTF-8 并剥离 `EF BB BF` | 返回串首不含 BOM 字符 |
| UTF-16 LE / BE BOM | 按 BOM 识别后转成 UTF-8 | 调用方只看到 UTF-8 |
| 其他（GBK 等） | 不做额外转码 | 非 UTF-8 字节按原字节返回，可能乱码 |

内置兜底文本的职责（三段各对应装配器的一个段落；兜底文本必须与框架的上下文结构自洽——装配器把三段放进固定段落，模型必须按四个标记输出，所以兜底文本里显式写出了这四个标记）：

| 段落 | 落位 | 职责 |
|---|---|---|
| `character_setting` | `[助手人设]` | 通用「桌面陪伴助手」基线：持续观察、不过度打扰、用户静默时自行推进、不编造信息 |
| `rule` | `[核心规则]` | 输出纪律：`[工具]`/`[外援]`/`[回答]`/`[摘要]` 四标记必须全在、无内容留空、`[摘要]` 必填且写清「上一轮做了什么、当前状态、下一步依赖什么」、工具调用 JSON 形状、一次流转最多 2 个工具块、不得编造工具结果 |
| `example` | `【示例】` | 两段完整「输入片段 → 模型输出」范例：一轮带工具调用，一轮静默轮 |

> ⚠️ 文件名 `character setting.md` 含空格。写成 `character_setting.md` 不报错，只会静默读不到，现象上表现为「人设段为空」或「兜底莫名触发」，很难反推原因。改名或拼路径时逐字核对。

> ⚠️ 目录基准是 exe 所在目录，不是 CWD。把 `config/` 放在仓库根下、再从无关目录启动 exe 就读不到；调试期先打印 `default_preset_dir()` 对一眼。本模块不创建 `config` 预设目录、不写 `res/`——但它并非绝对不落盘：走兜底时会打一条 `MES::_log`，日志系统首次写入会创建 `<exe目录>/log/` 并把日志文件写进去（`message` 模块的既有行为，不是本模块建的目录）。

> ⚠️ 兜底只看「三个文件是否全缺失」，不看内容。三个文件都存在但都是空文件时，三段皆空串且 `used_builtin_fallback == false`，模型会收到没有规则的空上下文。手工建占位文件时不要留空。

> ⚠️ 读取失败与文件不存在走同一条空串路径。文件被占用、无权限、编码转换失败时该段为空并打 `MES::_war`；兜底那条是 `MES::_log`。两者落点不同：`MES::_log` 默认只写日志文件、不进控制台，首次写时会连 `<exe目录>/log/` 一起建出来；`MES::_war` 在默认 `MES::get_log_enable() == false` 下只到控制台、不落盘。排查时两处都要看。

> ⚠️ `reload_preset` 读的是 `preset.source_dir` 而非默认目录。先 `load_preset(some_dir)` 再 `reload_preset`，第二次读的还是 `some_dir`；要回到默认目录必须重新调 `load_preset()`。

> ⚠️ 用**相对路径**装载会在 CWD 变化后漂移。`load_preset` 把传入的 `dir` 原样存进 `source_dir`、不做规范化，而 `reload_preset` 又直接拿这个相对路径重读；相对路径是按**重载那一刻**的 CWD 解析的。例：CWD 在 `root1` 时 `load_preset("sub")` 读的是 `root1/sub`，随后 CWD 切到 `root2` 再 `reload_preset`，读的就变成 `root2/sub`——内容静默换掉，`source_dir` 却仍是 `"sub"`，日志和排查看不出异常。规避：装载一律传绝对路径（如 `fs::absolute(dir)`），或干脆用无参 `load_preset()`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

含全部所需 include，可直接编译（工程侧需链接 `mylib_file` 与 `mylib_message`）：

```cpp
#include "AI/agent/preset.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

// 路径转 UTF-8 串：经 u8string 中转，避开 MSVC 的 ACP 窄转换
static std::string u8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

int main() {
    // 1. 默认目录：<exe 目录>/config（与 CWD 无关）
    std::cout << "默认预设目录: " << u8(AI::agent::default_preset_dir()) << "\n";

    // 2. 临时预设目录：只放人设与规则，example.md 故意不放
    const fs::path dir = fs::temp_directory_path() / "preset_demo";
    fs::create_directories(dir);
    { std::ofstream(dir / "character setting.md", std::ios::binary) << "你是桌面陪伴助手。\n"; }
    { std::ofstream(dir / "rule.md", std::ios::binary) << "输出四个标记。\n"; }

    // 3. 装载：example.md 缺失，该段留空但不报错
    AI::agent::Preset preset = AI::agent::load_preset(dir);
    std::cout << "走兜底: " << std::boolalpha << preset.used_builtin_fallback << "\n";
    std::cout << "人设: " << preset.character_setting;
    std::cout << "规则: " << preset.rule;
    std::cout << "示例是否为空: " << preset.example.empty() << "\n";

    // 4. 补上 example.md 后热重载，无需重建 Preset
    { std::ofstream(dir / "example.md", std::ios::binary) << "示例内容。\n"; }
    AI::agent::reload_preset(preset);
    std::cout << "重载后的示例: " << preset.example;

    return 0;
}
```

**预期输出**：

```text
默认预设目录: <exe目录>\config
走兜底: false
人设: 你是桌面陪伴助手。
规则: 输出四个标记。
示例是否为空: true
重载后的示例: 示例内容。
```

> 示例已编译运行，实测输出与上面一致（第一行 `<exe目录>` 为实际 exe 所在目录）。分隔符以平台为准；`character_setting` 自带文件末尾换行，因此 `人设:` 与 `规则:` 各占一行。

## 8. 常见问题

**人设读不出来，其他两段正常？** 先核对文件名：固定是 `character setting.md`（中间是空格），写成 `character_setting.md` 会静默读不到。再确认目录基准是 exe 所在目录而非 CWD。

**明明一个文件都没放，却拿到了中文人设和规则？** 内置兜底生效了，`used_builtin_fallback` 为 `true`。不影响运行，但说明部署目录没配对。

**只放了 `rule.md`，人设怎么变空了？** 兜底只在三个全缺失时启用。存在任意一个文件就按「缺失即空串」处理，装配器把空段渲染成空占位。

**带 BOM 的文件读出来开头有乱码？** `read_text` 用 `encoding::auto_detect`，UTF-8 BOM 会被识别并剥离。若仍有异常字节，多半文件本身不是 UTF-8（如 GBK）——本模块不做额外转码，需先把文件转成 UTF-8。

**`reload_preset` 之后内容没变？** 它读的是 `preset.source_dir`，与当初 `load_preset` 传入的一致。改了别的目录下的文件当然看不到。

**自己写验证程序时中文路径读不到？** MSVC 下 `fs::path("中文字面量")` 会按系统 ACP 转换窄串。构造路径走 `char8_t` 通道（`fs::path(std::u8string(u8"中文 目录"))`），打印用 `p.u8string()`；本模块对日志也是这个口径。
