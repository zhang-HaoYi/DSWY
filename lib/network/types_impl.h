#pragma once

#include "types.h"
#include "platform.h"
#include <algorithm>
#include <sstream>
#include <iomanip>

namespace network {

inline ipv4_address::ipv4_address() {
    octet[0] = octet[1] = octet[2] = octet[3] = 0;
    port = 0;
}

inline ipv4_address::ipv4_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t p)
    : port(p) {
    octet[0] = a;
    octet[1] = b;
    octet[2] = c;
    octet[3] = d;
}

inline ipv4_address::ipv4_address(const std::string& ip_string, uint16_t default_port) : port(default_port) {
    size_t dot1 = ip_string.find('.');
    size_t dot2 = ip_string.find('.', dot1 + 1);
    size_t dot3 = ip_string.find('.', dot2 + 1);
    size_t colon = ip_string.find(':');

    if (dot1 == std::string::npos || dot2 == std::string::npos || dot3 == std::string::npos) {
        return;
    }

    try {
        if (colon != std::string::npos) {
            port = static_cast<uint16_t>(std::stoi(ip_string.substr(colon + 1)));
        }

        octet[0] = static_cast<uint8_t>(std::stoi(ip_string.substr(0, dot1)));
        octet[1] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot1 + 1, dot2 - dot1 - 1)));
        octet[2] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot2 + 1, dot3 - dot2 - 1)));
        octet[3] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot3 + 1, (colon != std::string::npos) ? colon - dot3 - 1 : std::string::npos)));
    } catch (...) {
        octet[0] = octet[1] = octet[2] = octet[3] = 0;
        port = 0;
    }
}

inline ipv4_address::ipv4_address(const std::string& ip_string) : port(0) {
    size_t dot1 = ip_string.find('.');
    size_t dot2 = ip_string.find('.', dot1 + 1);
    size_t dot3 = ip_string.find('.', dot2 + 1);
    size_t colon = ip_string.find(':');

    if (dot1 == std::string::npos || dot2 == std::string::npos || dot3 == std::string::npos) {
        return;
    }

    try {
        if (colon != std::string::npos) {
            port = static_cast<uint16_t>(std::stoi(ip_string.substr(colon + 1)));
        }

        octet[0] = static_cast<uint8_t>(std::stoi(ip_string.substr(0, dot1)));
        octet[1] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot1 + 1, dot2 - dot1 - 1)));
        octet[2] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot2 + 1, dot3 - dot2 - 1)));
        octet[3] = static_cast<uint8_t>(std::stoi(ip_string.substr(dot3 + 1, (colon != std::string::npos) ? colon - dot3 - 1 : std::string::npos)));
    } catch (...) {
        octet[0] = octet[1] = octet[2] = octet[3] = 0;
        port = 0;
    }
}

inline ipv4_address::ipv4_address(uint32_t ip, uint16_t p) : port(p) {
    octet[0] = static_cast<uint8_t>((ip >> 0) & 0xFF);
    octet[1] = static_cast<uint8_t>((ip >> 8) & 0xFF);
    octet[2] = static_cast<uint8_t>((ip >> 16) & 0xFF);
    octet[3] = static_cast<uint8_t>((ip >> 24) & 0xFF);
}

inline std::string ipv4_address::to_string() const {
    std::ostringstream oss;
    oss << static_cast<int>(octet[0]) << "."
        << static_cast<int>(octet[1]) << "."
        << static_cast<int>(octet[2]) << "."
        << static_cast<int>(octet[3]) << ":"
        << port;
    return oss.str();
}

inline uint32_t ipv4_address::to_uint32() const {
    return (static_cast<uint32_t>(octet[0]) |
            (static_cast<uint32_t>(octet[1]) << 8) |
            (static_cast<uint32_t>(octet[2]) << 16) |
            (static_cast<uint32_t>(octet[3]) << 24));
}

inline bool ipv4_address::is_valid() const {
    return (octet[0] != 0 || octet[1] != 0 || octet[2] != 0 || octet[3] != 0);
}

inline ipv4_address ipv4_address::any(uint16_t p) {
    return ipv4_address(0, 0, 0, 0, p);
}

inline ipv4_address ipv4_address::loopback(uint16_t p) {
    return ipv4_address(127, 0, 0, 1, p);
}

inline ipv4_address ipv4_address::broadcast(uint16_t p) {
    return ipv4_address(255, 255, 255, 255, p);
}

inline ipv6_address::ipv6_address() : zone_id(0), port(0) {}

inline ipv6_address::ipv6_address(uint16_t zone, uint16_t p) : zone_id(static_cast<uint8_t>(zone)), port(p) {}

inline std::string ipv6_address::to_string() const {
    std::ostringstream oss;
    oss << "[::" << zone_id << "]:" << port;
    return oss.str();
}

inline bool ipv6_address::is_valid() const {
    return zone_id != 0 || port != 0;
}

inline ipv6_address ipv6_address::any(uint16_t p) {
    return ipv6_address(0, p);
}

inline ipv6_address ipv6_address::loopback(uint16_t p) {
    return ipv6_address(1, p);
}

}
