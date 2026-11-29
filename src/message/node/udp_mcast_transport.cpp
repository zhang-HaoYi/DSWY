/**
 * @file udp_mcast_transport.cpp
 * @brief UDP 组播载荷传输层实现（组播 + §4.4 分片/重组）
 */

#include "message/node/udp_mcast_transport.h"

#include "message/node/fragment_codec.h"
#include "message/node/message_base.h"   // normalize_name（topic 归一化口径统一）
#include "network/platform.hpp"     // 引入 winsock2 / netinet，并做平台检测
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

#if NETWORK_PLATFORM_WINDOWS
  #include <ws2tcpip.h>
#else
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
#endif

namespace message::node {

namespace {

/// 接收轮询超时（毫秒）：决定 shutdown 响应延迟与重组清扫粒度
constexpr int kRecvTimeoutMs = 100;
/// 接收缓冲（4 MB）：5 Hz × 128 KB 帧 + 分片突发时降低内核丢包
constexpr int kRecvBufferBytes = 4 * 1024 * 1024;
/// 单次 recvfrom 的临时缓冲（一条数据报最大 kMaxDatagramPayload）
constexpr int kDatagramBufBytes = 2048;

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

// ============================================================
// impl
// ============================================================

struct udp_mcast_transport::impl {
    std::string group;
    std::uint16_t port = 0;

    /// 订阅条目
    struct sub_entry {
        std::string topic;
        bool binary = false;
        std::function<void(const std::string&)> text_cb;
        std::function<void(std::vector<std::uint8_t>)> bin_cb;
    };

    mutable std::mutex mtx_;                      ///< 保护 subs_ / sub_id_to_topic_
    std::unordered_map<std::uint64_t, sub_entry> subs_;
    std::unordered_map<std::uint64_t, std::string> sub_id_to_topic_;
    std::atomic<std::uint64_t> next_sub_id{1};

    std::unique_ptr<reassembler> reasm_;
    /// 发送/接收共用同一张统计表：接收侧由 reassembler 内记账，发送侧在 publish
    /// 里记账。**不能各开一份**，否则 transport::stats() 看不到 rx 计数
    /// （实测取证时 rx_frag 恒 0 的坑）。
    fragment_stats* stats_ = nullptr;

    // ---- 平台 socket ----
    network::handle_type send_sock = SOCKET_INVALID;
    network::handle_type recv_sock = SOCKET_INVALID;
    std::thread recv_thread;
    std::atomic<bool> running{false};
    std::atomic<bool> joined{false};
    std::atomic<std::uint32_t> seq{0};

    mutable std::mutex err_mtx_;
    std::string last_error;

    // 发送侧故障注入（验收用；默认全关，不影响正常路径）
    double fault_drop_rate = 0.0;
    bool fault_reorder = false;
    std::uint32_t rng_state = 0x9E3779B9u;

    /// xorshift32：故障注入用的确定性随机（不引入 <random> 依赖）
    std::uint32_t next_rand() {
        rng_state ^= rng_state << 13;
        rng_state ^= rng_state >> 17;
        rng_state ^= rng_state << 5;
        return rng_state;
    }

    /**
     * @brief 发送一批分片（带可选故障注入）
     * @return 实际发出的片数
     */
    std::size_t send_batch(datagram_list& dgrams) {
        if (fault_reorder && dgrams.size() > 2) {
            for (std::size_t i = dgrams.size(); i > 1; --i) {
                const std::size_t j = next_rand() % i;
                std::swap(dgrams[i - 1], dgrams[j]);
            }
        }
        std::size_t ok = 0;
        for (const auto& d : dgrams) {
            if (fault_drop_rate > 0.0) {
                const double r = static_cast<double>(next_rand() % 100000u) / 100000.0;
                if (r < fault_drop_rate) continue;   // 人为丢片（模拟 UDP 丢包）
            }
            if (send_datagram(d)) ++ok;
        }
        return ok;
    }

    void set_error(const std::string& e) {
        std::lock_guard<std::mutex> lock(err_mtx_);
        last_error = e;
    }

    void close_sockets() {
        if (send_sock != SOCKET_INVALID) {
            network::platform::detail::close_socket(send_sock);
            send_sock = SOCKET_INVALID;
        }
        if (recv_sock != SOCKET_INVALID) {
            network::platform::detail::close_socket(recv_sock);
            recv_sock = SOCKET_INVALID;
        }
    }

    /// 打开发送 socket（UDP，开启组播回环，TTL=1）
    bool open_sender() {
        auto r = network::platform::detail::create_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!r.ok()) {
            set_error("create_socket(send) 失败: " + r.error_string());
            return false;
        }
        send_sock = r.value();
        int loop = 1;
        int ttl = 1;
        setsockopt(static_cast<SOCKET>(send_sock), IPPROTO_IP, IP_MULTICAST_LOOP,
                   reinterpret_cast<const char*>(&loop), sizeof(loop));
        setsockopt(static_cast<SOCKET>(send_sock), IPPROTO_IP, IP_MULTICAST_TTL,
                   reinterpret_cast<const char*>(&ttl), sizeof(ttl));
        return true;
    }

    /// 打开接收 socket（绑定组播端口 + 加入组播组）
    bool open_receiver() {
        auto r = network::platform::detail::create_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!r.ok()) {
            set_error("create_socket(recv) 失败: " + r.error_string());
            return false;
        }
        recv_sock = r.value();

        // 端口复用：同一台机上的多个进程（主程序 + 模拟节点）共享组播端口
        {
            int yes = 1;
            setsockopt(static_cast<SOCKET>(recv_sock), SOL_SOCKET, SO_REUSEADDR,
                       reinterpret_cast<const char*>(&yes), sizeof(yes));
        }
        // 接收缓冲放大（失败不致命）
        {
            int sz = kRecvBufferBytes;
            setsockopt(static_cast<SOCKET>(recv_sock), SOL_SOCKET, SO_RCVBUF,
                       reinterpret_cast<const char*>(&sz), sizeof(sz));
        }
        // 接收超时：让接收线程按 kRecvTimeoutMs 醒来做超时清扫
        network::platform::detail::set_recv_timeout(recv_sock, kRecvTimeoutMs);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(static_cast<SOCKET>(recv_sock), reinterpret_cast<sockaddr*>(&addr),
                 sizeof(addr)) != 0) {
            set_error("bind(" + std::to_string(port) + ") 失败，组播载荷不可接收");
            return false;
        }

        ip_mreq mreq{};
#if NETWORK_PLATFORM_WINDOWS
        if (InetPtonA(AF_INET, group.c_str(), &mreq.imr_multiaddr) != 1) {
#else
        if (inet_pton(AF_INET, group.c_str(), &mreq.imr_multiaddr) != 1) {
#endif
            mreq.imr_multiaddr.s_addr = htonl(INADDR_ANY);
        }
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        if (setsockopt(static_cast<SOCKET>(recv_sock), IPPROTO_IP, IP_ADD_MEMBERSHIP,
                       reinterpret_cast<const char*>(&mreq), sizeof(mreq)) != 0) {
            set_error("IP_ADD_MEMBERSHIP(" + group + ") 失败，可能被防火墙/交换机阻断");
            // 不作为致命错误：单播回环到本机仍能收到（同机多进程验收口径）
            joined = false;
        } else {
            joined = true;
        }
        return true;
    }

    /// 发送一条数据报到组播组
    bool send_datagram(const std::vector<std::uint8_t>& dgram) {
        if (send_sock == SOCKET_INVALID) return false;
        sockaddr_in dest{};
        dest.sin_family = AF_INET;
        dest.sin_port = htons(port);
#if NETWORK_PLATFORM_WINDOWS
        if (InetPtonA(AF_INET, group.c_str(), &dest.sin_addr) != 1) return false;
#else
        if (inet_pton(AF_INET, group.c_str(), &dest.sin_addr) != 1) return false;
#endif
        const int sent = network::platform::detail::send_to_socket(
            send_sock, &dest, sizeof(dest),
            reinterpret_cast<const char*>(dgram.data()), dgram.size());
        return sent >= 0;
    }

    /// 分发一条重组完成的整消息
    void dispatch(const std::string& topic, std::uint8_t flags,
                  std::vector<std::uint8_t> data) {
        const bool binary = (flags & kFragmentFlagBinary) != 0;
        std::vector<std::function<void()>> calls;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            for (const auto& [id, e] : subs_) {
                (void)id;
                if (normalize_name(e.topic) != topic) continue;
                if (binary && e.bin_cb) {
                    auto blob = data;
                    auto cb = e.bin_cb;
                    calls.push_back([cb, blob = std::move(blob)]() { cb(blob); });
                } else if (!binary && e.text_cb) {
                    std::string text(data.begin(), data.end());
                    auto cb = e.text_cb;
                    calls.push_back([cb, text = std::move(text)]() { cb(text); });
                }
            }
        }
        for (auto& c : calls) c();
    }

    /// 接收线程主体
    void recv_loop() {
        std::vector<std::uint8_t> buf(kDatagramBufBytes);
        std::vector<std::uint8_t> assembled;
        std::int64_t last_purge = now_ms();

        while (running.load()) {
            sockaddr_in from{};
            // 注意：platform::detail::receive_from_socket 的 sender_len 是 size_t*，
            // 传 int*（再 reinterpret_cast 成 size_t*）会写 8 字节到 4 字节变量上，
            // Debug 下表现为 "Stack around the variable was corrupted"（实测踩过）。
            size_t from_len = sizeof(from);
            const int got = network::platform::detail::receive_from_socket(
                recv_sock, &from, &from_len,
                reinterpret_cast<char*>(buf.data()), buf.size());

            if (got > 0) {
                const std::size_t n = static_cast<std::size_t>(got);
                // 只处理本分片协议的数据报；发现公告（裸 JSON）静默跳过
                if (is_fragment_datagram(buf.data(), n)) {
                    std::uint8_t flags = 0;
                    std::string topic;
                    assembled.clear();
                    if (reasm_->on_datagram(buf.data(), n, assembled, flags, &topic)) {
                        dispatch(topic, flags, assembled);
                    }
                }
            } else {
                // 超时或无数据：按 100 ms 粒度推进一次超时清扫
                const std::int64_t t = now_ms();
                if (t - last_purge >= kRecvTimeoutMs) {
                    last_purge = t;
                    reasm_->purge();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
    }
};

// ============================================================
// 构造/析构
// ============================================================

udp_mcast_transport::udp_mcast_transport(const std::string& group, std::uint16_t port)
    : impl_(std::make_unique<impl>()) {
    impl_->group = group;
    impl_->port = port;
    impl_->reasm_ = std::make_unique<reassembler>();
    // 发送侧与接收侧共用 reassembler 内的统计表（tx_/rx_ 分字段累加，互不覆盖）
    impl_->stats_ = &impl_->reasm_->stats();
}

udp_mcast_transport::~udp_mcast_transport() {
    shutdown();
}

// ============================================================
// 生命周期
// ============================================================

void udp_mcast_transport::start() {
    if (impl_->running.load()) return;

    // 网络子系统（winsock 初始化）由调用方 network::init() 完成；此处不再重复
    if (!impl_->open_sender()) return;
    if (!impl_->open_receiver()) {
        impl_->close_sockets();
        return;
    }

    impl_->running.store(true);
    impl_->recv_thread = std::thread([this]() { impl_->recv_loop(); });
}

void udp_mcast_transport::shutdown() {
    if (!impl_->running.exchange(false)) {
        impl_->close_sockets();
        return;
    }
    // recv 有 100 ms 超时，join 可在 1 个 tick 内返回
    if (impl_->recv_thread.joinable()) impl_->recv_thread.join();
    impl_->close_sockets();
    impl_->reasm_->purge();
    impl_->reasm_->clear_pending();
}

bool udp_mcast_transport::is_running() const {
    return impl_->running.load();
}

const char* udp_mcast_transport::get_type() const {
    return "udp_mcast";
}

const std::string& udp_mcast_transport::get_group() const {
    return impl_->group;
}

std::uint16_t udp_mcast_transport::get_port() const {
    return impl_->port;
}

bool udp_mcast_transport::joined() const {
    return impl_->joined.load();
}

std::string udp_mcast_transport::last_error() const {
    std::lock_guard<std::mutex> lock(impl_->err_mtx_);
    return impl_->last_error;
}

fragment_stats& udp_mcast_transport::stats() {
    return *impl_->stats_;
}

const fragment_stats& udp_mcast_transport::stats() const {
    return *impl_->stats_;
}

// ============================================================
// 发布
// ============================================================

void udp_mcast_transport::publish(const std::string& topic, const std::string& data) {
    // §4.4：JSON 走单数据报路径，超限报错而非分片。
    // 单数据报 1400 B 上限是**含 32 B 分片头**的口径，故 JSON 净荷上限是扣头后的
    // kMaxFragmentBody(=1368)；若按 1400 判，1369–1400 B 的 JSON 会做出一条
    // >1400 B 的数据报，接收侧按畸形整条丢弃（发送放行/接收丢弃的静默黑洞）。
    if (data.size() > kMaxFragmentBody) {
        impl_->stats_->add_malformed(normalize_name(topic));
        print(MES::_war, "<udp_mcast> JSON 载荷超单数据报净荷上限已丢弃（§4.4：JSON 不分片）: " +
                         normalize_name(topic) + " bytes=" + std::to_string(data.size()) +
                         " cap=" + std::to_string(kMaxFragmentBody));
        return;
    }
    if (!impl_->running.load() && impl_->send_sock == SOCKET_INVALID) return;

    datagram_list dgrams;
    const std::uint32_t seq = ++impl_->seq;
    fragment_message(topic, seq, /*binary=*/false,
                     reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), dgrams);
    const std::size_t ok = impl_->send_batch(dgrams);
    impl_->stats_->add_tx(normalize_name(topic), ok, data.size(), ok == dgrams.size());
}

void udp_mcast_transport::publish_binary(const std::string& topic,
                                         const std::vector<std::uint8_t>& blob) {
    if (!impl_->running.load() && impl_->send_sock == SOCKET_INVALID) return;

    datagram_list dgrams;
    const std::uint32_t seq = ++impl_->seq;
    fragment_message(topic, seq, /*binary=*/true,
                     blob.data(), blob.size(), dgrams);
    const std::size_t ok = impl_->send_batch(dgrams);
    impl_->stats_->add_tx(normalize_name(topic), ok, blob.size(), ok == dgrams.size());
}

// ============================================================
// 订阅
// ============================================================

std::uint64_t udp_mcast_transport::subscribe(
    const std::string& topic, std::function<void(const std::string&)> callback) {
    const std::string key = normalize_name(topic);
    const std::uint64_t id = impl_->next_sub_id++;
    {
        std::lock_guard<std::mutex> lock(impl_->mtx_);
        impl::sub_entry e;
        e.topic = key;
        e.binary = false;
        e.text_cb = std::move(callback);
        impl_->subs_[id] = std::move(e);
        impl_->sub_id_to_topic_[id] = key;
    }
    impl_->reasm_->register_topic(key);
    return id;
}

std::uint64_t udp_mcast_transport::subscribe_binary(
    const std::string& topic,
    std::function<void(std::vector<std::uint8_t>)> callback) {
    const std::string key = normalize_name(topic);
    const std::uint64_t id = impl_->next_sub_id++;
    {
        std::lock_guard<std::mutex> lock(impl_->mtx_);
        impl::sub_entry e;
        e.topic = key;
        e.binary = true;
        e.bin_cb = std::move(callback);
        impl_->subs_[id] = std::move(e);
        impl_->sub_id_to_topic_[id] = key;
    }
    impl_->reasm_->register_topic(key);
    return id;
}

void udp_mcast_transport::unsubscribe(std::uint64_t id) {
    std::string key;
    {
        std::lock_guard<std::mutex> lock(impl_->mtx_);
        auto it = impl_->sub_id_to_topic_.find(id);
        if (it == impl_->sub_id_to_topic_.end()) return;
        key = it->second;
        impl_->sub_id_to_topic_.erase(it);
        impl_->subs_.erase(id);
    }
    // 该 topic 若无其它订阅者，撤销重组登记（顺带丢弃未完成消息）
    bool still = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mtx_);
        for (const auto& [sid, e] : impl_->subs_) {
            (void)sid;
            if (normalize_name(e.topic) == key) { still = true; break; }
        }
    }
    if (!still) impl_->reasm_->unregister_topic(key);
}

std::vector<std::string> udp_mcast_transport::get_subscribed_topics() const {
    std::lock_guard<std::mutex> lock(impl_->mtx_);
    std::vector<std::string> out;
    out.reserve(impl_->sub_id_to_topic_.size());
    for (const auto& [id, t] : impl_->sub_id_to_topic_) {
        (void)id;
        if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    }
    return out;
}

void udp_mcast_transport::register_topic(const std::string& topic) {
    impl_->reasm_->register_topic(topic);
}

// ============================================================
// Service（组播传输不承载 RPC：如实返回不支持）
// ============================================================

void udp_mcast_transport::advertise_service(
    const std::string& name, std::function<std::string(const std::string&)> handler) {
    (void)name;
    (void)handler;
    // 本 transport 只负责 topic 收发；RPC 请用 http_transport（transport 注册位可扩展）
}

std::string udp_mcast_transport::call_service(const std::string& host, int port,
                                              const std::string& service_name,
                                              const std::string& request,
                                              int timeout_ms) {
    (void)host;
    (void)port;
    (void)service_name;
    (void)request;
    (void)timeout_ms;
    return "";
}

bool udp_mcast_transport::supports_binary() const {
    return true;
}

void udp_mcast_transport::set_tx_fault(double drop_rate, bool reorder) {
    impl_->fault_drop_rate = (drop_rate > 0.0) ? (drop_rate > 1.0 ? 1.0 : drop_rate) : 0.0;
    impl_->fault_reorder = reorder;
}

} // namespace message::node
