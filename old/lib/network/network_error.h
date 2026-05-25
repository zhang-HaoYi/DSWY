#pragma once

#include "types.h"
#include <stdexcept>

namespace network {

class network_exception : public std::runtime_error {
public:
    network_exception(const std::string& message, int error_code = 0)
        : std::runtime_error(message), error_code_(error_code) {}

    int error_code() const { return error_code_; }

private:
    int error_code_;
};

class socket_exception : public network_exception {
public:
    socket_exception(const std::string& operation, int error_code)
        : network_exception(operation + " failed: " + translate_error_message(error_code), error_code) {}

private:
    static std::string translate_error_message(int error_code);
};

class connection_refused_exception : public network_exception {
public:
    connection_refused_exception()
        : network_exception("Connection refused", 10061) {}
};

class connection_timeout_exception : public network_exception {
public:
    connection_timeout_exception()
        : network_exception("Connection timed out", 10060) {}
};

class connection_reset_exception : public network_exception {
public:
    connection_reset_exception()
        : network_exception("Connection reset by peer", 10054) {}
};

class would_block_exception : public network_exception {
public:
    would_block_exception()
        : network_exception("Operation would block", 10035) {}
};

class invalid_socket_exception : public network_exception {
public:
    invalid_socket_exception()
        : network_exception("Invalid socket", 0) {}
};

}