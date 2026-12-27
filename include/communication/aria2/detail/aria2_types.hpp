#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file aria2_types.hpp
 * @brief aria2 RPC 公共类型定义
 * @details 包含 rpc_response 等跨模块共享的类型
 */

#include <string>
#include <vector>
#include <optional>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace aria2_rpc {

/**
 * @brief 任务状态结构体
 * @details 包含下载任务的所有状态信息
 */
struct DSWY_API task_status {
    std::string gid;                ///< 全局唯一标识符
    std::string status;             ///< 任务状态（active/waiting/paused/error/complete/removed）
    uint64_t total_length = 0;      ///< 总大小（字节）
    uint64_t completed_length = 0;  ///< 已完成大小（字节）
    uint64_t download_speed = 0;    ///< 下载速度（字节/秒）
    uint64_t upload_speed = 0;      ///< 上传速度（仅 BT，字节/秒）
    int connections = 0;            ///< 当前连接数
    std::string error_code;         ///< 错误码
    std::string error_message;      ///< 错误信息
    
    std::vector<std::string> files; ///< 文件列表
    std::string dir;                ///< 保存目录
    std::string info_hash;          ///< BT 信息哈希
    
    /**
     * @brief 从 JSON 解析任务状态
     * @param json JSON 对象
     * @return 解析后的任务状态
     */
    static task_status parse_from_json(const nlohmann::json& json);
};

/**
 * @brief JSON-RPC 响应结构体
 * @details 封装 JSON-RPC 2.0 响应格式
 */
struct DSWY_API rpc_response {
    std::string jsonrpc = "2.0";    ///< JSON-RPC 版本
    std::optional<nlohmann::json> result;  ///< 结果数据
    std::optional<nlohmann::json> error;   ///< 错误信息
    std::optional<std::string> id;         ///< 请求 ID
    
    /**
     * @brief 从 JSON 解析响应
     * @param json JSON 对象
     * @return 解析后的响应
     */
    static rpc_response parse_from_json(const nlohmann::json& json);
    
    /// 是否有错误
    bool has_error() const;
    
    /// 获取错误消息
    std::string get_error_message() const;
};

} // namespace aria2_rpc
