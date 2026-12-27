// result.hpp - 项目级统一错误处理类型（规范头）
//
// 位置：include/dswy/result.hpp；旧路径 include/mylib/result.hpp 为兼容转发头。
// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
//
// 功能：
// - 提供通用错误码枚举 dswy::error_code
// - 提供 result<T, E> 返回值包装模板（默认 E = error_code）
// - 替代模块内 bool / throw / 自定义 *result 的混乱现状
// - 兼容 C++20，不依赖 std::expected（C++23）或第三方库
//
// 使用约定：
// - 各模块可继续使用自己的领域错误枚举 E，通过 dswy::result<T, E> 返回
// - 默认使用 dswy::result<T> 即 dswy::result<T, dswy::error_code>
// - 错误枚举第一项必须为 success = 0，作为默认成功判断依据
// - 本头为 header-only 模板与内联实现，导出宏 DSWY_API 由 config.hpp 提供，
//   无需对模板或内联函数逐个修饰
// - 旧名 mylib::result / mylib::error_code 等由本文别名区提供，未迁移模块可继续使用

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与 dswy:: 规范类型；引入 config.hpp 与 DSWY_API）
// ==============================================================================

#include "../config.hpp"

#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace dswy {

// 通用错误码枚举
enum class error_code {
    success = 0,        // 成功，必须保持 0
    unknown,            // 未知错误
    invalid_argument,   // 无效参数
    null_pointer,       // 空指针
    not_found,          // 未找到
    already_exists,     // 已存在
    not_initialized,    // 未初始化
    out_of_range,       // 越界
    io_error,           // IO 错误
    parse_error,        // 解析错误
    serialization_error,// 序列化错误
    unsupported,        // 不支持
    unavailable,        // 不可用
    timeout,            // 超时
    cancelled,          // 已取消
    internal_error      // 内部错误
};

// error_code 的默认文字描述
inline std::string error_message(error_code e) {
    switch (e) {
        case error_code::success: return "成功";
        case error_code::invalid_argument: return "无效参数";
        case error_code::null_pointer: return "空指针";
        case error_code::not_found: return "未找到";
        case error_code::already_exists: return "已存在";
        case error_code::not_initialized: return "未初始化";
        case error_code::out_of_range: return "越界";
        case error_code::io_error: return "IO 错误";
        case error_code::parse_error: return "解析错误";
        case error_code::serialization_error: return "序列化错误";
        case error_code::unsupported: return "不支持";
        case error_code::unavailable: return "不可用";
        case error_code::timeout: return "超时";
        case error_code::cancelled: return "已取消";
        case error_code::internal_error: return "内部错误";
        case error_code::unknown:
        default: return "未知错误";
    }
}

// 通用回退：为自定义错误枚举提供基础描述
// 调用方可通过在同名命名空间重载 error_message(E) 来定制
// ADL 会优先找到模块级重载
inline std::string to_error_string(long long v) {
    return std::to_string(v);
}

template<typename E>
inline std::string error_message(E e) {
    static_assert(std::is_enum_v<E>, "error_message(E) 仅适用于枚举类型");
    return "错误码(" + to_error_string(static_cast<std::underlying_type_t<E>>(e)) + ")";
}

// 判断错误码是否表示成功（约定：枚举值 0 为成功）
template<typename E>
constexpr bool is_success(E e) noexcept {
    static_assert(std::is_enum_v<E>, "is_success 仅适用于枚举类型");
    return static_cast<std::underlying_type_t<E>>(e) == 0;
}

// result<T, E> - 统一返回值包装
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4068) // 未知的杂注"GCC"
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wchanges-meaning"
template<typename T, typename E = error_code>
class result {
public:
    using value_type = T;
    using error_type = E;

    result() : error_(static_cast<E>(0)) {}

    // 构造成功结果
    static result success(T value) {
        result r;
        r.value_ = std::move(value);
        r.error_ = static_cast<E>(0);
        return r;
    }

    // 构造失败结果
    static result failure(E err, std::string msg = "") {
        result r;
        r.error_ = err;
        r.message_ = std::move(msg);
        return r;
    }

    // 是否成功
    [[nodiscard]] bool ok() const noexcept { return is_success(error_); }
    [[nodiscard]] bool has_value() const noexcept { return value_.has_value(); }
    explicit operator bool() const noexcept { return ok(); }

    // 取值（失败时抛出 bad_optional_access，调用前请先检查 ok()）
    const T& value() const& { return value_.value(); }
    T& value() & { return value_.value(); }
    T&& value() && { return std::move(value_.value()); }

    // 取值或返回默认值
    const T& value_or(const T& default_val) const& {
        return value_.has_value() ? *value_ : default_val;
    }
    T value_or(T&& default_val) const& {
        return value_.has_value() ? *value_ : std::move(default_val);
    }

    // 错误信息访问
    [[nodiscard]] E error() const noexcept { return error_; }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }

    [[nodiscard]] std::string error_string() const {
        if (ok()) return "OK";
        if (!message_.empty()) return message_;
        return error_message(error_);
    }

private:
    E error_;
    std::optional<T> value_;
    std::string message_;
};

// result<void, E> - 无返回值的特化
template<typename E>
class result<void, E> {
public:
    using value_type = void;
    using error_type = E;

    result() : error_(static_cast<E>(0)) {}

    static result success() {
        result r;
        r.error_ = static_cast<E>(0);
        return r;
    }

    static result failure(E err, std::string msg = "") {
        result r;
        r.error_ = err;
        r.message_ = std::move(msg);
        return r;
    }

    [[nodiscard]] bool ok() const noexcept { return is_success(error_); }
    explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] E error() const noexcept { return error_; }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }

    [[nodiscard]] std::string error_string() const {
        if (ok()) return "OK";
        if (!message_.empty()) return message_;
        return error_message(error_);
    }

private:
    E error_;
    std::string message_;
};
#pragma GCC diagnostic pop
#ifdef _MSC_VER
#pragma warning(pop)
#endif

}  // namespace dswy

// ==============================================================================
// 变量别名向后兼容区（mylib:: 旧名逐位兼容；不用 namespace 别名以免与
// include/debug/env.hpp 等真实 namespace mylib 声明冲突）
// ==============================================================================

namespace mylib {
using dswy::error_code;
using dswy::error_message;
using dswy::is_success;
using dswy::to_error_string;
using dswy::result;
}  // namespace mylib

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

static_assert(static_cast<int>(dswy::error_code::success) == 0,
              "error_code::success 必须为 0");

#define DSWY_RESULT_LOADED 1
