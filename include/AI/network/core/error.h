// error.h - 统一错误处理类型
// 参照llama.cpp风格设计的result<T>错误处理模式
//
// 功能：
// - 定义network_error枚举（所有网络操作错误码）
// - 提供result<T>模板（带错误信息的返回值包装）
// - 替代异常抛出模式，确保API一致性

#pragma once

#include <string>
#include <optional>
#include <type_traits>

namespace AI {
namespace network {

// 网络错误码枚举
enum class network_error {
    success = 0,
    not_initialized,
    invalid_dimension,
    dimension_mismatch,
    invalid_argument,
    file_not_found,
    file_write_error,
    serialization_error,
    gpu_unavailable,
    gpu_error,
    numerical_error,    // NaN/Inf检测
    training_failed,
    inference_failed,
    unknown_error
};

// 获取错误码的文字描述
inline std::string network_error_message(network_error err) {
    switch (err) {
        case network_error::success:            return "操作成功";
        case network_error::not_initialized:    return "网络未初始化";
        case network_error::invalid_dimension:  return "无效维度";
        case network_error::dimension_mismatch: return "维度不匹配";
        case network_error::invalid_argument:   return "无效参数";
        case network_error::file_not_found:     return "文件不存在";
        case network_error::file_write_error:   return "文件写入失败";
        case network_error::serialization_error:return "序列化错误";
        case network_error::gpu_unavailable:    return "GPU不可用";
        case network_error::gpu_error:          return "GPU错误";
        case network_error::numerical_error:    return "数值错误（NaN/Inf）";
        case network_error::training_failed:    return "训练失败";
        case network_error::inference_failed:   return "推理失败";
        case network_error::unknown_error:      return "未知错误";
        default:                                return "未定义错误码";
    }
}

// result<T> — 统一返回值包装，参照llama.cpp模式
template<typename T>
struct result {
    network_error error = network_error::success;
    std::optional<T> value;
    std::string message;

    // 检查是否成功
    bool ok() const { return error == network_error::success; }
    explicit operator bool() const { return ok(); }

    // 获取值（调用前应检查ok()）
    const T& value() const {
        return this->value.value();
    }
    T& value() {
        return this->value.value();
    }

    // 获取值或默认值
    const T& value_or(const T& default_val) const {
        return value.has_value() ? *value : default_val;
    }

    // 创建成功结果
    static result success(T val) {
        return {network_error::success, std::move(val), ""};
    }

    // 创建失败结果
    static result failure(network_error err, std::string msg = "") {
        if (msg.empty()) {
            msg = network_error_message(err);
        }
        return {err, std::nullopt, std::move(msg)};
    }

    // 获取错误描述
    std::string error_string() const {
        if (ok()) return "OK";
        if (!message.empty()) return message;
        return network_error_message(error);
    }
};

// void特化（无返回值，仅表示成功/失败）
template<>
struct result<void> {
    network_error error = network_error::success;
    std::string message;

    bool ok() const { return error == network_error::success; }
    explicit operator bool() const { return ok(); }

    static result success() {
        return {network_error::success, ""};
    }

    static result failure(network_error err, std::string msg = "") {
        if (msg.empty()) {
            msg = network_error_message(err);
        }
        return {err, std::move(msg)};
    }

    std::string error_string() const {
        if (ok()) return "OK";
        if (!message.empty()) return message;
        return network_error_message(error);
    }
};

} // namespace network
} // namespace AI