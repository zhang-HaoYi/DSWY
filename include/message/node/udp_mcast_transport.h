#pragma once

/**
 * @file udp_mcast_transport.h
 * @brief UDP 组播载荷传输层 — 让组播真正承载二进制/文本载荷（方案 §4.4）
 *
 * 定位（方案 §4.3 反哺归属表「分片/重组传输层 → message」）：
 *   http_transport 的跨进程扇出逐个 HTTP POST，**不承载 §4.4 的 UDP 分片**；
 *   本类实现同一 transport 接口，但 payload 走「组播组 + 分片/重组」：
 *
 *   publish(topic, data)        — 文本载荷（JSON）：≤1368 B 单数据报；
 *                                 >1368 B 按 §4.4 报错丢弃（JSON 不分片）
 *   publish_binary(topic, blob) — 二进制载荷：>1368 B 自动分片（128 KB → 96 片）
 *   subscribe(topic, cb)        — 加入组播组收片 → 重组 → 文本回调
 *   subscribe_binary(topic, cb) — 同上，回调拿到原始字节
 *
 * 与 http_transport 的关系：**并存、不替代**。小状态 JSON 仍可走 http_transport
 * （Master 订阅注册 / 发现公告 subs 兜底），大数据走本类；选路由使用方决定
 * （同一 topic 只绑定一种 transport，由 node_handle 的 typed 接口保证）。
 *
 * 实现要点：
 *   · 发送 socket 开 IP_MULTICAST_LOOP=1，同机多进程可收；出口接口默认由
 *     内核按路由选路，需要限定在本机时由调用方 set_multicast_interface 指定；
 *   · 接收 socket 绑定组播端口（SO_REUSEADDR，多进程共享同一组播端口）并
 *     IP_ADD_MEMBERSHIP 加入组（入组接口随 set_multicast_interface 口径）；
 *     接收缓冲放大到 4 MB，降低高频大帧的丢包；
 *   · 接收线程每 100 ms 轮询一次（recv 超时 100 ms），顺带清扫 500 ms 重组超时；
 *   · 组播端口上同时存在发现公告（JSON）：魔数不匹配的数据报**静默丢弃**，
 *     不计入分片丢弃率（见 reassembler::on_datagram 注释）。
 *
 * 平台：Windows 用 winsock2（经 network/platform.hpp 引入，顺序在 windows.h 之前），
 *       Linux 走 POSIX 同名 API；平台差异全部封装在本类 .cpp 内。
 */

#include "transport.h"
#include "fragment_codec.h"      // fragment_stats（统计表）

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace message::node {

#pragma warning(push)
#pragma warning(disable: 4251)

/**
 * @brief UDP 组播载荷传输层
 */
class MYLIB_API udp_mcast_transport : public transport {
public:
    /**
     * @param group 组播组地址（如 239.255.42.97）
     * @param port  组播端口（与发现公告共用，靠魔数区分载荷/公告）
     */
    udp_mcast_transport(const std::string& group, std::uint16_t port);
    ~udp_mcast_transport() override;

    udp_mcast_transport(const udp_mcast_transport&) = delete;
    udp_mcast_transport& operator=(const udp_mcast_transport&) = delete;

    // ======================== transport 接口 ========================

    /// 文本载荷发布（JSON：≤kMaxFragmentBody(1368) B 单数据报；超限报错丢弃，符合 §4.4）
    void publish(const std::string& topic, const std::string& data) override;

    /// 文本载荷订阅（重组完成后回调，参数为完整文本/JSON 字符串）
    std::uint64_t subscribe(const std::string& topic,
                            std::function<void(const std::string&)> callback) override;

    /// 二进制载荷发布（> kMaxFragmentBody(1368) 自动分片，每片数据报 ≤ 1400 B）
    void publish_binary(const std::string& topic,
                        const std::vector<std::uint8_t>& blob) override;

    /// 二进制载荷订阅（重组完成后回调，参数为完整字节）
    std::uint64_t subscribe_binary(
        const std::string& topic,
        std::function<void(std::vector<std::uint8_t>)> callback) override;

    void unsubscribe(std::uint64_t id) override;
    std::vector<std::string> get_subscribed_topics() const override;

    /// 本 transport 支持二进制载荷通道（§4.4）
    bool supports_binary() const override;

    void advertise_service(const std::string& name,
                           std::function<std::string(const std::string&)> handler) override;
    std::string call_service(const std::string& host, int port,
                             const std::string& service_name,
                             const std::string& request,
                             int timeout_ms = 5000) override;

    void start() override;
    void shutdown() override;
    bool is_running() const override;
    const char* get_type() const override;

    // ======================== 专有接口 ========================

    const std::string& get_group() const;
    std::uint16_t get_port() const;

    /// 组播加入是否成功（false = 环境限制，收不到载荷）
    bool joined() const;
    /// 最近一次错误的说明（组播加入失败/绑定失败等，空 = 无错）
    std::string last_error() const;

    /// 统计表（发送片数/接收片数/重组成功/超时/版本/CRC 失败 …）
    fragment_stats& stats();
    const fragment_stats& stats() const;

    /// 关掉某 topic 的重组登记（unsubscribe 时内部调用；供测试直接调用）
    void register_topic(const std::string& topic);

    /**
     * @brief 指定组播出口与入组接口（可选，未调用时走内核默认选路）
     *
     * 默认行为与历史版本完全一致：发送 socket 不设 IP_MULTICAST_IF、接收侧
     * imr_interface 取 INADDR_ANY，出口交给内核按默认路由选路。该默认在多网卡
     * 主机上可能把组播发到物理网卡进入局域网，需要限定在本机的调用方应显式
     * 传入 127.0.0.1。
     *
     * 显式指定后：发送侧设 IP_MULTICAST_IF，接收侧以同一地址作 imr_interface。
     * 绑回环时同机多进程仍能互通（组播回环语义），跨机收不到；确有跨机部署
     * 需要时传物理网卡地址即可。
     *
     * 必须在 start() 之前调用，start() 之后调用不生效。显式指定接口后，地址
     * 解析或 setsockopt 失败一律使 start() 失败（不静默降级回内核选路）。
     *
     * @param ip 接口地址（点分十进制）；传空串等于恢复未指定状态
     */
    void set_multicast_interface(const std::string& ip);

    /**
     * @brief 发送侧故障注入（仅验收/自测用，默认全关）
     *
     * §4.4 规定 UDP 尽力而为、不重传，接收侧必须能「发现丢片 → 超时丢弃并计数」。
     * 该开关让发送端按概率丢片、按概率打乱片序，用来在本地稳定复现：
     *   · 乱序到达：重组器仍能按 frag_idx 归位（reassembled 计数增长）
     *   · 缺片到达：500 ms 后整消息丢弃（timeout_dropped 计数增长，日志可见）
     *
     * @param drop_rate 每片丢弃概率 [0,1]
     * @param reorder   是否打乱每批分片的发送顺序
     */
    void set_tx_fault(double drop_rate, bool reorder);

private:
    struct impl;
    std::unique_ptr<impl> impl_;
};

#pragma warning(pop)

} // namespace message::node
