# 新增解析器类型

## 步骤概览

1. 创建头文件和实现文件
2. 定义解析器类和结果类型
3. 实现解析逻辑
4. 在 CMakeLists.txt 中注册
5. 编写测试
6. 验证构建

## 详细步骤

### 1. 创建头文件

在 `include/parser/` 下创建子目录和头文件：

```bash
mkdir -p include/parser/myformat
```

**文件**: `include/parser/myformat/myformat_parser.h`

```cpp
#pragma once

/// @file myformat_parser.h
/// @brief MyFormat 格式解析器

#include <string>
#include <string_view>
#include "../parser_error.hpp"

namespace parser::myformat {

/// 解析 MyFormat 输入，返回解析结果
parser_result<std::string> parse(std::string_view input);

/// 解析 MyFormat 文件
parser_result<std::string> parse_file(const std::string& path);

} // namespace parser::myformat
```

### 2. 创建实现文件

**文件**: `src/parser/myformat_parser.cpp`

```cpp
#include "parser/myformat/myformat_parser.h"
#include "parser/core/text_stream.h"

namespace parser::myformat {

parser_result<std::string> parse(std::string_view input) {
    parser::core::text_stream stream(input);
    // ... 解析逻辑 ...
    return parser_result<std::string>::success("result");
}

parser_result<std::string> parse_file(const std::string& path) {
    // 读取文件内容，调用 parse
    // ...
}

} // namespace parser::myformat
```

### 3. 注册到 CMake

**文件**: `src/parser/CMakeLists.txt`

```cmake
# 在 MYLIB_PARSER_SOURCES 中添加新源文件
set(MYLIB_PARSER_SOURCES
    # ... 已有文件 ...
    myformat_parser.cpp
)

# 在 MYLIB_PARSER_HEADERS 中添加新头文件
set(MYLIB_PARSER_HEADERS
    # ... 已有文件 ...
    ${PROJECT_SOURCE_DIR}/include/parser/myformat/myformat_parser.h
)
```

### 4. 编写测试

**文件**: `tests/parser/test_parser.cpp`

在现有测试文件中添加新测试套件：

```cpp
// ═══════════════════════════════════════════════════
// parser::myformat 解析测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(myformat_parse, basic_parse) {
    auto result = parser::myformat::parse("input data");
    DEBUG_EXPECT_TRUE(result.is_success());
}
```

### 5. 验证构建

```bash
# 重新配置 CMake（检测新文件）
cmake -B build -DMYLIB_BUILD_TESTS=ON

# 编译 parser 模块
cmake --build build --target mylib_parser

# 编译并运行测试
cmake --build build --target test_parser
.\tests\release\parser\test_parser.exe
```

## 注意事项

1. **错误类型**：使用 `parser::error` 枚举，或为新格式定义子域错误类型并实现 ADL `error_message`
2. **文本流复用**：优先使用 `parser::core::text_stream` 进行词法分析，避免重复实现
3. **命名空间**：新解析器放在 `parser::<format>` 命名空间下
4. **头文件隔离**：公有头文件不得包含第三方库头文件
5. **向后兼容**：新增功能不影响现有 API
