/**
 * @file url_parser.hpp
 * @brief URL 解析器
 *
 * 解析 URL 字符串为结构化组件，支持 scheme、host、port、path、query、fragment
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <string>
#include <map>
#include <cstdint>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


namespace network::http {

/**
 * @brief URL 结构体
 */
struct DSWY_API url {
    std::string scheme;     ///< 协议（http、https）
    std::string host;       ///< 主机名
    uint16_t port = 0;      ///< 端口号（0 表示使用默认端口）
    std::string path;       ///< 路径
    std::string query;      ///< 原始查询字符串
    std::string fragment;   ///< 片段标识
    std::string user_info;  ///< 用户信息（user:password）

    /**
     * @brief 解析 URL 字符串
     * @param url_str URL 字符串
     * @return 是否解析成功
     */
    bool parse(const std::string& url_str);

    /**
     * @brief 序列化为 URL 字符串
     * @return 完整 URL 字符串
     */
    std::string to_string() const;

    /**
     * @brief 获取默认端口
     * @return 默认端口号
     */
    uint16_t default_port() const;

    /**
     * @brief 获取带端口的主机字符串（host:port）
     * @return 主机字符串
     */
    std::string host_with_port() const;

    /**
     * @brief 检查是否为 HTTPS
     */
    bool is_https() const;

    /**
     * @brief 解析查询参数
     * @return 查询参数映射
     */
    std::map<std::string, std::string, std::less<>> parse_query() const;

    /**
     * @brief URL 编码
     * @param str 待编码字符串
     * @return 编码后字符串
     */
    static std::string encode(const std::string& str);

    /**
     * @brief URL 解码
     * @param str 待解码字符串
     * @return 解码后字符串
     */
    static std::string decode(const std::string& str);

    /**
     * @brief 构建查询字符串
     * @param params 参数映射
     * @return 查询字符串（不含 '?'）
     */
    static std::string build_query(const std::map<std::string, std::string>& params);
};

}