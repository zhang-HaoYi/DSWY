#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file shader_validator.h
 * @brief 着色器源代码静态验证器
 *
 * 对着色器源代码进行静态分析，在编译前检测常见问题：
 *
 * - 缺少 #version 指令
 * - 特定着色器阶段的必要输出（如顶点着色器的 gl_Position）
 * - 大括号/圆括号不匹配
 * - 使用已弃用的 GLSL 关键字
 * - 源代码过大或行数过多
 * - 文件编码问题（非法控制字符、空字节）
 *
 * @note 此验证器仅做静态检查，不能替代编译器/驱动程序的错误检测。
 *
 * @see rhi::shader_validator
 * @see rhi::shader_validation_result
 */

#include "types.h"
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

/**
 * @brief 着色器验证结果
 *
 * 包含验证的状态（通过/失败）、警告列表和错误列表。
 * 任何 add_error() 调用都会将 valid 置为 false。
 */
struct shader_validation_result {
    bool valid = true;                          ///< 验证是否通过
    std::vector<std::string> warnings;          ///< 警告信息列表
    std::vector<std::string> errors;            ///< 错误信息列表

    /**
     * @brief 添加警告
     * @param msg 警告描述
     */
    void add_warning(const std::string& msg) {
        warnings.push_back(msg);
    }

    /**
     * @brief 添加错误
     * @param msg 错误描述
     *
     * 添加错误的同时会将 valid 置为 false。
     */
    void add_error(const std::string& msg) {
        valid = false;
        errors.push_back(msg);
    }

    /**
     * @brief 合并另一个验证结果
     * @param other 要合并的验证结果
     *
     * 合并警告列表、错误列表，valid 取逻辑与。
     */
    void merge(const shader_validation_result& other) {
        valid = valid && other.valid;
        warnings.insert(warnings.end(), other.warnings.begin(), other.warnings.end());
        errors.insert(errors.end(), other.errors.begin(), other.errors.end());
    }
};

/**
 * @brief 着色器静态验证器
 *
 * 提供静态方法对着色器源代码进行编译前检查。
 * 所有方法均为静态，无需实例化即可使用。
 *
 * 典型用法：
 * @code
 * auto result = shader_validator::validate_source(source, shader_stage::vertex);
 * if (!result.valid) {
 *     for (const auto& err : result.errors) {
 *         log_error(err);
 *     }
 * }
 * @endcode
 */
class shader_validator {
public:
    /**
     * @brief 验证着色器源代码
     * @param source 着色器源代码字符串
     * @param stage  着色器阶段（vertex、fragment、compute 等）
     * @return 验证结果，包含错误和警告
     *
     * 依次执行以下检查：
     * 1. 空源码检查
     * 2. #version 指令完整性检查
     * 3. 着色器阶段特定检查
     * 4. 常见问题检查（括号匹配、弃用关键字等）
     * 5. 大小限制检查
     */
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

    /**
     * @brief 验证着色器文件内容
     * @param source   文件内容
     * @param filepath 文件路径（仅用于错误信息显示）
     * @return 验证结果，包含编码和内容检查
     *
     * 检查文件内容的有效性，包括编码和空字节等。
     * 不检查着色器语义，仅做文件级检查。
     */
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
    /**
     * @brief 检查 #version 指令
     * @param source 着色器源代码
     * @param result [out] 验证结果
     *
     * 检查是否存在 #version 指令，以及是否指定了 profile（core/compatibility/es）。
     */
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

    /**
     * @brief 检查着色器阶段特定要求
     * @param source 着色器源代码
     * @param stage  着色器阶段
     * @param result [out] 验证结果
     *
     * - 顶点着色器：检查是否写入 gl_Position
     * - 计算着色器：检查是否缺少 local_size_x 布局限定符
     */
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

    /**
     * @brief 检查常见语法问题
     * @param source 着色器源代码
     * @param result [out] 验证结果
     *
     * 检查内容包括：
     * - 大括号匹配
     * - 圆括号匹配
     * - 使用已弃用的 GLSL 关键字（gl_FragColor、varying、texture2D 等）
     */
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

    /**
     * @brief 检查着色器大小限制
     * @param source 着色器源代码
     * @param result [out] 验证结果
     *
     * 检查源代码是否超过 1MB 或行数超过 10000 行。
     */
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

    /**
     * @brief 检查文件编码（非法控制字符）
     * @param source 文件内容
     * @param result [out] 验证结果
     *
     * 检测文本文件中是否存在非法控制字符（除换行、回车、制表符外）。
     */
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

    /**
     * @brief 检查文件中的空字节
     * @param source   文件内容
     * @param result   [out] 验证结果
     * @param filepath 文件路径（用于错误信息）
     *
     * 检测着色器文件中是否包含空字节（通常意味着不是有效的文本文件）。
     */
    static void check_null_bytes(const std::string& source, shader_validation_result& result, const std::string& filepath) {
        if (source.find('\0') != std::string::npos) {
            result.add_error("着色器文件包含空字节，可能不是有效的文本文件: " + filepath);
        }
    }
};

} // namespace rhi
