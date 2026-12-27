# dswy 子分支开发手册

> 适用范围：My_lib/include/parser/dswy/ 与 My_lib/src/parser/dswy/
> 职责：实现本库专用数据集写盘协议 DSWY_data_json 的数据结构、JSON 读写、校验器与可见性 flag 翻转工具。
> 交叉链接：[parser 分支总览](../README.md)；协议规范真源见 docs/compose/plans/2026-12-16-dswy-data-json-protocol.md。

## 目录

1. [模块定位](#1-模块定位)
2. [文件清单](#2-文件清单)
3. [最小开始](#3-最小开始)
4. [公共约定](#4-公共约定)
5. [分册索引](#5-分册索引)
6. [易错点](#6-易错点)

## 1. 模块定位

dswy 子分支负责把协议 §5 的各张表落地为 C++ 结构，并提供读写、校验与转换能力：

| 能力 | 说明 |
|---|---|
| 数据结构 | info、categories、images、annotations、videos、keypoint_types、generic_keypoints，以及 segmentation 的 polygon 与 RLE 双形态 |
| 读写 | 基于 parser::json::json_value 与 file::read_text/write_text；无第三方 JSON 依赖 |
| 兼容 | 顶层无 info.protocol 的文件按 legacy 读入（v 不翻转）；未知字段原样透传 |
| 校验 | 协议 §8 的 V1 至 V12，V12 为提示级不报错 |
| 转换 | 文件2 口径 1准确2遮挡 与 DSWY 口径 1遮挡2准确 的机械翻转，双向无损 |

不负责：视频逐帧解码（由读端媒体层负责）、标注软件写盘改造、AI 加载链直读（由 T2、T3 负责）。

## 2. 文件清单

### 2.1 头文件

| 相对路径 | 分册 | 作用 |
|---|---|---|
| include/parser/dswy/dswy_data.h | [dswy_data.md](dswy_data.md) | 数据结构、枚举与常量 |
| include/parser/dswy/dswy_codec.h | [dswy_codec.md](dswy_codec.md) | JSON 读写 API |
| include/parser/dswy/dswy_validator.h | [dswy_validator.md](dswy_validator.md) | V1 至 V12 校验 API |
| include/parser/dswy/dswy_flags.h | [dswy_flags.md](dswy_flags.md) | 可见性 flag 翻转 API |

### 2.2 实现与构建

| 相对路径 | 说明 |
|---|---|
| src/parser/dswy/dswy_data.cpp | 数据结构辅助实现（有效保护标记等） |
| src/parser/dswy/dswy_codec.cpp | 读写器实现 |
| src/parser/dswy/dswy_validator.cpp | 校验器实现 |
| src/parser/dswy/dswy_flags.cpp | 翻转工具实现 |
| src/parser/CMakeLists.txt | 源文件与头文件列表已登记 |
| tests/parser/test_dswy.cpp | 单元测试，CTest 目标 test_dswy |
| tests/parser/test_dswy_chili_dataset.cpp（由 tests/parser/CMakeLists.txt 登记） | 辣椒苗数据集协议校验回归（V5-V8），CTest 目标 test_dswy_chili_dataset（缺数据集时 SKIP_RETURN_CODE 77） |

## 3. 最小开始

库目标由 src/parser/CMakeLists.txt 定义，名字 dswy_parser，依赖 file 模块。业务方链接：

```cmake
target_link_libraries(my_app PRIVATE dswy_parser)
```

最小示例：读入 DSWY 文件、校验、写回。

```cpp
#include <parser/dswy/dswy_codec.h>
#include <parser/dswy/dswy_validator.h>
#include <iostream>

int main() {
    auto loaded = parser::dswy::load_file("dataset.dswy.json");
    if (!loaded.ok()) {
        std::cout << loaded.error_string() << "\n";
        return 1;
    }
    auto report = parser::dswy::validate(loaded.value());
    if (report.has_error()) {
        std::cout << report.to_string() << "\n";
        return 1;
    }
    auto saved = parser::dswy::save_file("out.dswy.json", loaded.value());
    return saved.ok() ? 0 : 1;
}
```

预期输出：全部合法时无输出，退出码 0。

## 4. 公共约定

| 约定 | 说明 |
|---|---|
| 命名空间 | parser::dswy（parser 主分支下的 dswy 子分支） |
| 命名 | 类型大驼峰，成员与函数蛇形，成员带尾下划线，常量 k 前缀 |
| 错误 | 读写使用 dswy::result<T, dswy_error>；校验使用 validation_report |
| 协议标识 | info.protocol 恒为 DSWY_data_json，info.protocol_version 当前为 1.0 |
| v 口径 | 0=不存在、1=遮挡、2=准确，与官方 COCO 可见性一致 |
| 注释 | 不含反引号、加粗标记、代码围栏与表情符号 |

## 5. 分册索引

| 分册 | 内容 |
|---|---|
| [dswy_data.md](dswy_data.md) | 数据结构、枚举、常量与有效保护标记 |
| [dswy_codec.md](dswy_codec.md) | load_string、load_file、to_string、save_file、mark_dswy |
| [dswy_validator.md](dswy_validator.md) | V1 至 V12 逐条规则与报告 |
| [dswy_flags.md](dswy_flags.md) | flip_visibility_value、flip_dataset_flags、flip_json_flags |

## 6. 易错点

| 易错点 | 正确做法 |
|---|---|
| 误把 legacy 文件的 v 按 DSWY 口径翻转 | load_string 的 auto_detect 分支已识别 protocol；legacy 读入 v 保持源值 |
| 写回时丢掉文件2 的魔改 info 字段 | 未知字段进入各结构体的 extra，to_string 会原样写回 |
| DSWY 文件未写 protocol | 用 mark_dswy 或在读入的 DSWY 数据集上直接写回；legacy 数据集写回仍不带 protocol |
| V12 提示被当成错误 | validation_report::has_error 只统计强制级，V12 走 has_warning |
| 强制 DSWY 读入失败 | read_mode::dswy 要求 protocol 与版本都合法，否则返回 invalid_protocol |