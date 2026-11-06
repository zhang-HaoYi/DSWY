# shader_validator

> 模块文件：`include/rhi/shader_validator.h`（声明） / 无独立 `.cpp`
> 职责：定义 shader_validation_result、shader_validator 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/shader_validator.h` 的职责是：定义 shader_validation_result、shader_validator 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `shader_validation_result` | 着色器验证结果 * * 包含验证的状态（通过/失败）、警告列表和错误列表 | 具体后端或调用方按接口使用 |
| `shader_validator` | 着色器静态验证器 * * 提供静态方法对着色器源代码进行编译前检查 | 具体后端或调用方按接口使用 |

设计要点：

- `shader_validation_result`：着色器验证结果 * * 包含验证的状态（通过/失败）、警告列表和错误列表
- `shader_validator`：着色器静态验证器 * * 提供静态方法对着色器源代码进行编译前检查

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/shader_validator.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `cctype` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct shader_validation_result`

着色器验证结果 * * 包含验证的状态（通过/失败）、警告列表和错误列表

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `valid` | `bool` | `true` | < 验证是否通过 |
| `warnings` | `std::vector<std::string>` | `见定义` | < 警告信息列表 |
| `errors` | `std::vector<std::string>` | `见定义` | < 错误信息列表 |

### `class shader_validator`

着色器静态验证器 * * 提供静态方法对着色器源代码进行编译前检查

无公开字段。

## 4. API 参考

### `shader_validation_result`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void add_warning(const std::string& msg)` | msg: const std::string& | `void` | 添加警告 |
| `void add_error(const std::string& msg)` | msg: const std::string& | `void` | 添加错误 |
| `void add_warning(const std::string& msg) { warnings.push_back(msg); }` | msg: const std::string& msg) { warnings.push_back( | `void` | 添加警告 |
| `warnings.push_back(msg)` | msg: msg | `warnings.` | 添加警告 |
| `void add_error(const std::string& msg) { valid = false; errors.push_back(msg); }` | valid: const std::string& msg) { = false; errors.push_back(msg | `void` | 添加错误 |
| `void merge(const shader_validation_result& other) { valid = valid && other.valid; warnings.insert(warnings.end(), other.warnings.begin(), other.warnings.end()); errors.insert(errors.end(), other.errors.begin(), other.errors.end()); }` | valid: const shader_validation_result& other) { = valid && other.valid; warnings.insert(warnings.end(), other.warnings.begin(): other.warnings.begin(), other.warnings.end()); errors.insert(errors.end(): other.warnings.end()); errors.insert(errors.end(), other.errors.begin(): other.errors.begin(), other.errors.end(): other.errors.end() | `void` | 合并另一个验证结果 |
| `warnings.insert(warnings.end(), other.warnings.begin(), other.warnings.end())` | warnings.end(): warnings.end(), other.warnings.begin(): other.warnings.begin(), other.warnings.end(): other.warnings.end() | `warnings.` | 合并另一个验证结果 |
| `errors.insert(errors.end(), other.errors.begin(), other.errors.end())` | errors.end(): errors.end(), other.errors.begin(): other.errors.begin(), other.errors.end(): other.errors.end() | `errors.` | 合并另一个验证结果 |

### `shader_validator`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static shader_validation_result validate_file_content(const std::string& source, const std::string& filepath)` | source: const std::string&, filepath: const std::string& | `shader_validation_result` | 验证着色器文件内容 |
| `} static void check_encoding(const std::string& source, shader_validation_result& result)` | source: const std::string&, result: shader_validation_result& | `} static void` | 验证着色器文件内容 |
| `static void check_null_bytes(const std::string& source, shader_validation_result& result, const std::string& filepath)` | source: const std::string&, result: shader_validation_result&, filepath: const std::string& | `void` | 验证着色器文件内容 |
| `public: static shader_validation_result validate_source(const std::string& source, shader_stage stage) { shader_validation_result result; if (source.empty()) { result.add_error("着色器源代码为空"); return result; } check_version_directive(source, result); check_stage_specific(source, stage, result); check_common_issues(source, result); check_size_limits(source, result); return result; }` | source: const std::string&, source: shader_stage stage) { shader_validation_result result; if (source.empty()) { result.add_error("着色器源代码为空"); return result; } check_version_directive(, source: result); check_stage_specific(, stage: stage, source: result); check_common_issues(, source: result); check_size_limits(, result: result | `public: static shader_validation_result` | 验证着色器源代码 |
| `result.add_error("着色器源代码为空")` | "着色器源代码为空": "着色器源代码为空" | `result.` | 验证着色器源代码 |
| `check_version_directive(source, result)` | source: source, result: result | `构造` | 验证着色器源代码 |
| `check_stage_specific(source, stage, result)` | source: source, stage: stage, result: result | `构造` | 验证着色器源代码 |
| `check_common_issues(source, result)` | source: source, result: result | `构造` | 验证着色器源代码 |
| `check_size_limits(source, result)` | source: source, result: result | `构造` | 验证着色器源代码 |
| `static shader_validation_result validate_file_content(const std::string& source, const std::string& filepath) { shader_validation_result result; if (source.empty()) { result.add_error("文件内容为空: " + filepath); return result; } check_encoding(source, result); check_null_bytes(source, result, filepath); return result; }` | source: const std::string&, source: const std::string& filepath) { shader_validation_result result; if (source.empty()) { result.add_error("文件内容为空: " + filepath); return result; } check_encoding(, source: result); check_null_bytes(, result: result, filepath: filepath | `shader_validation_result` | 验证着色器文件内容 |
| `result.add_error("文件内容为空: " + filepath)` | filepath: "文件内容为空: " + | `result.` | 验证着色器文件内容 |
| `check_encoding(source, result)` | source: source, result: result | `构造` | 验证着色器文件内容 |
| `check_null_bytes(source, result, filepath)` | source: source, result: result, filepath: filepath | `构造` | 验证着色器文件内容 |
| `private: static void check_version_directive(const std::string& source, shader_validation_result& result) { if (source.find("#version") == std::string::npos) { result.add_warning("着色器缺少#version指令，将使用默认版本"); } else { size_t pos = source.find("#version"); size_t end = source.find('\n', pos); std::string version_line = (end != std::string::npos) ? source.substr(pos, end - pos) : source.substr(pos); if (version_line.find("330") != std::string::npos \|\| version_line.find("400") != std::string::npos \|\| version_line.find("410") != std::string::npos \|\| version_line.find("420") != std::string::npos \|\| version_line.find("430") != std::string::npos \|\| version_line.find("440") != std::string::npos \|\| version_line.find("450") != std::string::npos \|\| version_line.find("460") != std::string::npos) { } else if (version_line.find("core") == std::string::npos && version_line.find("compatibility") == std::string::npos && version_line.find("es") == std::string::npos) { result.add_warning("#version指令未指定profile（如core/compatibility/es）: " + version_line); } } }` | source: const std::string&, end: shader_validation_result& result) { if (source.find("#version") == std::string::npos) { result.add_warning("着色器缺少#version指令，将使用默认版本"); } else { size_t pos = source.find("#version"); size_t = source.find('\n', pos); std::string version_line = (end !: pos); std::string version_line = (end ! = std::string::npos) ? source.substr(pos, end - pos) : source.substr(pos); if (version_line.find("330") != std::string::npos \|\| version_line.find("400") != std::string::npos \|\| version_line.find("410") != std::string::npos \|\| version_line.find("420") != std::string::npos \|\| version_line.find("430") != std::string::npos \|\| version_line.find("440") != std::string::npos \|\| version_line.find("450") != std::string::npos \|\| version_line.find("460") != std::string::npos) { } else if (version_line.find("core") == std::string::npos && version_line.find("compatibility") == std::string::npos && version_line.find("es") =: end - pos) : source.substr(pos); if (version_line.find("330") != std::string::npos \|\| version_line.find("400") != std::string::npos \|\| version_line.find("410") != std::string::npos \|\| version_line.find("420") != std::string::npos \|\| version_line.find("430") != std::string::npos \|\| version_line.find("440") != std::string::npos \|\| version_line.find("450") != std::string::npos \|\| version_line.find("460") != std::string::npos) { } else if (version_line.find("core") == std::string::npos && version_line.find("compatibility") == std::string::npos && version_line.find("es") = = std::string::npos) { result.add_warning("#version指令未指定profile（如core/compatibility/es）: " + version_line | `private: static void` | 检查 #version 指令 |
| `result.add_warning("着色器缺少#version指令，将使用默认版本")` | "着色器缺少#version指令，将使用默认版本": "着色器缺少#version指令，将使用默认版本" | `result.` | 检查 #version 指令 |
| `size_t pos = source.find("#version")` | "#version": "#version" | `size_t pos = source.` | 检查 #version 指令 |
| `size_t end = source.find('\n', pos)` | '\n': '\n', pos: pos | `size_t end = source.` | 检查 #version 指令 |
| `std::string version_line = (end != std::string::npos) ? source.substr(pos, end - pos) : source.substr(pos)` | pos: pos, pos: end - pos) : source.substr( | `std::string version_line = (end != std::string::npos) ? source.` | 检查 #version 指令 |
| `result.add_warning("#version指令未指定profile（如core/compatibility/es）: " + version_line)` | version_line: "#version指令未指定profile（如core/compatibility/es）: " + | `result.` | 检查 #version 指令 |
| `static void check_stage_specific(const std::string& source, shader_stage stage, shader_validation_result& result) { switch (stage) { case shader_stage::vertex: if (source.find("gl_Position") == std::string::npos) { result.add_warning("顶点着色器未写入gl_Position"); } break; case shader_stage::fragment: break; case shader_stage::compute: if (source.find("layout") != std::string::npos && source.find("local_size_x") == std::string::npos) { result.add_warning("计算着色器缺少local_size布局限定符"); } break; default: break; } }` | source: const std::string&, stage: shader_stage, shader_validation_result& result) { switch (stage) { case shader_stage::vertex: if (source.find("gl_Position") == std::string::npos) { result.add_warning("顶点着色器未写入gl_Position"); } break; case shader_stage::fragment: break; case shader_stage::compute: if (source.find("layout") != std::string::npos && source.find("local_size_x") =: shader_validation_result& result) { switch (stage) { case shader_stage::vertex: if (source.find("gl_Position") == std::string::npos) { result.add_warning("顶点着色器未写入gl_Position"); } break; case shader_stage::fragment: break; case shader_stage::compute: if (source.find("layout") != std::string::npos && source.find("local_size_x") = = std::string::npos) { result.add_warning("计算着色器缺少local_size布局限定符" | `void` | 检查着色器阶段特定要求 |
| `result.add_warning("顶点着色器未写入gl_Position")` | "顶点着色器未写入gl_Position": "顶点着色器未写入gl_Position" | `result.` | 检查着色器阶段特定要求 |
| `result.add_warning("计算着色器缺少local_size布局限定符")` | "计算着色器缺少local_size布局限定符": "计算着色器缺少local_size布局限定符" | `result.` | 检查着色器阶段特定要求 |
| `static void check_common_issues(const std::string& source, shader_validation_result& result) { size_t open_braces = 0; size_t close_braces = 0; for (char c : source) { if (c == '{') open_braces++; else if (c == '}') close_braces++; } if (open_braces != close_braces) { result.add_error("大括号不匹配: 开=" + std::to_string(open_braces) + " 闭=" + std::to_string(close_braces)); } size_t open_parens = 0; size_t close_parens = 0; for (char c : source) { if (c == '(') open_parens++; else if (c == ')') close_parens++; } if (open_parens != close_parens) { result.add_warning("圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭=" + std::to_string(close_parens)); } const std::string deprecated[] = { "gl_FragColor", "gl_FragData", "varying", "attribute", "texture2D", "texture2DProj", "texture2DLod", "textureCube" }; for (const auto& keyword : deprecated) { if (source.find(keyword) != std::string::npos) { result.add_warning("使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)"); break; } } }` | source: const std::string&, shader_validation_result& result) { size_t open_braces = 0; size_t close_braces = 0; for (char c : source) { if (c == '{') open_braces++; else if (c == '}') close_braces++; } if (open_braces != close_braces) { result.add_error("大括号不匹配: 开=" + std::to_string(open_braces) + " 闭=" + std::to_string(close_braces)); } size_t open_parens = 0; size_t close_parens = 0; for (char c : source) { if (c == '(') open_parens++; else if (c == ')') close_parens++; } if (open_parens != close_parens) { result.add_warning("圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭=" + std::to_string(close_parens)); } const std::string deprecated[] = { "gl_FragColor", "gl_FragData", "varying", "attribute", "texture2D", "texture2DProj", "texture2DLod", "textureCube" }; for (const auto& keyword : deprecated) { if (source.find(keyword) !: shader_validation_result& result) { size_t open_braces = 0; size_t close_braces = 0; for (char c : source) { if (c == '{') open_braces++; else if (c == '}') close_braces++; } if (open_braces != close_braces) { result.add_error("大括号不匹配: 开=" + std::to_string(open_braces) + " 闭=" + std::to_string(close_braces)); } size_t open_parens = 0; size_t close_parens = 0; for (char c : source) { if (c == '(') open_parens++; else if (c == ')') close_parens++; } if (open_parens != close_parens) { result.add_warning("圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭=" + std::to_string(close_parens)); } const std::string deprecated[] = { "gl_FragColor", "gl_FragData", "varying", "attribute", "texture2D", "texture2DProj", "texture2DLod", "textureCube" }; for (const auto& keyword : deprecated) { if (source.find(keyword) ! = std::string::npos) { result.add_warning("使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)" | `void` | 检查常见语法问题 |
| `result.add_error("大括号不匹配: 开=" + std::to_string(open_braces) + " 闭=" + std::to_string(close_braces))` | "大括号不匹配: 开=" + std::to_string(open_braces) + " 闭: "大括号不匹配: 开=" + std::to_string(open_braces) + " 闭 = " + std::to_string(close_braces) | `result.` | 检查常见语法问题 |
| `result.add_warning("圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭=" + std::to_string(close_parens))` | "圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭: "圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭 = " + std::to_string(close_parens) | `result.` | 检查常见语法问题 |
| `result.add_warning("使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)")` | "使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)": "使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)" | `result.` | 检查常见语法问题 |
| `static void check_size_limits(const std::string& source, shader_validation_result& result) { const size_t max_size = 1024 * 1024; if (source.size() > max_size) { result.add_warning("着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)"); } size_t line_count = std::count(source.begin(), source.end(), '\n') + 1; if (line_count > 10000) { result.add_warning("着色器源代码行数过多: " + std::to_string(line_count) + " 行"); } }` | source: const std::string&, line_count: shader_validation_result& result) { const size_t max_size = 1024 * 1024; if (source.size() > max_size) { result.add_warning("着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)"); } size_t = std::count(source.begin(), source.end(), '\n') + 1; if (line_count > 10000) { result.add_warning("着色器源代码行数过多: " + std::to_string(line_count) + " 行" | `void` | 检查着色器大小限制 |
| `result.add_warning("着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)")` | "着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)": "着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)" | `result.` | 检查着色器大小限制 |
| `result.add_warning("着色器源代码行数过多: " + std::to_string(line_count) + " 行")` | "着色器源代码行数过多: " + std::to_string(line_count) + " 行": "着色器源代码行数过多: " + std::to_string(line_count) + " 行" | `result.` | 检查着色器大小限制 |
| `static void check_encoding(const std::string& source, shader_validation_result& result) { for (size_t i = 0; i < source.size(); ++i) { unsigned char c = static_cast<unsigned char>(source[i]); if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') { result.add_error("着色器文件包含非法控制字符 (0x" + std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i)); break; } } }` | source: const std::string&, shader_validation_result& result) { for (size_t i = 0; i < source.size(); ++i) { unsigned char c = static_cast<unsigned char>(source[i]); if (c < 0x20 && c != '\n' && c != '\r' && c !: shader_validation_result& result) { for (size_t i = 0; i < source.size(); ++i) { unsigned char c = static_cast<unsigned char>(source[i]); if (c < 0x20 && c != '\n' && c != '\r' && c ! = '\t') { result.add_error("着色器文件包含非法控制字符 (0x" + std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i) | `void` | 检查文件编码（非法控制字符） |
| `i < source.size()` | 无 | `i < source.` | 检查文件编码（非法控制字符） |
| `result.add_error("着色器文件包含非法控制字符 (0x" + std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i))` | "着色器文件包含非法控制字符 (0x" + std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i): "着色器文件包含非法控制字符 (0x" + std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i) | `result.` | 检查文件编码（非法控制字符） |
| `static void check_null_bytes(const std::string& source, shader_validation_result& result, const std::string& filepath) { if (source.find('\0') != std::string::npos) { result.add_error("着色器文件包含空字节，可能不是有效的文本文件: " + filepath); } }` | source: const std::string&, result: shader_validation_result&, const std::string& filepath) { if (source.find('\0') !: const std::string& filepath) { if (source.find('\0') ! = std::string::npos) { result.add_error("着色器文件包含空字节，可能不是有效的文本文件: " + filepath | `void` | 检查文件中的空字节 |
| `result.add_error("着色器文件包含空字节，可能不是有效的文本文件: " + filepath)` | filepath: "着色器文件包含空字节，可能不是有效的文本文件: " + | `result.` | 检查文件中的空字节 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

