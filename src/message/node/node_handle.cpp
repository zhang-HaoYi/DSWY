/**
 * @file node_handle.cpp
 * @brief 节点句柄核心逻辑实现
 */

#include "message/node/node_handle.h"
#include "message/node/intra_process_transport.h"
#include "message/node/queue_transport.h"

#ifdef MYLIB_NODE_ENABLED
#include "message/node/http_transport.h"
#endif

#include <stdexcept>

namespace message::node {

// ============================================================
// node_handle::impl — Pimpl 内部实现
// ============================================================

struct node_handle::impl {
    std::string name;
    std::string host;
    int port = 0;
    bool remote = false;
    std::shared_ptr<transport> transport;
    std::shared_ptr<queue_transport> queue_transport_ptr;
    std::string master_host;
    int master_port = -1;
#ifdef MYLIB_NODE_ENABLED
    std::unique_ptr<network::discovery::multicast_discovery> discovery;
#endif

    explicit impl(std::string n)
        : name(std::move(n))
        , transport(std::make_shared<intra_process_transport>())
    {
        transport->start();
    }

#ifdef MYLIB_NODE_ENABLED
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
#ifdef MYLIB_NODE_ENABLED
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

#ifdef MYLIB_NODE_ENABLED
    if (impl_->remote && impl_->transport) {
        auto* http = dynamic_cast<http_transport*>(impl_->transport.get());
        if (http) {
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
#ifdef MYLIB_NODE_ENABLED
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

#ifdef MYLIB_NODE_ENABLED
// ============================================================
// 发现功能
// ============================================================

void node_handle::enable_multicast_discovery(const std::string& group, uint16_t port) {
    network::discovery::multicast_config config;
    config.multicast_group = group;
    config.multicast_port = port;

    impl_->discovery = std::make_unique<network::discovery::multicast_discovery>(config);
    impl_->discovery->start(impl_->name, impl_->host, impl_->port);
}

std::vector<network::discovery::discovered_node> node_handle::discover_peers(int timeout_ms) {
    if (!impl_->discovery) return {};

    std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
    return impl_->discovery->get_discovered_nodes();
}
#endif

} // namespace message::node
