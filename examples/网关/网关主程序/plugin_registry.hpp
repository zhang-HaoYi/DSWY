/**
 * @file plugin_registry.hpp
 * @brief T5 插件注册表：双目录 manifest 扫描 + 内存注册表 + 查询 JSON（C8/C10）
 *
 * 扫描目录（gateway_config::plugin_scan_dirs，顺序即优先级）：
 *   1) <exe>/插件/        —— 源目录（examples/网关/插件 经 POST_BUILD 复制而来）
 *   2) <exe>/web/plugins/ —— 网页体系运行时自维护区
 * **重名以先扫描到的目录为准（即 插件/）并告警**（C8）。
 *
 * manifest 字段：name / entry / role / mount / takeover / callback，另预留 auth
 * （值 "token" | "none"，本期不消费，仅原样透出）。
 *
 * 约束：
 *   - C8：扫描不到目录/manifest/entry 只告警，网关正常运行（不抛、不中断）；
 *   - 所有 fs 操作包 try/catch，异常绝不逃逸到库请求线程；
 *   - 路径 ↔ 文本只走 path_text.hpp（禁裸 .string()）。
 * C12：实现 TU 只包含 parser/json/json_value.h，不与 json_parser.h 同 TU。
 */
#pragma once

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

namespace gateway {

/// 单条插件 manifest（字段与方案 T5 一一对应）
struct plugin_manifest {
    std::string name;        ///< 插件名（重名判定的键）
    std::string entry;       ///< 入口文件（相对插件目录；原样记录）
    std::string role;        ///< "admin" / "user"（默认 user）
    std::string mount;       ///< 挂载点（前端/静态区路径，形如 /plugins/x/）
    std::string takeover;    ///< 接管网址前缀（形如 /tp/；空=不接管）
    std::string callback;    ///< 回调 URL（http://host:port/path）
    std::string auth = "none"; ///< 预留：token | none（本期不消费）
    std::string source_dir;  ///< 来源目录（UTF-8）
    bool entry_present = false; ///< entry 文件是否真实存在（缺失只告警）
};

/**
 * @brief 插件注册表（进程内单例，由 server.cpp 持有并注入路由）
 *
 * 线程安全：plugins_ 在扫描期写入、请求期只读，全部经 mutex_ 保护。
 */
class plugin_registry {
public:
    /**
     * @brief 扫描双目录，重建内存注册表
     * @param scan_dirs 扫描目录（UTF-8，顺序即优先级）
     * @return 告警条数（告警文本见 warnings()）
     *
     * C8：目录缺失/不可读/manifest 非法/entry 缺失一律只记告警，不抛异常。
     */
    std::size_t scan(const std::vector<std::string>& scan_dirs);

    /// 插件全量快照（按扫描顺序）
    std::vector<plugin_manifest> snapshot() const;

    /// 按请求路径找接管插件（最长前缀匹配）；未命中返回 nullptr
    bool find_by_takeover(const std::string& path, plugin_manifest& out) const;

    /// 扫描告警（调用方按角色选择输出通道：运行期 LOG_WARN）
    std::vector<std::string> warnings() const;

    /// 插件条数
    std::size_t size() const;

    /**
     * @brief 查询响应体（手工拼 JSON，不引入 JSON 头）
     * @param detailed true = admin 全量字段 + 管理地址；false = user 简版
     */
    std::string to_json(bool detailed) const;

private:
    mutable std::mutex mutex_;
    std::vector<plugin_manifest> plugins_;
    std::vector<std::string> warnings_;
};

} // namespace gateway
