# dswy_codec 模块手册

> 模块文件：include/parser/dswy/dswy_codec.h（声明）+ src/parser/dswy/dswy_codec.cpp（实现）
> 职责：DSWY_data_json 的 JSON 读入与写出，复用 parser::json::json_value 与 file::read_text/write_text。
> 交叉链接：[README.md](README.md)；数据结构见 [dswy_data.md](dswy_data.md)；校验见 [dswy_validator.md](dswy_validator.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [错误类型](#3-错误类型)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | JSON 文本与文件读入、数据集序列化与文件写出、协议标识写入 |
| 不负责 | 校验（由 dswy_validator 负责）、视频解码、第三方 JSON 依赖 |

## 2. 引入方式与依赖

```cpp
#include <parser/dswy/dswy_codec.h>
```

依赖：

| 依赖 | 用途 |
|---|---|
| parser/json/json_value.h | JSON 解析与序列化 |
| file/file.hpp | 文本文件读写，支持中文路径 |
| mylib/result.hpp | 返回值包装 |

## 3. 错误类型

| dswy_error | 含义 |
|---|---|
| success | 成功 |
| io_error | 文件读写失败 |
| parse_error | JSON 解析失败或顶层不是对象 |
| invalid_protocol | protocol 或 protocol_version 不合法 |
| validation_error | 预留，校验失败由 validation_report 表达 |

## 4. API 参考

### 4.1 load_string

```cpp
dswy_result<dataset> load_string(std::string_view text,
                                 read_mode mode = read_mode::auto_detect);
```

从 JSON 文本读入数据集。auto_detect 分支：无 info.protocol 走 legacy（is_legacy 为 true，v 不翻转）；有 protocol 时必须是 DSWY_data_json 且版本可识别。

### 4.2 load_file

```cpp
dswy_result<dataset> load_file(const std::filesystem::path& path,
                               read_mode mode = read_mode::auto_detect);
```

从文件读入，内部调用 file::read_text。成功时把路径记入 dataset::source_path，仅供诊断，不参与序列化。

### 4.3 to_string

```cpp
std::string to_string(const dataset& data);
```

序列化为紧凑 JSON 文本。带 protocol 的数据集写出 info.protocol 与 info.protocol_version；legacy 数据集写回仍不带 protocol（结构保真，C3）。

### 4.4 save_file

```cpp
dswy_result<void> save_file(const std::filesystem::path& path, const dataset& data);
```

写出文件，父目录不存在时自动创建。

### 4.5 mark_dswy

```cpp
void mark_dswy(dataset& data);
```

把数据集标记为 DSWY，写入协议标识与版本并清除 legacy 标记，供新建数据集写出使用。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 未知字段 | info 与各表内的未知键收集到对应结构体的 extra，写出时原样合并 |
| 可选表缺省 | videos、keypoint_types、generic_keypoints 缺省时不写出；显式空数组写出为空数组 |
| segmentation | polygon 写为数组，RLE 写为对象；counts 保留压缩串或计数数组原形态 |
| 顶层非对象 | 返回 parse_error |
| 强制 dswy 读入但协议非法 | 返回 invalid_protocol |
| 顶层缺少 info 表 | load_string 仍成功，has_info 为 false，校验器 V1 会报错 |

## 6. 完整示例

```cpp
#include <parser/dswy/dswy_codec.h>
#include <iostream>

int main() {
    const char* text = R"({"info":{},"categories":[],"images":[],"annotations":[]})";
    auto loaded = parser::dswy::load_string(text);
    if (!loaded.ok()) {
        std::cout << loaded.error_string() << "\n";
        return 1;
    }
    std::cout << loaded.value().is_legacy << "\n";
    std::cout << parser::dswy::to_string(loaded.value()) << "\n";
}
```

预期输出：

```text
1
{"annotations":[],"categories":[],"images":[],"info":{}}
```

对象键顺序由 json_value 的 unordered_map 决定，实际输出顺序可能不同。
