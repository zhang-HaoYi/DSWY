#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../shader_reflection.h"
#include "gl_utils.h"
#include "gl_post.h"
#include "gl_shader_reflection.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include <string>
#include <vector>
#include <unordered_map>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // OpenGL着色器实现
    class gl_shader : public shader {
    public:
        gl_shader(const std::string& shader_code, [[maybe_unused]] const std::string& entry_point)
            : m_program_id(0), m_is_linked(false) {
            
            print(MES::_log, "<OpenGL_Shader> 开始编译着色器...");

            // 解析着色器代码，检测着色器阶段
            std::vector<std::pair<shader_stage, std::string>> shader_sources = parse_shader_code(shader_code);

            if (shader_sources.empty()) {
                throw rhi_error("未找到有效的着色器代码");
            }

            // GL 唯一执行线程：整段编译/链接投递到执行线程。异常信息回填调用线程后
            // 原样重抛，保留旧的抛错语义（compute_shader.h 走 device 级 posting 时
            // 本段在闭包里原地执行，不会重复投递）。
            std::string compile_error;
            gl_post([&] {
            try {
            // 创建着色器程序
            m_program_id = glCreateProgram();
            if (m_program_id == 0) {
                compile_error = "创建OpenGL着色器程序失败";
                return;
            }

            // 编译所有着色器阶段
            std::vector<GLuint> shader_ids;
            for (const auto& [stage, source] : shader_sources) {
                GLuint shader_id = compile_shader(stage, source);
                glAttachShader(m_program_id, shader_id);
                shader_ids.push_back(shader_id);
            }

            // 链接程序
            glLinkProgram(m_program_id);

            // 检查链接状态
            GLint link_status;
            glGetProgramiv(m_program_id, GL_LINK_STATUS, &link_status);
            if (link_status == GL_FALSE) {
                GLint log_length;
                glGetProgramiv(m_program_id, GL_INFO_LOG_LENGTH, &log_length);
                // log_length 可为 0（部分驱动链接失败时不写日志）：此时 log.data()
                // 为 nullptr，std::string(nullptr) 是 UB，必须判空兜底
                std::string log_str;
                if (log_length > 0) {
                    std::vector<char> log(log_length);
                    glGetProgramInfoLog(m_program_id, log_length, nullptr, log.data());
                    log_str.assign(log.data());
                }

                // 清理着色器
                for (GLuint shader_id : shader_ids) {
                    glDetachShader(m_program_id, shader_id);
                    glDeleteShader(shader_id);
                }
                glDeleteProgram(m_program_id);
                m_program_id = 0;

                m_compile_log += "link: " + log_str + "\n";
                compile_error = "着色器程序链接失败: " + log_str;
                return;
            }

            // 清理着色器对象（已链接到程序中）
            for (GLuint shader_id : shader_ids) {
                glDetachShader(m_program_id, shader_id);
                glDeleteShader(shader_id);
            }

            m_is_linked = true;
            print(MES::_log, "<OpenGL_Shader> 着色器编译链接成功: 程序ID=" + std::to_string(m_program_id));

            // 缓存uniform位置
            cache_uniform_locations();
            } catch (const std::exception& e) {
                compile_error = e.what();
            } catch (...) {
                compile_error = "着色器编译未知异常";
            }
            });
            if (!compile_error.empty()) {
                throw rhi_error(compile_error);
            }
        }

        ~gl_shader() override {
            if (m_program_id != 0) {
                gl_post([&] { glDeleteProgram(m_program_id); });
                print(MES::_log, "<OpenGL_Shader> 销毁着色器程序: ID=" + std::to_string(m_program_id));
            }
        }

        // 使用着色器程序
        // 本类下列发射方法（use/unuse/set_uniform*/get_uniform_location/反射）均由
        // gl_command_buffer 的 bind/dispatch 段或 compute_shader.h 的投递闭包内调用，
        // 已在执行线程上；此处不重复投递（嵌套 gl_post 虽安全但徒增开销）。
        void use() const {
            if (m_is_linked) {
                glUseProgram(m_program_id);
            }
        }

        // 停止使用着色器程序
        static void unuse() {
            glUseProgram(0);
        }

        // 设置uniform值
        void set_uniform(const std::string& name, int value) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniform1i(m_program_id, location, value);
            }
        }

        void set_uniform(const std::string& name, float value) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniform1f(m_program_id, location, value);
            }
        }

        void set_uniform(const std::string& name, float x, float y) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniform2f(m_program_id, location, x, y);
            }
        }

        void set_uniform(const std::string& name, float x, float y, float z) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniform3f(m_program_id, location, x, y, z);
            }
        }

        void set_uniform(const std::string& name, float x, float y, float z, float w) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniform4f(m_program_id, location, x, y, z, w);
            }
        }

        void set_uniform_matrix4(const std::string& name, const float* matrix) {
            GLint location = get_uniform_location(name);
            if (location >= 0) {
                glProgramUniformMatrix4fv(m_program_id, location, 1, GL_FALSE, matrix);
            }
        }

        // 获取OpenGL程序ID
        GLuint get_gl_program() const {
            return m_program_id;
        }

        // 获取uniform位置映射
        const std::unordered_map<std::string, GLint>& get_uniform_locations() const {
            return m_uniform_locations;
        }

        // 获取uniform位置（跨 dispatch 持久缓存）
        // gl_shader 对象生命周期贯穿 dispatcher 的着色器缓存，m_uniform_locations 天然跨 dispatch 复用；
        // 仅缓存有效位置（>=0），无效名仍每次查询驱动（避免 program ID 复用导致脏缓存）
        GLint get_uniform_location(const std::string& name) {
            auto it = m_uniform_locations.find(name);
            if (it != m_uniform_locations.end()) {
                return it->second;
            }

            // 如果缓存中没有，尝试获取
            GLint location = glGetUniformLocation(m_program_id, name.c_str());
            if (location >= 0) {
                m_uniform_locations[name] = location;
            }
            return location;
        }

        // T4 反哺：抽象 shader 接口实现（编译日志 + 按名查询 uniform 位置）
        std::string get_compile_log() const override {
            return m_compile_log;
        }

        int get_uniform_location(const std::string& name) const override {
            if (m_program_id == 0) return -1;
            auto it = m_uniform_locations.find(name);
            if (it != m_uniform_locations.end()) return it->second;
            GLint location = -1;
            gl_post([&] { location = glGetUniformLocation(m_program_id, name.c_str()); });
            if (location >= 0) m_uniform_locations[name] = location;
            return location;
        }

        // 检查是否链接成功
        bool is_linked() const {
            return m_is_linked;
        }
        
        // 获取着色器反射数据
        const shader_reflection_data& get_reflection() const {
            if (!m_reflection_cached) {
                // 反射读取 GL 程序状态：投递执行线程，结果回填调用线程。
                gl_post([&] {
                    m_reflection_data = gl_shader_reflector::reflect(m_program_id);
                });
                m_reflection_cached = true;
            }
            return m_reflection_data;
        }
        
        // 刷新着色器反射数据
        void refresh_reflection() {
            gl_post([&] {
                m_reflection_data = gl_shader_reflector::reflect(m_program_id);
            });
            m_reflection_cached = true;
        }

    private:
        // 从着色器代码中移除#version指令（由parse_shader_code统一添加）
        static std::string strip_version_directives(const std::string& code) {
            std::string result = code;
            size_t pos = 0;
            while ((pos = result.find("#version")) != std::string::npos) {
                size_t line_end = result.find('\n', pos);
                if (line_end != std::string::npos) {
                    result.erase(pos, line_end - pos + 1);
                } else {
                    result.erase(pos);
                }
            }
            return result;
        }

        // 解析着色器代码，检测着色器阶段
        std::vector<std::pair<shader_stage, std::string>> parse_shader_code(const std::string& code) {
            std::vector<std::pair<shader_stage, std::string>> result;

            // 首先提取#version指令，每个着色器阶段都需要
            std::string version_directive;
            size_t version_pos = code.find("#version");
            if (version_pos != std::string::npos) {
                size_t version_end = code.find('\n', version_pos);
                if (version_end != std::string::npos) {
                    version_directive = code.substr(version_pos, version_end - version_pos + 1);
                } else {
                    version_directive = code.substr(version_pos);
                }
            }

            // 查找着色器阶段标记
            // 支持格式：#pragma vertex, #pragma fragment, #pragma geometry, #pragma compute
            // 也支持：#vertex, #fragment, #geometry, #compute
            size_t pos = 0;
            shader_stage current_stage = shader_stage::vertex;
            std::string current_code;

            // 跳过#version行
            if (!version_directive.empty()) {
                pos = code.find('\n', version_pos) + 1;
            }

            while (pos < code.size()) {
                // 同时查找#pragma和# 阶段标记
                size_t next_pragma = code.find("#pragma", pos);
                size_t next_stage = std::string::npos;
                
                // 查找#vertex, #fragment等简写标记
                for (const auto& marker : {"#vertex", "#fragment", "#geometry", "#compute", "#pixel"}) {
                    size_t found = code.find(marker, pos);
                    if (found != std::string::npos && (next_stage == std::string::npos || found < next_stage)) {
                        next_stage = found;
                    }
                }
                
                // 取最近的一个标记
                size_t next_marker = std::string::npos;
                bool is_pragma = false;
                if (next_pragma != std::string::npos && (next_stage == std::string::npos || next_pragma <= next_stage)) {
                    next_marker = next_pragma;
                    is_pragma = true;
                } else if (next_stage != std::string::npos) {
                    next_marker = next_stage;
                    is_pragma = false;
                }
                
                if (next_marker == std::string::npos) {
                    // 没有更多标记，添加剩余代码
                    current_code += code.substr(pos);
                    break;
                }

                // 添加标记之前的代码
                current_code += code.substr(pos, next_marker - pos);

                // 解析标记行
                size_t line_end = code.find('\n', next_marker);
                if (line_end == std::string::npos) {
                    line_end = code.size();
                }

                std::string marker_line = code.substr(next_marker, line_end - next_marker);

                // 检测着色器阶段
                shader_stage detected_stage = current_stage;
                if (marker_line.find("vertex") != std::string::npos) {
                    detected_stage = shader_stage::vertex;
                } else if (marker_line.find("fragment") != std::string::npos || 
                          marker_line.find("pixel") != std::string::npos) {
                    detected_stage = shader_stage::fragment;
                } else if (marker_line.find("geometry") != std::string::npos) {
                    detected_stage = shader_stage::geometry;
                } else if (marker_line.find("compute") != std::string::npos) {
                    detected_stage = shader_stage::compute;
                }

                // 保存当前阶段的代码（移除可能残留的#version指令）
                if (!current_code.empty() && detected_stage != current_stage) {
                    std::string cleaned = strip_version_directives(current_code);
                    result.push_back({current_stage, version_directive + cleaned});
                    current_code.clear();
                }
                current_stage = detected_stage;

                pos = line_end + 1;
            }

            // 添加最后一个着色器阶段（移除可能残留的#version指令）
            if (!current_code.empty()) {
                std::string cleaned = strip_version_directives(current_code);
                std::string full_code = version_directive + cleaned;
                
                // 检测着色器类型
                shader_stage final_stage = current_stage;
                if (full_code.find("local_size_x") != std::string::npos ||
                    full_code.find("local_size_y") != std::string::npos ||
                    full_code.find("local_size_z") != std::string::npos ||
                    full_code.find("gl_GlobalInvocationID") != std::string::npos ||
                    full_code.find("gl_WorkGroupID") != std::string::npos ||
                    full_code.find("gl_LocalInvocationID") != std::string::npos) {
                    final_stage = shader_stage::compute;
                }
                
                result.push_back({final_stage, full_code});
            }

            // 如果没有找到任何标记，检测着色器类型
            if (result.empty() && !code.empty()) {
                // 检测是否为计算着色器（包含local_size_x或gl_GlobalInvocationID）
                if (code.find("local_size_x") != std::string::npos ||
                    code.find("local_size_y") != std::string::npos ||
                    code.find("local_size_z") != std::string::npos ||
                    code.find("gl_GlobalInvocationID") != std::string::npos ||
                    code.find("gl_WorkGroupID") != std::string::npos ||
                    code.find("gl_LocalInvocationID") != std::string::npos) {
                    result.push_back({shader_stage::compute, code});
                } else {
                    result.push_back({shader_stage::vertex, code});
                }
            }

            return result;
        }

        // 编译单个着色器（仅由构造函数的 gl_post 闭包调用，执行线程）
        GLuint compile_shader(shader_stage stage, const std::string& source) {
            GLenum shader_type = gl_utils::to_gl_shader_type(stage);
            GLuint shader_id = glCreateShader(shader_type);

            if (shader_id == 0) {
                throw rhi_error("创建OpenGL着色器对象失败");
            }

            const char* source_ptr = source.c_str();
            glShaderSource(shader_id, 1, &source_ptr, nullptr);
            glCompileShader(shader_id);

            // 检查编译状态
            GLint compile_status;
            glGetShaderiv(shader_id, GL_COMPILE_STATUS, &compile_status);
            if (compile_status == GL_FALSE) {
                GLint log_length;
                glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH, &log_length);
                // log_length 可为 0（部分驱动编译失败时不写日志）：此时 log.data()
                // 为 nullptr，std::string(nullptr) 是 UB（进程崩溃而非抛异常），
                // 必须判空兜底
                std::string log_str;
                if (log_length > 0) {
                    std::vector<char> log(log_length);
                    glGetShaderInfoLog(shader_id, log_length, nullptr, log.data());
                    log_str.assign(log.data());
                }

                std::string stage_name;
                switch (stage) {
                    case shader_stage::vertex: stage_name = "顶点"; break;
                    case shader_stage::fragment: stage_name = "片段"; break;
                    case shader_stage::geometry: stage_name = "几何"; break;
                    case shader_stage::compute: stage_name = "计算"; break;
                    default: stage_name = "未知"; break;
                }

                m_compile_log += stage_name + "着色器编译失败: " + log_str + "\n";
                glDeleteShader(shader_id);
                throw rhi_error(stage_name + "着色器编译失败: " + log_str);
            }

            print(MES::_log, "<OpenGL_Shader> 着色器编译成功: 类型=" + 
                            std::to_string(static_cast<int>(stage)));
            return shader_id;
        }

        // 缓存uniform位置（仅由构造函数的 gl_post 闭包调用，执行线程）
        void cache_uniform_locations() {
            GLint uniform_count;
            glGetProgramiv(m_program_id, GL_ACTIVE_UNIFORMS, &uniform_count);

            for (GLint i = 0; i < uniform_count; ++i) {
                const GLsizei buf_size = 256;
                char name[buf_size];
                GLsizei length;
                GLint size;
                GLenum type;

                glGetActiveUniform(m_program_id, i, buf_size, &length, &size, &type, name);
                GLint location = glGetUniformLocation(m_program_id, name);

                if (location >= 0) {
                    m_uniform_locations[name] = location;
                }
            }
        }

        GLuint m_program_id;
        bool m_is_linked;
        mutable std::unordered_map<std::string, GLint> m_uniform_locations;
        std::string m_compile_log;
        mutable shader_reflection_data m_reflection_data;
        mutable bool m_reflection_cached = false;
    };

} // namespace opengl
} // namespace rhi
