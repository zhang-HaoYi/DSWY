/**
 * @file search_cache.h
 * @brief --search 结果缓存的纯逻辑层（路径生成、命中判定、原子读写、force 绕过）
 *
 * 缓存目录统一在 %TEMP%/lingshu/search/<关键字>/ （小写 lingshu，约束 C2），
 * 目录内固定文件名 result.json。路径拼装走 config/path_text.h 的 u8 通道（约束 C4）。
 * 命中判定与读写与网络解耦，网络获取以可注入的 fetcher 传入，便于测试桩验证
 * 命中时 0 次网络请求。
 *
 * 约束 C1：本模块不碰网络、不碰前端协议，只做纯文件与 JSON 校验。
 * 约束 C8：落盘复用 file::write_bytes 的 atomic 选项，JSON 复用 parser::json::json_value。
 */

#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lingshu {

/// 搜索缓存结果：data 为已序列化的成功响应 JSON 文本（与后端 data 字段同形）
struct SearchCacheResult {
    bool from_cache = false;  ///< true 表示直接命中缓存，未调用 fetcher
    int code = 0;             ///< 0 成功；非 0 透传 fetcher 的错误码
    std::string data;         ///< 成功时的 data JSON 文本
    std::string error;        ///< 失败时的人读原因（来自 fetcher）
    std::string cache_error;  ///< 缓存写失败的非致命提示（不影响本次搜索成功）
};

/// 关键字 -> 安全目录名：替换路径分隔符与 Windows 保留字符，拒绝空/点目录
std::string search_cache_key(const std::string& keyword);

/// 缓存根目录：temp_root/lingshu/search（temp_root 可注入，默认取系统临时目录）
std::filesystem::path search_cache_root(
    const std::filesystem::path& temp_root = std::filesystem::temp_directory_path());

/// 单个关键字的缓存目录
std::filesystem::path search_cache_dir(
    const std::string& keyword,
    const std::filesystem::path& temp_root = std::filesystem::temp_directory_path());

/// 单个关键字的缓存文件（目录内固定 result.json）
std::filesystem::path search_cache_file_path(
    const std::string& keyword,
    const std::filesystem::path& temp_root = std::filesystem::temp_directory_path());

/// 读取并校验缓存：文件缺失、JSON 损坏、结构非对象一律按 miss 返回 false（不抛异常）
bool search_cache_read(const std::filesystem::path& path, std::string& out_data);

/// 原子写入缓存：目录不存在时创建，path_exists 视为成功；失败写入 error 并返回 false
bool search_cache_write(const std::filesystem::path& path, const std::string& data,
                        std::string& error);

/// 剥离参数末尾的 --force token（约定 token 经 args 协议透传）
bool search_cache_strip_force(std::vector<std::string>& args);

/**
 * @brief 带缓存的搜索编排（纯逻辑，不访问网络）
 * @param keyword 搜索关键字（llama 走 GitHub 分支，其余走魔搭分支）
 * @param force true 时绕过缓存、强制调用 fetcher 并回写
 * @param temp_root 临时根目录（测试可注入隔离目录）
 * @param fetcher 签名 int(std::string& out_data, std::string& out_error)，返回 0 成功
 * @return 命中缓存时 fetcher 调用次数为 0
 */
template <typename Fetcher>
SearchCacheResult search_cached(const std::string& keyword, bool force,
                                const std::filesystem::path& temp_root, Fetcher&& fetcher) {
    SearchCacheResult result;
    const std::filesystem::path path = search_cache_file_path(keyword, temp_root);
    if (!force) {
        std::string cached;
        if (search_cache_read(path, cached)) {
            result.from_cache = true;
            result.data = std::move(cached);
            return result;
        }
    }
    std::string fetch_error;
    result.code = fetcher(result.data, fetch_error);
    if (result.code != 0) {
        result.error = std::move(fetch_error);
        result.data.clear();
        return result;
    }
    // 缓存写失败不否定本次搜索结果，只留非致命提示供运行期日志使用
    search_cache_write(path, result.data, result.cache_error);
    return result;
}

} // namespace lingshu
