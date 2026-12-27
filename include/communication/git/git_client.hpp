/**
 * @file git_client.hpp
 * @brief git 客户端门面（git 路径解析、clone、pull、版本查询）
 * @details comm 反哺模块的上层入口：以 git CLI 为唯一传输手段，全部经 argv 数组
 *          启动子进程，不经文本 shell、不拼接命令行。
 *
 * 能力边界（本阶段只做 clone/pull 子集）：
 * - 已实现：clone（克隆到调用方给定目录）、pull（更新已克隆工作区）、
 *   version（诊断用 git --version）；
 * - 明确不做：fetch/checkout/tag/branch 管理、远端网络重试、凭据管理；
 * - 扩展点：新操作以「同客户端新增方法 + 同名 options 结构增字段」方式落地，
 *   既有 clone/pull 签名不变，调用方无需修改；选项结构的字段只增不删不改语义；
 *   进度上报经 CloneOptions::on_progress / PullOptions::on_progress 逐块回调输出。
 *
 * 路径约定：克隆目标目录由调用方传入（上层按 %TEMP%/lingshu/<git名称> 约定拼路径），
 * 模块本身不硬编码任何目标目录。
 *
 * 执行层（detail）：CommandRunner 抽象 + ProcessRunner（comm::ProcessPipe），
 * argv 构造在 detail::make_*_argv，错误统一为 GitError + GitResult<T>。
 * 无 git 环境下可注入 mock 执行器（依赖注入），公共 API 不变。
 *
 * 公共头约束：不包含进程管道/线程池等实现细节头；无虚函数（PIMPL）。
 *
 * 典型用法：
 * @code
 *   comm::git::GitClient client;
 *   auto cloned = client.clone("https://github.com/ggml-org/llama.cpp",
 *                              "C:/Users/me/AppData/Local/Temp/lingshu/llama.cpp");
 *   if (!cloned.ok()) {
 *       return 1;  // cloned.error_string() 给出中文原因
 *   }
 *   client.pull("C:/Users/me/AppData/Local/Temp/lingshu/llama.cpp");
 * @endcode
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


#include "git_error.hpp"
#include "git_types.hpp"

#include <memory>
#include <string>

namespace comm::git {

namespace detail {
class CommandRunner;
}

/**
 * @brief git 客户端（PIMPL，不可拷贝、可移动）
 * @details git 路径解析优先级：GitConfig::git_path > DSWY_GIT_PATH > PATH。
 */
class DSWY_API GitClient {
public:
    /**
     * @brief 构造客户端
     * @param config 执行层配置（路径/超时/输出上限）
     * @param runner 执行器注入（空 = 默认 ProcessRunner；单测可传 mock）
     */
    explicit GitClient(GitConfig config = {},
                        std::shared_ptr<detail::CommandRunner> runner = nullptr);

    ~GitClient();

    GitClient(GitClient&&) noexcept;
    GitClient& operator=(GitClient&&) noexcept;
    GitClient(const GitClient&) = delete;
    GitClient& operator=(const GitClient&) = delete;

    /**
     * @brief 克隆仓库到目标目录
     * @param url 仓库地址（本地路径或远端 URL；不以 - 开头误判为选项，位置参数前有 --）
     * @param destination 目标目录（由调用方给定；已存在且非空直接报 destination_exists）
     * @param options 分支/裸仓库选项及可选 on_progress 进度回调（默认全空，使用 git 默认行为）
     * @return 成功返回 success；参数非法/路径无法解码/git 未找到/非零退出/超时返回对应错误
     */
    GitResult<void> clone(const std::string& url, const std::string& destination,
                           const CloneOptions& options = {});

    /**
     * @brief 更新已克隆的工作区（git -C <dir> pull）
     * @param repo_dir 工作区目录（必须存在且含 .git，否则返回 not_a_repository）
     * @param options 合并策略选项及可选 on_progress 进度回调（默认 git pull 行为）
     * @return 成功返回 success；目录非工作区/git 未找到/非零退出/超时返回对应错误
     */
    GitResult<void> pull(const std::string& repo_dir, const PullOptions& options = {});

    /**
     * @brief 查询 git 版本（git --version 的 stdout，去首尾空白）
     * @return 形如 git version 2.51.0.windows.2；失败返回对应错误
     */
    GitResult<std::string> version();

    /// 已解析的 git 可执行文件路径（未配置且解析失败时为空）
    std::string git_path() const;

    /**
     * @brief 绑定 git 可执行文件路径（必须存在且为普通文件）
     * @param path UTF-8 路径
     */
    GitResult<void> set_git_path(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comm::git
