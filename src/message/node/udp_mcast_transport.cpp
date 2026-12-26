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

// STANDARDS §1.4/§7：message::node 视为笔误，本 TU 统一以 MES::node 称呼。
// 头文件仍声明历史命名空间 message::node，用嵌套命名空间别名映射到同一实体，
// 不改变未触碰头文件与其他 TU 的符号（§0 渐进整改，不扩大违规面）。
namespace MES { namespace node = message::node; }

namespace message::node {

namespace {

/// 接收轮询超时（毫秒）：决定 shutdown 响应延迟与重组清扫粒度
constexpr int kRecvTimeoutMs = 100;
/// 接收缓冲（4 MB）：5 Hz × 128 KB 帧 + 分片突发时降低内核丢包
constexpr int kRecvBufferBytes = 4 * 1024 * 1024;
/// 发送缓冲（4 MB，与接收侧对称）：系统默认仅 64 KB，而一帧 900 KB 的二进制
/// 载荷切成 674 片后是一次性突发，缓冲装不下会让逐片 sendto 阻塞等内核排水。
constexpr int kSendBufferBytes = 4 * 1024 * 1024;
/// 单次 recvfrom 的临时缓冲（一条数据报最大 kMaxDatagramPayload）
constexpr int kDatagramBufBytes = 2048;
/// 发送 socket 超时（毫秒）：SO_SNDTIMEO 兜底，避免内核发送缓冲满时 sendto
/// 无限阻塞，把 depth/image 定时器永久钉死在发送链上
constexpr std::uint32_t kSendTimeoutMs = 1000;
/// 整帧发送预算（毫秒）：SO_SNDTIMEO 逐片生效，674 片突发最坏原本可达 674s；
/// 整帧预算把上限压到 kSendBatchBudgetMs + 单片 kSendTimeoutMs，避免发送定时器被钉死
constexpr std::uint32_t kSendBatchBudgetMs = 3000;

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

    /// 组播出口/入组接口（点分十进制）：空串表示未指定，走内核默认选路，
    /// 与历史行为一致；调用方显式 set_multicast_interface 后才绑定该接口。
    std::string iface_ip;
    /// 出口接口解析结果（启动期算一次，发送与接收两侧共用；未指定时不使用）
    in_addr iface_addr{};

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
    // sock_mtx_ 保护 send_sock/recv_sock 的打开与关闭，并与 send_datagram 的
    // send_to_socket 串行：防止 shutdown 的 close_sockets 在发送在途时关闭并
    // 复用句柄（UAF / 向陌生 fd 写入）。SO_SNDTIMEO 保证持锁发送有界。
    mutable std::mutex sock_mtx_;
    network::handle_type send_sock = SOCKET_INVALID;
    network::handle_type recv_sock = SOCKET_INVALID;

    /// 发送目标地址（启动期解析一次并缓存）：大帧 674 片/帧的热路径不再逐片做地址解析
    sockaddr_in tx_dest{};
    /// tx_dest 就绪标志：release 写 / acquire 读，保证多线程发送时看到的是完整 sockaddr_in
    std::atomic<bool> tx_dest_ready{false};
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

    /// 发送失败取证：从 MLFG 分片头取消息序号与片号，落 [ERR]（含 socket 错误）
    void log_send_failure(const std::vector<std::uint8_t>& dgram, const std::string& reason) {
        fragment_header header;
        std::uint32_t msg_seq = 0;
        std::uint16_t frag_idx = 0;
        std::uint16_t frag_count = 0;
        if (decode_header(dgram.data(), dgram.size(), header)) {
            msg_seq = header.msg_seq;
            frag_idx = header.frag_idx;
            frag_count = header.frag_count;
        }
        print(MES::_err, "<udp_mcast> [ERR] 发送失败 msg_seq={} frag={}/{} reason={}",
              msg_seq, frag_idx, frag_count, reason);
        set_error("sendto 失败 msg_seq=" + std::to_string(msg_seq) + " frag=" +
                  std::to_string(frag_idx) + "/" + std::to_string(frag_count) +
                  ": " + reason);
    }

    /**
     * @brief 发送一批分片（带可选故障注入与整帧发送预算）
     * @return 实际发出的片数
     */
    std::size_t send_batch(datagram_list& dgrams) {
        if (fault_reorder && dgrams.size() > 2) {
            for (std::size_t i = dgrams.size(); i > 1; --i) {
                const std::size_t j = next_rand() % i;
                std::swap(dgrams[i - 1], dgrams[j]);
            }
        }
        // 整帧预算：与 sock_mtx_ 顺序一致地逐片发送，超时即停止本帧余下分片
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(kSendBatchBudgetMs);
        std::size_t ok = 0;
        for (const auto& d : dgrams) {
            if (fault_drop_rate > 0.0) {
                const double r = static_cast<double>(next_rand() % 100000u) / 100000.0;
                if (r < fault_drop_rate) continue;   // 人为丢片（模拟 UDP 丢包）
            }
            if (send_datagram(d, deadline)) ++ok;
        }
        return ok;
    }

    void set_error(const std::string& e) {
        std::lock_guard<std::mutex> lock(err_mtx_);
        last_error = e;
    }

    void close_sockets() {
        std::lock_guard<std::mutex> lock(sock_mtx_);
        if (send_sock != SOCKET_INVALID) {
            network::platform::detail::close_socket(send_sock);
            send_sock = SOCKET_INVALID;
        }
        if (recv_sock != SOCKET_INVALID) {
            network::platform::detail::close_socket(recv_sock);
            recv_sock = SOCKET_INVALID;
        }
    }

    /**
     * @brief 解析组播出口/入组接口地址（启动期一次）
     *
     * 仅在调用方显式指定接口时执行。未指定（iface_ip 为空）直接返回 true，
     * 不设置任何选项，发送与接收都保持内核默认选路，与历史行为完全一致。
     * 显式指定后解析失败即返回 false 并终止启动：此时无法保证流量走预期
     * 接口，继续跑等于放任组播落到非预期网卡。
     */
    bool resolve_iface_addr() {
        if (iface_ip.empty()) return true;
#if NETWORK_PLATFORM_WINDOWS
        if (InetPtonA(AF_INET, iface_ip.c_str(), &iface_addr) != 1) {
#else
        if (inet_pton(AF_INET, iface_ip.c_str(), &iface_addr) != 1) {
#endif
            set_error("组播出口接口地址解析失败: " + iface_ip +
                      "，无法保证流量走指定接口，拒绝启动");
            return false;
        }
        return true;
    }

    /// 打开发送 socket（UDP，开回环，TTL=1；显式指定接口时绑该接口）
    /// 全部 setsockopt 与赋值都在 sock_mtx_ 内完成，消除与并发 shutdown/close_sockets 的竞态
    bool open_sender() {
        auto r = network::platform::detail::create_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!r.ok()) {
            set_error("create_socket(send) 失败: " + r.error_string());
            return false;
        }
        std::lock_guard<std::mutex> lock(sock_mtx_);
        send_sock = r.value();
        // 失败路径直接在本锁内关闭句柄，不可调 close_sockets（会重复加锁死锁）
        const auto close_send_only = [this]() {
            network::platform::detail::close_socket(send_sock);
            send_sock = SOCKET_INVALID;
        };
        // 发送超时兜底：设置失败视为致命，避免无界 sendto 卡死发送定时器
        const auto to = network::platform::detail::set_send_timeout(send_sock, kSendTimeoutMs);
        if (!to.ok()) {
            set_error("SO_SNDTIMEO(" + std::to_string(kSendTimeoutMs) + ") 设置失败: " +
                      to.error_string());
            close_send_only();
            return false;
        }
        int loop = 1;
        int ttl = 1;
        setsockopt(static_cast<SOCKET>(send_sock), IPPROTO_IP, IP_MULTICAST_LOOP,
                   reinterpret_cast<const char*>(&loop), sizeof(loop));
        setsockopt(static_cast<SOCKET>(send_sock), IPPROTO_IP, IP_MULTICAST_TTL,
                   reinterpret_cast<const char*>(&ttl), sizeof(ttl));

        // 发送缓冲放大到与接收侧对称的量级。实测该设置能成功授予 4 MB，但对本机
        // 回环组播的单帧 publish 耗时无实质改善：决定性实验证明 674 片突发的耗时
        // 与订阅方数量正相关（0 订阅方约 8 ms、3 订阅方约 100~220 ms），与缓冲区
        // 容量无关——真正的成本是回环向各订阅 socket 的扇出复制，而非缓冲装不下
        // 导致的逐片阻塞（旧归因已被否证，勿再沿此方向加大缓冲）。失败不致命，
        // 仅留错误信息供诊断。
        if (!network::platform::detail::set_send_buffer_size(send_sock,
                                                            kSendBufferBytes)
                 .ok()) {
            set_error("SO_SNDBUF(" + std::to_string(kSendBufferBytes) +
                      ") 设置失败，发送缓冲采用系统默认（实测对回环扇出耗时无实质影响）");
        }

        // 仅在调用方显式指定接口时才设 IP_MULTICAST_IF。不设此项时出口由内核
        // 按默认路由选路，本机同时存在以太网与 WLAN 且 metric 相同时不保证选
        // 回环，组播可能直接落到物理网卡进入局域网：IP_MULTICAST_TTL=1 只阻止
        // 跨路由转发，并不阻止上局域网。
        //
        // 指定后设置失败必须致命：静默失败会让流量继续走非预期接口，与调用方
        // 指定该接口的意图直接冲突；此处不沿用 IP_ADD_MEMBERSHIP 的非致命口径，
        // 宁可启动失败也不带病运行。
        if (!iface_ip.empty()) {
            if (setsockopt(static_cast<SOCKET>(send_sock), IPPROTO_IP, IP_MULTICAST_IF,
                           reinterpret_cast<const char*>(&iface_addr),
                           sizeof(iface_addr)) != 0) {
                const auto e = network::platform::detail::get_last_error();
                set_error("IP_MULTICAST_IF(" + iface_ip + ") 设置失败: " + e.error_string() +
                          "；组播出口未绑定到指定接口，拒绝启动");
                close_send_only();
                return false;
            }
        }
        return true;
    }

    /// 打开接收 socket（绑定组播端口 + 加入组播组）
    bool open_receiver() {
        auto r = network::platform::detail::create_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!r.ok()) {
            set_error("create_socket(recv) 失败: " + r.error_string());
            return false;
        }
        std::lock_guard<std::mutex> lock(sock_mtx_);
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
        // 入组接口：调用方显式指定时绑该接口（与发送侧 IP_MULTICAST_IF 同口径），
        // 未指定时保持 INADDR_ANY 由内核选路，与历史行为一致。
        // 指定为回环时同机多进程仍能收到（组播回环语义），跨机收不到，这是
        // 调用方把链路限定在本机的预期结果，不是缺陷。
        if (iface_ip.empty()) {
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        } else {
            mreq.imr_interface = iface_addr;
        }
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

    /**
     * @brief 预解析发送目标地址（启动期一次性完成，发送热路径只做复用）
     *
     * 大帧 921600+20 B 切成 674 片，原先每片都做一次地址解析。改为启动期解析一次、
     * 发送期只读缓存，语义不变：解析失败在此阶段报错并使 start() 失败，不退化成
     * 每片静默失败。
     *
     * 实测口径（本机回环）：674 次 InetPtonA 约 0.04 ms，同规模 674 次 sendto 约
     * 8.1 ms。故本改动消除的是每帧 674 次重复解析，属确定性开销削减；它不构成
     * 单帧 publish 79 ms 的主要成因，频率上限另受发送路径与调度支配。
     */
    bool prepare_tx_dest() {
        sockaddr_in dest{};
        dest.sin_family = AF_INET;
        dest.sin_port = htons(port);
#if NETWORK_PLATFORM_WINDOWS
        if (InetPtonA(AF_INET, group.c_str(), &dest.sin_addr) != 1) {
#else
        if (inet_pton(AF_INET, group.c_str(), &dest.sin_addr) != 1) {
#endif
            set_error("组播组地址解析失败: " + group + "，发送目标不可用");
            tx_dest_ready.store(false, std::memory_order_release);
            return false;
        }
        tx_dest = dest;
        // release 写：此后任何线程 acquire 读到 true 即能看到完整的 tx_dest
        tx_dest_ready.store(true, std::memory_order_release);
        return true;
    }

    /// 发送一条数据报到组播组（复用启动期缓存的发送目标地址，受整帧预算约束）
    bool send_datagram(const std::vector<std::uint8_t>& dgram,
                       std::chrono::steady_clock::time_point deadline) {
        if (dgram.empty()) return false;
        if (!tx_dest_ready.load(std::memory_order_acquire)) {
            log_send_failure(dgram, "发送目标地址未就绪");
            return false;
        }
        // 组播组地址与端口在构造后不再变化（无 setter），缓存无需重解析；
        // 副本读取配合上面的 acquire 屏障，多线程发送时拿到的是一致的 sockaddr_in
        const sockaddr_in dest = tx_dest;
        // 持锁发送：close_sockets 必须等当前 sendto 返回（受 SO_SNDTIMEO 约束）
        // 才能关闭句柄，消除发送与关闭之间的句柄复用竞态。
        std::lock_guard<std::mutex> lock(sock_mtx_);
        if (send_sock == SOCKET_INVALID) {
            log_send_failure(dgram, "发送 socket 未打开或已关闭");
            return false;
        }
        const auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining_ms <= 0) {
            log_send_failure(dgram, "整帧发送预算耗尽(" +
                             std::to_string(kSendBatchBudgetMs) + "ms，单片上限 " +
                             std::to_string(kSendTimeoutMs) + "ms)");
            return false;
        }
        // 预算尾段收紧单片 SO_SNDTIMEO，且只在 sock_mtx_ 内改，避免超过整帧预算；
        // 发送结束立即恢复 kSendTimeoutMs，供下一帧使用
        const bool tight = remaining_ms < static_cast<std::int64_t>(kSendTimeoutMs);
        if (tight) {
            network::platform::detail::set_send_timeout(
                send_sock, static_cast<std::uint32_t>(remaining_ms));
        }
        const int sent = network::platform::detail::send_to_socket(
            send_sock, &dest, sizeof(dest),
            reinterpret_cast<const char*>(dgram.data()), dgram.size());
        // 立即取 socket 错误，避免后续 setsockopt 覆盖 WSAGetLastError/errno
        const std::string sock_err = (sent < 0)
            ? network::platform::detail::get_last_error().error_string()
            : std::string();
        if (tight) {
            network::platform::detail::set_send_timeout(send_sock, kSendTimeoutMs);
        }
        if (sent < 0) {
            log_send_failure(dgram, "sendto 错误=" + sock_err + "（含 SO_SNDTIMEO 超时）");
            return false;
        }
        return true;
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

    // 发送目标地址在启动期解析一次：失败即启动失败（保持原有解析失败语义，
    // 不退化成每片静默失败）。必须在 open_sender 之前，发送路径依赖该缓存。
    if (!impl_->prepare_tx_dest()) return;

    // 组播出口接口同样在启动期解析一次：发送侧 IP_MULTICAST_IF 与接收侧
    // imr_interface 共用同一份地址，两处口径必须一致
    if (!impl_->resolve_iface_addr()) return;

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
    if (!impl_->running.load()) return;

    datagram_list dgrams;
    const std::uint32_t seq = ++impl_->seq;
    fragment_message(topic, seq, /*binary=*/false,
                     reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), dgrams);
    const std::size_t ok = impl_->send_batch(dgrams);
    impl_->stats_->add_tx(normalize_name(topic), ok, data.size(), ok == dgrams.size());
}

void udp_mcast_transport::publish_binary(const std::string& topic,
                                         const std::vector<std::uint8_t>& blob) {
    if (!impl_->running.load()) return;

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

void udp_mcast_transport::set_multicast_interface(const std::string& ip) {
    // 仅在启动前生效：socket 打开后再改不影响已设定的 IP_MULTICAST_IF
    if (impl_->running.load()) return;
    if (ip.empty()) return;
    impl_->iface_ip = ip;
}

void udp_mcast_transport::set_tx_fault(double drop_rate, bool reorder) {
    impl_->fault_drop_rate = (drop_rate > 0.0) ? (drop_rate > 1.0 ? 1.0 : drop_rate) : 0.0;
    impl_->fault_reorder = reorder;
}

} // namespace message::node (MES::node alias in this TU)
