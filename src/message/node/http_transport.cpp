/**
 * @file http_transport.cpp
 * @brief 跨进程 HTTP 传输层实现（使用自实现网络库）
 */

#include <debug/debug_config.hpp>
#include "message/node/http_transport.h"

#ifdef DSWY_NODE_ENABLED

#include "message/node/message_base.h"
#include "network/network.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <chrono>
#include <algorithm>

#ifdef DSWY_HAS_HTTPLIB
#include <httplib.h>
#endif

#pragma warning(disable: 4251)

namespace message::node {

// ============================================================
// 内部常量
// ============================================================

namespace {
/// 扇出队列容量（满则丢最旧，publish 热路径零阻塞）
constexpr size_t kFanoutQueueCap = 1024;
/// 扇出工作线程 tick
constexpr int kFanoutTickMs = 200;
/// Master 同步最小间隔（防打爆 Master）
constexpr int64_t kSyncMinIntervalMs = 1000;
/// 空闲时订阅表刷新周期
constexpr int64_t kSyncIdlePeriodMs = 5000;
/// 有消息待投递时订阅表刷新周期（保证新订阅者及时生效）
constexpr int64_t kSyncBusyPeriodMs = 2000;
/// 控制面（注册/查询）HTTP 超时与重试
constexpr int kControlTimeoutMs = 800;
/// 扇出投递 HTTP 超时与重试
constexpr int kDeliverTimeoutMs = 1000;

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
} // namespace

// ============================================================
// 构造/析构
// ============================================================

http_transport::http_transport(const std::string& host, int port)
    : host_(host)
    , port_(port)
{
    network::api::http_server_config config;
    config.host = host;
    config.port = static_cast<uint16_t>(port);
    server_ = std::make_unique<network::api::http_server>(config);
}

http_transport::~http_transport() {
    shutdown();
}

// ============================================================
// transport 接口 — Topic
// ============================================================

void http_transport::publish(const std::string& topic, const std::string& data) {
    // ① 本地分发（原语义：本节点订阅者同步收到）
    std::string key = normalize_name(topic);
    std::vector<local_sub> subs;
    {
        std::lock_guard lock(mtx_);
        auto it = local_subscribers_.find(key);
        if (it != local_subscribers_.end()) {
            subs = it->second;
        }
    }
    for (auto& s : subs) {
        if (s.cb) s.cb(data);
    }

    // ② 异步扇出到远程订阅者（Master 订阅表 / 组播发现订阅表兜底）
    if (!fanout_running_) return;
    bool master_on = (master_port_ >= 0 && !master_host_.empty());
    bool peer_on = false;
    {
        std::lock_guard plock(peer_mtx_);
        peer_on = static_cast<bool>(peer_provider_);
    }
    if (!master_on && !peer_on) return;

    {
        std::lock_guard lock(fanout_mtx_);
        if (fanout_queue_.size() >= kFanoutQueueCap) {
            fanout_queue_.pop_front();  // drop_oldest
        }
        fanout_queue_.push_back(fanout_item{std::move(key), data});
    }
    fanout_cv_.notify_one();
}

uint64_t http_transport::subscribe(const std::string& topic,
                                   std::function<void(const std::string&)> callback) {
    std::string key = normalize_name(topic);
    uint64_t id = next_sub_id_++;
    {
        std::lock_guard lock(mtx_);
        local_subscribers_[key].push_back(local_sub{id, std::move(callback)});
        sub_id_to_topic_[id] = key;
    }
    // 触发向 Master 注册（worker 限速内完成）
    need_register_.store(true);
    return id;
}

void http_transport::unsubscribe(uint64_t id) {
    std::string key;
    {
        std::lock_guard lock(mtx_);
        auto it = sub_id_to_topic_.find(id);
        if (it == sub_id_to_topic_.end()) return;
        key = it->second;
        sub_id_to_topic_.erase(it);

        auto lit = local_subscribers_.find(key);
        if (lit != local_subscribers_.end()) {
            auto& vec = lit->second;
            vec.erase(std::remove_if(vec.begin(), vec.end(),
                [id](const local_sub& s) { return s.id == id; }), vec.end());
            if (vec.empty()) local_subscribers_.erase(lit);
        }
    }
    // worker 下轮同步会向 Master 清理该 topic 的残留注册（TTL 兜底）
    need_register_.store(true);
}

std::vector<std::string> http_transport::get_subscribed_topics() const {
    std::lock_guard lock(mtx_);
    std::vector<std::string> topics;
    topics.reserve(local_subscribers_.size());
    for (const auto& [key, subs] : local_subscribers_) {
        (void)subs;
        topics.push_back(key);
    }
    return topics;
}

void http_transport::subscribe(const std::string& /*host*/, int /*port*/,
                               const std::string& topic,
                               std::function<void(const std::string&)> callback) {
    // 远程订阅注册已由 Master /sub/register 接管（connect_master 后自动生效），
    // 本地回调注册与普通 subscribe 相同。
    subscribe(topic, std::move(callback));
}

// ============================================================
// transport 接口 — Service
// ============================================================

void http_transport::advertise_service(const std::string& name,
                                       std::function<std::string(const std::string&)> handler) {
    std::lock_guard lock(mtx_);
    services_[normalize_name(name)] = std::move(handler);
}

std::string http_transport::call_service(const std::string& host, int port,
                                         const std::string& service_name,
                                         const std::string& request,
                                         int timeout_ms) {
    // 如果 host:port 是本节点，走本地查找
    if ((host == host_ || host == "127.0.0.1" || host == "localhost") && port == port_) {
        std::function<std::string(const std::string&)> handler;
        {
            std::lock_guard lock(mtx_);
            auto it = services_.find(normalize_name(service_name));
            if (it == services_.end()) return "";
            handler = it->second;
        }
        return handler(request);
    }

    // 跨进程 HTTP 调用
    return call_service_remote(host, port, service_name, request, timeout_ms);
}

// ============================================================
// transport 接口 — 生命周期
// ============================================================

void http_transport::start() {
    if (running_) return;

    setup_routes();

    if (!server_->start()) {
        running_ = false;
        return;
    }

    // 获取实际端口（port=0 时自动分配）
    port_ = server_->config().port;

    running_ = true;

    // 在独立线程中等待服务器
    server_thread_ = std::thread([this]() {
        server_->wait();
    });

    // 启动异步扇出/心跳线程
    if (!fanout_running_) {
        fanout_running_ = true;
        fanout_thread_ = std::thread([this]() {
            fanout_loop();
        });
    }

    // 等待服务器启动就绪
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
}

void http_transport::shutdown() {
    if (!running_ && !fanout_running_) return;
    running_ = false;

    // 先停扇出线程，再向 Master 注销本节点订阅（尽力而为）
    if (fanout_running_) {
        fanout_running_ = false;
        fanout_cv_.notify_all();
        if (fanout_thread_.joinable()) {
            fanout_thread_.join();
        }
    }

    if (master_port_ >= 0 && !master_host_.empty() && !node_name_.empty()) {
        for (const auto& topic : get_subscribed_topics()) {
            std::string path = "/sub/unregister?topic=" + topic +
                               "&node=" + node_name_;
            http_del(master_host_, master_port_, path,
                     kControlTimeoutMs, 0);
        }
    }

    if (server_) {
        server_->stop();
    }

    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

bool http_transport::is_running() const {
    return running_;
}

const char* http_transport::get_type() const {
    return "http";
}

std::string http_transport::get_host() const {
    return host_;
}

int http_transport::get_port() const {
    return port_;
}

int http_transport::get_actual_port() const {
    return port_;
}

// ============================================================
// 路由注册
// ============================================================

void http_transport::setup_routes() {
    // 健康检查
    server_->get("/health", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"status":"ok"})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    });

    // 接收远程发布的消息 → 分发给本地订阅者
    server_->post("/msg/", [this](const network::http::request& req) {
        // 从 URL 路径提取 topic（统一 normalize，避免前导 '/' 导致 key 不一致）
        std::string path = req.url_;
        auto pos = path.find("/msg/");
        std::string topic = (pos != std::string::npos)
            ? normalize_name(path.substr(pos + 5)) : "";

        std::string body = req.body;

        // 复制回调列表（避免持锁时回调）
        std::vector<local_sub> subs;
        {
            std::lock_guard lock(mtx_);
            auto it = local_subscribers_.find(topic);
            if (it != local_subscribers_.end()) {
                subs = it->second;
            }
        }
        for (auto& s : subs) {
            if (s.cb) s.cb(body);
        }

        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);

    // 接收远程服务调用 → 调用本地 handler
    server_->post("/svc/", [this](const network::http::request& req) {
        std::string path = req.url_;
        auto pos = path.find("/svc/");
        std::string name = (pos != std::string::npos) ? path.substr(pos + 5) : "";
        // 如果是 /svc/xxx/register，去掉 /register 后缀
        auto reg_pos = name.find("/register");
        if (reg_pos != std::string::npos) {
            name = name.substr(0, reg_pos);
        }
        name = normalize_name(name);
        std::string body = req.body;

        std::function<std::string(const std::string&)> handler;
        {
            std::lock_guard lock(mtx_);
            auto it = services_.find(name);
            if (it == services_.end()) {
                network::http::response resp;
                resp.status_code = 404;
                resp.body = R"({"error":"service not found"})";
                resp.headers["Content-Type"] = "application/json";
                return resp;
            }
            handler = it->second;
        }
        std::string response = handler(body);

        network::http::response resp;
        resp.status_code = 200;
        resp.body = response;
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);

    // 本地订阅者注册远程 topic（兼容保留；订阅注册已由 Master 接管）
    server_->post("/subscribe/", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.body = R"({"ok":true})";
        resp.headers["Content-Type"] = "application/json";
        return resp;
    }, network::api::route_match_type::prefix);
}

// ============================================================
// 远程操作
// ============================================================

bool http_transport::publish_remote(const std::string& host, int port,
                                    const std::string& topic, const std::string& data,
                                    int timeout_ms) {
    // 去除 topic 开头的 '/' 避免路径双斜杠
    std::string clean_topic = normalize_name(topic);
    std::string path = "/msg/" + clean_topic;
    std::string response = http_post(host, port, path, data, timeout_ms);
    return !response.empty();
}

int http_transport::publish_to(const std::vector<std::string>& node_names,
                               const std::string& topic, const std::string& data,
                               int timeout_ms) {
    if (master_port_ < 0 || master_host_.empty()) return 0;

    int sent = 0;
    for (const auto& name : node_names) {
        // 经 Master 解析节点端点（GET /node?name=）
        std::string path = "/node?name=" + name;
        std::string resp = http_get(master_host_, master_port_, path,
                                    kControlTimeoutMs, 0);
        if (resp.empty()) continue;
        try {
            auto doc = nlohmann::json::parse(resp);
            std::string h = doc.value("host", "");
            int p = doc.value("port", 0);
            if (h.empty() || p <= 0) continue;
            // 跳过自身
            if (h == host_ && p == port_) continue;
            if (publish_remote(h, p, topic, data, timeout_ms)) {
                ++sent;
            }
        } catch (...) {
            // 解析失败跳过该节点
        }
    }
    return sent;
}

std::string http_transport::call_service_remote(const std::string& host, int port,
                                                const std::string& service_name,
                                                const std::string& request,
                                                int timeout_ms) {
    std::string clean_name = normalize_name(service_name);
    std::string path = "/svc/" + clean_name;
    return http_post(host, port, path, request, timeout_ms);
}

bool http_transport::register_service_remote(const std::string& host, int port,
                                             const std::string& service_name,
                                             int timeout_ms) {
    std::string clean_name = normalize_name(service_name);
    std::string path = "/svc/" + clean_name + "/register";
    std::string response = http_post(host, port, path, "{}", timeout_ms);
    return !response.empty();
}

// ============================================================
// Master 绑定 / 订阅表 / 扇出
// ============================================================

void http_transport::set_master(const std::string& host, int port,
                                const std::string& node_name) {
    master_host_ = host;
    master_port_ = port;
    node_name_ = node_name;
    // 立即触发一轮同步（无论订阅先于/后于本调用都能注册上）
    need_register_.store(true);
    fanout_cv_.notify_all();
}

void http_transport::set_peer_provider(
    std::function<std::vector<std::pair<std::string, int>>(const std::string&)> provider) {
    std::lock_guard lock(peer_mtx_);
    peer_provider_ = std::move(provider);
}

void http_transport::register_my_subs() {
    // 当前订阅 topic 快照（已 normalize）
    std::vector<std::string> topics = get_subscribed_topics();

    // ① 注册/心跳全部当前订阅
    for (const auto& topic : topics) {
        nlohmann::json body;
        body["topic"] = topic;
        body["node"] = node_name_;
        body["host"] = host_;
        body["port"] = port_;
        http_post(master_host_, master_port_, "/sub/register", body.dump(),
                  kControlTimeoutMs, 0);
    }

    // ② 拉全量订阅表，清理本节点已注销的残留注册
    std::string resp = http_get(master_host_, master_port_,
                                "/sub/list?topic=",
                                kControlTimeoutMs, 0);
    if (resp.empty()) return;  // Master 不可达：残留由 TTL(15s) 兜底

    try {
        auto arr = nlohmann::json::parse(resp);
        if (!arr.is_array()) return;
        for (const auto& e : arr) {
            std::string n = e.value("node", "");
            std::string t = e.value("topic", "");
            if (n != node_name_ || t.empty()) continue;
            bool still = std::find(topics.begin(), topics.end(), t) != topics.end();
            if (!still) {
                std::string path = "/sub/unregister?topic=" + t + "&node=" + node_name_;
                http_del(master_host_, master_port_, path,
                         kControlTimeoutMs, 0);
            }
        }
    } catch (...) {
        // 解析失败忽略
    }
}

void http_transport::refresh_sub_cache() {
    std::string resp = http_get(master_host_, master_port_,
                                "/sub/list?topic=",
                                kControlTimeoutMs, 0);
    if (resp.empty()) {
        // Master 不可达 → 清缓存 = 优雅降级为仅本地投递
        std::lock_guard lock(cache_mtx_);
        sub_cache_.clear();
        cache_valid_ = false;
        return;
    }

    try {
        auto arr = nlohmann::json::parse(resp);
        std::unordered_map<std::string, std::vector<remote_sub>> cache;
        if (arr.is_array()) {
            for (const auto& e : arr) {
                remote_sub rs;
                rs.host = e.value("host", "");
                rs.port = e.value("port", 0);
                if (rs.host.empty() || rs.port <= 0) continue;
                // 排除自身（本节点本地已分发过）
                if (rs.host == host_ && rs.port == port_) continue;
                cache[e.value("topic", "")].push_back(rs);
            }
        }
        std::lock_guard lock(cache_mtx_);
        sub_cache_ = std::move(cache);
        cache_valid_ = true;
    } catch (...) {
        std::lock_guard lock(cache_mtx_);
        sub_cache_.clear();
        cache_valid_ = false;
    }
}

void http_transport::fanout_deliver(const fanout_item& item) {
    std::vector<std::pair<std::string, int>> targets;
    bool from_cache = false;
    {
        std::lock_guard lock(cache_mtx_);
        if (cache_valid_) {
            from_cache = true;
            auto it = sub_cache_.find(item.topic);
            if (it != sub_cache_.end()) {
                for (const auto& rs : it->second) {
                    targets.emplace_back(rs.host, rs.port);
                }
            }
        }
    }

    // 无 Master 缓存时，用组播发现的订阅表兜底
    if (!from_cache) {
        std::lock_guard plock(peer_mtx_);
        if (peer_provider_) {
            targets = peer_provider_(item.topic);
        }
    }

    for (const auto& [h, p] : targets) {
        if (h == host_ && p == port_) continue;  // 自身跳过（本地已分发）
        std::string path = "/msg/" + item.topic;  // topic 已 normalize
        http_post(h, p, path, item.data, kDeliverTimeoutMs, 1);
    }
}

void http_transport::fanout_loop() {
    int64_t last_sync_ms = 0;
    int tick = 0;

    while (fanout_running_) {
        std::vector<fanout_item> batch;
        {
            std::unique_lock lock(fanout_mtx_);
            fanout_cv_.wait_for(lock, std::chrono::milliseconds(kFanoutTickMs),
                [this]() { return !fanout_running_ || !fanout_queue_.empty(); });
            if (!fanout_running_) break;
            size_t n = (std::min)(fanout_queue_.size(), size_t{256});
            for (size_t i = 0; i < n; ++i) {
                batch.push_back(std::move(fanout_queue_.front()));
                fanout_queue_.pop_front();
            }
        }

        ++tick;
        bool master_on = (master_port_ >= 0 && !master_host_.empty());
        int64_t now = now_ms();

        if (master_on) {
            int64_t age = now - last_sync_ms;
            bool first = (last_sync_ms == 0);
            bool need = need_register_.load();
            bool cache_miss = false;
            {
                std::lock_guard lock(cache_mtx_);
                cache_miss = !cache_valid_;
            }
            int64_t threshold = need || cache_miss
                ? 0
                : (batch.empty() ? kSyncIdlePeriodMs : kSyncBusyPeriodMs);
            bool due = first || (age >= (std::max)(threshold, kSyncMinIntervalMs));

            if (due) {
                register_my_subs();
                refresh_sub_cache();
                last_sync_ms = now;
                need_register_.store(false);
            }
        }

        for (const auto& item : batch) {
            if (!fanout_running_) break;
            fanout_deliver(item);
        }
    }
}

// ============================================================
// HTTP 客户端工具
// ============================================================

std::string http_transport::http_post(const std::string& host, int port,
                                      const std::string& path, const std::string& body,
                                      int timeout_ms, int max_retries) {
    for (int attempt = 0; attempt <= max_retries; ++attempt) {
        try {
            network::api::http_client_config config;
            config.base_url = "http://" + host + ":" + std::to_string(port);
            config.connect_timeout_ms = timeout_ms;
            config.read_timeout_ms = timeout_ms;

            network::api::http_client client(config);
            auto resp = client.post(path, body, "application/json");

            if (resp.status_code == 200) {
                return resp.body;
            }
        } catch (const std::exception& e) {
            std::cout << "[HTTP_POST] Exception: " << e.what() << std::endl;
        } catch (...) {
            std::cout << "[HTTP_POST] Unknown exception" << std::endl;
        }

        if (attempt < max_retries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
    }
    return "";
}

std::string http_transport::http_get(const std::string& host, int port,
                                     const std::string& path,
                                     int timeout_ms, int max_retries) {
    for (int attempt = 0; attempt <= max_retries; ++attempt) {
        try {
            network::api::http_client_config config;
            config.base_url = "http://" + host + ":" + std::to_string(port);
            config.connect_timeout_ms = timeout_ms;
            config.read_timeout_ms = timeout_ms;

            network::api::http_client client(config);
            auto resp = client.get(path);
            if (resp.status_code == 200) {
                return resp.body;
            }
        } catch (...) {
            // 网络异常：重试
        }
        if (attempt < max_retries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
    }
    return "";
}

std::string http_transport::http_del(const std::string& host, int port,
                                     const std::string& path,
                                     int timeout_ms, int max_retries) {
    for (int attempt = 0; attempt <= max_retries; ++attempt) {
        try {
            network::api::http_client_config config;
            config.base_url = "http://" + host + ":" + std::to_string(port);
            config.connect_timeout_ms = timeout_ms;
            config.read_timeout_ms = timeout_ms;

            network::api::http_client client(config);
            auto resp = client.del(path);
            if (resp.status_code == 200) {
                return resp.body;
            }
        } catch (...) {
            // 网络异常：重试
        }
        if (attempt < max_retries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * (attempt + 1)));
        }
    }
    return "";
}

} // namespace message::node

#endif // DSWY_NODE_ENABLED
