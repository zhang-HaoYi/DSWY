// error.h - AI/network 模块错误处理类型
//
// 功能：
// - 定义 network_error 枚举（AI/network 模块领域错误码）
// - 提供模块级 result<T> 别名，底层统一使用 mylib::result<T, E>
// - 保持向后兼容：旧代码中的 AI::network::result<T> 仍可继续使用

#pragma once

#include "mylib/result.hpp"
#include <string>

namespace AI {
namespace network {

// ==============================================================================
// 网络错误码枚举（领域特定）
// 注意：success 必须保持为 0，以兼容 mylib::is_success 判断
// ==============================================================================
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
    numerical_error,    // NaN/Inf 检测
    out_of_range,       // 索引/范围越界
    training_failed,
    inference_failed,
    unknown_error
};

// network_error 的文字描述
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
        case network_error::out_of_range:       return "索引越界";
        case network_error::training_failed:    return "训练失败";
        case network_error::inference_failed:   return "推理失败";
        case network_error::unknown_error:      return "未知错误";
        default:                                return "未定义错误码";
    }
}

// 让 mylib::error_message 能通过 ADL 找到 network_error 的描述
inline std::string error_message(network_error err) {
    return network_error_message(err);
}

// ==============================================================================
// 模块级 result 别名
// 统一到底层 mylib::result<T, E>，便于后续全项目规范迁移
// ==============================================================================
template<typename T>
using result = mylib::result<T, network_error>;

} // namespace network
} // namespace AI
