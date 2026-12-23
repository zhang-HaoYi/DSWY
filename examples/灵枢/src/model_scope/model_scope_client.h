/**
 * @file model_scope_client.h
 * @brief 魔搭（ModelScope）免鉴权公开 API 客户端（T5，方案 0.1 #6/#7/#8 模型部分）
 *
 * 实测口径（2026-12-03，样例存 T5 检查点）：
 *   - 搜索：PUT /api/v1/dolphin/models，体为 JSON（Name/PageSize/PageNumber/SortBy），
 *     免鉴权；结果在 Data.Model.Models[]，总数在 Data.Model.TotalCount。
 *   - 详情：GET /api/v1/models/{namespace}/{name}，免鉴权；字段在 Data。
 *   - 文件清单：GET /api/v1/models/{namespace}/{name}/repo/files?Revision=master&Root=，
 *     免鉴权；条目在 Data.Files[]（Path/Size/Sha256/Type，Type=blob|tree，目录递归查 Root）。
 *   - 文件下载：GET /models/{namespace}/{name}/resolve/master/{file_path}，免鉴权；
 *     小文件直出 200 + Content-Length，LFS 文件 302 到 CDN 签名 URL（匿名可用）。
 *   - 三个 API 响应均为 Transfer-Encoding: chunked 且体量远超库 get 的首缓冲
 *     （4096 量级），统一走 http_fetch.h 的 fetch_body 应用侧读满后解码。
 *
 * C10：JSON 细节只在实现 TU；本头不包含 parser/json 头。
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "model_scope/http_fetch.h"
#include "task/task_registry.h"

namespace lingshu {

/// 搜索结果条目
struct ModelSummary {
    std::string id;             ///< 命名空间/名称（如 Qwen/Qwen2.5-0.5B-Instruct）
    std::string path;           ///< 命名空间
    std::string name;           ///< 模型名
    std::string chinese_name;   ///< 中文名（可为空）
    long long downloads = 0;    ///< 累计下载次数
    std::string license;        ///< 许可证
    long long storage_size = 0; ///< 存储大小（字节；搜索响应缺此字段时为 0）
};

/// 仓库文件条目（文件清单 Type=blob 的项）
struct RepoFile {
    std::string path;           ///< 仓库内路径
    long long size = 0;         ///< 字节数
    std::string sha256;         ///< 魔搭给的哈希（可能为空）
};

/// 远端详情（show 命令的远端部分）
struct RemoteDetail {
    std::string id;             ///< 命名空间/名称
    std::string chinese_name;
    std::string license;
    long long downloads = 0;
    long long storage_size = 0;
    std::string description;    ///< 简介（过长时截断）
};

class ModelScopeClient {
public:
    ModelScopeClient();

    /**
     * @brief 按关键字搜索模型（免鉴权 PUT 搜索接口）
     * @param keyword 关键字
     * @param page_size 单页条数（上限 50）
     * @param out 结果列表（按魔搭返回顺序）
     * @param total_count 搜索命中总数
     * @param error 失败时写入人读原因
     * @return true 成功
     */
    bool search(const std::string& keyword, int page_size, std::vector<ModelSummary>& out,
                long long& total_count, std::string& error);

    /**
     * @brief 拉取仓库完整文件清单（目录递归；深度上限 8、文件数上限 4096）
     * @param repo_id 命名空间/名称
     * @param error 失败时写入人读原因
     * @return true 成功
     */
    bool list_repo_files(const std::string& repo_id, std::vector<RepoFile>& out,
                         std::string& error);

    /**
     * @brief 拉取远端详情
     * @param error 失败时写入人读原因
     * @return true 成功
     */
    bool fetch_detail(const std::string& repo_id, RemoteDetail& out, std::string& error);

    /**
     * @brief 仓库 id -> 安装目录相对路径（T9 两层口径，推翻旧单层下划线口径）
     *
     * 发布者/模型 与 LM Studio 落盘同构：org/name -> org/name（保持一层发布者
     * 目录 + 一层模型目录）。裸名（无斜杠）回退单层目录名（直接用原名）。
     * 禁止 "." ".." 与空，防路径穿越。
     * @return 相对路径的 UTF-8 形态（以 / 分隔）；非法输入返回空串
     */
    static std::string model_dir_name(const std::string& repo_id);

    /**
     * @brief 解析安装目录（config models_dir 相对路径已由 load_config 按 exe 目录
     *        解析为绝对路径，本函数在其下拼两层 发布者/模型 目录并校验合法性）
     * @param models_dir_utf8 已解析的模型根目录（UTF-8）
     * @param out_dir_utf8 成功时写入安装目录（UTF-8）
     * @return false 表示 repo_id 非法（错误经 error 说明）
     */
    static bool resolve_install_dir(const std::string& models_dir_utf8,
                                    const std::string& repo_id,
                                    std::string& out_dir_utf8, std::string& error);

    /// repo_id 形态：不含斜杠视为裸名，需搜索取首条补全命名空间
    static bool is_full_repo_id(const std::string& repo_id);

    /**
     * @brief 模型文件下载 URL（resolve 端点；LFS 由下载层应用侧追 302 到 CDN）
     */
    static std::string download_file_url(const std::string& repo_id,
                                         const std::string& file_path);

    /// 路径段百分号编码（保留斜杠；下载 URL 与查询参数拼接用）
    static std::string encode_path_segment(const std::string& segment);

    /**
     * @brief 单文件下载并透传字节进度回调（http_fetch 三层策略入口）
     * @param url 文件下载 URL
     * @param save_path 最终落盘路径
     * @param expected_sha256_hex 期望哈希（空 = 不验）
     * @param stats 取回统计（重定向次数、分帧标志、落盘字节、哈希复核标志）
     * @param error 失败时写入人读原因
     * @param on_progress 可选字节进度回调（默认空，既有调用不变）
     * @return true 下载完整且哈希复核通过
     */
    static bool download_to_file(const std::string& url,
                                 const std::filesystem::path& save_path,
                                 const std::string& expected_sha256_hex,
                                 FetchStats& stats, std::string& error,
                                 const DownloadBytesFn& on_progress = {});

private:
    int read_timeout_ms_;  ///< 请求读取超时（毫秒）

    bool request_json(const std::string& http_method, const std::string& url,
                      const std::string& body, std::string& response_text,
                      std::string& error);
};

// ==================== 响应解析纯函数（供单测以录制样例覆盖） ====================

/// 解析搜索响应（Data.Model.Models[] + Data.Model.TotalCount）；非 200 或结构非法返回 false
bool parse_search_response(const std::string& text, std::vector<ModelSummary>& out,
                           long long& total_count);

/// 解析单层文件清单响应（Data.Files[] 中 blob 项入列表，目录项路径入 out_dirs）
bool parse_files_response(const std::string& text, std::vector<RepoFile>& out_files,
                          std::vector<std::string>& out_dirs);

/// 安装清单过滤口径（质量轮挂账项：全仓库下载体积失控）：
///   - .gguf 文件全要（模型本体，含全部量化变体；未来支持指定量化再收窄）；
///   - 仓库根级（路径不含斜杠）且体积不超过 1MB 的元数据小文件（config.json /
///     README.md / LICENSE / tokenizer 配置等 manifest）也要；
///   - 其余一律跳过：非根目录的重复 LICENSE、无关 md、各变体目录里的杂项等。
/// 1MB 阈值理由：正常元数据均在百 KB 内，阈值仅作保护性上限。
/// 过滤后清单入返回值，被跳过路径入 skipped。
std::vector<RepoFile> filter_install_files(const std::vector<RepoFile>& files,
                                           std::vector<std::string>& skipped);

/// 解析详情响应（Data 下的核心字段）；非 200 或结构非法返回 false
bool parse_detail_response(const std::string& text, RemoteDetail& out);

/**
 * @brief 按安装清单与当前文件进度汇总一条 task.download 快照（resolve|fetch|verify）
 *
 * bytes_total 取 RepoFile.size 汇总（全为 0 或空清单记 -1）；
 * bytes_received 为 completed_bytes 与当前文件已收字节之和（当前未知传 -1）；
 * 总量未知或已收未知时 percent=-1，否则按 0..100 钳制；files_done 在 0..files_total 内钳制。
 */
task::DownloadProgress make_model_download_progress(
    const std::string& repo_id, const std::string& phase,
    const std::vector<RepoFile>& files, long long files_done,
    long long completed_bytes, const std::string& current_file,
    long long current_bytes_received, int redirects, bool hash_verified);

} // namespace lingshu
