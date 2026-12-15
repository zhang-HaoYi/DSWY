/**
 * @file run_registry.h
 * @brief --run 会话运行注册表（exe 旁 run_registry.json）
 *
 * 记录每个运行会话的 run-token、模型名、运行参数与 PID，供 T6 /api/resource/*
 * 与 T7 --run 交互循环复用。所有读写以全文件原子替换落地：写临时文件再
 * rename（复用 file::write_bytes 的 atomic 选项），进程内用互斥锁串行化
 * 读-改-写全过程，避免同一进程内多线程交叠丢失更新。
 *
 * JSON 解析失败（文件损坏 / 半截写）按空表处理并重建，不让异常逃逸到
 * main 触发 0xC0000409。所有对外报错只用字符串返回，不抛异常。
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace lingshu {

/// 一条运行会话登记项
struct RunRegistryEntry {
    std::string run_token;                       ///< 会话令牌（uid::generate_sk_token 生成）
    std::string model;                           ///< 模型名（可能是 scope/name 两段）
    std::map<std::string, std::string> params;   ///< 运行参数键 -> 数值字符串
    std::int64_t pid = 0;                        ///< 后端进程 PID（0 表示未知）
    std::string created_at;                      ///< 登记时间（ISO 8601，UTC）
    std::string note;                            ///< 附加说明（可为空）
    std::string external_task_token;              ///< T3 外部 acquire 回显的任务 token（内部会话为空）
};

/// 运行注册表：路径可注入（测试用），默认取 exe 同目录 run_registry.json。
/// 所有方法线程安全；跨进程靠原子整文件替换避免半截写，无文件锁（见 note）。
class RunRegistry {
public:
    explicit RunRegistry(std::filesystem::path registry_path = {});

    /// 实际使用的注册表路径（默认构造时为 exe 旁 run_registry.json）
    const std::filesystem::path& path() const { return path_; }

    /// 登记一条会话（run_token 由调用方生成并传入；重复 token 返回 false）
    bool register_entry(const RunRegistryEntry& entry, std::string& error);

    /// 生成一个唯一 run-token（uid::generate_sk_token，校验前缀格式）
    static std::string generate_run_token();

    /// 按 token 查询（常量时间比对；未找到返回 false）
    bool query_by_token(const std::string& run_token, RunRegistryEntry& out) const;

    /// 按外部任务 token 查询（T8 外部回调卸载通道：命中 external_task_token 字段；
    /// 空字段不参与比对；未找到返回 false）
    bool query_by_external_task_token(const std::string& task_token,
                                      RunRegistryEntry& out) const;

    /// 按 PID 查询（取第一个匹配项；未找到返回 false）
    bool query_by_pid(std::int64_t pid, RunRegistryEntry& out) const;

    /// 按 token 删除（返回是否删除成功）
    bool remove_by_token(const std::string& run_token, std::string& error);

    /// 按 PID 删除（返回是否删除成功）
    bool remove_by_pid(std::int64_t pid, std::string& error);

    /// 列出全部登记项（按 token 字典序）
    std::vector<RunRegistryEntry> list_all() const;

    /// 启动期清理：删除确认已退出的进程对应的登记项并原子写回，返回删除条数。
    /// 只删条目、绝不终止任何进程（C6）。alive 判定可注入以便单测；留空使用
    /// 内置的 Windows 进程存活检测（OpenProcess + GetExitCodeProcess，任一失败
    /// 视为死亡）。PID <= 0 的条目视为未知，保留不删；检测有权限/复用风险，
    /// 因此只对明确检测到已退出的条目下手，不确定时一律保留。
    int prune_dead_entries(std::function<bool(std::int64_t)> alive = {},
                           std::string* error = nullptr);

private:
    // 内部无锁实现，由 public 方法持锁调用
    std::vector<RunRegistryEntry> load_unlocked() const;
    bool write_unlocked(const std::vector<RunRegistryEntry>& entries, std::string& error) const;

    std::filesystem::path path_;
    mutable std::mutex mutex_;
};

/// 默认注册表路径（exe 同目录 run_registry.json）
std::filesystem::path default_run_registry_path();

} // namespace lingshu
