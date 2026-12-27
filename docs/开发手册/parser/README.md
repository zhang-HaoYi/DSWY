# parser 分支开发手册

> 适用范围：My_lib/include/parser/ 与 My_lib/src/parser/
> 模块总数：18 个模块，覆盖统一错误、文本流、HTML DOM 与 JS 桥、JSON、YAML、ONNX、命令行解析；另有 dswy 子分支 4 个模块。
> 手册拆分：按源码目录同构拆成 7 个子目录，入口为本文件的 [§2 文件清单与归属](#2-文件清单与归属)。

## 1. 这个分支是什么

parser 是文本与数据结构的统一解析分支，解决四件事：

1. 把外部文本（HTML、YAML、JSON、ONNX、命令行）转成 C++ 数据结构。
2. 用统一的错误枚举与结果包装向调用方报告失败。
3. 提供反向输出（DOM 序列化、ONNX 写出、JSON 序列化）。
4. 为 JS 脚本执行留出可替换的引擎接口。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 错误类型 | 解析失败统一用 `parser::error` 与 `parser_result<T>`，见 [parser_error.md](parser_error.md) |
| 异常边界 | 解析入口不抛异常；值访问器（`as_*`）类型不符抛 `std::runtime_error`；argparse 两套实现用异常报错 |
| 命名空间 | 顶层 `parser`，二级按子目录 `core`、`html`、`json`、`yaml`、`onnx`、`argparse` |
| 路径写法 | 文档内路径自仓库根开始，如 `include/parser/yaml/yaml_parser.h` |
| 编译单元 | header-only 模块直接包含即可；带 `.cpp` 的模块编译进 `dswy_parser` 目标 |

## 2. 文件清单与归属

### 2.1 对外头文件

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| `include/parser/parser_error.hpp` | [parser_error.md](parser_error.md) | 错误枚举、错误描述、`parser_result<T>` |
| `include/parser/core/text_stream.h` | [core/text_stream.md](core/text_stream.md) | 文本游标与词法辅助 |
| `include/parser/html/dom_node.h` | [html/dom_node.md](html/dom_node.md) | DOM 节点与树操作 |
| `include/parser/html/html_parser.h` | [html/html_parser.md](html/html_parser.md) | HTML 文本与文件解析 |
| `include/parser/html/serializer.h` | [html/serializer.md](html/serializer.md) | DOM 序列化为 HTML |
| `include/parser/html/js_bridge.h` | [html/js_bridge.md](html/js_bridge.md) | JS 上下文抽象与工厂 |
| `include/parser/html/quickjs_ng_context.h` | [html/quickjs_ng_context.md](html/quickjs_ng_context.md) | QuickJS-ng 实现（条件编译） |
| `include/parser/json/json_value.h` | [json/json_value.md](json/json_value.md) | JSON 值、解析与序列化 |
| `include/parser/json/json_parser.h` | [json/json_parser.md](json/json_parser.md) | JSON 解析抽象接口（预留，无实现） |
| `include/parser/json/model_json_parser.h` | [json/model_json_parser.md](json/model_json_parser.md) | 模型 JSON 与伴生 .bin 读写 |
| `include/parser/json/nlohmann_compat.h` | [json/nlohmann_compat.md](json/nlohmann_compat.md) | nlohmann::json 兼容转换（宏开关） |
| `include/parser/dswy/dswy_data.h` | [dswy/dswy_data.md](dswy/dswy_data.md) | DSWY 数据结构与枚举 |
| `include/parser/dswy/dswy_codec.h` | [dswy/dswy_codec.md](dswy/dswy_codec.md) | DSWY JSON 读写器 |
| `include/parser/dswy/dswy_validator.h` | [dswy/dswy_validator.md](dswy/dswy_validator.md) | DSWY 校验器 V1 至 V12 |
| `include/parser/dswy/dswy_flags.h` | [dswy/dswy_flags.md](dswy/dswy_flags.md) | DSWY 可见性 flag 翻转 |
| `include/parser/yaml/yaml_value.h` | [yaml/yaml_value.md](yaml/yaml_value.md) | YAML 值（保序映射） |
| `include/parser/yaml/yaml_parser.h` | [yaml/yaml_parser.md](yaml/yaml_parser.md) | YAML 文本与文件解析 |
| `include/parser/onnx/onnx_proto.h` | [onnx/onnx_proto.md](onnx/onnx_proto.md) | ONNX 消息结构与枚举 |
| `include/parser/onnx/onnx_parser.h` | [onnx/onnx_parser.md](onnx/onnx_parser.md) | ONNX wire-format 读取 |
| `include/parser/onnx/onnx_writer.h` | [onnx/onnx_writer.md](onnx/onnx_writer.md) | ONNX wire-format 写出 |
| `include/parser/argparse/argparse.hpp` | [argparse/argparse.md](argparse/argparse.md) | 命令行解析实现 A |
| `include/parser/argparse/argument_parser.hpp` | [argparse/argument_parser.md](argparse/argument_parser.md) | 命令行解析实现 B |

特殊情况：

| 文件 | 性质 |
|---|---|
| `include/parser/README.md` | 源码内背景说明，不单独成册；与实现或本手册冲突时以实现为准 |
| `include/parser/.vscode/launch.json` | 开发环境配置，不属于模块 |
| `include/parser/argparse/*.hpp` | 两套实现同名类冲突，只能选一套包含，见 [argparse/argparse.md §1](argparse/argparse.md#1-模块定位) |
| `include/parser/json/json_parser.h` | 预留接口，授权范围内无实现类 |

### 2.2 实现与构建

| 相对路径 | 说明 |
|---|---|
| `src/parser/dom_node.cpp` | dom_node 实现 |
| `src/parser/html_parser.cpp` | html_parser 实现 |
| `src/parser/serializer.cpp` | serializer 实现 |
| `src/parser/js_bridge.cpp` | JS 工厂与 null 实现 |
| `src/parser/quickjs_ng_context.cpp` | QuickJS-ng 实现（条件编译） |
| `src/parser/json_value.cpp` | json_value 实现 |
| `src/parser/dswy/*.cpp` | dswy 子分支实现（数据结构辅助、读写器、校验器、翻转工具） |
| `src/parser/yaml_parser.cpp` | yaml_value 与 yaml_parser 实现 |
| `src/parser/onnx_parser.cpp` | ONNX 解析实现 |
| `src/parser/onnx_writer.cpp` | ONNX 序列化实现 |
| `src/parser/CMakeLists.txt` | 库目标 `dswy_parser`、源文件列表、JS 引擎开关 |

### 2.3 本手册文件

| 相对链接 | 内容 |
|---|---|
| [README.md](README.md) | 本文件，分支总览与导航 |
| [parser_error.md](parser_error.md) | 错误枚举与结果包装 |
| [core/text_stream.md](core/text_stream.md) | 文本流工具 |
| [html/dom_node.md](html/dom_node.md) | DOM 节点 |
| [html/html_parser.md](html/html_parser.md) | HTML 解析 |
| [html/serializer.md](html/serializer.md) | DOM 序列化 |
| [html/js_bridge.md](html/js_bridge.md) | JS 抽象接口 |
| [html/quickjs_ng_context.md](html/quickjs_ng_context.md) | QuickJS-ng 后端 |
| [json/json_value.md](json/json_value.md) | JSON 值与解析 |
| [json/json_parser.md](json/json_parser.md) | JSON 抽象接口 |
| [json/model_json_parser.md](json/model_json_parser.md) | 模型 JSON 读写 |
| [json/nlohmann_compat.md](json/nlohmann_compat.md) | nlohmann 兼容层 |
| [dswy/README.md](dswy/README.md) | dswy 子分支总览（DSWY 协议核心） |
| [dswy/dswy_data.md](dswy/dswy_data.md) | DSWY 数据结构 |
| [dswy/dswy_codec.md](dswy/dswy_codec.md) | DSWY 读写器 |
| [dswy/dswy_validator.md](dswy/dswy_validator.md) | DSWY 校验器 |
| [dswy/dswy_flags.md](dswy/dswy_flags.md) | DSWY flag 翻转 |
| [yaml/yaml_value.md](yaml/yaml_value.md) | YAML 值 |
| [yaml/yaml_parser.md](yaml/yaml_parser.md) | YAML 解析 |
| [onnx/onnx_proto.md](onnx/onnx_proto.md) | ONNX 结构定义 |
| [onnx/onnx_parser.md](onnx/onnx_parser.md) | ONNX 解析 |
| [onnx/onnx_writer.md](onnx/onnx_writer.md) | ONNX 写出 |
| [argparse/argparse.md](argparse/argparse.md) | 命令行解析实现 A |
| [argparse/argument_parser.md](argparse/argument_parser.md) | 命令行解析实现 B |

## 3. 文件引入方式

源码内部相对引入（箭头后是解析后的真实路径）：

```text
include/parser/parser_error.hpp
└── #include "../dswy/result.hpp"         → include/dswy/result.hpp（dswy::error_code、dswy::result；旧路径 include/mylib/result.hpp 为兼容转发头）

include/parser/html/html_parser.h
├── #include "dom_node.h"                 → include/parser/html/dom_node.h
└── #include "../parser_error.hpp"        → include/parser/parser_error.hpp

include/parser/yaml/yaml_parser.h
├── #include "../parser_error.hpp"        → include/parser/parser_error.hpp
└── #include "yaml_value.h"               → include/parser/yaml/yaml_value.h

include/parser/onnx/onnx_parser.h
├── #include "../parser_error.hpp"        → include/parser/parser_error.hpp
└── #include "onnx_proto.h"               → include/parser/onnx/onnx_proto.h

src/parser/onnx_parser.cpp
├── #include "parser/onnx/onnx_parser.h"  → include/parser/onnx/onnx_parser.h
└── #include "file/file.hpp"              → include/file/file.hpp（宽路径读取）

include/parser/json/model_json_parser.h
├── #include <nlohmann/json.hpp>          → 第三方 nlohmann-json
└── #include "dswy/result.hpp"            → include/dswy/result.hpp
```

用户侧引入（把 `include` 目录加入头文件搜索路径后）：

```cpp
#include <parser/parser_error.hpp>       // 错误与结果包装
#include <parser/yaml/yaml_parser.h>     // YAML 解析
#include <parser/json/json_value.h>      // JSON 解析
#include <parser/html/html_parser.h>     // HTML 解析
#include <parser/onnx/onnx_parser.h>     // ONNX 解析
#include <parser/argparse/argparse.hpp>  // 命令行解析（与 argument_parser.hpp 二选一）
```

## 4. 公共约定

### 4.1 错误枚举

完整取值与含义见 [parser_error.md §3.1](parser_error.md#31-enum-class-error)。

| 用途 | 接口 | 定义位置 |
|---|---|---|
| 枚举文字 | `error_message(error)` | `include/parser/parser_error.hpp` |
| 跨模块映射 | `to_dswy_error(error)`（旧名 `to_mylib_error` 内联转发） | 同上 |
| 结果包装 | `parser_result<T>` | 同上 |
| YAML 结果别名 | `yaml_result = parser_result<yaml_value>` | `include/parser/yaml/yaml_parser.h` |

### 4.2 返回值风格

| 风格 | 使用模块 | 失败方式 |
|---|---|---|
| `parser_result<T>` | yaml、html、onnx | 错误码 + 描述 |
| 抛 `std::runtime_error` | json_value 的 `parse` 与 `as_*` | 异常 |
| `dswy::result` | model_json_parser、json_parser 接口 | 错误码 |
| 异常分层 | argparse 两套实现 | `argument_error` / `conversion_error` |

### 4.3 编码与线程

| 约定 | 说明 |
|---|---|
| 文本编码 | 字符串接口按字节处理，不做 UTF-8 校验；ONNX 文件路径要求 UTF-8 |
| 线程 | 各解析器无共享可变状态，不同实例可并行使用；同一实例不加锁 |
| 日志 | dom_node、html_parser、serializer、js_bridge 通过 `message/print.hpp` 写日志 |

## 5. 最小开始

### 5.1 构建与链接

库目标由 `src/parser/CMakeLists.txt` 定义，`dswy_parser`，依赖 `file` 模块（ONNX 宽路径读取）。公开头统一引入 `include/config.hpp`，以 `DSWY_API` 为导出宏（兼容别名 `MYLIB_API`）。业务目标链接：

```cmake
target_link_libraries(my_app PRIVATE dswy_parser)
```

可选 JS 引擎：

```cmake
set(DSWY_PARSER_ENABLE_JS ON)   # 启用 QuickJS-ng，定义 DSWY_PARSER_JS_ENABLED=1
```

找不到 quickjs-ng 时 CMake 告警并退回 null 实现，见 [html/js_bridge.md §5](html/js_bridge.md#5-行为详解)。

| 项目 | 规范名 | 兼容旧名 | 说明 |
|---|---|---|---|
| 库目标 | `dswy_parser` | `mylib_parser` | `add_library(mylib_parser ALIAS dswy_parser)` |
| JS 开关 | `DSWY_PARSER_ENABLE_JS` | `MYLIB_PARSER_ENABLE_JS` | CMake 条件变量 |
| JS 引擎宏 | `DSWY_PARSER_JS_ENABLED` | `MYLIB_PARSER_JS_ENABLED` | 条件编译宏，由 debug 统合层登记 |
| 模块存在性 | `DSWY_PARSER_ENABLED` | `MYLIB_PARSER_ENABLED` | 由 `cmake/DSWYDebugConfig.cmake` 统合 |
| nlohmann 兼容 | `DSWY_USE_NLOHMANN_JSON_COMPAT` | `MYLIB_USE_NLOHMANN_JSON_COMPAT` | 仅 `json/nlohmann_compat.h` |
| 导出宏 | `DSWY_API` | `MYLIB_API` | 定义于 `include/config.hpp` |

测试目标（STANDARDS §4.5/§4.6）：聚合目标 `test_parser` 覆盖本目录全部测试；原 parser 单测改为 `test_parser_entry`，全部产物输出至 `build/tests/<Release|Debug>/parser/`。

```cmake
cmake --build build --config Release --target test_parser
```

### 5.2 最小示例

```cpp
#include <parser/yaml/yaml_parser.h>
#include <iostream>

int main() {
    // ① 解析 YAML 文本
    auto r = parser::yaml::parse("name: my_lib\ncount: 2\n");

    // ② 检查结果
    if (!r.is_success()) {
        std::cout << r.error_string() << "\n";
        return 1;
    }

    // ③ 取值
    std::cout << r.value()["name"].as_string() << "\n";
    std::cout << r.value()["count"].as_int() << "\n";
}
```

预期输出：

```text
my_lib
2
```

### 5.3 易错点

| 易错点 | 正确做法 |
|---|---|
| 两个 argparse 头文件、两个 json 头文件同名类冲突 | 一个编译单元只包含其中一个，见 [§2.1](#21-对外头文件) |
| `parser_result` 默认构造没有值 | 取值前用 `value_or` 或只对 `success(...)` 的结果调 `value()` |
| DOM 节点挂接子节点 | 节点必须由 `shared_ptr` 管理，否则 `append_child` 抛 `std::bad_weak_ptr` |
| YAML、HTML、ONNX 写文件用窄路径 | 含中文的 Windows 路径优先走 ONNX 的宽路径方案或自行转换 |
| ONNX 子图属性导出丢失 | 导出前确认模型不含子图属性，见 [onnx/onnx_writer.md §5.1](onnx/onnx_writer.md#51-字段覆盖) |

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 6. 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 错误与结果 | parser_error | `parser_result<T>` | [parser_error.md §4](parser_error.md#4-api-参考) |
| 文本游标 | core/text_stream | `text_stream` | [core/text_stream.md §4](core/text_stream.md#4-api-参考) |
| HTML 解析 | html/html_parser | `html_parser::parse` | [html/html_parser.md §4.2](html/html_parser.md#42-parse) |
| DOM 操作 | html/dom_node | `create_element`、`find_by_*` | [html/dom_node.md §4](html/dom_node.md#4-api-参考) |
| HTML 输出 | html/serializer | `serializer::serialize` | [html/serializer.md §4.2](html/serializer.md#42-serialize) |
| JS 执行 | html/js_bridge、quickjs_ng_context | `create_js_context` | [html/js_bridge.md §4.5](html/js_bridge.md#45-create_js_context) |
| JSON 解析 | json/json_value | `json_value::parse` | [json/json_value.md §4.1](json/json_value.md#41-parse) |
| 模型 JSON | json/model_json_parser | `ModelJsonParser::save/load` | [json/model_json_parser.md §4](json/model_json_parser.md#4-api-参考) |
| nlohmann 兼容 | json/nlohmann_compat | `adl_serializer` | [json/nlohmann_compat.md §4](json/nlohmann_compat.md#4-api-参考) |
| YAML 解析 | yaml/yaml_parser | `parse`、`parse_file` | [yaml/yaml_parser.md §4](yaml/yaml_parser.md#4-api-参考) |
| ONNX 解析 | onnx/onnx_parser | `parse_from_buffer/file` | [onnx/onnx_parser.md §4](onnx/onnx_parser.md#4-api-参考) |
| ONNX 导出 | onnx/onnx_writer | `to_buffer`、`to_file` | [onnx/onnx_writer.md §4](onnx/onnx_writer.md#4-api-参考) |
| 命令行解析 | argparse（二选一） | `ArgumentParser::parse_args` | [argparse/argparse.md §4.4](argparse/argparse.md#44-argumentparser)、[argparse/argument_parser.md §4.3](argparse/argument_parser.md#43-argumentparser) |
| DSWY 读写 | dswy/dswy_codec | `load_file`、`save_file` | [dswy/dswy_codec.md](dswy/dswy_codec.md) |
| DSWY 校验 | dswy/dswy_validator | `validate` | [dswy/dswy_validator.md](dswy/dswy_validator.md) |
| DSWY flag 翻转 | dswy/dswy_flags | `flip_json_flags` | [dswy/dswy_flags.md](dswy/dswy_flags.md) |

## 7. 依赖与平台

依赖树：

```text
dswy_parser
├── include/dswy/result.hpp      错误码与结果包装
├── include/file/file.hpp        ONNX 宽路径读取（仅 onnx_parser.cpp）
├── message/print.hpp            日志输出
├── nlohmann/json.hpp            仅 model_json_parser、nlohmann_compat
└── quickjs-ng（可选）            仅 quickjs_ng_context，CMake 选项 DSWY_PARSER_ENABLE_JS
```

| 平台或场景 | 差异 | 后端或限制 |
|---|---|---|
| Windows 含中文路径 | ONNX 读取安全 | `parse_from_file` 走 `file` 模块宽路径 |
| Windows 含中文路径 | YAML、HTML、ONNX 写出不保证 | 窄字符 `ifstream` / `ofstream`，见各模块行为详解 |
| 未启用 JS | JS 接口全失败 | null 实现，返回 false 或 nullopt |
| 启用 JS | 真实执行 | QuickJS-ng，目标 `qjs` |
| 字节序 | ONNX 浮点按本机序 | 跨字节序数据需调用方转换 |

## 8. 手册使用建议

| 目标 | 阅读路径 |
|---|---|
| 快速上手 | 本文件 [§5 最小开始](#5-最小开始) → 对应模块手册的 §4 API 参考 |
| 查接口细节 | 模块手册 §3 类型定义 → §4 API 参考 → §5 行为详解 |
| 排错 | 模块手册 §5 行为详解的错误对照表 → [parser_error.md §5](parser_error.md#5-行为详解) → 本文件 [§5.3 易错点](#53-易错点) |

## 9. 待确认清单

| 事项 | 原因 | 影响 |
|---|---|---|
| `dswy::result` 的完整接口 | `include/dswy/result.hpp` 为准，`include/mylib/result.hpp` 为兼容转发头 | 示例中 `dswy::result` 的构造写法以头文件为准 |
| 编译标准设置 | 根 `CMakeLists.txt` 不在授权范围；`text_stream::read_while(auto)` 语法要求 C++20 | 构建时若为 C++17，text_stream 需调整或不使用该接口 |
| 是否有外部类继承 `parser::json::json_parser` | 实现可能在授权范围外 | 该接口的错误码约定需集成方确认 |
| `ModelJsonParser::save` 传无目录的相对路径 | `create_directories` 对空路径的行为依赖标准库实现 | 建议传带目录的路径 |
| 示例编译运行 | 本任务为只读源码环境，未构建 | 交付说明标注未运行验证 |