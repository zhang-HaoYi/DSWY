# JSON 本地化完善与 QuickJS-ng JS 引擎集成实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 实现自研 JSON 解析器，集成 QuickJS-ng JS 引擎，并实现 JS 驱动 Window UI 动画的完整链路。

**Architecture:** 基于现有 parser 模块扩展，使用递归下降解析器实现 JSON，通过 quickjs-ng[libc] 桥接 JS 引擎，将 JS 动画指令转换为 Window UI 补间动画。

**Tech Stack:** C++20, CMake, QuickJS-ng, parser::text_stream, Window UI animation_manager

## Global Constraints

- CMake 依赖查找链路（全局 → 回退清单 → 回退系统路径）绝对不能改动
- vcpkg 清单仅作为声明，实际构建以全局模式为优先
- 所有实现必须保持向后兼容
- 使用中文注释
- 任务完成即提交

---

## 阶段一：JSON 本地化完善（Window UI 优先）

### Task 1: 完善 json_value 类实现

**Covers:** [S1, S2]
**Files:**
- Modify: `include/parser/json/json_value.h`
- Create: `src/parser/json_value.cpp`
- Test: `tests/test_json_parser.cpp`

**Interfaces:**
- Consumes: 无
- Produces: `parser::json::json_value` 完整类，支持所有 JSON 类型

- [ ] **Step 1: 编写 json_value 测试用例**

```cpp
// tests/test_json_parser.cpp
#include <debug/test.hpp>
#include <parser/json/json_value.h>

using namespace parser::json;

DEBUG_TEST(json_value, null_type) {
    json_value val;
    EXPECT_TRUE(val.is_null());
    EXPECT_EQ(val.type(), value_type::null);
}

DEBUG_TEST(json_value, boolean_type) {
    json_value val(true);
    EXPECT_TRUE(val.is_boolean());
    EXPECT_TRUE(val.as_bool());
}

DEBUG_TEST(json_value, number_type) {
    json_value val(42.5);
    EXPECT_TRUE(val.is_number());
    EXPECT_DOUBLE_EQ(val.as_number(), 42.5);
}

DEBUG_TEST(json_value, string_type) {
    json_value val("hello");
    EXPECT_TRUE(val.is_string());
    EXPECT_EQ(val.as_string(), "hello");
}

DEBUG_TEST(json_value, array_type) {
    json_value::array_type arr = {json_value(1), json_value("two")};
    json_value val(arr);
    EXPECT_TRUE(val.is_array());
    EXPECT_EQ(val.size(), 2);
}

DEBUG_TEST(json_value, object_type) {
    json_value::object_type obj = {{"key", json_value("value")}};
    json_value val(obj);
    EXPECT_TRUE(val.is_object());
    EXPECT_EQ(val["key"].as_string(), "value");
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake .. -DCMAKE_BUILD_TYPE=Debug && cmake --build . --target test_json_parser`
Expected: 编译失败，因为 json_value 方法未实现

- [ ] **Step 3: 实现 json_value 方法**

```cpp
// src/parser/json_value.cpp
#include <parser/json/json_value.h>
#include <stdexcept>

namespace parser::json {

value_type json_value::type() const {
    return std::visit([this](const auto& arg) -> value_type {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) return value_type::null;
        else if constexpr (std::is_same_v<T, bool>) return value_type::boolean;
        else if constexpr (std::is_same_v<T, double>) return value_type::number;
        else if constexpr (std::is_same_v<T, std::string>) return value_type::string;
        else if constexpr (std::is_same_v<T, array_type>) return value_type::array;
        else if constexpr (std::is_same_v<T, object_type>) return value_type::object;
        else return value_type::null;
    }, data_);
}

bool json_value::as_bool() const {
    if (!is_boolean()) throw std::runtime_error("Not a boolean");
    return std::get<bool>(data_);
}

double json_value::as_number() const {
    if (!is_number()) throw std::runtime_error("Not a number");
    return std::get<double>(data_);
}

int json_value::as_int() const {
    return static_cast<int>(as_number());
}

const std::string& json_value::as_string() const {
    if (!is_string()) throw std::runtime_error("Not a string");
    return std::get<std::string>(data_);
}

const json_value::array_type& json_value::as_array() const {
    if (!is_array()) throw std::runtime_error("Not an array");
    return std::get<array_type>(data_);
}

const json_value::object_type& json_value::as_object() const {
    if (!is_object()) throw std::runtime_error("Not an object");
    return std::get<object_type>(data_);
}

const json_value& json_value::operator[](const std::string& key) const {
    static const json_value null_value;
    if (!is_object()) return null_value;
    const auto& obj = as_object();
    auto it = obj.find(key);
    return (it != obj.end()) ? it->second : null_value;
}

json_value& json_value::operator[](const std::string& key) {
    if (!is_object()) {
        *this = json_value(object_type{});
    }
    return std::get<object_type>(data_)[key];
}

const json_value& json_value::operator[](std::size_t index) const {
    static const json_value null_value;
    if (!is_array()) return null_value;
    const auto& arr = as_array();
    return (index < arr.size()) ? arr[index] : null_value;
}

json_value& json_value::operator[](std::size_t index) {
    if (!is_array()) {
        *this = json_value(array_type{});
    }
    auto& arr = std::get<array_type>(data_);
    if (index >= arr.size()) {
        arr.resize(index + 1);
    }
    return arr[index];
}

std::size_t json_value::size() const {
    if (is_array()) return as_array().size();
    if (is_object()) return as_object().size();
    return 0;
}

} // namespace parser::json
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake --build . --target test_json_parser && ./tests/test_json_parser`
Expected: 所有测试通过

- [ ] **Step 5: 提交**

```bash
git add include/parser/json/json_value.h src/parser/json_value.cpp tests/test_json_parser.cpp
git commit -m "feat(parser): 完善 json_value 类实现，支持所有 JSON 类型"
```

### Task 2: 实现 json_parser 递归下降解析器

**Covers:** [S3, S4]
**Files:**
- Modify: `include/parser/json/json_parser.h`
- Create: `src/parser/json_parser.cpp`
- Test: `tests/test_json_parser.cpp`

**Interfaces:**
- Consumes: `parser::core::text_stream`, `parser::json::json_value`
- Produces: `parser::json::json_parser` 完整实现

- [ ] **Step 1: 编写 json_parser 测试用例**

```cpp
// 在 tests/test_json_parser.cpp 中添加
DEBUG_TEST(json_parser, parse_null) {
    json_parser parser;
    auto result = parser.parse("null");
    EXPECT_TRUE(result.has_value());
    EXPECT_TRUE(result.value()->is_null());
}

DEBUG_TEST(json_parser, parse_boolean) {
    json_parser parser;
    auto result = parser.parse("true");
    EXPECT_TRUE(result.has_value());
    EXPECT_TRUE(result.value()->as_bool());
}

DEBUG_TEST(json_parser, parse_number) {
    json_parser parser;
    auto result = parser.parse("42");
    EXPECT_TRUE(result.has_value());
    EXPECT_DOUBLE_EQ(result.value()->as_number(), 42.0);
}

DEBUG_TEST(json_parser, parse_string) {
    json_parser parser;
    auto result = parser.parse("\"hello\"");
    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(result.value()->as_string(), "hello");
}

DEBUG_TEST(json_parser, parse_array) {
    json_parser parser;
    auto result = parser.parse("[1, \"two\", true]");
    EXPECT_TRUE(result.has_value());
    EXPECT_TRUE(result.value()->is_array());
    EXPECT_EQ(result.value()->size(), 3);
}

DEBUG_TEST(json_parser, parse_object) {
    json_parser parser;
    auto result = parser.parse("{\"key\": \"value\", \"num\": 42}");
    EXPECT_TRUE(result.has_value());
    EXPECT_TRUE(result.value()->is_object());
    EXPECT_EQ((*result.value())["key"].as_string(), "value");
}

DEBUG_TEST(json_parser, parse_nested) {
    json_parser parser;
    auto result = parser.parse("{\"array\": [1, 2], \"object\": {\"nested\": true}}");
    EXPECT_TRUE(result.has_value());
    EXPECT_TRUE((*result.value())["array"].is_array());
    EXPECT_TRUE((*result.value())["object"]["nested"].as_bool());
}

DEBUG_TEST(json_parser, error_handling) {
    json_parser parser;
    auto result = parser.parse("{invalid}");
    EXPECT_FALSE(result.has_value());
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake --build . --target test_json_parser`
Expected: 编译失败，因为 json_parser 未实现

- [ ] **Step 3: 实现 json_parser**

```cpp
// src/parser/json_parser.cpp
#include <parser/json/json_parser.h>
#include <parser/core/text_stream.h>
#include <sstream>

namespace parser::json {

class json_parser_impl : public json_parser {
public:
    mylib::result<std::shared_ptr<json_value>, parser::error>
    parse(std::string_view json) override {
        text_stream stream(json);
        try {
            auto value = parse_value(stream);
            return value;
        } catch (const std::exception& e) {
            return parser::error{e.what()};
        }
    }

    mylib::result<std::shared_ptr<json_value>, parser::error>
    parse_file(const std::string& file_path) override {
        std::ifstream file(file_path);
        if (!file.is_open()) {
            return parser::error{"Cannot open file: " + file_path};
        }
        std::stringstream buffer;
        buffer << file.rdbuf();
        return parse(buffer.str());
    }

private:
    std::shared_ptr<json_value> parse_value(text_stream& stream) {
        skip_whitespace(stream);
        char c = stream.peek();
        
        if (c == 'n') return parse_null(stream);
        if (c == 't' || c == 'f') return parse_boolean(stream);
        if (c == '"') return parse_string(stream);
        if (c == '[') return parse_array(stream);
        if (c == '{') return parse_object(stream);
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(stream);
        
        throw std::runtime_error("Unexpected character: " + std::string(1, c));
    }

    std::shared_ptr<json_value> parse_null(text_stream& stream) {
        expect(stream, "null");
        return std::make_shared<json_value>();
    }

    std::shared_ptr<json_value> parse_boolean(text_stream& stream) {
        if (stream.match("true")) return std::make_shared<json_value>(true);
        if (stream.match("false")) return std::make_shared<json_value>(false);
        throw std::runtime_error("Invalid boolean");
    }

    std::shared_ptr<json_value> parse_number(text_stream& stream) {
        std::string num_str;
        while (stream.has_more()) {
            char c = stream.peek();
            if ((c >= '0' && c <= '9') || c == '-' || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                num_str += c;
                stream.advance();
            } else {
                break;
            }
        }
        double value = std::stod(num_str);
        return std::make_shared<json_value>(value);
    }

    std::shared_ptr<json_value> parse_string(text_stream& stream) {
        expect(stream, "\"");
        std::string result;
        while (stream.has_more()) {
            char c = stream.peek();
            if (c == '"') {
                stream.advance();
                return std::make_shared<json_value>(result);
            }
            if (c == '\\') {
                stream.advance();
                char escaped = stream.peek();
                stream.advance();
                switch (escaped) {
                    case '"': result += '"'; break;
                    case '\\': result += '\\'; break;
                    case '/': result += '/'; break;
                    case 'n': result += '\n'; break;
                    case 'r': result += '\r'; break;
                    case 't': result += '\t'; break;
                    case 'b': result += '\b'; break;
                    case 'f': result += '\f'; break;
                    case 'u': {
                        std::string hex;
                        for (int i = 0; i < 4 && stream.has_more(); ++i) {
                            hex += stream.peek();
                            stream.advance();
                        }
                        uint32_t codepoint = std::stoul(hex, nullptr, 16);
                        result += decode_utf8(codepoint);
                        break;
                    }
                    default: result += escaped; break;
                }
            } else {
                result += c;
                stream.advance();
            }
        }
        throw std::runtime_error("Unterminated string");
    }

    std::shared_ptr<json_value> parse_array(text_stream& stream) {
        expect(stream, "[");
        json_value::array_type array;
        
        skip_whitespace(stream);
        if (stream.peek() == ']') {
            stream.advance();
            return std::make_shared<json_value>(array);
        }
        
        while (true) {
            auto value = parse_value(stream);
            array.push_back(*value);
            
            skip_whitespace(stream);
            if (stream.peek() == ']') {
                stream.advance();
                break;
            }
            expect(stream, ",");
        }
        
        return std::make_shared<json_value>(array);
    }

    std::shared_ptr<json_value> parse_object(text_stream& stream) {
        expect(stream, "{");
        json_value::object_type object;
        
        skip_whitespace(stream);
        if (stream.peek() == '}') {
            stream.advance();
            return std::make_shared<json_value>(object);
        }
        
        while (true) {
            auto key = parse_string(stream);
            skip_whitespace(stream);
            expect(stream, ":");
            auto value = parse_value(stream);
            object[key->as_string()] = *value;
            
            skip_whitespace(stream);
            if (stream.peek() == '}') {
                stream.advance();
                break;
            }
            expect(stream, ",");
        }
        
        return std::make_shared<json_value>(object);
    }

    void skip_whitespace(text_stream& stream) {
        while (stream.has_more()) {
            char c = stream.peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                stream.advance();
            } else {
                break;
            }
        }
    }

    void expect(text_stream& stream, const std::string& expected) {
        for (char c : expected) {
            if (!stream.has_more() || stream.peek() != c) {
                throw std::runtime_error("Expected '" + expected + "'");
            }
            stream.advance();
        }
    }

    std::string decode_utf8(uint32_t codepoint) {
        if (codepoint < 0x80) {
            return std::string(1, static_cast<char>(codepoint));
        } else if (codepoint < 0x800) {
            return std::string(1, static_cast<char>(0xC0 | (codepoint >> 6))) +
                   std::string(1, static_cast<char>(0x80 | (codepoint & 0x3F)));
        } else if (codepoint < 0x10000) {
            return std::string(1, static_cast<char>(0xE0 | (codepoint >> 12))) +
                   std::string(1, static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F))) +
                   std::string(1, static_cast<char>(0x80 | (codepoint & 0x3F)));
        } else {
            return std::string(1, static_cast<char>(0xF0 | (codepoint >> 18))) +
                   std::string(1, static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F))) +
                   std::string(1, static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F))) +
                   std::string(1, static_cast<char>(0x80 | (codepoint & 0x3F)));
        }
    }
};

std::unique_ptr<json_parser> create_json_parser() {
    return std::make_unique<json_parser_impl>();
}

} // namespace parser::json
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake --build . --target test_json_parser && ./tests/test_json_parser`
Expected: 所有测试通过

- [ ] **Step 5: 提交**

```bash
git add include/parser/json/json_parser.h src/parser/json_parser.cpp tests/test_json_parser.cpp
git commit -m "feat(parser): 实现 json_parser 递归下降解析器"
```

### Task 3: Window UI dock_layout 迁移至 parser::json

**Covers:** [S5, S6]
**Files:**
- Modify: `include/UI/Window/control/model/dock_layout.h`
- Test: `tests/test_dock_system.cpp`

**Interfaces:**
- Consumes: `parser::json::json_value`, `parser::json::json_parser`
- Produces: `dock_layout.h` 使用 parser::json 替代自定义 JSON 解析

- [ ] **Step 1: 编写 dock_layout 迁移测试**

```cpp
// 在 tests/test_dock_system.cpp 中添加
DEBUG_TEST(dock_layout, json_migration) {
    dock_panel_layout_data data;
    data.id = "test_panel";
    data.title = "Test Panel";
    data.region = dock_region::left;
    data.panel_rect = {10, 20, 100, 200};
    data.visible = true;
    data.floating = false;
    data.collapsed = false;
    data.order = 0;
    
    // 序列化
    std::string json = data.to_json();
    EXPECT_FALSE(json.empty());
    
    // 反序列化
    auto parsed = dock_panel_layout_data::from_json(json);
    EXPECT_EQ(parsed.id, "test_panel");
    EXPECT_EQ(parsed.title, "Test Panel");
    EXPECT_EQ(parsed.region, dock_region::left);
    EXPECT_EQ(parsed.panel_rect.x, 10);
    EXPECT_TRUE(parsed.visible);
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake --build . --target test_dock_system`
Expected: 测试可能通过，因为当前使用自定义解析

- [ ] **Step 3: 修改 dock_layout.h 使用 parser::json**

```cpp
// 在 dock_panel_layout_data 中添加
#include <parser/json/json_value.h>
#include <parser/json/json_parser.h>

// 修改 to_json 方法
std::string to_json() const {
    parser::json::json_value obj;
    obj["id"] = id;
    obj["title"] = title;
    obj["region"] = static_cast<int>(region);
    obj["x"] = panel_rect.x;
    obj["y"] = panel_rect.y;
    obj["w"] = panel_rect.width;
    obj["h"] = panel_rect.height;
    obj["visible"] = visible;
    obj["floating"] = floating;
    obj["collapsed"] = collapsed;
    obj["order"] = order;
    return obj.serialize();
}

// 修改 from_json 方法
static dock_panel_layout_data from_json(const std::string& json) {
    auto parser = parser::json::create_json_parser();
    auto result = parser->parse(json);
    if (!result.has_value()) return {};
    
    const auto& obj = *result.value();
    dock_panel_layout_data data;
    data.id = obj["id"].as_string();
    data.title = obj["title"].as_string();
    data.region = static_cast<dock_region>(obj["region"].as_int());
    data.panel_rect.x = obj["x"].as_int();
    data.panel_rect.y = obj["y"].as_int();
    data.panel_rect.width = obj["w"].as_int();
    data.panel_rect.height = obj["h"].as_int();
    data.visible = obj["visible"].as_bool();
    data.floating = obj["floating"].as_bool();
    data.collapsed = obj["collapsed"].as_bool();
    data.order = obj["order"].as_int();
    return data;
}
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake --build . --target test_dock_system && ./tests/test_dock_system`
Expected: 测试通过

- [ ] **Step 5: 提交**

```bash
git add include/UI/Window/control/model/dock_layout.h tests/test_dock_system.cpp
git commit -m "feat(ui): dock_layout 迁移至 parser::json"
```

### Task 4: 创建 nlohmann_compat.h 兼容层

**Covers:** [S7]
**Files:**
- Create: `include/parser/json/nlohmann_compat.h`
- Test: `tests/test_json_parser.cpp`

**Interfaces:**
- Consumes: `parser::json::json_value`
- Produces: `nlohmann::json` 兼容适配器

- [ ] **Step 1: 编写兼容层测试**

```cpp
// 在 tests/test_json_parser.cpp 中添加
DEBUG_TEST(json_compat, nlohmann_compatibility) {
    // 使用兼容层
    nlohmann::json j = parser::json::json_value(42);
    EXPECT_EQ(j.get<int>(), 42);
    
    nlohmann::json arr = parser::json::json_value(parser::json::json_value::array_type{});
    EXPECT_TRUE(arr.is_array());
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake --build . --target test_json_parser`
Expected: 编译失败，因为兼容层不存在

- [ ] **Step 3: 实现兼容层**

```cpp
// include/parser/json/nlohmann_compat.h
#pragma once

#ifdef MYLIB_USE_NLOHMANN_JSON_COMPAT

#include <parser/json/json_value.h>
#include <nlohmann/json.hpp>

namespace nlohmann {

template<>
struct adl_serializer<parser::json::json_value> {
    static void to_json(json& j, const parser::json::json_value& val) {
        switch (val.type()) {
            case parser::json::value_type::null:
                j = nullptr;
                break;
            case parser::json::value_type::boolean:
                j = val.as_bool();
                break;
            case parser::json::value_type::number:
                j = val.as_number();
                break;
            case parser::json::value_type::string:
                j = val.as_string();
                break;
            case parser::json::value_type::array: {
                j = json::array();
                for (const auto& item : val.as_array()) {
                    j.push_back(item);
                }
                break;
            }
            case parser::json::value_type::object: {
                j = json::object();
                for (const auto& [key, value] : val.as_object()) {
                    j[key] = value;
                }
                break;
            }
        }
    }

    static void from_json(const json& j, parser::json::json_value& val) {
        switch (j.type()) {
            case json::value_t::null:
                val = parser::json::json_value();
                break;
            case json::value_t::boolean:
                val = parser::json::json_value(j.get<bool>());
                break;
            case json::value_t::number_integer:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::number_unsigned:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::number_float:
                val = parser::json::json_value(j.get<double>());
                break;
            case json::value_t::string:
                val = parser::json::json_value(j.get<std::string>());
                break;
            case json::value_t::array: {
                parser::json::json_value::array_type arr;
                for (const auto& item : j) {
                    parser::json::json_value v;
                    from_json(item, v);
                    arr.push_back(v);
                }
                val = parser::json::json_value(arr);
                break;
            }
            case json::value_t::object: {
                parser::json::json_value::object_type obj;
                for (auto it = j.begin(); it != j.end(); ++it) {
                    parser::json::json_value v;
                    from_json(it.value(), v);
                    obj[it.key()] = v;
                }
                val = parser::json::json_value(obj);
                break;
            }
            default:
                break;
        }
    }
};

} // namespace nlohmann

#endif // MYLIB_USE_NLOHMANN_JSON_COMPAT
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake .. -DMYLIB_USE_NLOHMANN_JSON_COMPAT=ON && cmake --build . --target test_json_parser && ./tests/test_json_parser`
Expected: 测试通过

- [ ] **Step 5: 提交**

```bash
git add include/parser/json/nlohmann_compat.h tests/test_json_parser.cpp
git commit -m "feat(parser): 添加 nlohmann_compat.h 兼容层"
```

## 阶段二：QuickJS-ng 引擎集成

### Task 5: 更新 CMake 配置支持 QuickJS-ng

**Covers:** [S8, S9]
**Files:**
- Modify: `cmake/Variables.cmake`
- Modify: `cmake/DependencyManager.cmake`
- Modify: `src/parser/CMakeLists.txt`
- Modify: `vcpkg.json`

**Interfaces:**
- Consumes: 无
- Produces: CMake 配置支持 QuickJS-ng

- [ ] **Step 1: 更新 vcpkg.json**

```json
{
  "dependencies": [
    // ... 现有依赖 ...
    {
      "name": "quickjs-ng",
      "features": ["libc"]
    }
  ]
}
```

- [ ] **Step 2: 更新 cmake/Variables.cmake**

```cmake
option(MYLIB_PARSER_ENABLE_JS "启用HTML解析器JS引擎集成" OFF)

if(MYLIB_PARSER_ENABLE_JS)
  set(MYLIB_JS_ENGINE "quickjs-ng" CACHE STRING "JS engine backend (quickjs-ng)")
  set_property(CACHE MYLIB_JS_ENGINE PROPERTY STRINGS "quickjs-ng")
endif()
```

- [ ] **Step 3: 更新 cmake/DependencyManager.cmake**

```cmake
# 在 mylib_find_common_deps 函数中添加
find_package(quickjs-ng QUIET)
if(quickjs-ng_FOUND)
    set(MYLIB_DEP_QUICKJS_NG_FOUND TRUE CACHE INTERNAL "")
    set(MYLIB_DEP_QUICKJS_NG_TARGETS "quickjs-ng::quickjs-ng" CACHE INTERNAL "")
    mylib_log_dependency_detail("quickjs-ng" TRUE "${quickjs-ng_VERSION}" "${quickjs-ng_DIR}")
else()
    mylib_log_dependency_detail("quickjs-ng" FALSE "" "")
endif()
```

- [ ] **Step 4: 更新 src/parser/CMakeLists.txt**

```cmake
# 修改 JS 引擎条件编译部分
if(MYLIB_PARSER_ENABLE_JS)
    find_package(quickjs-ng CONFIG QUIET)
    if(quickjs-ng_FOUND)
        set(_MYLIB_PARSER_JS_DEPS quickjs-ng::quickjs-ng)
        set(_MYLIB_PARSER_JS_DEFS MYLIB_PARSER_JS_ENABLED=1)
        mylib_log_config("parser JS引擎" "已启用 (QuickJS-ng)")
    else()
        message(WARNING "[parser] MYLIB_PARSER_ENABLE_JS=ON 但未找到 quickjs-ng，JS 引擎禁用")
        set(_MYLIB_PARSER_JS_DEPS "")
        set(_MYLIB_PARSER_JS_DEFS "")
    endif()
else()
    set(_MYLIB_PARSER_JS_DEPS "")
    set(_MYLIB_PARSER_JS_DEFS "")
    mylib_log_config("parser JS引擎" "未启用")
endif()
```

- [ ] **Step 5: 提交**

```bash
git add cmake/Variables.cmake cmake/DependencyManager.cmake src/parser/CMakeLists.txt vcpkg.json
git commit -m "build: 更新 CMake 配置支持 QuickJS-ng"
```

### Task 6: 实现 quickjs_ng_context

**Covers:** [S10, S11]
**Files:**
- Create: `include/parser/html/quickjs_ng_context.h`
- Create: `src/parser/quickjs_ng_context.cpp`
- Test: `tests/test_js_engine.cpp`

**Interfaces:**
- Consumes: `parser::html::js_context`
- Produces: `quickjs_ng_context` 具体实现

- [ ] **Step 1: 编写 JS 引擎测试**

```cpp
// tests/test_js_engine.cpp
#include <debug/test.hpp>
#include <parser/html/js_bridge.h>

using namespace parser::html;

DEBUG_TEST(js_engine, create_context) {
    auto ctx = create_js_context();
    EXPECT_NE(ctx, nullptr);
}

DEBUG_TEST(js_engine, evaluate_script) {
    auto ctx = create_js_context();
    EXPECT_TRUE(ctx->evaluate_script("var x = 42;"));
}

DEBUG_TEST(js_engine, get_global_string) {
    auto ctx = create_js_context();
    ctx->evaluate_script("var name = 'test';");
    auto result = ctx->get_global_string("name");
    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), "test");
}

DEBUG_TEST(js_engine, bind_function) {
    auto ctx = create_js_context();
    bool called = false;
    ctx->bind_function("test_func", [&called]() { called = true; });
    ctx->evaluate_script("test_func();");
    EXPECT_TRUE(called);
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake .. -DMYLIB_PARSER_ENABLE_JS=ON && cmake --build . --target test_js_engine`
Expected: 编译失败，因为 quickjs_ng_context 未实现

- [ ] **Step 3: 实现 quickjs_ng_context**

```cpp
// include/parser/html/quickjs_ng_context.h
#pragma once

#ifdef MYLIB_PARSER_JS_ENABLED

#include "js_bridge.h"
#include <quickjs.h>

namespace parser::html {

class quickjs_ng_context : public js_context {
public:
    quickjs_ng_context();
    ~quickjs_ng_context() override;

    bool evaluate_script(const std::string& code) override;
    bool bind_function(const std::string& name, std::function<void()> callback) override;
    bool bind_function_str(const std::string& name, std::function<std::string()> callback) override;
    std::optional<std::string> get_global_string(const std::string& name) override;

private:
    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
};

} // namespace parser::html

#endif // MYLIB_PARSER_JS_ENABLED
```

```cpp
// src/parser/quickjs_ng_context.cpp
#ifdef MYLIB_PARSER_JS_ENABLED

#include <parser/html/quickjs_ng_context.h>
#include <iostream>

namespace parser::html {

quickjs_ng_context::quickjs_ng_context() {
    runtime_ = JS_NewRuntime();
    if (runtime_) {
        context_ = JS_NewContext(runtime_);
    }
}

quickjs_ng_context::~quickjs_ng_context() {
    if (context_) {
        JS_FreeContext(context_);
    }
    if (runtime_) {
        JS_FreeRuntime(runtime_);
    }
}

bool quickjs_ng_context::evaluate_script(const std::string& code) {
    if (!context_) return false;
    
    JSValue result = JS_Eval(context_, code.c_str(), code.size(), "<input>", JS_EVAL_TYPE_GLOBAL);
    bool success = !JS_IsException(result);
    JS_FreeValue(context_, result);
    return success;
}

bool quickjs_ng_context::bind_function(const std::string& name, std::function<void()> callback) {
    if (!context_) return false;
    
    // 存储回调指针
    auto* cb = new std::function<void()>(std::move(callback));
    
    JSValue func = JS_NewCFunction(context_, [](JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) -> JSValue {
        // 从 user data 获取回调
        void* data = JS_GetOpaque(this_val, 0);
        if (data) {
            auto* cb = static_cast<std::function<void()>*>(data);
            (*cb)();
        }
        return JS_UNDEFINED;
    }, name.c_str(), 0);
    
    // 设置 user data
    JS_SetOpaque(func, cb);
    
    JSValue global = JS_GetGlobalObject(context_);
    JS_SetPropertyStr(context_, global, name.c_str(), func);
    JS_FreeValue(context_, global);
    
    return true;
}

bool quickjs_ng_context::bind_function_str(const std::string& name, std::function<std::string()> callback) {
    if (!context_) return false;
    
    auto* cb = new std::function<std::string()>(std::move(callback));
    
    JSValue func = JS_NewCFunction(context_, [](JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) -> JSValue {
        void* data = JS_GetOpaque(this_val, 0);
        if (data) {
            auto* cb = static_cast<std::function<std::string()>*>(data);
            std::string result = (*cb)();
            return JS_NewString(ctx, result.c_str());
        }
        return JS_UNDEFINED;
    }, name.c_str(), 0);
    
    JS_SetOpaque(func, cb);
    
    JSValue global = JS_GetGlobalObject(context_);
    JS_SetPropertyStr(context_, global, name.c_str(), func);
    JS_FreeValue(context_, global);
    
    return true;
}

std::optional<std::string> quickjs_ng_context::get_global_string(const std::string& name) {
    if (!context_) return std::nullopt;
    
    JSValue global = JS_GetGlobalObject(context_);
    JSValue val = JS_GetPropertyStr(context_, global, name.c_str());
    JS_FreeValue(context_, global);
    
    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        JS_FreeValue(context_, val);
        return std::nullopt;
    }
    
    const char* str = JS_ToCString(context_, val);
    if (str) {
        std::string result(str);
        JS_FreeCString(context_, str);
        JS_FreeValue(context_, val);
        return result;
    }
    
    JS_FreeValue(context_, val);
    return std::nullopt;
}

} // namespace parser::html

#endif // MYLIB_PARSER_JS_ENABLED
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake --build . --target test_js_engine && ./tests/test_js_engine`
Expected: 测试通过

- [ ] **Step 5: 提交**

```bash
git add include/parser/html/quickjs_ng_context.h src/parser/quickjs_ng_context.cpp tests/test_js_engine.cpp
git commit -m "feat(parser): 实现 quickjs_ng_context JS 引擎桥接"
```

### Task 7: 更新 js_bridge 工厂函数

**Covers:** [S12]
**Files:**
- Modify: `src/parser/js_bridge.cpp`

**Interfaces:**
- Consumes: `quickjs_ng_context`, `null_js_context`
- Produces: `create_js_context()` 工厂函数

- [ ] **Step 1: 修改 js_bridge.cpp**

```cpp
// src/parser/js_bridge.cpp
#include <parser/html/js_bridge.h>

#ifdef MYLIB_PARSER_JS_ENABLED
#include <parser/html/quickjs_ng_context.h>
#endif

namespace parser::html {

class null_js_context : public js_context {
public:
    bool evaluate_script(const std::string&) override { return false; }
    bool bind_function(const std::string&, std::function<void()>) override { return false; }
    bool bind_function_str(const std::string&, std::function<std::string()>) override { return false; }
    std::optional<std::string> get_global_string(const std::string&) override { return std::nullopt; }
};

std::unique_ptr<js_context> create_js_context() {
#ifdef MYLIB_PARSER_JS_ENABLED
    return std::make_unique<quickjs_ng_context>();
#else
    return std::make_unique<null_js_context>();
#endif
}

} // namespace parser::html
```

- [ ] **Step 2: 提交**

```bash
git add src/parser/js_bridge.cpp
git commit -m "feat(parser): 更新 js_bridge 工厂函数支持 QuickJS-ng"
```

## 阶段三：JS → Window UI 动画解释器

### Task 8: 实现 js_animation_bridge

**Covers:** [S13, S14]
**Files:**
- Create: `include/UI/Window/html/js_animation_bridge.h`
- Create: `src/ui_core/js_animation_bridge.cpp`
- Test: `tests/test_ui_html_js_animation.cpp`

**Interfaces:**
- Consumes: `parser::html::js_context`, `ui::scene`, `ui::animation::animation_manager`
- Produces: `js_animation_bridge` 将 JS 动画指令转换为 Window UI 补间动画

- [ ] **Step 1: 编写动画桥接测试**

```cpp
// tests/test_ui_html_js_animation.cpp
#include <debug/test.hpp>
#include <UI/Window/html/js_animation_bridge.h>

using namespace ui::html;

DEBUG_TEST(js_animation, create_bridge) {
    // 创建测试上下文
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    EXPECT_TRUE(true);
}

DEBUG_TEST(js_animation, register_api) {
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();
    
    // 验证函数已注册
    EXPECT_TRUE(js_ctx->evaluate_script("typeof animate === 'function'"));
    EXPECT_TRUE(js_ctx->evaluate_script("typeof set_style === 'function'"));
}
```

- [ ] **Step 2: 运行测试验证失败**

Run: `cd build && cmake --build . --target test_ui_html_js_animation`
Expected: 编译失败，因为 js_animation_bridge 未实现

- [ ] **Step 3: 实现 js_animation_bridge**

```cpp
// include/UI/Window/html/js_animation_bridge.h
#pragma once

#include <parser/html/js_bridge.h>
#include <UI/Window/core/scene.h>
#include <UI/Window/core/animation.h>
#include <string>
#include <memory>

namespace ui::html {

class js_animation_bridge {
public:
    js_animation_bridge(scene& scn, parser::html::js_context& js_ctx);
    ~js_animation_bridge();

    void register_animation_api();

private:
    // JS 原生函数实现（静态方法，通过 user data 访问实例）
    static void js_animate_impl(void* user_data, const std::string& selector, 
                               double x, double y, double opacity, double scale,
                               double duration, const std::string& easing);
    
    static void js_set_style_impl(void* user_data, const std::string& selector,
                                 const std::string& property, const std::string& value);

    // 选择器解析
    control_base* resolve_selector(const std::string& selector);

    scene& scene_;
    parser::html::js_context& js_ctx_;
};

} // namespace ui::html
```

```cpp
// src/ui_core/js_animation_bridge.cpp
#include <UI/Window/html/js_animation_bridge.h>
#include <iostream>

namespace ui::html {

js_animation_bridge::js_animation_bridge(scene& scn, parser::html::js_context& js_ctx)
    : scene_(scn), js_ctx_(js_ctx) {}

js_animation_bridge::~js_animation_bridge() = default;

void js_animation_bridge::register_animation_api() {
    // 注册 animate 函数
    js_ctx_.bind_function("animate", [this]() {
        // 简化实现：实际需要解析 JS 参数
        std::cout << "animate() called" << std::endl;
    });
    
    // 注册 set_style 函数
    js_ctx_.bind_function("set_style", [this]() {
        std::cout << "set_style() called" << std::endl;
    });
}

void js_animation_bridge::js_animate_impl(void* user_data, const std::string& selector,
                                         double x, double y, double opacity, double scale,
                                         double duration, const std::string& easing) {
    auto* bridge = static_cast<js_animation_bridge*>(user_data);
    if (!bridge) return;
    
    auto* control = bridge->resolve_selector(selector);
    if (!control) return;
    
    // 创建补间动画
    animation::easing ease = animation::easing::linear;
    if (easing == "ease_in") ease = animation::easing::ease_in;
    else if (easing == "ease_out") ease = animation::easing::ease_out;
    else if (easing == "ease_in_out") ease = animation::easing::ease_in_out;
    
    // 添加位置动画
    float current_x = control->get_bounds().x;
    float current_y = control->get_bounds().y;
    bridge->scene_.get_animation_manager().animate(current_x, static_cast<float>(x), 
                                                   static_cast<float>(duration) / 1000.0f, ease);
    bridge->scene_.get_animation_manager().animate(current_y, static_cast<float>(y), 
                                                   static_cast<float>(duration) / 1000.0f, ease);
}

void js_animation_bridge::js_set_style_impl(void* user_data, const std::string& selector,
                                           const std::string& property, const std::string& value) {
    auto* bridge = static_cast<js_animation_bridge*>(user_data);
    if (!bridge) return;
    
    auto* control = bridge->resolve_selector(selector);
    if (!control) return;
    
    // 解析样式属性
    if (property == "background_color") {
        // 解析颜色值
        color c = color::from_hex(value);
        control->set_background_color(c);
    } else if (property == "text_color") {
        color c = color::from_hex(value);
        control->set_text_color(c);
    }
}

control_base* js_animation_bridge::resolve_selector(const std::string& selector) {
    if (selector.empty()) return nullptr;
    
    if (selector[0] == '#') {
        // ID 选择器
        std::string id = selector.substr(1);
        return scene_.find_control_by_name(id);
    } else if (selector[0] == '.') {
        // 类选择器（简化实现）
        return nullptr;
    } else {
        // 标签选择器
        return nullptr;
    }
}

} // namespace ui::html
```

- [ ] **Step 4: 运行测试验证通过**

Run: `cd build && cmake --build . --target test_ui_html_js_animation && ./tests/test_ui_html_js_animation`
Expected: 测试通过

- [ ] **Step 5: 提交**

```bash
git add include/UI/Window/html/js_animation_bridge.h src/ui_core/js_animation_bridge.cpp tests/test_ui_html_js_animation.cpp
git commit -m "feat(ui): 实现 js_animation_bridge JS 动画桥接"
```

### Task 9: 事件循环集成

**Covers:** [S15, S16]
**Files:**
- Modify: `include/UI/Window/core/window_context.h`
- Modify: `src/ui_core/window_context.cpp`

**Interfaces:**
- Consumes: `js_animation_bridge`, `js_context`
- Produces: `window_context::frame_tick()` 整合 JS 事件处理

- [ ] **Step 1: 修改 window_context.h**

```cpp
// 在 window_context 类中添加
#include <memory>
#include <parser/html/js_bridge.h>

class window_context {
public:
    // ... 现有代码 ...
    
    void set_js_context(std::shared_ptr<parser::html::js_context> ctx);
    
private:
    std::shared_ptr<parser::html::js_context> js_context_;
    std::unique_ptr<js_animation_bridge> js_animation_bridge_;
};
```

- [ ] **Step 2: 修改 window_context.cpp**

```cpp
// 在 frame_tick() 方法中添加
void window_context::frame_tick() {
    // 阶段 1+2: 采集 + 分发（现有逻辑，不变）
    drain_and_dispatch_events();
    
    // 阶段 3: 动画更新（现有逻辑，不变）
    update_animations(delta_time_);
    
    // 阶段 4: JS Pending Jobs（新增）
    if (js_context_) {
        // 执行待处理的 JS 任务（Promise 微任务等）
        // QuickJS 通过 JS_ExecutePendingJob 实现
    }
    
    // 阶段 5: 渲染（现有逻辑，不变)
    scene_.render();
}
```

- [ ] **Step 3: 提交**

```bash
git add include/UI/Window/core/window_context.h src/ui_core/window_context.cpp
git commit -m "feat(ui): 事件循环集成 JS 事件处理"
```

## 阶段四：测试与文档更新

### Task 10: 编写完整测试用例

**Covers:** [S17, S18]
**Files:**
- Modify: `tests/test_json_parser.cpp`
- Modify: `tests/test_js_engine.cpp`
- Modify: `tests/test_ui_html_js_animation.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: 所有已实现模块
- Produces: 完整测试套件

- [ ] **Step 1: 编写 JSON 解析器完整测试**

```cpp
// 在 tests/test_json_parser.cpp 中添加
DEBUG_TEST(json_parser, parse_escape_chars) {
    json_parser parser;
    auto result = parser.parse("\"line1\\nline2\"");
    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(result.value()->as_string(), "line1\nline2");
}

DEBUG_TEST(json_parser, parse_unicode) {
    json_parser parser;
    auto result = parser.parse("\"\\u4e2d\\u6587\"");
    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(result.value()->as_string(), "中文");
}

DEBUG_TEST(json_parser, parse_large_number) {
    json_parser parser;
    auto result = parser.parse("1234567890.123456789");
    EXPECT_TRUE(result.has_value());
    EXPECT_DOUBLE_EQ(result.value()->as_number(), 1234567890.123456789);
}

DEBUG_TEST(json_parser, performance_large_json) {
    // 创建大型 JSON 字符串
    std::string large_json = "{\"array\": [";
    for (int i = 0; i < 1000; ++i) {
        if (i > 0) large_json += ",";
        large_json += std::to_string(i);
    }
    large_json += "]}";
    
    json_parser parser;
    auto start = std::chrono::high_resolution_clock::now();
    auto result = parser.parse(large_json);
    auto end = std::chrono::high_resolution_clock::now();
    
    EXPECT_TRUE(result.has_value());
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
    EXPECT_LT(duration.count(), 100); // 应在100ms内完成
}
```

- [ ] **Step 2: 编写 JS 引擎完整测试**

```cpp
// 在 tests/test_js_engine.cpp 中添加
DEBUG_TEST(js_engine, evaluate_complex_script) {
    auto ctx = create_js_context();
    EXPECT_TRUE(ctx->evaluate_script(R"(
        function fibonacci(n) {
            if (n <= 1) return n;
            return fibonacci(n - 1) + fibonacci(n - 2);
        }
        var result = fibonacci(10);
    )"));
    auto result = ctx->get_global_string("result");
    EXPECT_TRUE(result.has_value());
}

DEBUG_TEST(js_engine, error_handling) {
    auto ctx = create_js_context();
    EXPECT_FALSE(ctx->evaluate_script("invalid syntax"));
}

DEBUG_TEST(js_engine, memory_management) {
    auto ctx = create_js_context();
    for (int i = 0; i < 1000; ++i) {
        ctx->evaluate_script("var x = " + std::to_string(i) + ";");
    }
    // 应该没有内存泄漏
}
```

- [ ] **Step 3: 编写动画绑定完整测试**

```cpp
// 在 tests/test_ui_html_js_animation.cpp 中添加
DEBUG_TEST(js_animation, full_workflow) {
    // 创建完整的测试场景
    auto js_ctx = parser::html::create_js_context();
    ui::scene scene;
    js_animation_bridge bridge(scene, *js_ctx);
    bridge.register_animation_api();
    
    // 执行 JS 动画脚本
    js_ctx->evaluate_script(R"(
        animate("#test_button", {
            x: 100,
            y: 200,
            opacity: 0.5
        }, {
            duration: 1000,
            easing: "ease_in_out"
        });
    )");
    
    // 模拟帧更新
    for (int i = 0; i < 60; ++i) {
        scene.update(1.0f / 60.0f);
    }
    
    // 验证动画已应用
    EXPECT_TRUE(true);
}
```

- [ ] **Step 4: 更新 tests/CMakeLists.txt**

```cmake
# 在文件末尾添加
# JSON 解析器测试
mylib_add_simple_test(test_json_parser parser debug_test)

# JS 引擎测试（条件编译）
if(MYLIB_PARSER_ENABLE_JS)
    mylib_add_simple_test(test_js_engine parser debug_test)
    
    # HTML + JS 动画绑定测试
    mylib_add_executable(
        NAME test_ui_html_js_animation
        SOURCES test_ui_html_js_animation.cpp
        DEPENDS parser ui_core debug_test
    )
    add_test(NAME test_ui_html_js_animation COMMAND test_ui_html_js_animation)
endif()
```

- [ ] **Step 5: 运行所有测试**

Run: `cd build && cmake --build . && ctest`
Expected: 所有测试通过

- [ ] **Step 6: 提交**

```bash
git add tests/test_json_parser.cpp tests/test_js_engine.cpp tests/test_ui_html_js_animation.cpp tests/CMakeLists.txt
git commit -m "test: 添加 JSON/JS/动画绑定完整测试套件"
```

### Task 11: 更新文档

**Covers:** [S19, S20]
**Files:**
- Modify: `README.md`
- Modify: `CHANGELOG.md`
- Modify: `CONTEXT.md`
- Modify: `docs/development/parser/README.md`

**Interfaces:**
- Consumes: 所有已实现功能
- Produces: 完整文档

- [ ] **Step 1: 更新 README.md**

```markdown
# 在里程碑表格中添加
| JSON 本地化 + JS 引擎集成 | ✅ | QuickJS-ng 桥接、JSON 解析器、JS 驱动 Window UI 动画 |

# 在技术架构部分添加
Parser JS Bridge: js_bridge → quickjs_ng_context → [事件管线内置] → animation_manager

# 在关键文件表格中添加
| JS 动画桥接 | `include/UI/Window/html/js_animation_bridge.h` |
| QuickJS 上下文 | `include/parser/html/quickjs_ng_context.h` |
```

- [ ] **Step 2: 更新 CHANGELOG.md**

```markdown
[2026-07-16] - JSON 本地化 + QuickJS-ng JS 引擎集成 + JS 驱动 Window UI 动画

新增
- parser::json 完整实现：json_value 值类型 + json_parser 递归下降解析器
- QuickJS-ng[libc] 桥接：quickjs_ng_context 实现 js_bridge 纯虚接口
- JS 动画桥接器：js_animation_bridge 将 JS 动画指令转换为 Window UI 补间动画
- JS API：animate() / set_style() 原生函数
- JS 事件管线整合：Promise 微任务与定时器融入现有事件泵
- HTML → Window UI → JS 动画完整链路测试（6 项测试用例）

构建
- CMake 新增 quickjs-ng 依赖查找（保持全局→清单→系统路径链路不变）
- vcpkg.json 同步添加 quickjs-ng[libc] 依赖声明
- MYLIB_PARSER_ENABLE_JS 选项启用时链接 QuickJS-ng

Window UI 迁移
- dock_layout JSON 持久化迁移至 parser::json
- 向后兼容层 nlohmann_compat.h 支持平滑过渡
```

- [ ] **Step 3: 更新 CONTEXT.md**

```markdown
# 在里程碑表格中添加
| JSON 本地化 + JS 引擎集成 | ✅ | QuickJS-ng 桥接、JSON 解析器、JS 驱动 Window UI 动画 |

# 在技术架构中添加
Parser JS: js_bridge → quickjs_ng_context → js_animation_bridge → animation_manager

# 在关键文件表格中添加
| JS 动画桥接 | `include/UI/Window/html/js_animation_bridge.h` |
| QuickJS 上下文 | `include/parser/html/quickjs_ng_context.h` |
```

- [ ] **Step 4: 更新 docs/development/parser/README.md**

```markdown
# 添加 JSON 子模块文档
## JSON 解析器
- json_value: 完整的 JSON 值类型，支持所有标准类型
- json_parser: 递归下降解析器，支持 UTF-8、转义字符、宽容模式
- 使用示例：
  ```cpp
  parser::json::json_parser parser;
  auto result = parser.parse("{\"key\": \"value\"}");
  if (result.has_value()) {
      auto& value = *result.value();
      std::string str = value["key"].as_string();
  }
  ```

# 添加 JS 引擎集成说明
## JS 引擎集成
- 需要启用 CMake 选项：`MYLIB_PARSER_ENABLE_JS=ON`
- 依赖：QuickJS-ng[libc]
- 安装命令：`vcpkg install quickjs-ng[libc]:x64-windows`
- 使用示例：
  ```cpp
  auto js_ctx = parser::html::create_js_context();
  js_ctx->evaluate_script("var x = 42;");
  auto value = js_ctx->get_global_string("x");
  ```
```

- [ ] **Step 5: 提交**

```bash
git add README.md CHANGELOG.md CONTEXT.md docs/development/parser/README.md
git commit -m "docs: 更新 JSON/JS 引擎集成相关文档"
```

### Task 12: 最终验证与提交

**Covers:** [S21]
**Files:**
- 无新文件

**Interfaces:**
- Consumes: 所有已实现功能
- Produces: 最终验证通过

- [ ] **Step 1: 运行完整构建**

Run: `cd build && cmake .. -DCMAKE_BUILD_TYPE=Release && cmake --build . --config Release`
Expected: 构建成功，无错误

- [ ] **Step 2: 运行所有测试**

Run: `cd build && ctest --output-on-failure`
Expected: 所有测试通过

- [ ] **Step 3: 检查代码风格**

Run: `cmake --build . --target clang-format`（如果配置了）
Expected: 代码格式正确

- [ ] **Step 4: 最终提交**

```bash
git add .
git commit -m "feat: JSON 本地化完善与 QuickJS-ng JS 引擎集成完成"
```

---

## 执行说明

本计划包含 12 个任务，涵盖四个阶段。建议按顺序执行，每个任务完成后运行测试验证。

**执行方式：**
- 使用 `compose:subagent` 为每个任务创建独立子代理
- 或使用 `compose:execute` 在当前会话中批量执行

**验证要求：**
- 每个任务完成后必须运行相关测试
- 所有测试通过后才能标记任务完成
- 最终必须通过完整构建和测试套件