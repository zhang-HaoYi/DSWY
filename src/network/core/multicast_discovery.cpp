/**
 * @file multicast_discovery.cpp
 * @brief UDP 组播发现实现
 */

#include "network/core/multicast_discovery.hpp"
#include "network/platform.hpp"
#include "message/print.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>

#if NETWORK_PLATFORM_WINDOWS
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

namespace network::discovery {

multicast_discovery::multicast_discovery(const multicast_config& config)
    : config_(config)
    , socket_(std::make_unique<udp_socket>())
{}

multicast_discovery::~multicast_discovery() {
    stop();
}

void multicast_discovery::start(const std::string& node_name,
                                 const std::string& node_host,
                                 int node_port) {
    if (running_) return;

    node_name_ = node_name;
    node_host_ = node_host;
    node_port_ = node_port;

    // 绑定组播端口
    auto bind_result = socket_->bind(config_.multicast_port);
    if (!bind_result.ok()) {
        print(MES::_err, "<MulticastDiscovery> 绑定失败: " + bind_result.error_string());
        return;
    }

    // 加入组播组
    struct ip_mreq mreq;
#if NETWORK_PLATFORM_WINDOWS
    if (InetPtonA(AF_INET, config_.multicast_group.c_str(), &mreq.imr_multiaddr) != 1) {
#else
    if (inet_pton(AF_INET, config_.multicast_group.c_str(), &mreq.imr_multiaddr) != 1) {
#endif
        mreq.imr_multiaddr.s_addr = INADDR_ANY;
    }
    // 入组接口保持 INADDR_ANY：本类是通用库，默认由内核按路由选路，
    // 不在此处擅自限定网卡，以免切断跨机发现能力。需要把发现链路限定在
    // 本机的调用方（如 Robot Control）应改用 config_.interface_ip 显式指定。
    if (config_.interface_ip.empty()) {
        mreq.imr_interface.s_addr = INADDR_ANY;
    } else {
        struct in_addr iface_addr;
#if NETWORK_PLATFORM_WINDOWS
        if (InetPtonA(AF_INET, config_.interface_ip.c_str(), &iface_addr) != 1) {
#else
        if (inet_pton(AF_INET, config_.interface_ip.c_str(), &iface_addr) != 1) {
#endif
            print(MES::_war, "<MulticastDiscovery> 接口地址解析失败: " +
                  config_.interface_ip + "，回退内核默认选路");
            iface_addr.s_addr = INADDR_ANY;
        }
        mreq.imr_interface = iface_addr;
    }
    if (setsockopt(socket_->get_handle(), IPPROTO_IP, IP_ADD_MEMBERSHIP,
                   reinterpret_cast<const char*>(&mreq), sizeof(mreq)) < 0) {
        print(MES::_war, "<MulticastDiscovery> 加入组播组失败，可能仅支持本地测试");
    }

    // 同一 socket 兼作公告发送：调用方显式指定接口时，出口也必须绑同一接口，
    // 否则公告仍按默认路由选路，与入组口径不一致。
    if (!config_.interface_ip.empty()) {
        if (setsockopt(socket_->get_handle(), IPPROTO_IP, IP_MULTICAST_IF,
                       reinterpret_cast<const char*>(&mreq.imr_interface),
                       sizeof(mreq.imr_interface)) < 0) {
            print(MES::_war, "<MulticastDiscovery> 组播出口绑定失败，公告可能走默认网卡");
        }
    }

    running_ = true;

    // 启动公告线程
    announcement_thread_ = std::thread([this]() {
        announcement_loop();
    });

    // 启动监听线程
    listening_thread_ = std::thread([this]() {
        listening_loop();
    });

    print(MES::_inf, "<MulticastDiscovery> 启动，组播地址: " +
          config_.multicast_group + ":" + std::to_string(config_.multicast_port));
}

void multicast_discovery::stop() {
    if (!running_) return;
    running_ = false;

    if (socket_) {
        socket_->close();
    }

    if (announcement_thread_.joinable()) {
        announcement_thread_.join();
    }

    if (listening_thread_.joinable()) {
        listening_thread_.join();
    }
}

std::vector<discovered_node> multicast_discovery::get_discovered_nodes() const {
    std::lock_guard lock(nodes_mutex_);
    return discovered_nodes_;
}

void multicast_discovery::set_on_node_discovered(std::function<void(const discovered_node&)> callback) {
    on_node_discovered_ = std::move(callback);
}

void multicast_discovery::set_on_node_lost(std::function<void(const std::string&)> callback) {
    on_node_lost_ = std::move(callback);
}

void multicast_discovery::set_topics_provider(std::function<std::vector<std::string>()> provider) {
    std::lock_guard lock(topics_provider_mutex_);
    topics_provider_ = std::move(provider);
}

void multicast_discovery::announcement_loop() {
    while (running_) {
        // 构建公告消息
        nlohmann::json announcement;
        announcement["name"] = node_name_;
        announcement["host"] = node_host_;
        announcement["port"] = node_port_;
        announcement["timestamp"] = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        // 附带本节点订阅表（供对端做无 Master 模式的组播收发）
        {
            std::lock_guard lock(topics_provider_mutex_);
            if (topics_provider_) {
                announcement["subs"] = topics_provider_();
            }
        }

        std::string data = announcement.dump();
        address dest(config_.multicast_group, config_.multicast_port);
        socket_->send_to(dest,
                        reinterpret_cast<const uint8_t*>(data.data()),
                        data.size());

        std::this_thread::sleep_for(std::chrono::milliseconds(config_.announcement_interval_ms));
    }
}

void multicast_discovery::listening_loop() {
    address sender;
    uint8_t buffer[4096];
    size_t bytes_received = 0;

    while (running_) {
        auto recv_result = socket_->receive_from(sender, buffer, sizeof(buffer), bytes_received);
        if (!recv_result.ok() || bytes_received == 0) {
            continue;
        }

        std::string data(reinterpret_cast<char*>(buffer), bytes_received);
        parse_announcement(data);
    }
}

void multicast_discovery::parse_announcement(const std::string& data) {
    try {
        auto json = nlohmann::json::parse(data);
        discovered_node node;
        node.name = json.value("name", "");
        node.host = json.value("host", "");
        node.port = json.value("port", 0);
        node.last_seen_ms = json.value("timestamp", 0);

        // 解析公告附带的订阅表
        if (json.contains("subs") && json["subs"].is_array()) {
            for (const auto& s : json["subs"]) {
                if (s.is_string()) node.subs.push_back(s.get<std::string>());
            }
        }

        // 忽略自己的公告
        if (node.name == node_name_) return;

        std::lock_guard lock(nodes_mutex_);
        auto it = std::find_if(discovered_nodes_.begin(), discovered_nodes_.end(),
                              [&node](const discovered_node& n) { return n.name == node.name; });

        if (it != discovered_nodes_.end()) {
            it->last_seen_ms = node.last_seen_ms;
            it->subs = std::move(node.subs);  // 订阅表随公告刷新
        } else {
            discovered_nodes_.push_back(node);
            if (on_node_discovered_) {
                on_node_discovered_(node);
            }
        }
    } catch (...) {
        // 解析失败，忽略
    }
}

} // namespace network::discovery
