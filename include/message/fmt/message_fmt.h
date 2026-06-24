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
    void register_placeholder(const std::string& name, PlaceholderResolver resolver);

    /**
     * @brief 获取所有已注册的占位符（只读引用）
     */
    const std::map<std::string, PlaceholderResolver>& get_placeholders();

    /**
     * @brief 替换字符串中的所有已注册内置占位符
     * @param input 包含 {PLACEHOLDER_NAME} 的字符串
     * @return 替换后的字符串（未识别的占位符保持原样）
     *
     * 先调用此函数完成阶段1，再调用 format() 完成阶段2。
     */
    std::string replace_placeholders(const std::string& input);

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

    /**
     * @brief 格式化字符串：无参数版本（基线终止条件）
     *
     * 若字符串中仍包含 {}，返回带错误提示的字符串（安全降级，不崩溃不抛异常）。
     */
    inline std::string format(const std::string& fmt_str) {
        if (fmt_str.find("{}") != std::string::npos) {
            return fmt_str + " [MES::fmt::error] 格式字符串中'{}'数量多于参数数量";
        }
        return fmt_str;
    }

    /**
     * @brief 格式化字符串：递归变参模板，按顺序替换 {} 为参数值
     *
     * @param fmt_str 包含 {} 占位符的格式字符串
     * @param first   当前要替换的参数
     * @param rest    剩余参数
     * @return 替换完成的字符串
     *
     * 安全降级规则：
     *   - {} 多于参数 → 附加 "[MES::fmt::error]" 提示
     *   - 参数多于 {} → 附加 "[MES::fmt::warning]" 提示
     */
    template<typename T, typename... Args>
    std::string format(const std::string& fmt_str, const T& first, const Args&... rest) {
        size_t pos = fmt_str.find("{}");
        if (pos == std::string::npos) {
            return fmt_str + " [MES::fmt::warning] 多余的参数被忽略";
        }
        std::string before = fmt_str.substr(0, pos);
        std::string after = fmt_str.substr(pos + 2);
        return before + to_string_single(first) + format(after, rest...);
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
