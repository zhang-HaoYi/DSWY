/**
 * @file model_variants.h
 * @brief 魔搭仓库 .gguf 量化变体清单与下载集合收窄的纯逻辑（T10C 人工验收第 7 项）
 *
 * 统一口径：同一发布者/同一仓库里所有 .gguf 文件都是量化变体（Q4_K_M /
 * Q8_0 / F16 / 全量等），原始 path 与 size 一律保留，量化标签只用于展示。
 * 本头不碰网络、不碰 JSON，供后端 command_router 与前端搜索页共同复用。
 */
#pragma once

#include <algorithm>
#include <climits>
#include <cctype>
#include <string>
#include <vector>

#include "model_scope/model_scope_client.h"

namespace lingshu {

/// 一条量化变体（path/size 为魔搭文件清单原值）
struct ModelVariant {
    std::string path;    ///< 仓库内原始路径
    long long size = 0;  ///< 原始字节数（未知为 0）
    std::string quant;   ///< 解析出的量化标签（Q4_K_M / Q8_0 / F16 / 全量）
};

/// 仓库内路径是否为 .gguf（大小写不敏感）
inline bool is_gguf_path(const std::string& path) {
    if (path.size() < 5) {
        return false;
    }
    std::string tail = path.substr(path.size() - 5);
    for (char& c : tail) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return tail == ".gguf";
}

/// 仓库内路径安全性：拒绝绝对路径、反斜杠与 .. 段
inline bool is_safe_repo_path(const std::string& path) {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string::npos) {
        return false;
    }
    std::size_t pos = 0;
    while (pos < path.size()) {
        const std::size_t slash = path.find('/', pos);
        const std::string seg = path.substr(pos, slash == std::string::npos
                                                     ? std::string::npos
                                                     : slash - pos);
        if (seg == "..") {
            return false;
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return true;
}

namespace detail {

/// ASCII 大写化（UTF-8 中文字节原样保留）
inline std::string upper_ascii(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

/// 标签在文件名中须以非字母数字下划线为界，避免把 AQ4 误判成 Q4
inline bool contains_bounded_tag(const std::string& upper, const char* tag) {
    const std::string pattern(tag);
    std::size_t pos = upper.find(pattern);
    while (pos != std::string::npos) {
        const bool left_ok = pos == 0 ||
                             !(std::isalnum(static_cast<unsigned char>(upper[pos - 1])) ||
                               upper[pos - 1] == '_');
        const std::size_t end = pos + pattern.size();
        const bool right_ok =
            end == upper.size() ||
            !(std::isalnum(static_cast<unsigned char>(upper[end])) || upper[end] == '_');
        if (left_ok && right_ok) {
            return true;
        }
        pos = upper.find(pattern, pos + 1);
    }
    return false;
}

} // namespace detail

/**
 * @brief 从 .gguf 路径解析量化标签（长标签优先，避免 Q4_K_M 被 Q4 截断）
 *
 * 识别常见的 Q2/Q3/Q4/Q5/Q6/Q8 与 K 变体、IQ/TQ 系列、F16/BF16/F32 及中文
 * 全量字样；未带标签的文件归为全量。量化标签仅用于展示，不改变 path/size。
 */
inline std::string quant_tag_from_path(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    const std::string base = slash == std::string::npos
                                 ? path
                                 : path.substr(slash + 1);
    const std::string upper = detail::upper_ascii(base);
    if (base.find("全量") != std::string::npos) {
        return "全量";
    }
    static const char* const kTags[] = {
        "Q3_K_L", "Q3_K_M", "Q3_K_S", "Q4_K_M", "Q4_K_S", "Q5_K_M", "Q5_K_S",
        "Q2_K", "Q6_K", "Q4_0", "Q4_1", "Q5_0", "Q5_1", "Q8_0", "Q8_1",
        "IQ4_XS", "IQ4_NL", "IQ3_XS", "IQ3_M", "IQ3_S", "IQ2_XS", "IQ2_M",
        "IQ2_S", "IQ1_S", "TQ1_0", "TQ2_0",
        "BF16", "FP16", "F16", "FP32", "F32",
        "Q8", "Q6", "Q5", "Q4", "Q3", "Q2", "FULL"};
    for (const char* tag : kTags) {
        if (detail::contains_bounded_tag(upper, tag)) {
            return std::string(tag);
        }
    }
    return "全量";
}

/// 变体展示标签（全精度归为「全量 <精度>」，未标精度归为「全量」）
inline std::string variant_display_label(const std::string& quant) {
    if (quant == "F16" || quant == "FP16" || quant == "BF16" ||
        quant == "F32" || quant == "FP32") {
        return "全量 " + quant;
    }
    if (quant.empty()) {
        return "全量";
    }
    return quant;
}

/// 变体展示标签（按路径取量化标签）
inline std::string variant_display_label(const ModelVariant& variant) {
    return variant_display_label(variant.quant);
}

/**
 * @brief 从仓库文件清单筛出 .gguf 量化变体，按体积升序稳定排序
 *
 * 体积未知（<= 0）排在末尾，体积相同按路径字典序；path/size 原样保留。
 * 目录穿越或非法路径直接跳过。
 */
inline std::vector<ModelVariant> variants_from_files(
    const std::vector<RepoFile>& files) {
    std::vector<ModelVariant> out;
    for (const RepoFile& file : files) {
        if (!is_gguf_path(file.path) || !is_safe_repo_path(file.path)) {
            continue;
        }
        ModelVariant variant;
        variant.path = file.path;
        variant.size = file.size;
        variant.quant = quant_tag_from_path(file.path);
        out.push_back(std::move(variant));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ModelVariant& a, const ModelVariant& b) {
                         const long long sa = a.size > 0 ? a.size : LLONG_MAX;
                         const long long sb = b.size > 0 ? b.size : LLONG_MAX;
                         if (sa != sb) {
                             return sa < sb;
                         }
                         return a.path < b.path;
                     });
    return out;
}

/**
 * @brief 按指定变体路径把安装清单收窄到单个 .gguf 加根级元数据小文件
 *
 * @param install_files 已经过 filter_install_files 的安装清单
 * @param variant_path 指定变体的原始 path；空串表示不收窄（下载全部变体）
 * @param out_files 收窄后的下载集合（保持原清单顺序）
 * @param out_skipped 被收窄掉的 .gguf 路径（追加到既有 skipped 清单）
 * @param error 非法路径或仓库中不存在时写入人读原因
 * @return true 成功
 */
inline bool narrow_install_variant(const std::vector<RepoFile>& install_files,
                                   const std::string& variant_path,
                                   std::vector<RepoFile>& out_files,
                                   std::vector<std::string>& out_skipped,
                                   std::string& error) {
    out_files.clear();
    out_skipped.clear();
    error.clear();
    if (variant_path.empty()) {
        out_files = install_files;
        return true;
    }
    if (!is_gguf_path(variant_path) || !is_safe_repo_path(variant_path)) {
        error = "非法量化变体路径（须为仓库内 .gguf 文件）：" + variant_path;
        return false;
    }
    bool found = false;
    for (const RepoFile& file : install_files) {
        if (file.path == variant_path && is_gguf_path(file.path)) {
            found = true;
            break;
        }
    }
    if (!found) {
        error = "仓库中不存在指定的量化变体：" + variant_path;
        return false;
    }
    for (const RepoFile& file : install_files) {
        if (file.path == variant_path) {
            out_files.push_back(file);
        } else if (is_gguf_path(file.path)) {
            out_skipped.push_back(file.path);
        } else if (file.path.find('/') == std::string::npos &&
                   file.size <= 1024 * 1024) {
            // 根级元数据小文件照常随变体一起下载
            out_files.push_back(file);
        } else {
            out_skipped.push_back(file.path);
        }
    }
    return true;
}

/**
 * @brief 安装清单过滤、变体校验与 resolve 进度上报（顺序单点）
 *
 * 先按 filter_install_files 过滤，再按 variant_path 收窄；只有清单非空且
 * 变体合法并存在于仓库时才经 progress 发出 resolve 阶段进度。非法或仓库中
 * 不存在变体时返回 false 并写 error，绝不调用 progress（不写任务进度）。
 * @param files 入出参：仓库文件清单，成功后替换为最终下载集合
 * @param repo_id 仓库 id（resolve 进度的 source）
 * @param variant_path 指定变体路径，空串表示不收窄
 * @param progress 可选任务进度回调（仅在校验通过后调用一次）
 * @param skipped_files 出参：被过滤或收窄掉的路径（追加）
 * @param error 出参：失败人读原因
 * @return true 校验通过且已发出 resolve 进度
 */
inline bool prepare_install_files(
    std::vector<RepoFile>& files, const std::string& repo_id,
    const std::string& variant_path, const task::TaskProgressFn& progress,
    std::vector<std::string>& skipped_files, std::string& error) {
    skipped_files.clear();
    error.clear();
    files = filter_install_files(files, skipped_files);
    if (variant_path.empty() && files.empty()) {
        error = "魔搭仓库无 .gguf 模型文件可安装: " + repo_id;
        return false;
    }
    if (!variant_path.empty()) {
        std::vector<RepoFile> narrowed;
        std::vector<std::string> narrowed_skipped;
        if (!narrow_install_variant(files, variant_path, narrowed,
                                    narrowed_skipped, error)) {
            return false;
        }
        files = std::move(narrowed);
        skipped_files.insert(skipped_files.end(), narrowed_skipped.begin(),
                             narrowed_skipped.end());
    }
    if (progress) {
        task::TaskProgress update;
        update.has_download = true;
        update.download = make_model_download_progress(
            repo_id, "resolve", {}, -1, 0, "", -1, 0, false);
        progress(update);
    }
    return true;
}

} // namespace lingshu
