/**
 * @file v1_runtime.h
 * @brief v1 API 后端运行时状态：jit 按需拉起 / model_ttl 空闲卸载 / cache_ttl 缓存（T5）
 *
 * 后端无状态（C12）：本类不保存跨请求的对话 history，只保存模型进程句柄、
 * 闸门记账与响应缓存。任务 token（RunRegistry/acquire/release）与 v1 会话
 * 鉴权 token（ctl token）严格分离，本类只碰前者（C11）。
 * C3：公开接口以 bool/错误串/状态码返回，不让异常逃逸。
 * C6：卸载只终止本进程亲自拉起并登记到 RunRegistry 的 llama-server，
 * 终止前确认进程仍存活且 PID 与登记项一致，绝不按端口杀进程。
 */
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "commands/model_cache.h"
#include "resource/resource_gate.h"

namespace comm::llama {
class LlamaServer;
}

namespace lingshu {
namespace v1 {

/// 由 role_server 从 config.json 注入的 v1 运行参数
struct V1Config {
    bool jit = true;
    int model_ttl = 0;
    int cache_ttl = 0;
    std::string models_dir_utf8;
    std::uint64_t kv_cache_budget_bytes = 0;
    int context_budget_tokens = 0;
};

/// 请求级覆盖（OpenAI 兼容扩展字段：jit/model_ttl/cache_ttl；-1 表示未指定）
struct V1RequestOverride {
    int jit = -1;
    int model_ttl = -1;
    int cache_ttl = -1;
};

/// 一个已由本后端持有的模型实例
struct LoadedModel {
    std::string model_name;
    int port = 0;
    std::string run_token;
    std::string external_task_token;
    std::shared_ptr<comm::llama::LlamaServer> server;
    ResourceRequirement requirement;
    bool gate_acquired = false;
    std::chrono::steady_clock::time_point last_access{};
};

/// 运行模型现算视图（T2：GET /api/task 的 running_models；只来自 loaded_，不缓存、不合并 ModelCache）
struct LiveModel {
    std::string model_name;      ///< 模型名
    std::string state = "running";  ///< 已加载即为运行中
    int port = 0;                ///< llama 端口
    int pid = 0;                 ///< 进程 PID（测试桩为 0）
    std::string run_token;       ///< 会话任务 token
    std::string last_access_at;  ///< 最近访问时刻（ISO 8601 UTC）
    double idle_seconds = -1;    ///< 距最近访问秒数（现算）
};

/**
 * @brief v1 运行时（单实例，线程安全）
 */
class V1Runtime {
public:
    V1Runtime(std::filesystem::path exe_dir, ModelCache* model_cache, V1Config config);
    ~V1Runtime();

    V1Runtime(const V1Runtime&) = delete;
    V1Runtime& operator=(const V1Runtime&) = delete;

    /**
     * @brief 确保模型已加载，返回 llama 端口（0 表示失败）
     *
     * @param model 模型名；空串返回失败
     * @param error 失败原因
     * @param http_status 建议 HTTP 状态（404 未加载且 jit=0，503 拉起失败）
     */
    int ensure_model(const std::string& model, std::string& error, int& http_status,
                     const V1RequestOverride& overrides = {});

    /// 记录一次访问（model_ttl 空闲计时重置）
    void touch(const std::string& model);

    /// 扫描并卸载空闲模型，返回卸载条数
    int sweep_idle();

    /// 扫描并卸载所有模型（model_ttl 扫描链无条件调用；内部按 idle 判定）
    int sweep_all_idle();

    /// 非流式响应缓存读（命中 true；cache_ttl<=0 恒不命中）
    bool cache_get(const std::string& key, std::string& out);

    /// 非流式响应缓存写（cache_ttl<=0 不写）
    void cache_put(const std::string& key, const std::string& body);

    /// 优雅收线：卸载全部模型、清缓存（退出链调用）
    void shutdown();

    /// 是否为已加载模型（供测试与诊断）
    bool has_model(const std::string& model) const;

    /// 已加载模型名列表（GET /v1/models 复用；含 ModelCache 清单）
    std::vector<std::string> list_loaded_models() const;

    /// 运行模型现算视图（GET /api/task 用；只含 loaded_，每次调用现算 idle，不缓存）
    std::vector<LiveModel> list_live_models() const;

    /**
     * @brief 测试桩：注入一个已加载模型到指定端口（不拉起真实 llama-server）
     *
     * 仅用于自动化覆盖 v1 数据面/流式转发；server 为空时 sweep_idle 不终止进程。
     */
    void inject_loaded_for_test(const std::string& model, int port);

private:
    int unload_one_locked(const std::string& model, bool verify_pid);

    std::filesystem::path exe_dir_;
    ModelCache* model_cache_;
    V1Config config_;
    mutable std::mutex mutex_;
    std::map<std::string, LoadedModel> loaded_;
    struct CacheEntry {
        std::chrono::steady_clock::time_point stored;
        std::string body;
    };
    std::map<std::string, CacheEntry> cache_;
};

/// 请求体缓存键：FNV-1a 64 位（稳定、无外部依赖；碰撞概率可忽略）
std::string request_cache_key(const std::string& request_body);

} // namespace v1
} // namespace lingshu
