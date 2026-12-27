/**
 * @file redirect_handler.hpp
 * @brief HTTP 重定向处理器
 *
 * 跟踪重定向链路，支持可配置的最大跟随次数
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "http_request.hpp"
#include "http_response.hpp"
#include <vector>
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
 * @brief 重定向链路中的一条记录
 */
struct DSWY_API redirect_entry {
    int status_code;            ///< 重定向状态码
    std::string location;       ///< 重定向目标 URL
    headers_type headers;       ///< 重定向响应的头部
};

/**
 * @brief 重定向处理器
 */
class DSWY_API redirect_handler {
public:
    /**
     * @brief 构造函数
     * @param max_redirects 最大跟随次数，0 表示不跟随
     */
    explicit redirect_handler(uint32_t max_redirects = 0);

    /**
     * @brief 检查是否应该跟随重定向
     * @param resp 当前响应
     * @return true 表示应该跟随
     */
    bool should_follow(const response& resp) const;

    /**
     * @brief 记录一次重定向
     * @param resp 重定向响应
     * @param next_url 重定向目标 URL
     */
    void record(const response& resp, const std::string& next_url);

    /**
     * @brief 构建重定向请求
     * @param original 原始请求
     * @param resp 重定向响应
     * @return 用于下一个跳转的请求
     */
    request build_redirect_request(const request& original, const response& resp) const;

    /**
     * @brief 获取重定向链路
     */
    const std::vector<redirect_entry>& chain() const;

    /**
     * @brief 获取已发生的重定向次数
     */
    uint32_t count() const;

    /**
     * @brief 检查是否已达到最大重定向次数
     */
    bool is_limit_reached() const;

    /**
     * @brief 重置状态
     */
    void reset();

    /**
     * @brief 获取最大跟随次数
     */
    uint32_t max_redirects() const;

    /**
     * @brief 设置最大跟随次数
     */
    void set_max_redirects(uint32_t max);

private:
    uint32_t max_redirects_;
    uint32_t count_ = 0;
    std::vector<redirect_entry> chain_;
};

}