# text_utils 开发手册

> 模块文件：`include/UI/Terminal/text_utils.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：UTF-8 / UTF-32 编解码、终端显示宽度计算与按宽度截断，集中在命名空间 `ui::terminal::text_utils`。
> 交叉链接：[README.md](README.md)、[types.md](./types.md)、[canvas.md](./canvas.md)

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

终端 UI 里凡是涉及"字符串占几列"的问题都由本模块回答，`canvas` 的文本绘制、控件的截断与对齐都调用它。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [types.md](./types.md) | 几何类型 | 截断宽度、文本包围盒使用 `size` / `rect` |
| [canvas.md](./canvas.md) | 逐格绘制 | 按 `string_width` 结果决定占用的单元格数 |
| [control/text_input.md](./control/text_input.md) | 光标定位 | 光标列位置按显示宽度而非字节偏移计算 |

设计要点：

1. 全部函数为 `inline` 自由函数，无状态、无全局数据。
2. 宽度按终端显示列计：CJK 等宽字符计 2 列，控制字符计 0 列。
3. UTF-8 解析容忍非法字节，解码失败返回码点 `0` 并继续前进，保证循环不卡死。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/text_utils.h"
```

头文件内部无相对引入，仅依赖 `<string>` 与 `<string_view>`。链接目标：无（同 `mylib_UI` INTERFACE 范围）。

## 3. 类型定义

本模块不定义新类型，操作的既有类型如下：

| 类型 | 来源 | 用途 |
|---|---|---|
| `char32_t` | 标准库 | Unicode 码点 |
| `std::string_view` | `<string_view>` | UTF-8 输入 |
| `std::u32string_view` | `<string_view>` | UTF-32 输入 |
| `std::string` / `std::u32string` | `<string>` | 转换与截断的返回值 |

## 4. API 参考

### 4.1 宽度计算

```cpp
inline bool is_wide_char(char32_t c);
inline int char_width(char32_t c);
inline int string_width(std::string_view text);
inline int string_width(std::u32string_view text);
```

| 参数 | 说明 |
|---|---|
| `c` | Unicode 码点 |
| `text` | 待测量文本（UTF-8 或 UTF-32） |

| 返回值 | 含义 |
|---|---|
| `is_wide_char` | 码点属于 CJK 等双宽区段时为 `true` |
| `char_width` | 终端显示列数：宽字符 2、普通字符 1、控制字符 0、`c == 0` 为 0 |
| `string_width` | 整串显示列数（逐字符累加 `char_width`，与实现一致） |

### 4.2 UTF-8 解码

```cpp
inline char32_t decode_utf8(std::string_view text, size_t& i);
inline size_t utf8_char_length(unsigned char lead);
```

| 参数 | 说明 |
|---|---|
| `text` | UTF-8 字符串视图 |
| `i` | [in/out] 起始字节偏移，返回时指向下一个字符起点 |
| `lead` | 疑似字符首字节 |

| 返回值 | 含义 |
|---|---|
| `decode_utf8` | 解码出的码点；越界或非法序列返回 `0` |
| `utf8_char_length` | 首字节推测的字符字节长度 1 至 4；非首字节（`0x80` 至 `0xBF`）或 5/6 字节序列头返回 `1` |

处理流程（与实现一致）：

1. `i >= text.length()` 时返回 `0`，不移动 `i`。
2. 按首字节前缀判定 1/2/3/4 字节序列，剩余字节不足时码点保持 `0`，`char_len` 保持 `1`。
3. 无论成功与否都执行 `i += char_len`（至少前进 1 字节）。

### 4.3 编码与转换

```cpp
inline std::string encode_utf8(char32_t codepoint);
inline std::u32string to_utf32(std::string_view utf8);
inline std::string to_utf8(std::u32string_view utf32);
```

| 参数 | 说明 |
|---|---|
| `codepoint` | 单个 Unicode 码点 |
| `utf8` / `utf32` | 待转换字符串 |

`encode_utf8` 按码点大小落到 1/2/3/4 字节模板（与实现一致），无失败分支。`to_utf32` 逐字符调用 `decode_utf8`，`to_utf8` 逐码点编码。

### 4.4 按宽度截断

```cpp
inline std::string truncate_utf8(std::string_view text, int max_width);
inline std::u32string truncate_utf32(std::u32string_view text, int max_width);
```

| 参数 | 说明 |
|---|---|
| `text` | 待截断文本 |
| `max_width` | 允许的最大显示列数 |

| 返回值 | 含义 |
|---|---|
| 截断后的字符串 | 累计宽度不超过 `max_width` 的最长前缀，不追加省略号 |

处理流程（与实现一致）：

1. 逐字符解码并取 `char_width`。
2. `current_width + cw > max_width` 时立即停止，该字符不入结果。
3. 循环条件为 `current_width < max_width`，因此 `max_width <= 0` 时直接返回空串。

## 5. 行为详解

### 5.1 边界与非法输入

| 场景 | 行为 | 依据 |
|---|---|---|
| `char_width(U'\n')`、`char_width(U'\t')` | `0` | 码点 `< 32` 属控制字符 |
| `char_width` 遇到 `0x7F` 至 `0x9F` | `0` | C1 控制字符区段 |
| `decode_utf8` 遇到孤立续字节（`0x80` 至 `0xBF`） | 返回 `0`，`i` 前进 1 | 首字节不匹配任何序列头 |
| `decode_utf8` 遇到截断序列（末尾缺字节） | 返回 `0`，`i` 前进 1 | 剩余字节不足分支 |
| 5/6 字节序列（首字节 `>= 0xF8`） | 返回 `0`，`i` 前进 1 | 只实现到 4 字节序列 |
| `string_width` 遇到非法字节 | 非法字节贡献 0 列 | `char_width(0) == 0` |

> ⚠️ 控制字符宽度为 0，但它仍占用字符串的字节位置。把"第 N 列"换算成字符位置时按显示宽度累加，不能数字符个数。

### 5.2 宽字符区间

`is_wide_char` 覆盖的区间（与实现一致）：

| 区段 | 内容 |
|---|---|
| `U+1100` 至 `U+115F` | 谚文字母 |
| `U+2329` 至 `U+232A` | 书名号 |
| `U+2E80` 至 `U+303E` | CJK 部首、假名、标点 |
| `U+3040` 至 `U+A4CF` | 假名、注音、彝文 |
| `U+AC00` 至 `U+D7A3` | 韩文音节 |
| `U+F900` 至 `U+FAFF`、`U+FE10` 至 `U+FE1F`、`U+FE30` 至 `U+FE6F` | CJK 兼容与竖排符号 |
| `U+FF00` 至 `U+FF60`、`U+FFE0` 至 `U+FFE6` | 全角形式 |
| `U+20000` 至 `U+2FFFD`、`U+30000` 至 `U+3FFFD` | CJK 扩展 B 及以上 |

区间外返回 `false`，`c < 0x1100` 直接判 `false`。emoji 与组合字符未单独处理，走 `char_width` 普通分支计 1 列。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/text_utils.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    std::string text = "ABC中文";
    std::cout << "width=" << text_utils::string_width(text) << "\n";

    std::string cut = text_utils::truncate_utf8(text, 5);
    std::cout << "cut=" << cut << " width=" << text_utils::string_width(cut) << "\n";

    size_t i = 0;
    char32_t cp = text_utils::decode_utf8(text, i);
    std::cout << "first=" << static_cast<unsigned long>(cp) << " next=" << i << "\n";

    std::u32string u32 = text_utils::to_utf32("中");
    std::cout << "roundtrip=" << text_utils::to_utf8(u32)
              << " char_width=" << text_utils::char_width(u32[0]) << "\n";
    std::cout << "tab_width=" << text_utils::char_width(U'\t') << "\n";
    return 0;
}
```

预期输出：

```text
width=7
cut=ABC中 width=5
first=65 next=1
roundtrip=中 char_width=2
tab_width=0
```

## 8. 常见问题

**`string_width` 和 `text.size()` 为什么不一致？** `size()` 返回字节数，`string_width` 返回终端列数。"中" 占 3 个字节但占 2 列，控制字符占 1 个字节但占 0 列。对齐、截断、光标定位一律用 `string_width`。

**截断会加省略号吗？** 不会。`truncate_utf8` 只返回前缀。需要省略号时调用方预留 1 列再拼接，避免总宽度超限。

**`decode_utf8` 的 `i` 为什么要传变量？** 它按引用推进偏移，一次调用解码一个字符。外层循环用 `while (i < text.length())` 配合推进即可，不要重复解码同一偏移。
