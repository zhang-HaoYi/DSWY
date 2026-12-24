/**
 * @file readme_cache.h
 * @brief 搜索详情 README 双级缓存的纯逻辑层（T5，方案约束 C6 防风控）
 *
 * 取用顺序（方案 T5 口径）：
 *   1. 持久层 exe_dir/config/model/<owner>/<name>/README.md（T1 已提供路径能力，
 *      本层负责读取与网络结果回写）
 *   2. 临时层 temp_root/lingshu/readme/<键>.md（键规则复用 search_cache_key，
 *      与 %TEMP%/lingshu/search 同根纪律）
 *   3. 网络抓取（fetcher 注入，本层不碰网络），成功后回写上述两级缓存
 *
 * 命中任一缓存层时 fetcher 调用次数为 0（二次打开同一模型详情无网络请求）。
 * llama 字面量分支无 readme（其数据服务设置页版本信息），readme_supported
 * 判定为不可用，resolve 直接返回且不调用 fetcher。
 *
 * 约束：本模块不碰网络、不做 JSON 解析，只做纯文件读写与层级判定，便于测试
 * 以注入的 fetcher 桩验证 0 次网络请求。
 */
#pragma once

#include <filesystem>
#include <string>
#include <utility>

namespace lingshu {

/// README 取用层级（none = 不可用或失败）
enum class ReadmeLayer {
    none,         ///< 未取到
    persistent,   ///< 命中持久层（config/model/.../README.md）
    temp,         ///< 命中临时层（%TEMP%/lingshu/readme）
    network       ///< 网络抓取并已回写两级缓存
};

/// 某模型是否有 readme 可取（字面量 llama 分支无 readme，返回 false）
bool readme_supported(const std::string& model_name);

/// 临时 readme 缓存根：temp_root/lingshu/readme（小写 lingshu，与搜索缓存同纪律）
std::filesystem::path readme_cache_root(const std::filesystem::path& temp_root);

/// 临时 readme 缓存文件：根目录 / <search_cache_key(模型名)>.md
std::filesystem::path readme_cache_file(
    const std::string& model_name,
    const std::filesystem::path& temp_root = std::filesystem::temp_directory_path());

/// 持久 readme 文件：exe_dir/config/model/<owner>/<name>/README.md（畸形模型名返回空路径）
std::filesystem::path readme_persistent_file(const std::filesystem::path& exe_dir,
                                             const std::string& model_name);

/// 一次 readme 取用的结果
struct ReadmeResolveResult {
    bool ok = false;                  ///< 是否拿到可用正文
    ReadmeLayer layer = ReadmeLayer::none;  ///< 命中的层级
    std::string content;              ///< README 正文（UTF-8）
    std::string error;                ///< 失败时的人读原因
    std::string cache_error;          ///< 缓存回写失败的非致命提示
};

/// 读文本文件（缺失、目录、不可读一律 false，不抛异常）
bool readme_read_file(const std::filesystem::path& path, std::string& out);

/// 写文本文件（目录不存在时创建，原子写；失败把人读原因写入 error）
bool readme_write_file(const std::filesystem::path& path, const std::string& content,
                       std::string& error);

/**
 * @brief 带双级缓存的 readme 取用编排（纯逻辑，网络经 fetcher 注入）
 * @param model_name 模型名（两级 owner/name 或裸名；字面量 llama 判不可用）
 * @param exe_dir exe 所在目录（持久层的根）
 * @param temp_root 临时根目录（测试注入隔离目录）
 * @param fetcher 签名 int(std::string& out_content, std::string& out_error)，0 成功
 * @return 命中任一缓存层时 fetcher 调用次数为 0；网络成功回写两级缓存
 */
template <typename Fetcher>
ReadmeResolveResult readme_resolved(const std::string& model_name,
                                    const std::filesystem::path& exe_dir,
                                    const std::filesystem::path& temp_root,
                                    Fetcher&& fetcher) {
    ReadmeResolveResult result;
    if (model_name.empty()) {
        result.error = "模型名为空，无法定位 readme";
        return result;
    }
    if (!readme_supported(model_name)) {
        result.error = "llama 分支不提供 readme（版本信息见设置页）";
        return result;
    }
    const std::filesystem::path persistent = readme_persistent_file(exe_dir, model_name);
    if (persistent.empty()) {
        result.error = "模型名非法，无法定位 readme 目录";
        return result;
    }
    if (readme_read_file(persistent, result.content)) {
        result.ok = true;
        result.layer = ReadmeLayer::persistent;
        return result;
    }
    const std::filesystem::path temp = readme_cache_file(model_name, temp_root);
    if (readme_read_file(temp, result.content)) {
        result.ok = true;
        result.layer = ReadmeLayer::temp;
        return result;
    }
    std::string fetch_error;
    if (fetcher(result.content, fetch_error) != 0 || result.content.empty()) {
        result.error = fetch_error.empty() ? "readme 获取失败" : fetch_error;
        result.content.clear();
        return result;
    }
    // 网络结果回写两级缓存：任一层失败只记非致命提示，不影响本次取用
    std::string write_error;
    if (!readme_write_file(temp, result.content, write_error)) {
        result.cache_error = write_error;
    }
    std::string persist_error;
    if (!readme_write_file(persistent, result.content, persist_error)) {
        if (result.cache_error.empty()) {
            result.cache_error = persist_error;
        } else {
            result.cache_error += "; " + persist_error;
        }
    }
    result.ok = true;
    result.layer = ReadmeLayer::network;
    return result;
}

} // namespace lingshu
