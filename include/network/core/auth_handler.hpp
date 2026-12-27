/**
 * @file auth_handler.hpp
 * @brief HTTP 鉴权处理器
 *
 * 提供可插拔的鉴权接口，支持 Basic 和 Bearer Token 认证方式
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "http_request.hpp"
#include <string>
#include <memory>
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
 * @brief 鉴权方式枚举
 */
enum class auth_type : uint8_t {
    none,       ///< 无鉴权
    basic,      ///< HTTP Basic 认证
    bearer,     ///< Bearer Token
    custom      ///< 自定义
};

/**
 * @brief 鉴权处理器基类
 */
class DSWY_API auth_handler {
public:
    virtual ~auth_handler() = default;

    /**
     * @brief 应用鉴权到请求
     * @param req 待鉴权的请求
     */
    virtual void apply(request& req) const = 0;

    /**
     * @brief 获取鉴权类型
     */
    virtual auth_type type() const = 0;

    /**
     * @brief 创建鉴权处理器的拷贝
     */
    virtual std::unique_ptr<auth_handler> clone() const = 0;
};

/**
 * @brief Basic 鉴权处理器
 */
class DSWY_API basic_auth : public auth_handler {
public:
    /**
     * @brief 构造函数
     * @param username 用户名
     * @param password 密码
     */
    basic_auth(const std::string& username, const std::string& password);

    void apply(request& req) const override;
    auth_type type() const override;
    std::unique_ptr<auth_handler> clone() const override;

    /**
     * @brief Base64 编码
     */
    static std::string base64_encode(const std::string& input);

private:
    std::string username_;
    std::string password_;
};

/**
 * @brief Bearer Token 鉴权处理器
 */
class DSWY_API bearer_auth : public auth_handler {
public:
    /**
     * @brief 构造函数
     * @param token Bearer Token
     */
    explicit bearer_auth(const std::string& token);

    void apply(request& req) const override;
    auth_type type() const override;
    std::unique_ptr<auth_handler> clone() const override;

private:
    std::string token_;
};

/**
 * @brief 自定义鉴权处理器（使用用户提供的回调）
 */
class DSWY_API custom_auth : public auth_handler {
public:
    /**
     * @brief 鉴权应用函数类型
     */
    using apply_fn = std::function<void(request& req)>;

    /**
     * @brief 构造函数
     * @param fn 自定义鉴权函数
     */
    explicit custom_auth(apply_fn fn);

    void apply(request& req) const override;
    auth_type type() const override;
    std::unique_ptr<auth_handler> clone() const override;

private:
    apply_fn fn_;
};

}