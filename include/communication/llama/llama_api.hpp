/**
 * @file llama_api.hpp
 * @brief llama-server HTTP 接口薄封装
 * @details health 探活 / 就绪轮询 / props 状态查询 / completion 推理，
 *          外加 get/post 两个通用扩展点：后续新增端点只加方法，不动调用方。
 *          传输层经 HttpTransport 注入，缺省使用内置 socket 传输。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "llama_error.hpp"
#include "llama_transport.hpp"
#include "llama_types.hpp"
#include <cstdint>
#include <memory>
#include <string>

namespace comm::llama {

/**
 * @brief 单个 llama-server 端点的 HTTP 客户端
 * @details 薄封装：不持有进程、不管理生命周期，只对 host:port 发请求。
 *          非线程安全（每个线程各自构造实例即可）。
 */
class DSWY_API LlamaApi {
public:
    /// 使用默认传输（内置 socket 客户端）
    LlamaApi(std::string host, std::uint16_t port);

    /// 注入传输（测试 mock 或自定义实现；传空等价于默认传输）
    LlamaApi(std::string host, std::uint16_t port, std::shared_ptr<HttpTransport> transport);

    const std::string& host() const noexcept { return host_; }
    std::uint16_t port() const noexcept { return port_; }

    /// 基址（http://host:port，诊断与日志用）
    std::string base_url() const;

    /**
     * @brief GET /health
     * @details 任何 HTTP 响应都返回成功（503 = 未就绪，ready 为 false）；
     *          只有传输层失败才是 llama_result 错误。
     */
    llama_result<HealthReport> health();

    /**
     * @brief 轮询 /health 直到就绪或超时
     * @param timeout_ms 总超时（必须为正）
     * @param interval_ms 轮询间隔（必须为正）
     * @return 就绪返回最后一次 HealthReport；超时返回 timeout（附最后一次状态）
     * @details 传输错误按「尚未就绪」重试，直到超时。
     */
    llama_result<HealthReport> wait_ready(int timeout_ms, int interval_ms = 100);

    /// GET /props（llama-server 模型/运行状态信息，原样 JSON）
    llama_result<std::string> props_json();

    /// POST /completion 推理（结构化请求/响应，见 CompletionRequest）
    llama_result<CompletionResponse> complete(const CompletionRequest& request);

    /**
     * @brief 通用 GET 扩展点
     * @return 原始 HttpResponse（含非 2xx，由调用方判定 ok()）
     */
    llama_result<HttpResponse> get(const std::string& path);

    /**
     * @brief 通用 POST 扩展点
     * @param path 以 / 开头的请求路径
     * @param body 请求体
     * @param content_type 请求体类型；空且 body 为空时不发 Content-Type
     */
    llama_result<HttpResponse> post(const std::string& path,
                                    const std::string& body,
                                    const std::string& content_type = "application/json");

private:
    std::string host_;
    std::uint16_t port_;
    std::shared_ptr<HttpTransport> transport_;
};

} // namespace comm::llama
