/**
 * @file node_handle.cpp
 * @brief 节点句柄核心逻辑实现
 */

#include <debug/debug_config.hpp>
#include "message/node/node_handle.h"
#include "message/node/intra_process_transport.h"
#include "message/node/queue_transport.h"

#ifdef DSWY_NODE_ENABLED
#include "message/node/http_transport.h"
#include "message/node/udp_mcast_transport.h"
#endif

#include <stdexcept>
#include <algorithm>

namespace message::node {

// ============================================================
// node_handle::impl — Pimpl 内部实现
// ============================================================

struct node_handle::impl {
    std::string name;
    std::string host;
    int port = 0;
    bool remote = false;
    std::string ns;  ///< 命名空间前缀（空 = 未启用）
    std::shared_ptr<transport> transport;
    std::shared_ptr<queue_transport> queue_transport_ptr;
    std::string master_host;
    int master_port = -1;
#ifdef DSWY_NODE_ENABLED
    std::unique_ptr<network::discovery::multicast_discovery> discovery;
    std::shared_ptr<udp_mcast_transport> mcast;   ///< §4.4 组播载荷 transport
#endif

    explicit impl(std::string n)
        : name(std::move(n))
        , transport(std::make_shared<intra_process_transport>())
    {
        transport->start();
    }

#ifdef DSWY_NODE_ENABLED
    impl(std::string n, std::string h, int p)
        : name(std::move(n))
        , host(std::move(h))
        , port(p)
        , remote(true)
    {
        transport = std::make_shared<http_transport>(host, port);
        transport->start();
        // bind_to_any_port 可能修改了实际端口，同步回去
        if (port == 0) {
            auto* http = dynamic_cast<http_transport*>(transport.get());
            if (http) port = http->get_port();
        }
    }
#endif

    ~impl() {
        // 先停组播载荷（其接收线程会在 discovery 释放前退出，避免回调踩空）
        if (mcast) {
            mcast->shutdown();
        }
        if (transport) {
            transport->shutdown();
        }
    }
};

// ============================================================
// 构造/析构
// ============================================================

node_handle::node_handle(std::unique_ptr<impl> p)
    : impl_(std::move(p))
{}

node_handle::~node_handle() = default;

// ============================================================
// 工厂方法
// ============================================================

std::shared_ptr<node_handle> node_handle::create(const std::string& name) {
    auto p = std::make_unique<impl>(name);
    return std::shared_ptr<node_handle>(new node_handle(std::move(p)));
}

std::shared_ptr<node_handle> node_handle::create(
    const std::string& name, const std::string& host, int port) {
#ifdef DSWY_NODE_ENABLED
    auto p = std::make_unique<impl>(name, host, port);
    return std::shared_ptr<node_handle>(new node_handle(std::move(p)));
#else
    // 没有 httplib 时退化为同进程模式
    (void)host;
    (void)port;
    auto p = std::make_unique<impl>(name);
    return std::shared_ptr<node_handle>(new node_handle(std::move(p)));
#endif
}

std::shared_ptr<node_handle> node_handle::create(const std::string& name,
                                                  node_mode mode) {
    auto p = std::make_unique<impl>(name);

    if (mode == node_mode::async) {
        auto qt = std::make_shared<queue_transport>();
        qt->start();
        p->transport = qt;
        p->queue_transport_ptr = qt;
    }
    // sync 模式使用 impl 构造函数中默认创建的 intra_process_transport

    return std::shared_ptr<node_handle>(new node_handle(std::move(p)));
}

// ============================================================
// Master
// ============================================================

void node_handle::connect_master(const std::string& host, int port) {
    impl_->master_host = host;
    impl_->master_port = port;

#ifdef DSWY_NODE_ENABLED
    if (impl_->remote && impl_->transport) {
        auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
        if (http) {
            // 下发 Master 地址给传输层（订阅注册 + 发布扇出由此生效）
            http->set_master(host, port, impl_->name);

            // 通过 Master REST API 注册节点
            nlohmann::json reg;
            reg["name"] = impl_->name;
            reg["host"] = http->get_host();
            reg["port"] = http->get_port();
            http->http_post(host, port, "/node/register", reg.dump());
        }
    }
#endif
}

// ============================================================
// 生命周期
// ============================================================

void node_handle::spin() {
    if (!impl_->transport) return;
    // 对于 intra_process_transport，spin 为空操作
    // 对于 http_transport，spin 会阻塞在 server 线程中
    impl_->transport->start();

    // 如果是 HTTP 模式，等待服务器线程
#ifdef DSWY_NODE_ENABLED
    if (impl_->remote) {
        auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
        if (http) {
            // HTTP 服务器已在 start() 中启动到独立线程
            // 此处阻塞等待 shutdown
            while (http->is_running()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }
#endif
}

void node_handle::spin_once() {
    // async 模式：驱动队列消费
    if (impl_->queue_transport_ptr) {
        impl_->queue_transport_ptr->spin_once();
    }
    // intra_process/http_transport 无事件循环，直接返回
}

void node_handle::shutdown() {
    if (impl_->transport) {
        impl_->transport->shutdown();
    }
}

// ============================================================
// 查询
// ============================================================

std::string node_handle::get_name() const { return impl_->name; }
std::string node_handle::get_host() const { return impl_->host; }
int node_handle::get_port() const { return impl_->port; }
bool node_handle::is_remote() const { return impl_->remote; }

std::shared_ptr<transport> node_handle::get_transport() {
    return impl_->transport;
}

// ============================================================
// 命名空间 / 定向组播
// ============================================================

void node_handle::set_namespace(const std::string& ns) {
    impl_->ns = ns;
}

std::string node_handle::get_namespace() const {
    return impl_->ns;
}

std::string node_handle::qualify(const std::string& name) const {
    if (impl_->ns.empty()) return name;

    std::string ns = impl_->ns;
    while (!ns.empty() && ns.back() == '/') {
        ns.pop_back();
    }
    if (ns.empty()) return name;

    // 统一规范化：ns 去尾 '/'，name 去前导 '/'
    std::string key = name;
    while (!key.empty() && key.front() == '/') {
        key.erase(key.begin());
    }
    return ns + "/" + key;
}

int node_handle::publish_to_raw(const std::vector<std::string>& node_names,
                                const std::string& topic, const std::string& data) {
#ifdef DSWY_NODE_ENABLED
    auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
    if (!http) return 0;
    return http->publish_to(node_names, topic, data);
#else
    (void)node_names;
    (void)topic;
    (void)data;
    return 0;
#endif
}

#ifdef DSWY_NODE_ENABLED
// ============================================================
// 发现功能
// ============================================================

void node_handle::enable_multicast_discovery(const std::string& group, uint16_t port) {
    network::discovery::multicast_config config;
    config.multicast_group = group;
    config.multicast_port = port;

    impl_->discovery = std::make_unique<network::discovery::multicast_discovery>(config);

    // 公告附带本节点订阅表（无 Master 模式的组播收发兜底）
    auto transport = impl_->transport;
    impl_->discovery->set_topics_provider([transport]() {
        return transport->get_subscribed_topics();
    });

    impl_->discovery->start(impl_->name, impl_->host, impl_->port);

    // http 传输层：无 Master 订阅缓存时，按发现节点公告的 subs 扇出兜底。
    // 生命周期：~impl 先 transport->shutdown()（扇出线程已停、不再回调），
    // 后析构 discovery，故 provider 不会在 discovery 释放后被调用。
    auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
    if (http) {
        auto* discovery = impl_->discovery.get();
        http->set_peer_provider([discovery](const std::string& topic) {
            std::vector<std::pair<std::string, int>> targets;
            if (!discovery) return targets;
            for (const auto& n : discovery->get_discovered_nodes()) {
                for (const auto& t : n.subs) {
                    if (t == topic) {
                        targets.emplace_back(n.host, n.port);
                        break;
                    }
                }
            }
            return targets;
        });
    }
}

void node_handle::enable_multicast_discovery(const std::string& group, uint16_t port,
                                             const std::string& iface_ip) {
    network::discovery::multicast_config config;
    config.multicast_group = group;
    config.multicast_port = port;
    config.interface_ip = iface_ip;

    impl_->discovery = std::make_unique<network::discovery::multicast_discovery>(config);

    auto transport = impl_->transport;
    impl_->discovery->set_topics_provider([transport]() {
        return transport->get_subscribed_topics();
    });

    impl_->discovery->start(impl_->name, impl_->host, impl_->port);

    auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
    if (http) {
        auto* discovery = impl_->discovery.get();
        http->set_peer_provider([discovery](const std::string& topic) {
            std::vector<std::pair<std::string, int>> targets;
            if (!discovery) return targets;
            for (const auto& n : discovery->get_discovered_nodes()) {
                for (const auto& t : n.subs) {
                    if (t == topic) {
                        targets.emplace_back(n.host, n.port);
                        break;
                    }
                }
            }
            return targets;
        });
    }
}

std::vector<network::discovery::discovered_node> node_handle::discover_peers(int timeout_ms) {
    if (!impl_->discovery) return {};

    std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
    return impl_->discovery->get_discovered_nodes();
}

bool node_handle::enable_udp_mcast(const std::string& group, uint16_t port) {
    if (impl_->mcast) {
        impl_->mcast->shutdown();
        impl_->mcast.reset();
    }
    impl_->mcast = std::make_shared<udp_mcast_transport>(group, port);
    impl_->mcast->start();
    if (!impl_->mcast->is_running()) {
        impl_->mcast.reset();
        return false;
    }
    // 公告的 subs 表补上组播订阅（无 Master 模式下对端据此判断谁在收）
    if (impl_->discovery) {
        auto mcast = impl_->mcast;
        auto base = impl_->transport;
        impl_->discovery->set_topics_provider([mcast, base]() {
            std::vector<std::string> topics = base ? base->get_subscribed_topics()
                                                   : std::vector<std::string>{};
            if (mcast) {
                for (const auto& t : mcast->get_subscribed_topics()) {
                    if (std::find(topics.begin(), topics.end(), t) == topics.end()) {
                        topics.push_back(t);
                    }
                }
            }
            return topics;
        });
    }
    return true;
}

std::shared_ptr<transport> node_handle::get_mcast_transport() const {
    return impl_->mcast;
}

bool node_handle::enable_udp_mcast(const std::string& group, uint16_t port,
                                   const std::string& iface_ip) {
    if (impl_->mcast) {
        impl_->mcast->shutdown();
        impl_->mcast.reset();
    }
    impl_->mcast = std::make_shared<udp_mcast_transport>(group, port);
    // 接口必须在 start() 之前指定：start() 内据此设置 IP_MULTICAST_IF 与
    // imr_interface，启动后再设不影响已打开的 socket
    impl_->mcast->set_multicast_interface(iface_ip);
    impl_->mcast->start();
    if (!impl_->mcast->is_running()) {
        impl_->mcast.reset();
        return false;
    }
    if (impl_->discovery) {
        auto mcast = impl_->mcast;
        auto base = impl_->transport;
        impl_->discovery->set_topics_provider([mcast, base]() {
            std::vector<std::string> topics = base ? base->get_subscribed_topics()
                                                   : std::vector<std::string>{};
            if (mcast) {
                for (const auto& t : mcast->get_subscribed_topics()) {
                    if (std::find(topics.begin(), topics.end(), t) == topics.end()) {
                        topics.push_back(t);
                    }
                }
            }
            return topics;
        });
    }
    return true;
}
#endif

} // namespace message::node
