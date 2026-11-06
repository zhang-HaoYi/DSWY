# gl_shader

> 模块文件：`include/rhi/opengl/gl_shader.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_shader 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_shader.h` 的职责是：定义 gl_shader 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_shader` | OpenGL着色器实现 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_shader`：OpenGL着色器实现

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_shader.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../shader_reflection.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `gl_shader_reflection.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_shader`

OpenGL着色器实现

无公开字段。

## 4. API 参考

### `gl_shader`

继承关系：`public shader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_shader() override` | 无 | `析构` | 未提供说明 |
| `void set_uniform(const std::string& name, float x, float y)` | name: const std::string&, x: float, y: float | `void` | 设置uniform值 |
| `void set_uniform(const std::string& name, float x, float y, float z, float w)` | name: const std::string&, x: float, y: float, z: float, w: float | `void` | 设置uniform值 |
| `GLuint get_gl_program() const` | 无 | `GLuint` | 获取OpenGL程序ID |
| `return location; } bool is_linked() const` | 无 | `return location; } bool` | 检查是否链接成功 |
| `const shader_reflection_data& get_reflection() const` | 无 | `const shader_reflection_data&` | 获取着色器反射数据 |
| `public: gl_shader(const std::string& shader_code, [[maybe_unused]] const std::string& entry_point) : m_program_id(0), m_is_linked(false) { print(MES::_log, "<OpenGL_Shader> 开始编译着色器..."); std::vector<std::pair<shader_stage, std::string>> shader_sources = parse_shader_code(shader_code); if (shader_sources.empty()) { throw rhi_error("未找到有效的着色器代码"); } m_program_id = glCreateProgram(); if (m_program_id == 0) { throw rhi_error("创建OpenGL着色器程序失败"); } std::vector<GLuint> shader_ids; for (const auto& [stage, source] : shader_sources) { GLuint shader_id = compile_shader(stage, source); glAttachShader(m_program_id, shader_id); shader_ids.push_back(shader_id); } glLinkProgram(m_program_id); GLint link_status; glGetProgramiv(m_program_id, GL_LINK_STATUS, &link_status); if (link_status == GL_FALSE) { GLint log_length; glGetProgramiv(m_program_id, GL_INFO_LOG_LENGTH, &log_length); std::string log_str; if (log_length > 0) { std::vector<char> log(log_length); glGetProgramInfoLog(m_program_id, log_length, nullptr, log.data()); log_str.assign(log.data()); } for (GLuint shader_id : shader_ids) { glDetachShader(m_program_id, shader_id); glDeleteShader(shader_id); } glDeleteProgram(m_program_id); m_program_id = 0; throw rhi_error("着色器程序链接失败: " + log_str); } for (GLuint shader_id : shader_ids) { glDetachShader(m_program_id, shader_id); glDeleteShader(shader_id); } m_is_linked = true; print(MES::_log, "<OpenGL_Shader> 着色器编译链接成功: 程序ID=" + std::to_string(m_program_id)); cache_uniform_locations(); }` | shader_code: const std::string&, _log: [[maybe_unused]] const std::string& entry_point) : m_program_id(0), m_is_linked(false) { print(MES::, shader_id: "<OpenGL_Shader> 开始编译着色器..."); std::vector<std::pair<shader_stage, std::string>> shader_sources = parse_shader_code(shader_code); if (shader_sources.empty()) { throw rhi_error("未找到有效的着色器代码"); } m_program_id = glCreateProgram(); if (m_program_id == 0) { throw rhi_error("创建OpenGL着色器程序失败"); } std::vector<GLuint> shader_ids; for (const auto& [stage, source] : shader_sources) { GLuint = compile_shader(stage, m_program_id: source); glAttachShader(, m_program_id: shader_id); shader_ids.push_back(shader_id); } glLinkProgram(m_program_id); GLint link_status; glGetProgramiv(, GL_LINK_STATUS: GL_LINK_STATUS, &link_status); if (link_status =: &link_status); if (link_status = = GL_FALSE) { GLint log_length; glGetProgramiv(m_program_id, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, ID: &log_length); std::string log_str; if (log_length > 0) { std::vector<char> log(log_length); glGetProgramInfoLog(m_program_id, log_length, nullptr, log.data()); log_str.assign(log.data()); } for (GLuint shader_id : shader_ids) { glDetachShader(m_program_id, shader_id); glDeleteShader(shader_id); } glDeleteProgram(m_program_id); m_program_id = 0; throw rhi_error("着色器程序链接失败: " + log_str); } for (GLuint shader_id : shader_ids) { glDetachShader(m_program_id, shader_id); glDeleteShader(shader_id); } m_is_linked = true; print(MES::_log, "<OpenGL_Shader> 着色器编译链接成功: 程序 = " + std::to_string(m_program_id)); cache_uniform_locations( | `public:` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Shader> 开始编译着色器...")` | _log: MES::, "<OpenGL_Shader> 开始编译着色器...": "<OpenGL_Shader> 开始编译着色器..." | `构造` | 未提供说明 |
| `std::vector<std::pair<shader_stage, std::string>> shader_sources = parse_shader_code(shader_code)` | shader_code: shader_code | `std::vector<std::pair<shader_stage, std::string>> shader_sources =` | 解析着色器代码，检测着色器阶段 |
| `throw rhi_error("未找到有效的着色器代码")` | "未找到有效的着色器代码": "未找到有效的着色器代码" | `throw` | 未提供说明 |
| `m_program_id = glCreateProgram()` | 无 | `m_program_id =` | 创建着色器程序 |
| `throw rhi_error("创建OpenGL着色器程序失败")` | "创建OpenGL着色器程序失败": "创建OpenGL着色器程序失败" | `throw` | 未提供说明 |
| `GLuint shader_id = compile_shader(stage, source)` | stage: stage, source: source | `GLuint shader_id =` | 未提供说明 |
| `glAttachShader(m_program_id, shader_id)` | m_program_id: m_program_id, shader_id: shader_id | `构造` | 未提供说明 |
| `shader_ids.push_back(shader_id)` | shader_id: shader_id | `shader_ids.` | 未提供说明 |
| `glLinkProgram(m_program_id)` | m_program_id: m_program_id | `构造` | 链接程序 |
| `glGetProgramiv(m_program_id, GL_LINK_STATUS, &link_status)` | m_program_id: m_program_id, GL_LINK_STATUS: GL_LINK_STATUS, link_status: & | `构造` | 未提供说明 |
| `glGetProgramiv(m_program_id, GL_INFO_LOG_LENGTH, &log_length)` | m_program_id: m_program_id, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, log_length: & | `构造` | 未提供说明 |
| `std::vector<char> log(log_length)` | log_length: log_length | `std::vector<char>` | 未提供说明 |
| `glGetProgramInfoLog(m_program_id, log_length, nullptr, log.data())` | m_program_id: m_program_id, log_length: log_length, nullptr: nullptr, log.data(): log.data() | `构造` | 未提供说明 |
| `log_str.assign(log.data())` | log.data(): log.data() | `log_str.` | 未提供说明 |
| `glDetachShader(m_program_id, shader_id)` | m_program_id: m_program_id, shader_id: shader_id | `构造` | 未提供说明 |
| `glDeleteShader(shader_id)` | shader_id: shader_id | `构造` | 未提供说明 |
| `glDeleteProgram(m_program_id)` | m_program_id: m_program_id | `构造` | 未提供说明 |
| `throw rhi_error("着色器程序链接失败: " + log_str)` | log_str: "着色器程序链接失败: " + | `throw` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Shader> 着色器编译链接成功: 程序ID=" + std::to_string(m_program_id))` | _log: MES::, ID: "<OpenGL_Shader> 着色器编译链接成功: 程序 = " + std::to_string(m_program_id) | `构造` | 未提供说明 |
| `cache_uniform_locations()` | 无 | `构造` | 缓存uniform位置 |
| `print(MES::_log, "<OpenGL_Shader> 销毁着色器程序: ID=" + std::to_string(m_program_id))` | _log: MES::, ID: "<OpenGL_Shader> 销毁着色器程序: = " + std::to_string(m_program_id) | `构造` | 未提供说明 |
| `void use() const { if (m_is_linked) { glUseProgram(m_program_id); } }` | m_program_id: ) const { if (m_is_linked) { glUseProgram( | `void` | 使用着色器程序 |
| `glUseProgram(m_program_id)` | m_program_id: m_program_id | `构造` | 未提供说明 |
| `static void unuse() { glUseProgram(0); }` | ) { glUseProgram(0: ) { glUseProgram(0 | `void` | 停止使用着色器程序 |
| `glUseProgram(0)` | 0: 0 | `构造` | 未提供说明 |
| `void set_uniform(const std::string& name, int value) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniform1i(m_program_id, location, value); } }` | name: const std::string&, int value) { GLint location = get_uniform_location(name); if (location >: int value) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniform1i(m_program_id, location, value | `void` | 设置uniform值 |
| `GLint location = get_uniform_location(name)` | name: name | `GLint location =` | 未提供说明 |
| `glProgramUniform1i(m_program_id, location, value)` | m_program_id: m_program_id, location: location, value: value | `构造` | 未提供说明 |
| `void set_uniform(const std::string& name, float value) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniform1f(m_program_id, location, value); } }` | name: const std::string&, float value) { GLint location = get_uniform_location(name); if (location >: float value) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniform1f(m_program_id, location, value | `void` | 未提供说明 |
| `glProgramUniform1f(m_program_id, location, value)` | m_program_id: m_program_id, location: location, value: value | `构造` | 未提供说明 |
| `void set_uniform(const std::string& name, float x, float y) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniform2f(m_program_id, location, x, y); } }` | name: const std::string&, x: float, float y) { GLint location = get_uniform_location(name); if (location >: float y) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniform2f(m_program_id, location, x, y | `void` | 未提供说明 |
| `glProgramUniform2f(m_program_id, location, x, y)` | m_program_id: m_program_id, location: location, x: x, y: y | `构造` | 未提供说明 |
| `void set_uniform(const std::string& name, float x, float y, float z) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniform3f(m_program_id, location, x, y, z); } }` | name: const std::string&, x: float, y: float, float z) { GLint location = get_uniform_location(name); if (location >: float z) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniform3f(m_program_id, location, x, y, z | `void` | 未提供说明 |
| `glProgramUniform3f(m_program_id, location, x, y, z)` | m_program_id: m_program_id, location: location, x: x, y: y, z: z | `构造` | 未提供说明 |
| `void set_uniform(const std::string& name, float x, float y, float z, float w) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniform4f(m_program_id, location, x, y, z, w); } }` | name: const std::string&, x: float, y: float, z: float, float w) { GLint location = get_uniform_location(name); if (location >: float w) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniform4f(m_program_id, location, x, y, z, w | `void` | 未提供说明 |
| `glProgramUniform4f(m_program_id, location, x, y, z, w)` | m_program_id: m_program_id, location: location, x: x, y: y, z: z, w: w | `构造` | 未提供说明 |
| `void set_uniform_matrix4(const std::string& name, const float* matrix) { GLint location = get_uniform_location(name); if (location >= 0) { glProgramUniformMatrix4fv(m_program_id, location, 1, GL_FALSE, matrix); } }` | name: const std::string&, const float* matrix) { GLint location = get_uniform_location(name); if (location >: const float* matrix) { GLint location = get_uniform_location(name); if (location > = 0) { glProgramUniformMatrix4fv(m_program_id, location, 1, GL_FALSE, matrix | `void` | 未提供说明 |
| `glProgramUniformMatrix4fv(m_program_id, location, 1, GL_FALSE, matrix)` | m_program_id: m_program_id, location: location, 1: 1, GL_FALSE: GL_FALSE, matrix: matrix | `构造` | 未提供说明 |
| `const std::unordered_map<std::string, GLint>& get_uniform_locations() const { return m_uniform_locations; }` | 无 | `const std::unordered_map<std::string, GLint>&` | 获取uniform位置映射 |
| `GLint get_uniform_location(const std::string& name) { auto it = m_uniform_locations.find(name); if (it != m_uniform_locations.end()) { return it->second; } GLint location = glGetUniformLocation(m_program_id, name.c_str()); if (location >= 0) { m_uniform_locations[name] = location; } return location; }` | const std::string& name) { auto it = m_uniform_locations.find(name); if (it != m_uniform_locations.end()) { return it->second; } GLint location = glGetUniformLocation(m_program_id, name.c_str()); if (location >: const std::string& name) { auto it = m_uniform_locations.find(name); if (it != m_uniform_locations.end()) { return it->second; } GLint location = glGetUniformLocation(m_program_id, name.c_str()); if (location > = 0 | `GLint` | 获取uniform位置（跨 dispatch 持久缓存） gl_shader 对象生命周期贯穿 dispatcher 的着色器缓存，m_uniform_locations 天然跨 dispatch 复用 |
| `auto it = m_uniform_locations.find(name)` | name: name | `auto it = m_uniform_locations.` | 未提供说明 |
| `GLint location = glGetUniformLocation(m_program_id, name.c_str())` | m_program_id: m_program_id, name.c_str(): name.c_str() | `GLint location =` | 如果缓存中没有，尝试获取 |
| `const shader_reflection_data& get_reflection() const { if (!m_reflection_cached) { m_reflection_data = gl_shader_reflector::reflect(m_program_id); m_reflection_cached = true; } return m_reflection_data; }` | m_reflection_data: ) const { if (!m_reflection_cached) { = gl_shader_reflector::reflect(m_program_id | `const shader_reflection_data&` | 获取着色器反射数据 |
| `m_reflection_data = gl_shader_reflector::reflect(m_program_id)` | m_program_id: m_program_id | `m_reflection_data =` | 未提供说明 |
| `void refresh_reflection() { m_reflection_data = gl_shader_reflector::reflect(m_program_id); m_reflection_cached = true; }` | m_reflection_data: ) { = gl_shader_reflector::reflect(m_program_id | `void` | 刷新着色器反射数据 |
| `private: static std::string strip_version_directives(const std::string& code) { std::string result = code; size_t pos = 0; while ((pos = result.find("#version")) != std::string::npos) { size_t line_end = result.find('\n', pos); if (line_end != std::string::npos) { result.erase(pos, line_end - pos + 1); } else { result.erase(pos); } } return result; }` | line_end: const std::string& code) { std::string result = code; size_t pos = 0; while ((pos = result.find("#version")) != std::string::npos) { size_t = result.find('\n', pos); if (line_end !: pos); if (line_end ! = std::string::npos) { result.erase(pos, pos: line_end - pos + 1); } else { result.erase( | `private: static std::string` | 从着色器代码中移除#version指令（由parse_shader_code统一添加） |
| `size_t line_end = result.find('\n', pos)` | '\n': '\n', pos: pos | `size_t line_end = result.` | 未提供说明 |
| `result.erase(pos, line_end - pos + 1)` | pos: pos, line_end - pos + 1: line_end - pos + 1 | `result.` | 未提供说明 |
| `result.erase(pos)` | pos: pos | `result.` | 未提供说明 |
| `std::vector<std::pair<shader_stage, std::string>> parse_shader_code(const std::string& code) { std::vector<std::pair<shader_stage, std::string>> result; std::string version_directive; size_t version_pos = code.find("#version"); if (version_pos != std::string::npos) { size_t version_end = code.find('\n', version_pos); if (version_end != std::string::npos) { version_directive = code.substr(version_pos, version_end - version_pos + 1); } else { version_directive = code.substr(version_pos); } } size_t pos = 0; shader_stage current_stage = shader_stage::vertex; std::string current_code; if (!version_directive.empty()) { pos = code.find('\n', version_pos) + 1; } while (pos < code.size()) { size_t next_pragma = code.find("#pragma", pos); size_t next_stage = std::string::npos; for (const auto& marker : {"#vertex", "#fragment", "#geometry", "#compute", "#pixel"}) { size_t found = code.find(marker, pos); if (found != std::string::npos && (next_stage == std::string::npos \|\| found < next_stage)) { next_stage = found; } } size_t next_marker = std::string::npos; bool is_pragma = false; if (next_pragma != std::string::npos && (next_stage == std::string::npos \|\| next_pragma <= next_stage)) { next_marker = next_pragma; is_pragma = true; } else if (next_stage != std::string::npos) { next_marker = next_stage; is_pragma = false; } if (next_marker == std::string::npos) { current_code += code.substr(pos); break; } current_code += code.substr(pos, next_marker - pos); size_t line_end = code.find('\n', next_marker); if (line_end == std::string::npos) { line_end = code.size(); } std::string marker_line = code.substr(next_marker, line_end - next_marker); shader_stage detected_stage = current_stage; if (marker_line.find("vertex") != std::string::npos) { detected_stage = shader_stage::vertex; } else if (marker_line.find("fragment") != std::string::npos \|\| marker_line.find("pixel") != std::string::npos) { detected_stage = shader_stage::fragment; } else if (marker_line.find("geometry") != std::string::npos) { detected_stage = shader_stage::geometry; } else if (marker_line.find("compute") != std::string::npos) { detected_stage = shader_stage::compute; } if (!current_code.empty() && detected_stage != current_stage) { std::string cleaned = strip_version_directives(current_code); result.push_back({current_stage, version_directive + cleaned}); current_code.clear(); } current_stage = detected_stage; pos = line_end + 1; } if (!current_code.empty()) { std::string cleaned = strip_version_directives(current_code); std::string full_code = version_directive + cleaned; shader_stage final_stage = current_stage; if (full_code.find("local_size_x") != std::string::npos \|\| full_code.find("local_size_y") != std::string::npos \|\| full_code.find("local_size_z") != std::string::npos \|\| full_code.find("gl_GlobalInvocationID") != std::string::npos \|\| full_code.find("gl_WorkGroupID") != std::string::npos \|\| full_code.find("gl_LocalInvocationID") != std::string::npos) { final_stage = shader_stage::compute; } result.push_back({final_stage, full_code}); } if (result.empty() && !code.empty()) { if (code.find("local_size_x") != std::string::npos \|\| code.find("local_size_y") != std::string::npos \|\| code.find("local_size_z") != std::string::npos \|\| code.find("gl_GlobalInvocationID") != std::string::npos \|\| code.find("gl_WorkGroupID") != std::string::npos \|\| code.find("gl_LocalInvocationID") != std::string::npos) { result.push_back({shader_stage::compute, code}); } else { result.push_back({shader_stage::vertex, code}); } } return result; }` | version_end: const std::string& code) { std::vector<std::pair<shader_stage, std::string>> result; std::string version_directive; size_t version_pos = code.find("#version"); if (version_pos != std::string::npos) { size_t = code.find('\n', version_directive: version_pos); if (version_end != std::string::npos) { = code.substr(version_pos, pos: version_end - version_pos + 1); } else { version_directive = code.substr(version_pos); } } size_t pos = 0; shader_stage current_stage = shader_stage::vertex; std::string current_code; if (!version_directive.empty()) { = code.find('\n', version_pos) + 1; } while (pos < code.size()) { size_t next_pragma = code.find("#pragma", pos); size_t next_stage = std::string::npos; for (const auto& marker : {"#vertex", "#fragment", "#geometry", "#compute", "#pixel"}) { size_t found = code.find(marker, pos); if (found != std::string::npos && (next_stage == std::string::npos \|\| found < next_stage)) { next_stage = found; } } size_t next_marker = std::string::npos; bool is_pragma = false; if (next_pragma != std::string::npos && (next_stage == std::string::npos \|\| next_pragma <= next_stage)) { next_marker = next_pragma; is_pragma = true; } else if (next_stage != std::string::npos) { next_marker = next_stage; is_pragma = false; } if (next_marker == std::string::npos) { current_code += code.substr(pos); break; } current_code += code.substr(pos, next_marker - pos); size_t line_end = code.find('\n', next_marker); if (line_end == std::string::npos) { line_end = code.size(); } std::string marker_line = code.substr(next_marker, line_end - next_marker); shader_stage detected_stage = current_stage; if (marker_line.find("vertex") != std::string::npos) { detected_stage = shader_stage::vertex; } else if (marker_line.find("fragment") != std::string::npos \|\| marker_line.find("pixel") != std::string::npos) { detected_stage = shader_stage::fragment; } else if (marker_line.find("geometry") != std::string::npos) { detected_stage = shader_stage::geometry; } else if (marker_line.find("compute") != std::string::npos) { detected_stage = shader_stage::compute; } if (!current_code.empty() && detected_stage != current_stage) { std::string cleaned = strip_version_directives(current_code); result.push_back({current_stage, version_directive + cleaned}); current_code.clear(); } current_stage = detected_stage; pos = line_end + 1; } if (!current_code.empty()) { std::string cleaned = strip_version_directives(current_code); std::string full_code = version_directive + cleaned; shader_stage final_stage = current_stage; if (full_code.find("local_size_x") != std::string::npos \|\| full_code.find("local_size_y") != std::string::npos \|\| full_code.find("local_size_z") != std::string::npos \|\| full_code.find("gl_GlobalInvocationID") != std::string::npos \|\| full_code.find("gl_WorkGroupID") != std::string::npos \|\| full_code.find("gl_LocalInvocationID") != std::string::npos) { final_stage = shader_stage::compute; } result.push_back({final_stage, full_code}); } if (result.empty() && !code.empty()) { if (code.find("local_size_x") != std::string::npos \|\| code.find("local_size_y") != std::string::npos \|\| code.find("local_size_z") != std::string::npos \|\| code.find("gl_GlobalInvocationID") != std::string::npos \|\| code.find("gl_WorkGroupID") != std::string::npos \|\| code.find("gl_LocalInvocationID") !: version_pos) + 1; } while (pos < code.size()) { size_t next_pragma = code.find("#pragma", pos); size_t next_stage = std::string::npos; for (const auto& marker : {"#vertex", "#fragment", "#geometry", "#compute", "#pixel"}) { size_t found = code.find(marker, pos); if (found != std::string::npos && (next_stage == std::string::npos \|\| found < next_stage)) { next_stage = found; } } size_t next_marker = std::string::npos; bool is_pragma = false; if (next_pragma != std::string::npos && (next_stage == std::string::npos \|\| next_pragma <= next_stage)) { next_marker = next_pragma; is_pragma = true; } else if (next_stage != std::string::npos) { next_marker = next_stage; is_pragma = false; } if (next_marker == std::string::npos) { current_code += code.substr(pos); break; } current_code += code.substr(pos, next_marker - pos); size_t line_end = code.find('\n', next_marker); if (line_end == std::string::npos) { line_end = code.size(); } std::string marker_line = code.substr(next_marker, line_end - next_marker); shader_stage detected_stage = current_stage; if (marker_line.find("vertex") != std::string::npos) { detected_stage = shader_stage::vertex; } else if (marker_line.find("fragment") != std::string::npos \|\| marker_line.find("pixel") != std::string::npos) { detected_stage = shader_stage::fragment; } else if (marker_line.find("geometry") != std::string::npos) { detected_stage = shader_stage::geometry; } else if (marker_line.find("compute") != std::string::npos) { detected_stage = shader_stage::compute; } if (!current_code.empty() && detected_stage != current_stage) { std::string cleaned = strip_version_directives(current_code); result.push_back({current_stage, version_directive + cleaned}); current_code.clear(); } current_stage = detected_stage; pos = line_end + 1; } if (!current_code.empty()) { std::string cleaned = strip_version_directives(current_code); std::string full_code = version_directive + cleaned; shader_stage final_stage = current_stage; if (full_code.find("local_size_x") != std::string::npos \|\| full_code.find("local_size_y") != std::string::npos \|\| full_code.find("local_size_z") != std::string::npos \|\| full_code.find("gl_GlobalInvocationID") != std::string::npos \|\| full_code.find("gl_WorkGroupID") != std::string::npos \|\| full_code.find("gl_LocalInvocationID") != std::string::npos) { final_stage = shader_stage::compute; } result.push_back({final_stage, full_code}); } if (result.empty() && !code.empty()) { if (code.find("local_size_x") != std::string::npos \|\| code.find("local_size_y") != std::string::npos \|\| code.find("local_size_z") != std::string::npos \|\| code.find("gl_GlobalInvocationID") != std::string::npos \|\| code.find("gl_WorkGroupID") != std::string::npos \|\| code.find("gl_LocalInvocationID") ! = std::string::npos) { result.push_back({shader_stage::compute, code}); } else { result.push_back({shader_stage::vertex, code} | `std::vector<std::pair<shader_stage, std::string>>` | 解析着色器代码，检测着色器阶段 |
| `size_t version_pos = code.find("#version")` | "#version": "#version" | `size_t version_pos = code.` | 未提供说明 |
| `size_t version_end = code.find('\n', version_pos)` | '\n': '\n', version_pos: version_pos | `size_t version_end = code.` | 未提供说明 |
| `version_directive = code.substr(version_pos, version_end - version_pos + 1)` | version_pos: version_pos, version_end - version_pos + 1: version_end - version_pos + 1 | `version_directive = code.` | 未提供说明 |
| `version_directive = code.substr(version_pos)` | version_pos: version_pos | `version_directive = code.` | 未提供说明 |
| `size_t next_pragma = code.find("#pragma", pos)` | "#pragma": "#pragma", pos: pos | `size_t next_pragma = code.` | 同时查找#pragma和# 阶段标记 |
| `size_t found = code.find(marker, pos)` | marker: marker, pos: pos | `size_t found = code.` | 未提供说明 |
| `current_code += code.substr(pos)` | pos: pos | `current_code += code.` | 没有更多标记，添加剩余代码 |
| `current_code += code.substr(pos, next_marker - pos)` | pos: pos, pos: next_marker - | `current_code += code.` | 添加标记之前的代码 |
| `size_t line_end = code.find('\n', next_marker)` | '\n': '\n', next_marker: next_marker | `size_t line_end = code.` | 解析标记行 |
| `line_end = code.size()` | 无 | `line_end = code.` | 未提供说明 |
| `std::string marker_line = code.substr(next_marker, line_end - next_marker)` | next_marker: next_marker, next_marker: line_end - | `std::string marker_line = code.` | 未提供说明 |
| `std::string cleaned = strip_version_directives(current_code)` | current_code: current_code | `std::string cleaned =` | 未提供说明 |
| `result.push_back({current_stage, version_directive + cleaned})` | current_stage: {, version_directive + cleaned}: version_directive + cleaned} | `result.` | 未提供说明 |
| `current_code.clear()` | 无 | `current_code.` | 未提供说明 |
| `result.push_back({final_stage, full_code})` | final_stage: {, full_code}: full_code} | `result.` | 未提供说明 |
| `result.push_back({shader_stage::compute, code})` | compute: {shader_stage::, code}: code} | `result.` | 未提供说明 |
| `GLuint compile_shader(shader_stage stage, const std::string& source) { GLenum shader_type = gl_utils::to_gl_shader_type(stage); GLuint shader_id = glCreateShader(shader_type); if (shader_id == 0) { throw rhi_error("创建OpenGL着色器对象失败"); } const char* source_ptr = source.c_str(); glShaderSource(shader_id, 1, &source_ptr, nullptr); glCompileShader(shader_id); GLint compile_status; glGetShaderiv(shader_id, GL_COMPILE_STATUS, &compile_status); if (compile_status == GL_FALSE) { GLint log_length; glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH, &log_length); std::string log_str; if (log_length > 0) { std::vector<char> log(log_length); glGetShaderInfoLog(shader_id, log_length, nullptr, log.data()); log_str.assign(log.data()); } std::string stage_name; switch (stage) { case shader_stage::vertex: stage_name = "顶点"; break; case shader_stage::fragment: stage_name = "片段"; break; case shader_stage::geometry: stage_name = "几何"; break; case shader_stage::compute: stage_name = "计算"; break; default: stage_name = "未知"; break; } glDeleteShader(shader_id); throw rhi_error(stage_name + "着色器编译失败: " + log_str); } print(MES::_log, "<OpenGL_Shader> 着色器编译成功: 类型=" + std::to_string(static_cast<int>(stage))); return shader_id; }` | stage: shader_stage, source_ptr: const std::string& source) { GLenum shader_type = gl_utils::to_gl_shader_type(stage); GLuint shader_id = glCreateShader(shader_type); if (shader_id == 0) { throw rhi_error("创建OpenGL着色器对象失败"); } const char* = source.c_str(); glShaderSource(shader_id, 1: 1, source_ptr: &, shader_id: nullptr); glCompileShader(shader_id); GLint compile_status; glGetShaderiv(, GL_COMPILE_STATUS: GL_COMPILE_STATUS, &compile_status); if (compile_status =: &compile_status); if (compile_status = = GL_FALSE) { GLint log_length; glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, &log_length); std::string log_str; if (log_length > 0) { std::vector<char> log(log_length); glGetShaderInfoLog(shader_id, log_length, nullptr, log.data()); log_str.assign(log.data()); } std::string stage_name; switch (stage) { case shader_stage::vertex: stage_name = "顶点"; break; case shader_stage::fragment: stage_name = "片段"; break; case shader_stage::geometry: stage_name = "几何"; break; case shader_stage::compute: stage_name = "计算"; break; default: stage_name = "未知"; break; } glDeleteShader(shader_id); throw rhi_error(stage_name + "着色器编译失败: " + log_str); } print(MES::_log, "<OpenGL_Shader> 着色器编译成功: 类型: &log_length); std::string log_str; if (log_length > 0) { std::vector<char> log(log_length); glGetShaderInfoLog(shader_id, log_length, nullptr, log.data()); log_str.assign(log.data()); } std::string stage_name; switch (stage) { case shader_stage::vertex: stage_name = "顶点"; break; case shader_stage::fragment: stage_name = "片段"; break; case shader_stage::geometry: stage_name = "几何"; break; case shader_stage::compute: stage_name = "计算"; break; default: stage_name = "未知"; break; } glDeleteShader(shader_id); throw rhi_error(stage_name + "着色器编译失败: " + log_str); } print(MES::_log, "<OpenGL_Shader> 着色器编译成功: 类型 = " + std::to_string(static_cast<int>(stage)) | `GLuint` | 编译单个着色器 |
| `GLenum shader_type = gl_utils::to_gl_shader_type(stage)` | stage: stage | `GLenum shader_type =` | 未提供说明 |
| `GLuint shader_id = glCreateShader(shader_type)` | shader_type: shader_type | `GLuint shader_id =` | 未提供说明 |
| `throw rhi_error("创建OpenGL着色器对象失败")` | "创建OpenGL着色器对象失败": "创建OpenGL着色器对象失败" | `throw` | 未提供说明 |
| `const char* source_ptr = source.c_str()` | 无 | `const char* source_ptr = source.` | 未提供说明 |
| `glShaderSource(shader_id, 1, &source_ptr, nullptr)` | shader_id: shader_id, 1: 1, source_ptr: &, nullptr: nullptr | `构造` | 未提供说明 |
| `glCompileShader(shader_id)` | shader_id: shader_id | `构造` | 未提供说明 |
| `glGetShaderiv(shader_id, GL_COMPILE_STATUS, &compile_status)` | shader_id: shader_id, GL_COMPILE_STATUS: GL_COMPILE_STATUS, compile_status: & | `构造` | 未提供说明 |
| `glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH, &log_length)` | shader_id: shader_id, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, log_length: & | `构造` | 未提供说明 |
| `glGetShaderInfoLog(shader_id, log_length, nullptr, log.data())` | shader_id: shader_id, log_length: log_length, nullptr: nullptr, log.data(): log.data() | `构造` | 未提供说明 |
| `throw rhi_error(stage_name + "着色器编译失败: " + log_str)` | log_str: stage_name + "着色器编译失败: " + | `throw` | 未提供说明 |
| `print(MES::_log, "<OpenGL_Shader> 着色器编译成功: 类型=" + std::to_string(static_cast<int>(stage)))` | _log: MES::, "<OpenGL_Shader> 着色器编译成功: 类型: "<OpenGL_Shader> 着色器编译成功: 类型 = " + std::to_string(static_cast<int>(stage)) | `构造` | 未提供说明 |
| `void cache_uniform_locations() { GLint uniform_count; glGetProgramiv(m_program_id, GL_ACTIVE_UNIFORMS, &uniform_count); for (GLint i = 0; i < uniform_count; ++i) { const GLsizei buf_size = 256; char name[buf_size]; GLsizei length; GLint size; GLenum type; glGetActiveUniform(m_program_id, i, buf_size, &length, &size, &type, name); GLint location = glGetUniformLocation(m_program_id, name); if (location >= 0) { m_uniform_locations[name] = location; } } }` | m_program_id: ) { GLint uniform_count; glGetProgramiv(, GL_ACTIVE_UNIFORMS: GL_ACTIVE_UNIFORMS, &uniform_count); for (GLint i = 0; i < uniform_count; ++i) { const GLsizei buf_size = 256; char name[buf_size]; GLsizei length; GLint size; GLenum type; glGetActiveUniform(m_program_id, i, buf_size, &length, &size, &type, name); GLint location = glGetUniformLocation(m_program_id, name); if (location >: &uniform_count); for (GLint i = 0; i < uniform_count; ++i) { const GLsizei buf_size = 256; char name[buf_size]; GLsizei length; GLint size; GLenum type; glGetActiveUniform(m_program_id, i, buf_size, &length, &size, &type, name); GLint location = glGetUniformLocation(m_program_id, name); if (location > = 0 | `void` | 缓存uniform位置 |
| `glGetProgramiv(m_program_id, GL_ACTIVE_UNIFORMS, &uniform_count)` | m_program_id: m_program_id, GL_ACTIVE_UNIFORMS: GL_ACTIVE_UNIFORMS, uniform_count: & | `构造` | 未提供说明 |
| `glGetActiveUniform(m_program_id, i, buf_size, &length, &size, &type, name)` | m_program_id: m_program_id, i: i, buf_size: buf_size, length: &, size: &, type: &, name: name | `构造` | 未提供说明 |
| `GLint location = glGetUniformLocation(m_program_id, name)` | m_program_id: m_program_id, name: name | `GLint location =` | 未提供说明 |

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

