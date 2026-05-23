#pragma once

#include <cstdint>
#include <string>

namespace network {

enum class protocol_type : uint8_t {
    tcp,
    udp
};

enum class address_family : uint8_t {
    ipv4,
    ipv6,
    unspecified
};

enum class socket_state : uint8_t {
    closed,
    opening,
    opened,
    listening,
    connected,
    error
};

struct ipv4_address {
    uint8_t octet[4];
    uint16_t port;

    ipv4_address();
    ipv4_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port);
    ipv4_address(const std::string& ip_string, uint16_t default_port);
    explicit ipv4_address(const std::string& ip_string);
    explicit ipv4_address(uint32_t ip, uint16_t port);

    std::string to_string() const;
    uint32_t to_uint32() const;
    bool is_valid() const;

    static ipv4_address any(uint16_t port);
    static ipv4_address loopback(uint16_t port);
    static ipv4_address broadcast(uint16_t port);
};

struct ipv6_address {
    uint8_t zone_id;
    uint16_t port;

    ipv6_address();
    ipv6_address(uint16_t zone, uint16_t port);

    std::string to_string() const;
    bool is_valid() const;

    static ipv6_address any(uint16_t port);
    static ipv6_address loopback(uint16_t port);
};

using address = ipv4_address;

struct socket_config {
    bool non_blocking = false;
    bool reuse_address = true;
    bool reuse_port = false;
    bool keep_alive = false;
    uint32_t send_buffer_size = 0;
    uint32_t recv_buffer_size = 0;
    uint32_t timeout_ms = 0;
};

}
