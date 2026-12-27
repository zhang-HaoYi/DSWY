/**
 * @file git_types.hpp
 * @brief git 子模块公共基础类型
 * @details 仅包含配置、操作选项与进度回调类型，不引入进程、路径或执行细节。
 *          扩展点约定：后续新增 fetch/checkout/tag 等操作时只增字段与新方法，
 *          不改动既有 clone/pull 方法签名，调用方无需修改；选项结构字段只增不删不改语义。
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


#include <cstddef>
#include <functional>
#include <string>

namespace comm::git {

/**
 * @brief 命令输出进度回调类型
 * @details 参数为 git 子进程单块输出文本（stdout/stderr 均会逐块上报），
 *          空回调表示不上报；回调不得阻塞过久，且不受 max_output_bytes 截断影响。
 */
using GitProgressFn = std::function<void(const std::string&)>;

/**
 * @brief git 执行层配置
 * @details 所有字符串均按 UTF-8 解释（Windows 下由实现转换为宽字符路径）。
 */
struct GitConfig {
    std::string git_path;                 ///< git 可执行文件路径；空表示按「显式 > DSWY_GIT_PATH > PATH」解析
    int exec_timeout_ms = 120000;         ///< 单次 git 命令默认超时（毫秒，clone 大仓库需要较长预算）
    std::size_t max_output_bytes = 8 * 1024 * 1024;  ///< 单次命令输出上限（字节，默认 8 MiB）
};

/**
 * @brief clone 操作选项
 * @details 留扩展位：后续增字段（如深度、模板目录）不改变 clone() 的函数签名。
 */
struct CloneOptions {
    std::string branch;                   ///< 指定分支；空表示使用远端默认分支
    bool bare = false;                    ///< 是否克隆为裸仓库
    GitProgressFn on_progress;            ///< 输出进度回调；空表示不上报（供上层展示下载进度）
};

/**
 * @brief pull 操作选项
 * @details 留扩展位：后续增字段（如 rebase、子模块策略）不改变 pull() 的函数签名。
 */
struct PullOptions {
    bool ff_only = false;                 ///< 仅允许快进合并（git pull --ff-only）
    GitProgressFn on_progress;            ///< 输出进度回调；空表示不上报（供上层展示下载进度）
};

} // namespace comm::git
