/**
 * @file gateway_config.hpp
 * @brief gateway.json 配置结构与加载（T3-T5 消费面）
 *
 * 规则：
 *   - 文件存在则读，不存在则全用默认值且不强制生成（记录一行提示即可）；
 *   - CLI 字段覆盖文件（--port 在 main.cpp 处理）；
 *   - 未知字段忽略并告警；类型错误告警回默认。
 * C12：实现 TU 只包含 parser/json/json_value.h，禁止与 json_parser.h 同 TU。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gateway {

/// 网关配置（gateway.json 全量字段；路径默认值相对 exe 目录解析）
struct gateway_config {
    uint16_t port = 8080;                      ///< 监听端口
    std::string web_root;                      ///< 静态网页根（默认 <exe>/web）
    std::string ledger_path;                   ///< token 台账 JSON（默认 <exe>/gateway_ledger.json）
    std::string audit_path;                    ///< 审计 JSONL（默认 <exe>/gateway_audit.jsonl）
    std::vector<std::string> plugin_scan_dirs; ///< 插件扫描目录（默认 插件、web/plugins，相对 exe 目录）
    int rate_limit_per_minute = 120;           ///< 每 token 每分钟限流配额
    int token_ttl_seconds = 604800;            ///< token 有效期秒数（默认 7 天）
    bool allow_register = true;                ///< 是否开放注册
    bool admin_bootstrap = true;               ///< 首启无 admin 时是否自动签发

    bool config_loaded = false;                ///< gateway.json 是否被成功读取
    std::vector<std::string> warnings;         ///< 配置提示/告警（调用方按角色选择输出通道）
};

/**
 * @brief 加载 <dir>/gateway.json
 * @param dir 程序所在目录（exe 目录）
 * @return 配置 + 提示/告警列表；文件缺失或非法时回退默认值
 */
gateway_config load_gateway_config(const std::filesystem::path& dir);

} // namespace gateway
