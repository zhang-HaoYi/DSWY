/**
 * @file test_byteorder.cpp
 * @brief 验证字节序问题
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <iostream>
#include <iomanip>

int main() {
    MES::get_console().set_console_utf8();

    network::ipv4_address addr("127.0.0.1", 80);

    std::cout << "127.0.0.1 的 octet: "
              << (int)addr.octet[0] << "."
              << (int)addr.octet[1] << "."
              << (int)addr.octet[2] << "."
              << (int)addr.octet[3] << std::endl;

    std::cout << "to_uint32(): 0x" << std::hex << std::setw(8) << std::setfill('0')
              << addr.to_uint32() << std::dec << std::endl;

    std::cout << "INADDR_LOOPBACK: 0x" << std::hex << std::setw(8) << std::setfill('0')
              << INADDR_LOOPBACK << std::dec << std::endl;

    std::cout << "htonl(to_uint32()): 0x" << std::hex << std::setw(8) << std::setfill('0')
              << htonl(addr.to_uint32()) << std::dec << std::endl;

    std::cout << "htonl(INADDR_LOOPBACK): 0x" << std::hex << std::setw(8) << std::setfill('0')
              << htonl(INADDR_LOOPBACK) << std::dec << std::endl;

    return 0;
}
