/**
 * llm_cache.cpp — 线程安全的 LLM 响应缓存实现
 *
 * 缓存策略:
 *  - LRU 淘汰: 最近最少使用的条目在满时被移除
 *  - TTL 过期: 惰性清理 (get/put 时检查), 也有定时清理
 *  - 磁盘持久化: JSON 格式, 支持自动定时保存
 *
 * 线程安全:
 *  - 所有公开方法通过 m_mutex 互斥
 *  - 持久化线程仅通过 m_mutex 访问数据
 */

#include "AI/client/llm_cache.h"
#include <fstream>
#include <sstream>
#include <functional>
#include <filesystem>

namespace fs = std::filesystem;

namespace AI {
namespace llm {

// ========== 构造 / 析构 ==========

llm_cache::llm_cache(size_t max_entries, std::chrono::seconds default_ttl)
    : m_max_entries(std::max<size_t>(1, max_entries))
    , m_default_ttl(default_ttl.count() > 0 ? default_ttl : std::chrono::seconds(60))
{
}

llm_cache::~llm_cache()
{
    if (m_auto_persist_running) {
        m_auto_persist_running = false;
        if (m_persist_thread && m_persist_thread->joinable()) {
            m_persist_thread->request_stop();
            m_persist_thread->join();
        }
    }
    if (!m_persist_path.empty()) {
        // 析构时持久化失败不抛异常，静默忽略
        (void)save_to_disk(m_persist_path);
    }
}

// ========== 缓存键生成 ==========

std::string llm_cache::make_key(const std::string& model,
                                 const std::vector<llm_message>& messages,
                                 const llm_options& options)
{
    nlohmann::json j;
    j["model"] = model;
    j["messages"] = nlohmann::json::array();
    for (const auto& msg : messages) {
        nlohmann::json mj;
        mj["role"] = msg.role;
        mj["content"] = nlohmann::json::array();
        if (!msg.parts.empty()) {
            mj["content"] = nlohmann::json::array();
            for (const auto& part : msg.parts) {
                nlohmann::json pj;
                pj["type"] = static_cast<int>(part.type);
                pj["text"] = part.text;
                if (!part.image_url.empty()) pj["image_url"] = part.image_url;
                if (!part.image_base64.empty()) pj["image_base64"] = part.image_base64;
                mj["content"].push_back(pj);
            }
        } else {
            mj["content"] = msg.content;
        }
        j["messages"].push_back(mj);
    }
    j["temperature"] = options.temperature;
    j["max_tokens"] = options.max_tokens;
    j["top_p"] = options.top_p;
    j["top_k"] = options.top_k;
    j["frequency_penalty"] = options.frequency_penalty;
    j["presence_penalty"] = options.presence_penalty;
    j["tool_choice"] = options.tool_choice;
    j["response_format"] = options.response_format;
    std::hash<std::string> hasher;
    return std::to_string(hasher(j.dump()));
}

std::string llm_cache::make_key(const std::string& model,
                                 const std::vector<std::string>& input)
{
    nlohmann::json j;
    j["model"] = model;
    j["input"] = input;
    std::hash<std::string> hasher;
    return std::to_string(hasher(j.dump()));
}

// ========== LRU 辅助 ==========

void llm_cache::touch_lru(const std::string& key)
{
    auto it = std::find(m_lru_list.begin(), m_lru_list.end(), key);
    if (it != m_lru_list.end()) {
        m_lru_list.splice(m_lru_list.begin(), m_lru_list, it);
    }
}

void llm_cache::evict_one()
{
    if (m_lru_list.empty()) return;
    // 淘汰最后端 (最久未使用)
    auto it = std::prev(m_lru_list.end());
    m_map.erase(*it);
    m_lru_list.erase(it);
    ++m_stats.evictions;
}

void llm_cache::clean_expired()
{
    auto now = std::chrono::steady_clock::now();
    auto it = m_map.begin();
    size_t expired_count = 0;
    while (it != m_map.end()) {
        auto age = now - it->second.created;
        if (age > it->second.ttl) {
            auto lru_it = std::find(m_lru_list.begin(), m_lru_list.end(), it->first);
            if (lru_it != m_lru_list.end()) m_lru_list.erase(lru_it);
            it = m_map.erase(it);
            ++expired_count;
        } else {
            ++it;
        }
    }
    m_stats.expired += expired_count;
}

// ========== CRUD ==========

bool llm_cache::get(const std::string& key, llm_response& out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_map.find(key);
    if (it == m_map.end()) {
        ++m_stats.misses;
        return false;
    }
    // 检查 TTL
    auto now = std::chrono::steady_clock::now();
    auto age = now - it->second.created;
    if (age > it->second.ttl) {
        auto lru_it = std::find(m_lru_list.begin(), m_lru_list.end(), key);
        if (lru_it != m_lru_list.end()) m_lru_list.erase(lru_it);
        m_map.erase(it);
        ++m_stats.misses;
        ++m_stats.expired;
        return false;
    }
    // 命中
    out = it->second.response;
    ++it->second.access_count;
    touch_lru(key);
    ++m_stats.hits;
    return true;
}

void llm_cache::put(const std::string& key, const llm_response& response,
                     std::optional<std::chrono::seconds> ttl)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    clean_expired();
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        it->second.response = response;
        it->second.created = std::chrono::steady_clock::now();
        it->second.ttl = ttl.value_or(m_default_ttl);
        it->second.access_count = 0;
        touch_lru(key);
        return;
    }
    // 淘汰
    while (m_map.size() >= m_max_entries) evict_one();
    // 插入
    entry e;
    e.response = response;
    e.created = std::chrono::steady_clock::now();
    e.ttl = ttl.value_or(m_default_ttl);
    e.access_count = 0;
    e.model_name = response.model;
    m_map[key] = std::move(e);
    m_lru_list.push_front(key);
}

void llm_cache::remove(const std::string& key)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        auto lru_it = std::find(m_lru_list.begin(), m_lru_list.end(), key);
        if (lru_it != m_lru_list.end()) m_lru_list.erase(lru_it);
        m_map.erase(it);
    }
}

void llm_cache::clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_map.clear();
    m_lru_list.clear();
}

void llm_cache::invalidate(std::string_view model)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_map.begin();
    while (it != m_map.end()) {
        if (it->second.model_name == model) {
            auto lru_it = std::find(m_lru_list.begin(), m_lru_list.end(), it->first);
            if (lru_it != m_lru_list.end()) m_lru_list.erase(lru_it);
            it = m_map.erase(it);
        } else {
            ++it;
        }
    }
}

// ========== 统计 ==========

llm_cache::stats llm_cache::get_stats() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    stats s = m_stats;
    s.entries = m_map.size();
    return s;
}

void llm_cache::reset_stats()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stats = stats{};
    m_stats.entries = m_map.size();
}

// ========== 磁盘持久化 ==========

client_result<void> llm_cache::save_to_disk(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    try {
        nlohmann::json j = nlohmann::json::array();
        for (auto& pair : m_map) {
            auto& e = pair.second;
            nlohmann::json item;
            item["key"] = pair.first;
            item["model"] = e.model_name;
            nlohmann::json rj;
            rj["id"] = e.response.id;
            rj["model"] = e.response.model;
            rj["content"] = e.response.content;
            rj["reasoning_content"] = e.response.reasoning_content;
            rj["finish_reason"] = e.response.finish_reason;
            rj["prompt_tokens"] = e.response.prompt_tokens;
            rj["completion_tokens"] = e.response.completion_tokens;
            rj["total_tokens"] = e.response.total_tokens;
            if (!e.response.tool_calls.empty()) {
                rj["tool_calls"] = nlohmann::json::array();
                for (auto& tc : e.response.tool_calls) {
                    rj["tool_calls"].push_back({
                        {"id", tc.id},
                        {"type", tc.type},
                        {"function", {{"name", tc.function.name}, {"arguments", tc.function.arguments}}}
                    });
                }
            }
            item["response"] = rj;
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                e.created.time_since_epoch()).count();
            item["created_ms"] = ms;
            item["ttl_sec"] = e.ttl.count();
            j.push_back(item);
        }
        std::ofstream ofs(path);
        if (!ofs) {
            return client_result<void>::failure(client_error::cache_save_error,
                "无法打开缓存文件进行写入: " + path);
        }
        ofs << j.dump(2);
        return client_result<void>::success();
    } catch (const std::exception& e) {
        return client_result<void>::failure(client_error::cache_save_error,
            std::string("保存缓存失败: ") + e.what());
    }
}

client_result<void> llm_cache::load_from_disk(const std::string& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    try {
        if (!fs::exists(path)) {
            return client_result<void>::failure(client_error::cache_load_error,
                "缓存文件不存在: " + path);
        }
        std::ifstream ifs(path);
        if (!ifs) {
            return client_result<void>::failure(client_error::cache_load_error,
                "无法打开缓存文件: " + path);
        }
        nlohmann::json j;
        ifs >> j;
        if (!j.is_array()) {
            return client_result<void>::failure(client_error::cache_load_error,
                "缓存文件格式错误，期望 JSON 数组: " + path);
        }
        for (auto& item : j) {
            if (!item.contains("key") || !item.contains("response")) continue;
            std::string key = item["key"].get<std::string>();
            entry e;
            if (item.contains("model")) e.model_name = item["model"].get<std::string>();
            auto& rj = item["response"];
            e.response.id = rj.value("id", "");
            e.response.model = rj.value("model", "");
            e.response.content = rj.value("content", "");
            e.response.reasoning_content = rj.value("reasoning_content", "");
            e.response.finish_reason = rj.value("finish_reason", "");
            e.response.prompt_tokens = rj.value("prompt_tokens", 0);
            e.response.completion_tokens = rj.value("completion_tokens", 0);
            e.response.total_tokens = rj.value("total_tokens", 0);
            if (rj.contains("tool_calls") && rj["tool_calls"].is_array()) {
                for (auto& tcj : rj["tool_calls"]) {
                    llm_tool_call tc;
                    tc.id = tcj.value("id", "");
                    if (tcj.contains("function")) {
                        tc.function.name = tcj["function"].value("name", "");
                        tc.function.arguments = tcj["function"].value("arguments", "");
                    }
                    e.response.tool_calls.push_back(tc);
                }
            }
            if (item.contains("created_ms") && item.contains("ttl_sec")) {
                auto ms = item["created_ms"].get<long long>();
                e.created = std::chrono::steady_clock::time_point(std::chrono::milliseconds(ms));
                e.ttl = std::chrono::seconds(item["ttl_sec"].get<long>());
            } else {
                e.created = std::chrono::steady_clock::now();
                e.ttl = m_default_ttl;
            }
            e.access_count = 0;
            m_map[key] = std::move(e);
            m_lru_list.push_front(key);
        }
        return client_result<void>::success();
    } catch (const nlohmann::json::exception& e) {
        return client_result<void>::failure(client_error::cache_load_error,
            std::string("解析缓存文件失败: ") + e.what());
    } catch (const std::exception& e) {
        return client_result<void>::failure(client_error::cache_load_error,
            std::string("加载缓存失败: ") + e.what());
    }
}

void llm_cache::set_auto_persist(const std::string& path,
                                  std::chrono::minutes interval)
{
    m_persist_path = path;
    if (m_auto_persist_running) return;
    m_auto_persist_running = true;
    auto self = shared_from_this();
    m_persist_thread = std::make_unique<std::jthread>(
        [this, self, path, interval](std::stop_token st) {
            while (!st.stop_requested()) {
                std::this_thread::sleep_for(interval);
                if (st.stop_requested()) break;
                // 自动保存失败不抛异常，静默忽略
                (void)save_to_disk(path);
            }
            // 线程退出前最后保存一次
            (void)save_to_disk(path);
        });
}

} // namespace llm
} // namespace AI
