/**
 * @file http_fetch.h
 * @brief 灵枢下载层：魔搭 HTTP 取回（方案 0.4 三层下载策略的落地入口）
 *
 * 三层策略（C13，库缺陷不修，规避全在本层）：
 *   1. 首选库 http_client::download 流式落盘（带 Content-Length 的响应）；
 *   2. 响应为 Transfer-Encoding: chunked（或无 Content-Length）时，应用侧解码：
 *      chunked_decode.h 的 ChunkedDecoder / dechunk_file（网关 dechunk_body 先例的
 *      灵枢独立实现），把库 download 原样落盘的分帧流还原为净荷；
 *   3. 完整性断言：Content-Length 路径断言落盘字节数相等；chunked 路径断言解码
 *      累计自洽且大于 0；不匹配或解码失败一律删除残文件并报错，绝不静默交付截断
 *      文件；魔搭给哈希字段时再按 sha256 复核。
 *
 * 已知库行为（网关实测与源码核对，本层按此规避）：
 *   - http_client::download 不跟随重定向（非 200/206 直接返回）；魔搭模型文件
 *     resolve 端点对 LFS 文件 302 到 CDN 签名 URL —— 本层在应用侧追重定向。
 *   - http_client::get/execute 对 chunked（无 Content-Length）响应只保留首个
 *     接收缓冲（4096 量级）的数据，超长 JSON（魔搭搜索/详情/文件清单均为
 *     chunked 且远超 4096B）会被静默截断 —— API JSON 统一走本层
 *     fetch_body（基于 network::http::http_connection 的自建请求通道，
 *     完整读取后再应用侧解码），不走库 get。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace lingshu {

/// 单文件下载字节进度回调：已收字节（重定向多跳累加）、总字节（未知 -1）、已跟随重定向次数
using DownloadBytesFn = std::function<void(long long bytes_received,
                                            long long bytes_total,
                                            int redirects)>;

/// 一次取回的统计（进入检查点与命令响应）
struct FetchStats {
    std::string final_url;      ///< 跟随重定向后的最终 URL
    int status_code = 0;        ///< 最终响应状态码
    bool chunked = false;       ///< 最终响应是否为 chunked
    bool has_content_length = false;
    long long content_length = -1;
    long long written_bytes = 0; ///< 落盘/解码净荷字节数
    int redirects = 0;           ///< 应用侧跟随的重定向次数
    bool hash_verified = false;  ///< 期望哈希非空且复核通过
};

/**
 * @brief 取回 URL 的完整响应体到内存（支持 GET/PUT，应用侧跟随重定向）
 *
 * 用途：魔搭 API JSON（搜索 PUT / 详情 GET / 文件清单 GET 均为 chunked 超长响应）。
 * Content-Length 路径精确读满；chunked 路径读到终止块后应用侧解码；
 * 两者皆无时读到连接关闭。响应体超过 max_body_bytes 视为异常终止。
 *
 * @param out_body 成功时写入净荷（chunked 已解码）
 * @param error 失败时写入人读原因；成功时清空
 * @return true 且 HTTP 状态码为 2xx 时 out_body 有效
 */
bool fetch_body(const std::string& url, const std::string& http_method,
                const std::string& request_body, long long max_body_bytes,
                std::string& out_body, FetchStats& stats, std::string& error);

/**
 * @brief 下载 URL 到文件（三层策略主入口）
 *
 * @param save_path 最终落盘路径（下载过程先写 .part / .dec 临时文件，成功后就位）
 * @param expected_sha256_hex 期望哈希（空 = 不验；大小写不敏感）
 * @param error 失败时写入人读原因；失败时任何残文件均已删除
 * @param on_progress 可选字节进度回调；重定向多跳间累加 bytes_received、total 取最后一跳；
 *                    chunked / 无 Content-Length 的 total 为 -1，chunked 解码后就位再回调
 *                    一次净荷字节数，使最终 bytes_received 与 stats.written_bytes 一致
 * @return true 下载完整且（若有期望值）哈希复核通过
 */
bool download_to_file(const std::string& url, const std::filesystem::path& save_path,
                      const std::string& expected_sha256_hex, FetchStats& stats,
                      std::string& error,
                      const DownloadBytesFn& on_progress = {});

} // namespace lingshu
