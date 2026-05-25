#pragma once

#include "types.h"
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>

namespace rhi {

struct shader_validation_result {
    bool valid = true;
    std::vector<std::string> warnings;
    std::vector<std::string> errors;

    void add_warning(const std::string& msg) {
        warnings.push_back(msg);
    }

    void add_error(const std::string& msg) {
        valid = false;
        errors.push_back(msg);
    }

    void merge(const shader_validation_result& other) {
        valid = valid && other.valid;
        warnings.insert(warnings.end(), other.warnings.begin(), other.warnings.end());
        errors.insert(errors.end(), other.errors.begin(), other.errors.end());
    }
};

class shader_validator {
public:
    static shader_validation_result validate_source(const std::string& source, shader_stage stage) {
        shader_validation_result result;

        if (source.empty()) {
            result.add_error("着色器源代码为空");
            return result;
        }

        check_version_directive(source, result);
        check_stage_specific(source, stage, result);
        check_common_issues(source, result);
        check_size_limits(source, result);

        return result;
    }

    static shader_validation_result validate_file_content(const std::string& source, const std::string& filepath) {
        shader_validation_result result;

        if (source.empty()) {
            result.add_error("文件内容为空: " + filepath);
            return result;
        }

        check_encoding(source, result);
        check_null_bytes(source, result, filepath);

        return result;
    }

private:
    static void check_version_directive(const std::string& source, shader_validation_result& result) {
        if (source.find("#version") == std::string::npos) {
            result.add_warning("着色器缺少#version指令，将使用默认版本");
        } else {
            size_t pos = source.find("#version");
            size_t end = source.find('\n', pos);
            std::string version_line = (end != std::string::npos) 
                ? source.substr(pos, end - pos) 
                : source.substr(pos);

            if (version_line.find("330") != std::string::npos ||
                version_line.find("400") != std::string::npos ||
                version_line.find("410") != std::string::npos ||
                version_line.find("420") != std::string::npos ||
                version_line.find("430") != std::string::npos ||
                version_line.find("440") != std::string::npos ||
                version_line.find("450") != std::string::npos ||
                version_line.find("460") != std::string::npos) {
            } else if (version_line.find("core") == std::string::npos &&
                       version_line.find("compatibility") == std::string::npos &&
                       version_line.find("es") == std::string::npos) {
                result.add_warning("#version指令未指定profile（如core/compatibility/es）: " + version_line);
            }
        }
    }

    static void check_stage_specific(const std::string& source, shader_stage stage, shader_validation_result& result) {
        switch (stage) {
            case shader_stage::vertex:
                if (source.find("gl_Position") == std::string::npos) {
                    result.add_warning("顶点着色器未写入gl_Position");
                }
                break;
            case shader_stage::fragment:
                break;
            case shader_stage::compute:
                if (source.find("layout") != std::string::npos &&
                    source.find("local_size_x") == std::string::npos) {
                    result.add_warning("计算着色器缺少local_size布局限定符");
                }
                break;
            default:
                break;
        }
    }

    static void check_common_issues(const std::string& source, shader_validation_result& result) {
        size_t open_braces = 0;
        size_t close_braces = 0;
        for (char c : source) {
            if (c == '{') open_braces++;
            else if (c == '}') close_braces++;
        }
        if (open_braces != close_braces) {
            result.add_error("大括号不匹配: 开=" + std::to_string(open_braces) + " 闭=" + std::to_string(close_braces));
        }

        size_t open_parens = 0;
        size_t close_parens = 0;
        for (char c : source) {
            if (c == '(') open_parens++;
            else if (c == ')') close_parens++;
        }
        if (open_parens != close_parens) {
            result.add_warning("圆括号不匹配: 开=" + std::to_string(open_parens) + " 闭=" + std::to_string(close_parens));
        }

        const std::string deprecated[] = {
            "gl_FragColor", "gl_FragData", "varying", "attribute",
            "texture2D", "texture2DProj", "texture2DLod", "textureCube"
        };
        for (const auto& keyword : deprecated) {
            if (source.find(keyword) != std::string::npos) {
                result.add_warning("使用了已弃用的GLSL关键字: " + keyword + " (建议改用新API)");
                break;
            }
        }
    }

    static void check_size_limits(const std::string& source, shader_validation_result& result) {
        const size_t max_size = 1024 * 1024;
        if (source.size() > max_size) {
            result.add_warning("着色器源代码过大: " + std::to_string(source.size() / 1024) + "KB (超过1MB)");
        }

        size_t line_count = std::count(source.begin(), source.end(), '\n') + 1;
        if (line_count > 10000) {
            result.add_warning("着色器源代码行数过多: " + std::to_string(line_count) + " 行");
        }
    }

    static void check_encoding(const std::string& source, shader_validation_result& result) {
        for (size_t i = 0; i < source.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(source[i]);
            if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') {
                result.add_error("着色器文件包含非法控制字符 (0x" + 
                    std::to_string(static_cast<int>(c)) + ") 位置: " + std::to_string(i));
                break;
            }
        }
    }

    static void check_null_bytes(const std::string& source, shader_validation_result& result, const std::string& filepath) {
        if (source.find('\0') != std::string::npos) {
            result.add_error("着色器文件包含空字节，可能不是有效的文本文件: " + filepath);
        }
    }
};

} // namespace rhi
