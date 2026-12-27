#pragma once

/**
 * @file message_fmt.h
 * @brief 格式化引擎与内置占位符管理（fmt 层）
 *
 * 提供两阶段格式化能力：
 *   阶段1：内置占位符替换（{EXE_PATH}, {SYSTEM_TYPE} 等关键字 → 实际值）
 *   阶段2：{} 位置参数格式化（按顺序替换为实际参数值）
 *
 * 内置占位符列表：
 *   {EXE_PATH}    → 当前可执行文件所在目录（绝对路径）
 *   {SYSTEM_TYPE} → 操作系统类型和版本（如 "Windows 10.0.19045"、"Linux 5.15.0"）
 *   {DATE}        → 当前系统日期（YYYY-MM-DD）
 *   {TIME}        → 当前系统时间（HH:MM:SS）
 *   {TIMESTAMP}   → 日期+时间（YYYY-MM-DD HH:MM:SS）
 *   {PID}         → 当前进程ID
 *   {TID}         → 当前线程ID
 *
 * 扩展示例：
 *   MES::fmt::register_placeholder("MY_VAR", []() { return "hello"; });
 *   print(MES::_inf, "值: {MY_VAR}");  // → "值: hello"
 */

#include <string>
#include <sstream>
#include <map>
#include <functional>
#include <type_traits>
#include <string_view>
#include <iomanip>
#include <cctype>

#include "../../config.hpp"

namespace MES {
namespace fmt {

    /**
     * @brief 占位符解析函数类型
     */
    using PlaceholderResolver = std::function<std::string()>;

    /**
     * @brief 注册自定义占位符
     * @param name 占位符名称（不含花括号，如 "MY_VAR"）
     * @param resolver 解析函数，返回占位符对应的字符串值
     *
     * 线程安全：内部使用互斥锁保护注册表。
     *
     * 示例：
     *   MES::fmt::register_placeholder("BUILD", []() { return "v1.2.3"; });
     *   print(MES::_inf, "版本: {BUILD}");  // → "版本: v1.2.3"
     */
    DSWY_API void register_placeholder(const std::string& name, PlaceholderResolver resolver);

    /**
     * @brief 获取所有已注册的占位符（只读引用）
     */
    DSWY_API const std::map<std::string, PlaceholderResolver>& get_placeholders();

    /**
     * @brief 替换字符串中的所有已注册内置占位符
     * @param input 包含 {PLACEHOLDER_NAME} 的字符串
     * @return 替换后的字符串（未识别的占位符保持原样）
     *
     * 先调用此函数完成阶段1，再调用 format() 完成阶段2。
     */
    DSWY_API std::string replace_placeholders(const std::string& input);

    /**
     * @brief 将单个参数转换为 std::string
     *
     * 支持类型：std::string, std::string_view, const char*, char*,
     *           bool, char, 所有算术类型，以及任何支持 operator<< 的类型。
     */
    template<typename T>
    std::string to_string_single(const T& value) {
        using Decayed = std::decay_t<T>;
        if constexpr (std::is_same_v<Decayed, std::string>) {
            return value;
        } else if constexpr (std::is_same_v<Decayed, std::string_view>) {
            return std::string(value);
        } else if constexpr (std::is_same_v<Decayed, const char*>) {
            return std::string(value);
        } else if constexpr (std::is_same_v<Decayed, char*>) {
            return std::string(value);
        } else if constexpr (std::is_same_v<Decayed, bool>) {
            return value ? "true" : "false";
        } else if constexpr (std::is_same_v<Decayed, char>) {
            return std::string(1, value);
        } else if constexpr (std::is_arithmetic_v<Decayed>) {
            return std::to_string(value);
        } else {
            std::ostringstream oss;
            oss << value;
            return oss.str();
        }
    }

    // ── 格式说明符支持 ──────────────────────────────────────────────

    /// 对齐方式
    enum class FormatAlign { Default, Left, Right, Center };

    /// 解析后的格式说明符
    struct FormatSpec {
        FormatAlign align = FormatAlign::Default;
        size_t width  = 0;
        int precision = -1;  // -1 表示未指定
        char type     = '\0';
    };

    /**
     * @brief 解析格式说明符字符串
     * @param spec 花括号内的说明符内容（不含 {: 和 }），如 ">3", ".4f", "5.2f"
     * @return 解析后的 FormatSpec 结构体
     *
     * 支持的语法（Python 格式说明符子集）：
     *   [[align]]width[.precision][type]
     *   align: '<' 左对齐 | '>' 右对齐 | '^' 居中对齐
     */
    inline FormatSpec parse_format_spec(const std::string& spec) {
        FormatSpec fs;
        size_t i = 0;

        // 对齐符
        if (i < spec.size()) {
            char c = spec[i];
            if (c == '<' || c == '>' || c == '^') {
                fs.align = (c == '<') ? FormatAlign::Left
                          : (c == '>') ? FormatAlign::Right
                                       : FormatAlign::Center;
                i++;
            }
        }

        // 宽度
        while (i < spec.size() && std::isdigit(static_cast<unsigned char>(spec[i]))) {
            fs.width = fs.width * 10 + static_cast<size_t>(spec[i] - '0');
            i++;
        }

        // 精度
        if (i < spec.size() && spec[i] == '.') {
            i++;
            fs.precision = 0;
            while (i < spec.size() && std::isdigit(static_cast<unsigned char>(spec[i]))) {
                fs.precision = fs.precision * 10 + (spec[i] - '0');
                i++;
            }
        }

        // 类型
        if (i < spec.size() && std::isalpha(static_cast<unsigned char>(spec[i]))) {
            fs.type = spec[i];
            i++;
        }

        return fs;
    }

    /**
     * @brief 按格式说明符格式化单个值
     * @param value 要格式化的值
     * @param spec  格式说明符字符串
     * @return 格式化后的字符串
     *
     * 支持的特性：
     *   - 浮点精度（std::fixed + setprecision）
     *   - 宽度与对齐（空格填充）
     *   - 默认对齐方式：数字右对齐，其他左对齐
     */
    template<typename T>
    std::string format_single(const T& value, const std::string& spec) {
        if (spec.empty()) {
            return to_string_single(value);
        }

        FormatSpec fs = parse_format_spec(spec);

        // ── 值 → 字符串 ──
        std::string result;
        if constexpr (std::is_floating_point_v<std::decay_t<T>>) {
            if (fs.precision >= 0) {
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(fs.precision) << value;
                result = oss.str();
            } else {
                result = to_string_single(value);
            }
        } else if constexpr (std::is_integral_v<std::decay_t<T>> &&
                              !std::is_same_v<std::decay_t<T>, bool>) {
            if (fs.precision >= 0) {
                // 整数指定精度时也使用 ostringstream
                std::ostringstream oss;
                oss << std::setprecision(fs.precision) << value;
                result = oss.str();
            } else {
                result = to_string_single(value);
            }
        } else {
            result = to_string_single(value);
        }

        // ── 宽度与对齐 ──
        if (fs.width > result.size()) {
            size_t pad = fs.width - result.size();

            // 数字默认右对齐，字符串默认左对齐
            if (fs.align == FormatAlign::Default) {
                fs.align = std::is_arithmetic_v<std::decay_t<T>>
                           ? FormatAlign::Right : FormatAlign::Left;
            }

            switch (fs.align) {
                case FormatAlign::Right:
                    result = std::string(pad, ' ') + result;
                    break;
                case FormatAlign::Left:
                    result = result + std::string(pad, ' ');
                    break;
                case FormatAlign::Center: {
                    size_t left = pad / 2;
                    size_t right = pad - left;
                    result = std::string(left, ' ') + result + std::string(right, ' ');
                    break;
                }
                default:
                    result = std::string(pad, ' ') + result;
                    break;
            }
        }

        return result;
    }

    /**
     * @brief 格式化字符串：无参数版本（基线终止条件）
     *
     * 若字符串中仍包含 {} 或 {:...}，返回带错误提示的字符串（安全降级，不崩溃不抛异常）。
     */
    inline std::string format(const std::string& fmt_str) {
        if (fmt_str.find("{}") != std::string::npos ||
            fmt_str.find("{:") != std::string::npos) {
            return fmt_str + " [MES::fmt::error] 格式字符串中占位符数量多于参数数量";
        }
        return fmt_str;
    }

    /**
     * @brief 格式化字符串：递归变参模板，按顺序替换 {} 和 {:<spec>} 为参数值
     *
     * @param fmt_str 包含 {} 或 {:spec} 占位符的格式字符串
     * @param first   当前要替换的参数
     * @param rest    剩余参数
     * @return 替换完成的字符串
     *
     * 同时支持：
     *   - {}          → 无格式替换（原有行为）
     *   - {:spec}     → 格式化替换（精度、宽度、对齐等，见 format_single）
     *
     * 安全降级规则：
     *   - 占位符多于参数 → 附加 "[MES::fmt::error]" 提示
     *   - 参数多于占位符 → 附加 "[MES::fmt::warning]" 提示
     */
    template<typename T, typename... Args>
    std::string format(const std::string& fmt_str, const T& first, const Args&... rest) {
        // 查找最早出现的占位符：{:<spec>} 优先于 {}（因为 {: 前缀与 {} 不重叠）
        size_t pos_spec = fmt_str.find("{:");
        size_t pos_plain = fmt_str.find("{}");

        if (pos_spec != std::string::npos &&
            (pos_plain == std::string::npos || pos_spec < pos_plain)) {
            // 处理 {:<spec>}
            size_t end = fmt_str.find('}', pos_spec + 2);
            if (end == std::string::npos) {
                return fmt_str + " [MES::fmt::error] 格式错误: 缺少 '}'";
            }
            std::string spec = fmt_str.substr(pos_spec + 2, end - pos_spec - 2);
            std::string before = fmt_str.substr(0, pos_spec);
            std::string after  = fmt_str.substr(end + 1);
            return before + format_single(first, spec) + format(after, rest...);
        }

        if (pos_plain != std::string::npos) {
            // 处理 {}
            std::string before = fmt_str.substr(0, pos_plain);
            std::string after  = fmt_str.substr(pos_plain + 2);
            return before + to_string_single(first) + format(after, rest...);
        }

        // 无任何占位符，但仍有参数剩余
        return fmt_str + " [MES::fmt::warning] 多余的参数被忽略";
    }

    /**
     * @brief 两阶段格式化：先替换内置占位符，再替换 {} 位置参数
     *
     * @param fmt_str 包含内置占位符和 {} 的格式字符串
     * @param args    要替换 {} 的参数列表
     * @return 完全格式化后的字符串
     */
    template<typename... Args>
    std::string format_with_placeholders(const std::string& fmt_str, const Args&... args) {
        std::string step1 = replace_placeholders(fmt_str);
        return format(step1, args...);
    }

} // namespace fmt
} // namespace MES
